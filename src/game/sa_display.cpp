// [sa] The 3D view in a picture wider (Hor+) or narrower (Vert+) than 4:3.
//
// The host shows the game's 640x448 frame at the display aspect (present::displayAspect, `display.aspect` / Match window)
// and squeezes the 2D (HUD, sprites) back to its 4:3 shape. The 3D view is the game's own: every frame
// DoRWStuffStartOfFrame (0x245F00, and its three variants in 0x246610) calls CDraw::CalculateAspectRatio (0x1130D0:
// 16:9 with the pause menu's Widescreen on, 5:4 while the camera's cinematic bars are up, else 4:3, kept in CDraw's
// aspect $gp+0xFC) and then CameraSize (0x111F50) with the view window's half width tan(FOV / 2) in f12 and that aspect
// in f13 (half height = f12 / f13). Nothing there knew the display aspect, so a wide picture showed the 4:3 view
// stretched across (1.68 times too wide at 2420x1080; with the menu's Widescreen on the 16:9 view, 1.26 times).
//
// With a display aspect other than 4:3 (widening w = aspect / (4/3)):
//  * CalculateAspectRatio: the menu's 16:9 is taken back to 4:3 (the host's widening replaces it; the cinematic 5:4
//    stays), so the game's own screen maths (sprites, coronas, aiming) keep their 4:3 frame, which the host squeezes.
//  * CameraSize, from the four start-of-frame calls only: half width x max(w, 1), aspect x w, so the half height stays
//    the 4:3 view's above 4:3 (Hor+: more to the sides) and grows by 1 / w below it (Vert+: more above and below).
//  * CCamera::CalculateDerivedValues (0x21EDB0): its frustum planes (IsSphereVisible: square, at FOV / 2 from the
//    middle) are built for a FOV widened to max(w, 1 / w) times the half width, so nothing in the wider view is culled.
//    CDraw's FOV (0x664B80) is put back right after; the LOD distances (70 / FOV) do not change.
//  * [sa] SKYWIDE: the sky (fn_002EDC40, five Im3D bands drawn first each frame; the colour buffer is never cleared) puts
//    its quads' corners at 1.4 x the forward distance to each side: twice the 4:3 view's half width at 70 degrees, short of
//    the wider view (and of the car camera's FOV at speed). Where it fell short, the screen's sides above the horizon kept
//    the last frames' picture, which the colour filter brightened frame after frame into a saturated yellow wedge (user
//    report: a yellow rectangle at the left / right edge while driving at noon). Each band's left / right corner pairs
//    are pushed apart about their middle by max(w, 1) for that call (the sky's colours change only with height).
//    SA_SKY_WIDE=0 / `skywide 0`: as before.
// At 4:3 nothing changes (the menu's Widescreen still gives its anamorphic 16:9 view, as on the PS2).
// SA_HORPLUS=0 / `horplus 0`: the game's view as before (stretched).
#include "game/sa_display.h"
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "game/sa_guest.h" // inRam
#include "game/sa_hook.h" // callGuest
#include "game/sa_hud.h" // [sa] AIMMARK: the HUD squeeze, the marker's place for the classifier
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gtasa::display
{
    namespace
    {
        // kFnCalcAspect, kFnCameraSize, kFnDerived, kDrawFov, kDegToRad, kRaFrameStart: src/game/sa_addr.h
        using namespace ::gtasa::addr::worldrender::display;
        using ::gtasa::addr::kDrawAspect; // CDraw's aspect ($gp + 0xFC)

        PS2Runtime::RecompiledFunction g_origAspect = nullptr, g_origSize = nullptr, g_origDerived = nullptr, g_origScreen = nullptr;
        std::atomic<bool> g_markFix{true};      // [sa] AIMMARK: SA_AIM_MARKER_FIX=0 / `aimmarker 0`: as before
        std::atomic<uint32_t> g_markCalls{0};
        std::atomic<bool> g_on{true};
        std::atomic<float> g_sx{1.0f}, g_sy{1.0f}; // the scale the last CameraSize got
        std::atomic<uint32_t> g_sizeCalls{0}, g_menuWide{0}, g_derivedCalls{0};

        float rdf(const uint8_t *rdram, uint32_t a)
        {
            float f;
            std::memcpy(&f, rdram + a, 4);
            return f;
        }
        void wrf(uint8_t *rdram, uint32_t a, float f) { std::memcpy(rdram + a, &f, 4); }

        // the display's widening over 4:3 (1 when off or at 4:3)
        float widening()
        {
            if (!g_on.load(std::memory_order_relaxed))
                return 1.0f;
            const float w = std::clamp(present::displayAspect(true), 0.5f, 4.0f) / (4.0f / 3.0f);
            return std::fabs(w - 1.0f) < 1e-3f ? 1.0f : w;
        }

        PS2_GUEST_CC void calcAspect(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_origAspect(rdram, ctx, runtime);
            if (widening() == 1.0f)
                return;
            const float a = rdf(rdram, kDrawAspect);
            if (std::fabs(a - 16.0f / 9.0f) < 1e-3f)
            {
                wrf(rdram, kDrawAspect, 4.0f / 3.0f);
                ctx->f[0] = 4.0f / 3.0f;
                g_menuWide.fetch_add(1, std::memory_order_relaxed);
            }
        }

        PS2_GUEST_CC void cameraSize(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if (std::find(std::begin(kRaFrameStart), std::end(kRaFrameStart), ra) != std::end(kRaFrameStart))
            {
                const float w = widening();
                const float sx = std::max(w, 1.0f), sy = std::min(w, 1.0f);
                if (w != 1.0f && ctx->f[12] > 0.0f && ctx->f[13] > 0.0f)
                {
                    ctx->f[12] *= sx;
                    ctx->f[13] *= w;
                    g_sizeCalls.fetch_add(1, std::memory_order_relaxed);
                }
                g_sx.store(w != 1.0f ? sx : 1.0f, std::memory_order_relaxed);
                g_sy.store(w != 1.0f ? sy : 1.0f, std::memory_order_relaxed);
            }
            g_origSize(rdram, ctx, runtime);
        }

        // [sa] AIMMARK: the lock-on marker (CWeaponEffects::Render) is 2D the host squeezes toward the picture's middle (the HUD's
        // 4:3 shape), but its place comes from CSprite::CalcScreenCoors, already right in the wide view: it landed between the
        // target and the middle (at 21:9 about 57 % of the way out). For the marker's calls only, the place is pushed out by
        // 1 / squeeze, so the squeeze brings its middle back onto the target and gives its shape the 4:3 proportions.
        PS2_GUEST_CC void calcScreenCoors(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if (!g_markFix.load(std::memory_order_relaxed) || ra < kWeaponEffectsRender || ra >= kWeaponEffectsRenderEnd)
                return g_origScreen(rdram, ctx, runtime);
            const uint32_t out = GPR_U32(ctx, 5), pw = GPR_U32(ctx, 6);
            if (!sa_hook::callGuest(g_origScreen, kFnCalcScreenCoors, ra, rdram, ctx, runtime))
                return; // cut by a checkpoint: the scheduler finishes it (this frame's marker as before)
            float sx = 1.0f, sy = 1.0f;
            gtasa::hud::squeeze(sx, sy);
            if (GPR_U32(ctx, 2) == 0u || !sa_guest::inRam(out, 8u) || !sa_guest::inRam(pw, 4u))
                return;
            float x = rdf(rdram, out), y = rdf(rdram, out + 4u);
            if (!std::isfinite(x) || !std::isfinite(y))
                return;
            if (sx > 0.05f && sx < 0.999f)
                x = 320.0f + (x - 320.0f) / sx;
            if (sy > 0.05f && sy < 0.999f)
                y = 224.0f + (y - 224.0f) / sy;
            wrf(rdram, out, x);
            wrf(rdram, out + 4u, y);
            // the marker's extent for the classifier: the larger entry's size at this depth, with room for its ring
            float size = 0.0f;
            for (uint32_t i = 0; i < 2; ++i)
                size = std::max(size, rdf(rdram, kCrossHairs + kCrossHairStride * i + 0x18u));
            const float w = rdf(rdram, pw);
            const float half = std::isfinite(size * w) ? std::clamp(2.0f * size * w, 24.0f, 120.0f) : 48.0f;
            gtasa::hud::noteAimMarker(x, y, half);
            g_markCalls.fetch_add(1, std::memory_order_relaxed);
        }

        // [sa] SKYWIDE (see the top of the file)
        PS2Runtime::RecompiledFunction g_origSkyQuad = nullptr;
        std::atomic<bool> g_skyWide{true};
        std::atomic<uint32_t> g_skyCalls{0};

        PS2_GUEST_CC void skyQuad(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            const float k = std::max(widening(), 1.0f);
            if (!g_skyWide.load(std::memory_order_relaxed) || k <= 1.0001f ||
                std::find(std::begin(kRaSkyBands), std::end(kRaSkyBands), ra) == std::end(kRaSkyBands))
                return g_origSkyQuad(rdram, ctx, runtime);
            uint32_t p[4];
            float v[4][3], saved[4][3];
            for (int i = 0; i < 4; ++i)
            {
                p[i] = GPR_U32(ctx, 4 + i);
                if (!sa_guest::inRam(p[i], 12u))
                    return g_origSkyQuad(rdram, ctx, runtime);
                for (int j = 0; j < 3; ++j)
                    v[i][j] = saved[i][j] = rdf(rdram, p[i] + 4u * j);
            }
            // a left / right pair at the same height: apart along the (horizontal) right vector only
            auto widen = [&](int a, int b) {
                const float dx = 0.5f * (v[b][0] - v[a][0]), dy = 0.5f * (v[b][1] - v[a][1]), dz = 0.5f * (v[b][2] - v[a][2]);
                const float len = std::sqrt(dx * dx + dy * dy);
                if (!(len > 1e-3f) || !(len < 1e5f) || std::fabs(dz) > 0.1f * len)
                    return false;
                const float cx = v[a][0] + dx, cy = v[a][1] + dy;
                v[a][0] = cx - dx * k, v[a][1] = cy - dy * k;
                v[b][0] = cx + dx * k, v[b][1] = cy + dy * k;
                return true;
            };
            if (!widen(0, 1) || !widen(2, 3))
                return g_origSkyQuad(rdram, ctx, runtime);
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 2; ++j)
                    wrf(rdram, p[i] + 4u * j, v[i][j]);
            g_skyCalls.fetch_add(1, std::memory_order_relaxed);
            // the quad add copies its corners first; the caller's own vectors are put back after it (cut by a checkpoint: left
            // widened, which only makes a later band that reuses one wider still)
            if (!sa_hook::callGuest(g_origSkyQuad, kFnSkyQuad, ra, rdram, ctx, runtime))
                return;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 2; ++j)
                    wrf(rdram, p[i] + 4u * j, saved[i][j]);
        }

        PS2_GUEST_CC void derivedValues(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float w = widening();
            const float fov = rdf(rdram, kDrawFov), k = rdf(rdram, kDegToRad);
            if (w == 1.0f || !(fov > 1.0f && fov < 170.0f) || !(k > 0.0f && k < 1.0f))
                return g_origDerived(rdram, ctx, runtime);
            const float m = std::max(w, 1.0f / w);
            const float wide = 2.0f * std::atan(std::tan(fov * k * 0.5f) * m) / k;
            wrf(rdram, kDrawFov, std::min(wide, 170.0f)); // degrees, as CDraw keeps it
            g_origDerived(rdram, ctx, runtime);
            wrf(rdram, kDrawFov, fov);
            g_derivedCalls.fetch_add(1, std::memory_order_relaxed);
        }
    }

    namespace
    {
        // `name [0|1]`: switch a fix on / off (only once hooked) -> "ok name=V calls=N"
        void addSwitch(const char *name, std::atomic<bool> &on, const std::atomic<uint32_t> &calls, bool hooked)
        {
            const std::string verb = name;
            ps2control::addCommand(verb, [verb, &on, &calls, hooked](const std::string &args, ps2control::Reply reply) {
                if (!args.empty() && (args[0] == '0' || args[0] == '1') && hooked)
                    on = args[0] == '1';
                reply("ok " + verb + "=" + std::to_string(on ? 1 : 0) + " calls=" + std::to_string(calls.load()));
            });
        }
    }

    void viewScale(float &sx, float &sy)
    {
        sx = g_sx.load(std::memory_order_relaxed);
        sy = g_sy.load(std::memory_order_relaxed);
    }

    void install(PS2Runtime &runtime)
    {
        if (sa_env::off("SA_HORPLUS"))
            g_on = false;
        if (sa_env::off("SA_AIM_MARKER_FIX"))
            g_markFix = false;
        if (sa_env::off("SA_SKY_WIDE"))
            g_skyWide = false;
        if (!sa_hook::replace(runtime, kFnSkyQuad, &skyQuad, g_origSkyQuad, "display"))
            g_skyWide = false;
        if (!sa_hook::replace(runtime, kFnCalcScreenCoors, &calcScreenCoors, g_origScreen, "display"))
            g_markFix = false;
        g_origAspect = runtime.lookupFunction(kFnCalcAspect);
        g_origSize = runtime.lookupFunction(kFnCameraSize);
        g_origDerived = runtime.lookupFunction(kFnDerived);
        const bool ok = g_origAspect && g_origSize && g_origDerived;
        if (ok)
        {
            runtime.replaceFunction(kFnCalcAspect, &calcAspect);
            runtime.replaceFunction(kFnCameraSize, &cameraSize);
            runtime.replaceFunction(kFnDerived, &derivedValues);
        }
        std::fprintf(stderr, "[display] 3D view follows the display aspect (Hor+ / Vert+): %s\n",
                     ok ? (g_on ? "on" : "off (SA_HORPLUS=0)") : "not hooked");
        std::fprintf(stderr, "[display] sky wide enough for the wide view: %s\n",
                     g_origSkyQuad ? (g_skyWide ? "on" : "off (SA_SKY_WIDE=0)") : "not hooked");
        addSwitch("aimmarker", g_markFix, g_markCalls, g_origScreen != nullptr);
        addSwitch("skywide", g_skyWide, g_skyCalls, g_origSkyQuad != nullptr);
        ps2control::addCommand("horplus", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty() && (args[0] == '0' || args[0] == '1'))
                g_on = args[0] == '1';
            char t[192];
            std::snprintf(t, sizeof(t), "ok horplus=%d widening=%.3f sx=%.3f sy=%.3f size_calls=%u menu16x9=%u derived=%u", g_on ? 1 : 0,
                          widening(), g_sx.load(), g_sy.load(), g_sizeCalls.load(), g_menuWide.load(), g_derivedCalls.load());
            reply(t);
        });
    }
}
