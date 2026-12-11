// [sa] MENUMOUSE: the mouse in the game's own pause menu / front end (docs/CONTROLS.md "Mouse in the pause menu").
//
// The PS2 menu only reads the pad. This layer reads which page is up and where its rows are from guest RAM
// (FrontEndMenuManager, the menu-page table: SLUS_209.46 v1.03), and turns the pointer into the pad presses the game
// expects: moving over a row selects it (D-pad steps towards it), a left click on the selected row is Cross, the right
// button is Triangle (back), the wheel steps up / down, and on a value row (a slider, a switch) a click on the left or right
// half of the picture steps the value with D-pad left / right. The map screen keeps its own layer (sa_mapmenu.h).
// Setting controls.menu_mouse (Controls > Mouse > Mouse in the pause menu), env SA_MENU_MOUSE=0|1.
#pragma once

#include <cstdint>

namespace gtasa::menumouse
{
    // Main thread, before settings::load(): controls.menu_mouse.
    void registerSettings();
    // The pad mapper in the menu context, after the map screen's layer declined (game thread, once per pad poll). `btns` is the
    // report (active low). Returns true when the mouse pressed something this poll.
    bool apply(uint8_t *ram, uint16_t &btns);
    // A poll this layer does not handle (the map screen's layer has the pad): a press it was playing is dropped, so it does
    // not come back half-played when the page returns.
    void idle();
    // Control-channel command `menumouse` (state: page, rows, hovered, selected, queued presses). The pointer of a hidden run
    // is `mapmouse X Y B`.
    void install();
}
