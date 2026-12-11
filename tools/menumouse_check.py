#!/usr/bin/env python3
"""Hidden check of the mouse in the pause menu (src/game/sa_menumouse.cpp MENUMOUSE, setting controls.menu_mouse,
docs/CONTROLS.md "Mouse in the pause menu").

    python3 tools/menumouse_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir> [--shots DIR]

Starts the game hidden (own control port, a copy of the data dir, a scratch sa.ini), opens the pause menu and drives the
pointer with `mapmouse X Y B` (a pointer in the game's 640 x 448 picture), reading FrontEndMenuManager through `menumouse`:
  - a click on the Display tab goes there and into the page (tab 8, page 4, focus in the page)
  - moving over a row selects it (+0x60)
  - the wheel changes the selected value (Brightness, +0x40)
  - a click on the selected row is Cross; the right button is back (focus to the tab bar)
  - a click on the page while the tab bar has the focus goes in; the Map tab's click opens the zoomed map (sa_mapmenu.cpp)
Exits non-zero on a failure.
"""
import argparse
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

MGR = 0x6FF940
BRIGHTNESS = MGR + 0x40


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47973)
    ap.add_argument("--shots", help="folder for screenshots")
    a = ap.parse_args()
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="menumouse_", unset=("SA_MENU_MOUSE", "SA_MAPMENU"),
                           skip=("mods*", "recordings"), keep=a.keep, ini_lines=[])
    c = g.send
    check = gamectl.Checks("  ")
    fails = check.fails

    def mm():
        return gamectl.reply_fields(c("menumouse"), 1)

    def peek32(addr):
        return struct.unpack("<i", bytes.fromhex(c("peek 0x%x 4" % addr).split()[1]))[0]

    def shot(name):
        if a.shots:
            os.makedirs(a.shots, exist_ok=True)
            c("screenshot " + os.path.join(os.path.abspath(a.shots), name))

    def click(x, y, button=1):
        c("mapmouse %d %d 0" % (x, y))
        time.sleep(0.25)
        c("mapmouse %d %d %d" % (x, y, button))
        time.sleep(0.25)
        c("mapmouse %d %d 0" % (x, y))
        time.sleep(0.25)

    def wait_for(pred, limit=6.0):
        end = time.time() + limit
        st = mm()
        while time.time() < end:
            st = mm()
            if pred(st):
                return st
            time.sleep(0.25)
        return st

    with g:
        g.boot(600.0)
        if not g.wait_player():
            sys.exit("no player ped")
        c("trainer god 1")
        time.sleep(2.0)
        opened = False
        for _ in range(4):  # the pause menu
            c("press Escape 150")
            end = time.time() + 6.0
            while time.time() < end and not opened:
                opened = " menu=1" in c("ctx")
                time.sleep(0.3)
            if opened:
                break
        check(opened, "pause menu open (%s)" % c("ctx"))
        time.sleep(1.0)
        st = mm()
        print("  open:", c("menumouse"), flush=True)
        check(st.get("valid") == "1" and st.get("page") == "5" and st.get("inpage") == "0", "menu opens on Map, tab bar focus")
        shot("01_open.png")

        click(459, 414)  # Display (tab 8)
        st = wait_for(lambda s: s.get("tab") == "8" and s.get("inpage") == "1", 8.0)
        print("  display:", c("menumouse"), flush=True)
        check(st.get("tab") == "8" and st.get("page") == "4" and st.get("inpage") == "1", "click on Display: tab 8, page 4, in the page")
        shot("02_display.png")

        c("mapmouse 200 160 0")  # over the second row (y 160)
        time.sleep(0.6)
        c("mapmouse 200 162 0")
        time.sleep(0.6)
        st = mm()
        check(st.get("selected") == "1", "hover row 1 selects it (selected=%s)" % st.get("selected"))
        c("mapmouse 200 131 0")  # Brightness (row 0, y 130)
        time.sleep(0.6)
        c("mapmouse 200 133 0")
        time.sleep(0.6)
        st = mm()
        check(st.get("selected") == "0", "hover row 0 selects it (selected=%s)" % st.get("selected"))
        b0 = peek32(BRIGHTNESS)
        c("press WheelUp 60")
        time.sleep(0.8)
        b1 = peek32(BRIGHTNESS)
        c("press WheelDown 60")
        time.sleep(0.8)
        b2 = peek32(BRIGHTNESS)
        check(b1 > b0 and b2 < b1, "the wheel steps Brightness: %d -> %d -> %d" % (b0, b1, b2))
        shot("03_hover.png")

        click(320, 300, 2)  # right button: back to the tab bar
        st = wait_for(lambda s: s.get("inpage") == "0", 4.0)
        check(st.get("inpage") == "0", "right click: back to the tab bar (inpage=%s)" % st.get("inpage"))
        click(320, 200)  # the page's picture: in again
        st = wait_for(lambda s: s.get("inpage") == "1", 4.0)
        check(st.get("inpage") == "1", "click on the page: in (inpage=%s)" % st.get("inpage"))

        click(349, 392)  # Map (tab 3): back, step there, in = the zoomed map (then the map's own layer has the pad)

        def map_up():
            raw = bytes.fromhex(c("peek 0x%x 0x%x" % (MGR, 0x179)).split()[1])
            return raw[0x84] == 1 and raw[0x171] == 5

        end = time.time() + 10.0
        up = False
        while time.time() < end and not up:
            up = map_up()
            time.sleep(0.3)
        print("  map:", c("menumouse"), flush=True)
        check(up, "click on Map: the zoomed map (page 5, focus in the page)")
        check(mm().get("pulse") == "0000", "no press left waiting in the menu layer while the map has the pad")
        shot("04_map.png")
        print("  counters:", c("menumouse"), "|", c("map"), flush=True)
        c("mapmouse")
        c("press Escape 150")
    print("FAIL: %d" % len(fails) if fails else "all ok")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
