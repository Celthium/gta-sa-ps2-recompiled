// [sa] MENUMOUSE: see sa_menumouse.h.
#include "game/sa_menumouse.h"

#include "game/sa_addr.h"
#include "game/sa_mapmenu.h" // the pointer in the 640 x 448 menu picture (menuPointer)
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/env.h"
#include "util/settings_rows.h"
#include "ps2_runtime.h" // PS2_RAM_SIZE

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace gtasa::menumouse
{
    namespace
    {
        using namespace ::gtasa::addr::byfile::frontend;
        using ::gtasa::addr::kMenuActive;

        constexpr uint16_t PAD_UP = 0x0010u, PAD_RIGHT = 0x0020u, PAD_DOWN = 0x0040u, PAD_LEFT = 0x0080u,
                           PAD_TRIANGLE = 0x1000u, PAD_CROSS = 0x4000u;

        // ---- the page on screen, from guest RAM (readPage) ----
        constexpr int kMaxRows = static_cast<int>(kEntries);
        struct Row
        {
            float y0 = 0, y1 = 0; // the row's band in the 640 x 448 picture (full width)
            bool selectable = false;
        };
        struct Page
        {
            int screen = -1;
            int selected = -1; // FrontEndMenuManager +0x60
            bool inPage = false; // +0x84: the page has the focus (else the tab bar)
            bool tabs = false;   // the pause menu's tab bar is drawn (not the start-up front end)
            int tab = 0;         // 1..8
            int count = 0;
            Row rows[kMaxRows];
        };

        // The tab bar (0x2420F0): two rows of four, centred, widths by GetStringWidth (by language). The centres measured with
        // the American text; a click goes to the nearest centre of its row, which other languages' widths move little.
        constexpr float kTabRowY0[2] = {381.0f, 403.0f}, kTabRowY1[2] = {403.0f, 426.0f};
        constexpr float kTabCentre[8] = {222.0f, 288.0f, 349.5f, 415.0f, 198.5f, 293.0f, 371.5f, 459.0f};
        constexpr float kTabX0 = 130.0f, kTabX1 = 510.0f; // a little past the widest row

        int s16(const uint8_t *ram, uint32_t a)
        {
            int16_t v;
            std::memcpy(&v, ram + a, 2);
            return v;
        }

        bool readPage(const uint8_t *ram, Page &pg)
        {
            if (ram[kMenuActive] == 0 || ram[kAdjustMode] != 0) // the screen-position adjust keeps the pad's own keys
                return false;
            const int screen = static_cast<int8_t>(ram[kScreen]);
            if (screen < 0 || screen >= static_cast<int>(kScreenCount))
                return false;
            pg.screen = screen;
            pg.inPage = ram[kInPage] != 0;
            pg.tab = static_cast<int8_t>(ram[kTab]);
            pg.tabs = ram[kNoTabs] == 0 && pg.tab >= 1 && pg.tab <= 8;
            int32_t sel;
            std::memcpy(&sel, ram + kSelected, 4);
            pg.selected = sel;
            // the entries, placed as the entry drawing does (0x234B60): x == y == 0 or type 37 is "below the one before"
            const uint32_t base = kScreens + static_cast<uint32_t>(screen) * kScreenSize + 8u;
            int prevX = 0, prevY = 0;
            const uint8_t firstAction = ram[base];
            pg.count = 0;
            for (int i = 0; i < kMaxRows; ++i)
            {
                const uint32_t e = base + static_cast<uint32_t>(i) * kEntrySize;
                const uint8_t action = ram[e];
                if (action == 0)
                    break;
                const int type = static_cast<int8_t>(ram[e + 9]);
                int x = s16(ram, e + 12), y = s16(ram, e + 14);
                if ((x == 0 && y == 0) || type == 37)
                {
                    if (i == 0 || (i == 1 && firstAction == 3))
                        x = 320, y = 130;
                    else
                        x = prevX, y = prevY + 30;
                }
                prevX = x, prevY = y;
                Row &r = pg.rows[pg.count++];
                const bool slot = type >= 2 && type <= 9; // a save slot: smaller text, rows 20 apart
                r.y0 = static_cast<float>(slot ? y : y - 2);
                r.y1 = static_cast<float>(slot ? y + 20 : y + 28);
                r.selectable = action != 1 && action != 3;
            }
            return true;
        }

        // ---- the presses the mouse queues: each a clean edge for the game (down for kDown polls, up for kUp) ----
        constexpr int kDown = 2, kUp = 2;
        struct Pulse
        {
            uint16_t mask = 0;
            int phase = 0;
        };
        struct State
        {
            Pulse pulse;
            float lastX = -1, lastY = -1;
            int prevButtons = 0;
            bool wheelPrev[2] = {false, false};
            int downRow = -1, downTab = 0; // where the left button went down
            bool downInPage = false;       // down on the page's picture while the tab bar had the focus
            int tabGoal = 0;               // a clicked tab: back to the tab bar, step there, enter
            int tabSteps = 0;              // steps left (a tab the game skips does not loop forever)
            uint32_t polls = 0, clicks = 0, hovers = 0, tabClicks = 0, backs = 0, wheels = 0;
            Page last;
            bool lastValid = false;
        } g_s;
        std::mutex g_mu; // `menumouse` reads g_s from the control channel's thread
        const bool g_envOff = sa_env::off("SA_MENU_MOUSE_CORE"); // a kill switch for the whole layer (tests)

        bool menuMouseOn() { return !g_envOff && settings::value("controls.menu_mouse") != 0; }

        int rowAt(const Page &pg, float y)
        {
            for (int i = 0; i < pg.count; ++i)
                if (pg.rows[i].selectable && y >= pg.rows[i].y0 && y < pg.rows[i].y1)
                    return i;
            return -1;
        }

        int tabAt(const Page &pg, float x, float y)
        {
            if (!pg.tabs || x < kTabX0 || x >= kTabX1)
                return 0;
            for (int row = 0; row < 2; ++row)
                if (y >= kTabRowY0[row] && y < kTabRowY1[row])
                {
                    int best = 0;
                    float bestD = 1e9f;
                    for (int i = 0; i < 4; ++i)
                        if (const float d = std::fabs(x - kTabCentre[row * 4 + i]); d < bestD)
                            bestD = d, best = row * 4 + i + 1;
                    return best;
                }
            return 0;
        }

        bool pulseBusy(const State &s) { return s.pulse.mask != 0; }
        void pulseQueue(State &s, uint16_t mask)
        {
            if (!pulseBusy(s))
                s.pulse = Pulse{mask, 0};
        }
        void pulsePlay(State &s, uint16_t &btns)
        {
            if (!s.pulse.mask)
                return;
            if (s.pulse.phase < kDown)
                btns = static_cast<uint16_t>(btns & ~s.pulse.mask);
            if (++s.pulse.phase >= kDown + kUp)
                s.pulse = Pulse{};
        }
        void reset(State &s)
        {
            s.pulse = Pulse{};
            s.downRow = -1;
            s.downTab = s.tabGoal = s.tabSteps = 0;
            s.downInPage = false;
            s.lastValid = false;
        }
        // one D-pad step from tab `c` towards `t` (Left / Right cycle in a row of four, Up / Down swap the rows)
        uint16_t tabStep(int c, int t)
        {
            if ((c - 1) / 4 != (t - 1) / 4)
                return PAD_DOWN;
            return t > c ? PAD_RIGHT : PAD_LEFT;
        }
    }

    void registerSettings()
    {
        settings::Rows{"Keyboard & mouse", "Mouse"}.toggle(
            "controls.menu_mouse", "Mouse in the pause menu",
            "Point at a row to select it, click to choose, wheel to change a value, right click to go back.", 1, "SA_MENU_MOUSE");
    }

    bool apply(uint8_t *ram, uint16_t &btns)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        State &s = g_s;
        Page pg;
        if (!ram || !menuMouseOn() || !readPage(ram, pg))
        {
            reset(s);
            return false;
        }
        ++s.polls;
        s.last = pg;
        s.lastValid = true;
        const bool hadPulse = pulseBusy(s);
        pulsePlay(s, btns);

        float x = 0, y = 0;
        int buttons = 0;
        const bool valid = gtasa::mapmenu::menuPointer(x, y, buttons);
        const bool left = valid && (buttons & 1), right = valid && (buttons & 2);
        const bool prevLeft = s.prevButtons & 1, prevRight = s.prevButtons & 2;
        s.prevButtons = valid ? buttons : 0;
        const bool moved = valid && (std::fabs(x - s.lastX) + std::fabs(y - s.lastY) > 0.5f);
        if (valid)
            s.lastX = x, s.lastY = y;
        const int row = valid ? rowAt(pg, y) : -1;
        const int tab = valid ? tabAt(pg, x, y) : 0;

        // hover inside a page: the entry under a moving pointer is selected (the game reads +0x60 every frame; the selection
        // worker 0x23A050 only ever lands on selectable entries, and so does this)
        if (moved && pg.inPage && row >= 0 && row != pg.selected && s.tabGoal == 0)
        {
            const int32_t v = row;
            std::memcpy(ram + kSelected, &v, 4);
            pg.selected = row;
            ++s.hovers;
        }

        // a clicked tab: Triangle back to the tab bar, the D-pad to the tab, Cross into the page
        if (s.tabGoal && !pulseBusy(s))
        {
            if (pg.inPage)
                pulseQueue(s, PAD_TRIANGLE);
            else if (pg.tab != s.tabGoal && s.tabSteps-- > 0)
                pulseQueue(s, tabStep(pg.tab, s.tabGoal));
            else
            {
                if (pg.tab == s.tabGoal)
                    pulseQueue(s, PAD_CROSS);
                s.tabGoal = 0;
            }
        }

        // the wheel: Left / Right on the selected entry (sliders, switches, choices; the stats panel)
        const bool wheelUp = ps2control::keyDown(platform::KEY_WHEEL_UP), wheelDown = ps2control::keyDown(platform::KEY_WHEEL_DOWN);
        if (pg.inPage && !pulseBusy(s) && ((wheelUp && !s.wheelPrev[0]) || (wheelDown && !s.wheelPrev[1])))
        {
            ++s.wheels;
            pulseQueue(s, wheelUp ? PAD_RIGHT : PAD_LEFT);
        }
        s.wheelPrev[0] = wheelUp;
        s.wheelPrev[1] = wheelDown;

        // the left button: a press and release on the same place
        if (left && !prevLeft)
        {
            s.downRow = row;
            s.downTab = tab;
            s.downInPage = !pg.inPage && tab == 0 && y < kTabRowY0[0];
        }
        if (!left && prevLeft && !pulseBusy(s))
        {
            if (s.downTab && s.downTab == tab) // a tab: go there and in
            {
                ++s.tabClicks;
                if (pg.tab == tab && !pg.inPage)
                    pulseQueue(s, PAD_CROSS);
                else
                    s.tabGoal = tab, s.tabSteps = 8;
            }
            else if (pg.inPage && s.downRow >= 0 && s.downRow == row && row == pg.selected) // the selected entry: Cross
            {
                ++s.clicks;
                pulseQueue(s, PAD_CROSS);
            }
            else if (s.downInPage && tab == 0 && y < kTabRowY0[0]) // the page's picture while the tab bar has the focus: in
            {
                ++s.clicks;
                pulseQueue(s, PAD_CROSS);
            }
        }
        if (!left)
            s.downRow = -1, s.downTab = 0, s.downInPage = false;
        // the right button: back (Triangle)
        if (right && !prevRight && !pulseBusy(s))
        {
            ++s.backs;
            s.tabGoal = 0;
            pulseQueue(s, PAD_TRIANGLE);
        }
        return hadPulse || pulseBusy(s);
    }

    void idle()
    {
        std::lock_guard<std::mutex> lock(g_mu);
        reset(g_s);
    }

    void install()
    {
        // menumouse -> ok on= valid= page= inpage= tab= selected= rows= pulse= goal= polls= clicks= hovers= tabclicks= backs= wheels=
        //              then each row "i:y0-y1" ("x" = not selectable)
        ps2control::addCommand("menumouse", [](const std::string &, ps2control::Reply reply) {
            std::lock_guard<std::mutex> lock(g_mu);
            const State &s = g_s;
            char buf[320];
            std::snprintf(buf, sizeof buf,
                          "ok on=%d valid=%d page=%d inpage=%d tab=%d selected=%d rows=%d pulse=%04x goal=%d polls=%u clicks=%u hovers=%u "
                          "tabclicks=%u backs=%u wheels=%u",
                          menuMouseOn() ? 1 : 0, s.lastValid ? 1 : 0, s.last.screen, s.last.inPage ? 1 : 0, s.last.tab, s.last.selected,
                          s.last.count, s.pulse.mask, s.tabGoal, s.polls, s.clicks, s.hovers, s.tabClicks, s.backs, s.wheels);
            std::string out = buf;
            for (int i = 0; s.lastValid && i < s.last.count; ++i)
            {
                const Row &r = s.last.rows[i];
                std::snprintf(buf, sizeof buf, " %d:%.0f-%.0f%s", i, r.y0, r.y1, r.selectable ? "" : "x");
                out += buf;
            }
            reply(out);
        });
    }
}
