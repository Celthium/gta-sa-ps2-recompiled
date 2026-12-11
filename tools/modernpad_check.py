#!/usr/bin/env python3
"""Hidden check of the modern gamepad layout (src/game/sa_controls.cpp MODERNPAD, setting controls.pad_layout,
docs/CONTROLS.md "Modern gamepad layout").

    python3 tools/modernpad_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/>

Starts the game hidden (own control port, a copy of the data dir), plugs in the stand-in pad (`pad2 on`), and for each
context holds one place of the pad at a time (`pad2 hold`, `pad2 trig`) and reads the PS2 report the game read (`pad`):

  on foot : LT -> R1 (aim), RT -> Circle (fire), B -> L1, LB / RB -> L2 / R2, A -> Cross
  car     : RT -> Cross (accelerate), LT -> Square (brake), LB / RB -> L2 / R2 (look left / right), RS -> L2 + R2 (look
            behind), A -> R1 (handbrake), X -> R3 (vehicle mission); layout 2 (drive-by on LB): LB -> L1, RB -> Circle
  classic : controls.pad_layout 0: RT -> R2, LT -> L2 (the pad as it is)
  menu    : B -> Triangle (back)

and the game text's prompts (`glyphs text xbox ...`) name the place that presses the button now ((LT) for R1 on foot).
Exits non-zero on a failure.
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

# PS2 report bits (active low)
SELECT, L3, R3, START, UP, RIGHT, DOWN, LEFT = 0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80
L2, R2, L1, R1, TRIANGLE, CIRCLE, CROSS, SQUARE = 0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x8000
# pad2 hold: platform::GamepadButton bits
P_A, P_B, P_X, P_Y, P_RS, P_LB, P_RB = 0x1, 0x2, 0x4, 0x8, 0x80, 0x100, 0x200


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47971)
    a = ap.parse_args()
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="modernpad_", unset=("SA_PAD_LAYOUT", "SA_PADMAP", "SA_PROMPTS"),
                           skip=("mods*", "recordings"), keep=a.keep, ini_lines=[])  # a scratch sa.ini, never yours
    c = g.send
    check = gamectl.Checks("  ")
    fails = check.fails

    def report():
        r = c("pad").split()  # ok <ctx> <buttons hex> ...
        return r[1], int(r[2], 16)

    def held(what, hold=0, lt=0.0, rt=0.0):
        c("pad2 hold %x" % hold)
        c("pad2 trig %.1f %.1f" % (lt, rt))
        time.sleep(0.4)
        ctx, b = report()
        c("pad2 hold 0")
        c("pad2 trig 0 0")
        time.sleep(0.3)
        return ctx, (~b) & 0xFFFF  # the PS2 buttons pressed

    def expect(what, pressed, want, also_not=0):
        ok = (pressed & want) == want and (pressed & also_not) == 0
        check(ok, "%s: pressed %04x, want %04x%s" % (what, pressed, want, (" without %04x" % also_not) if also_not else ""))

    with g:
        g.boot(600.0)
        if not g.wait_player():
            sys.exit("no player ped")
        c("trainer god 1")
        c("pad2 on Xbox Test Controller")
        time.sleep(1.0)
        # a real pad on this computer takes player 1: the stand-in pad plays player 1 for this run
        listing = c("pads")
        idx = None
        for part in listing.split("|")[1:]:
            f = part.split()
            if f and "Test" in part:
                idx = f[0]
        if idx is not None:
            c("pads set %s p1" % idx)
            time.sleep(1.0)
        print("  pads:", c("pads"), flush=True)
        c("setting controls.prompts 2")  # Xbox names
        c("setting controls.pad_layout 1")
        time.sleep(1.0)

        ctx, p = held("LT", lt=1.0)
        check(ctx == "foot", "on foot (%s)" % ctx)
        expect("foot LT -> R1", p, R1, L2)
        expect("foot RT -> Circle", held("RT", rt=1.0)[1], CIRCLE, R2)
        expect("foot B -> L1", held("B", P_B)[1], L1, CIRCLE)
        expect("foot LB -> L2", held("LB", P_LB)[1], L2, L1)
        expect("foot RB -> R2", held("RB", P_RB)[1], R2, R1)
        expect("foot A -> Cross", held("A", P_A)[1], CROSS)
        txt = c("glyphs text xbox Press ~j~ to aim, ~o~ to fire")
        check("(LT)" in txt and "(RT)" in txt, "foot prompts: %s" % txt)

        c("setting controls.pad_layout 0")
        time.sleep(0.5)
        expect("classic RT -> R2", held("RT", rt=1.0)[1], R2, CIRCLE)
        expect("classic B -> Circle", held("B", P_B)[1], CIRCLE, L1)
        txt = c("glyphs text xbox Press ~j~")
        check("(RB)" in txt, "classic prompts: %s" % txt)
        c("setting controls.pad_layout 1")

        def menu_up():
            return " menu=1" in c("ctx")

        def wait_menu(want, limit=6.0):
            end = time.time() + limit
            while time.time() < end:
                if menu_up() == want:
                    return True
                time.sleep(0.3)
            return False

        def pad_start():  # the pad's Menu / Start button (platform::GAMEPAD_START)
            c("pad2 hold 20")
            time.sleep(0.4)
            c("pad2 hold 0")

        for layout in ("0", "1"):  # the keyboard's Esc, reported only (a run with two pads: is it this layout's doing?)
            c("setting controls.pad_layout " + layout)
            c("press Escape 150")
            esc_ok = wait_menu(True)
            print("  info: layout %s: Esc %s the pause menu (stand-in pad as player 1)" % (layout, "opened" if esc_ok else "did NOT open"),
                  flush=True)
            for _ in range(4):
                if not menu_up():
                    break
                pad_start()
                wait_menu(False)
            time.sleep(1.0)
        c("setting controls.pad_layout 1")
        for _ in range(4):  # the pause menu again
            if menu_up():
                break
            c("press Escape 150")
            wait_menu(True)
        time.sleep(0.5)
        check(menu_up(), "pause menu open")
        # B goes back like Y: on the tab bar Triangle closes the menu, so go into a page first (the Display tab, clicked with
        # the menu mouse layer), then B must give the focus back to the tab bar (FrontEndMenuManager +0x84) with the menu still up
        for xy in ("459 414 0", "459 414 1", "459 414 0"):
            c("mapmouse " + xy)
            time.sleep(0.25)
        c("mapmouse")

        def in_page():
            return bytes.fromhex(c("peek 0x%x 1" % (0x6FF940 + 0x84)).split()[1])[0]

        end = time.time() + 8.0
        while time.time() < end and in_page() != 1:
            time.sleep(0.3)
        check(in_page() == 1, "into the Display page")
        c("pad2 hold %x" % P_B)
        time.sleep(0.4)
        ctx, b = report()
        c("pad2 hold 0")
        time.sleep(0.8)
        expect("menu B -> Triangle", (~b) & 0xFFFF, TRIANGLE, CIRCLE)
        check(in_page() == 0 and menu_up(), "B: back to the tab bar, menu still up (focus %d)" % in_page())
        for _ in range(4):  # back to the game
            if not menu_up():
                break
            pad_start()
            wait_menu(False)
        time.sleep(1.0)

        for _ in range(4):
            try:
                c("trainer veh 411 drive", 60.0)
                break
            except OSError:
                time.sleep(5)
        time.sleep(4)
        ctx, p = held("RT", rt=1.0)
        check(ctx == "car", "in a car (%s)" % ctx)
        expect("car RT -> Cross", p, CROSS, R2)
        expect("car LT -> Square", held("LT", lt=1.0)[1], SQUARE, L2)
        expect("car LB -> L2 (look left)", held("LB", P_LB)[1], L2, L1)
        expect("car RB -> R2 (look right)", held("RB", P_RB)[1], R2, R1)
        expect("car RS -> L2 + R2 (look behind)", held("RS", P_RS)[1], L2 | R2, R3)
        expect("car A -> R1 (handbrake)", held("A", P_A)[1], R1, CROSS)
        expect("car X -> R3 (vehicle mission)", held("X", P_X)[1], R3, SQUARE)
        txt = c("glyphs text xbox Press ~x~ to accelerate, ~q~ to brake")
        check("(RT)" in txt and "(LT)" in txt, "car prompts: %s" % txt)
        txt = c("glyphs text xbox ~m~ ~v~ look, ~c~ mission")
        check("(LB)" in txt and "(RB)" in txt and "(X)" in txt, "car look prompts: %s" % txt)
        c("setting controls.pad_layout 2")  # Modern, drive-by on LB
        time.sleep(0.5)
        expect("drive-by layout: car LB -> L1 (drive-by aim)", held("LB", P_LB)[1], L1, L2)
        expect("drive-by layout: car RB -> Circle (fire)", held("RB", P_RB)[1], CIRCLE, R1)
        expect("drive-by layout: car RS -> L2 + R2", held("RS", P_RS)[1], L2 | R2, R3)
        expect("drive-by layout: car RT -> Cross", held("RT", rt=1.0)[1], CROSS, R2)

        c("setting controls.pad_layout 0")
        c("setting controls.prompts 0")
        c("pad2 off")
    print("FAIL: %d" % len(fails) if fails else "all ok")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
