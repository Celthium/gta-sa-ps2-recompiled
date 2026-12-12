// [sa] See sa_hudtext.h.
#include "game/sa_hudtext.h"
#include "game/sa_addr.h"
#include "game/sa_hook.h"
#include "game/sa_hud.h"
#include "util/clock.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace gtasa::hudtext
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::hudtext;

        std::atomic<bool> g_helpLeft{true}, g_subCentre{true};
        std::atomic<int64_t> g_helpNs{0};                        // when the help box was last drawn
        std::atomic<float> g_helpBottom{0.0f}, g_helpRight{0.0f}; // its extent (640x448 units)
        std::atomic<uint32_t> g_helpFrames{0}, g_subMoved{0};
        std::atomic<float> g_subX{0.0f};
        PS2Runtime::RecompiledFunction g_origHelp = nullptr, g_origPrint = nullptr;

        template <class T> T guestValue(const uint8_t *ram, uint32_t a)
        {
            T v;
            std::memcpy(&v, ram + a, sizeof v);
            return v;
        }

        PS2_GUEST_CC void helpBoxHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_origHelp(rdram, ctx, runtime);
            if (rdram[kHelpText] == 0 || guestValue<uint32_t>(rdram, kHelpState) == 0)
                return;
            // rows of 18.4 units from y 26 (the box from 21); the game keeps the line count + 3, taken once as the message
            // starts, when its button names can still wrap otherwise: two rows to spare (nothing else is drawn there)
            const float rows = guestValue<float>(rdram, kHelpRows) - 1.0f;
            const bool stat = guestValue<uint16_t>(rdram, kHelpStat) != 0; // a stat's name, its bar and +/-: one wider line
            g_helpBottom.store(34.0f + 18.5f * (rows >= 1.0f && rows <= 14.0f ? rows : 14.0f), std::memory_order_relaxed);
            g_helpRight.store(stat ? 420.0f : 245.0f, std::memory_order_relaxed);
            g_helpNs.store(sa_clock::nowNs(), std::memory_order_release);
            g_helpFrames.fetch_add(1, std::memory_order_relaxed);
        }

        // CFont::PrintString(x in f12, y in f13, text): the subtitles' two in-game calls only
        PS2_GUEST_CC void printString(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if ((ra == kRaSubtitle || ra == kRaSubtitleStats) && g_subCentre.load(std::memory_order_relaxed) && hud::layout() == 2)
            {
                float s = 1.0f, sy = 1.0f;
                hud::squeeze(s, sy);
                const float width = guestValue<float>(rdram, kFontCentreSize); // the longest line the wrapping allows
                if (s > 0.05f && s < 0.999f && width > 0.0f && width < 640.0f && ctx->f[12] > 320.0f && ctx->f[12] < 640.0f)
                {
                    // the radar (to x 140) or the stats box (to x 218) at the left edge, squeezed; the text about the middle
                    const float clear = (ra == kRaSubtitleStats ? 218.0f : 140.0f) * s + 12.0f;
                    const float middle = hud::radarBottomLeft() ? std::max(320.0f, clear + 0.5f * width * s) : 320.0f;
                    ctx->f[12] = std::min(ctx->f[12], 320.0f + (middle - 320.0f) / s);
                    g_subX.store(ctx->f[12], std::memory_order_relaxed);
                    g_subMoved.fetch_add(1, std::memory_order_relaxed);
                }
            }
            g_origPrint(rdram, ctx, runtime);
        }
    }

    void setHelpLeft(bool on) { g_helpLeft = on; }
    void setSubtitlesCentre(bool on) { g_subCentre = on; }
    bool helpLeft() { return g_helpLeft.load(std::memory_order_relaxed) && g_origHelp; }

    bool helpPiece(bool text, float x0, float y0, float x1, float y1)
    {
        // the renderer draws a frame or two after the game
        if (x0 < 24.0f || y0 < 16.0f || sa_clock::nowNs() - g_helpNs.load(std::memory_order_acquire) > 150000000)
            return false;
        if (x1 > g_helpRight.load(std::memory_order_relaxed) || y1 > g_helpBottom.load(std::memory_order_relaxed))
            return false;
        // the radio name shares the first row and can reach left to x ~198: its glyphs are wider than high (19.5 x 18), the
        // help box's higher than wide (17 x 20.5)
        return !text || x1 - x0 < y1 - y0;
    }

    void install(PS2Runtime &runtime)
    {
        sa_hook::replace(runtime, kFnDrawHelpText, &helpBoxHook, g_origHelp, "hudtext");
        sa_hook::replace(runtime, ::gtasa::addr::kFnFontPrintString, &printString, g_origPrint, "hudtext");
        ps2control::addCommand("hudtext", [](const std::string &args, ps2control::Reply reply) {
            // hudtext | hudtext help 0|1 | hudtext subs 0|1
            if (args == "help 0" || args == "help 1")
                setHelpLeft(args.back() == '1');
            else if (args == "subs 0" || args == "subs 1")
                setSubtitlesCentre(args.back() == '1');
            char t[160];
            std::snprintf(t, sizeof t, "ok help=%d frames=%u bottom=%.1f subs=%d moved=%u x=%.1f", helpLeft() ? 1 : 0, g_helpFrames.load(),
                          g_helpBottom.load(), g_subCentre.load() ? 1 : 0, g_subMoved.load(), g_subX.load());
            reply(t);
        });
    }
}
