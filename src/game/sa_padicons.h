// [sa] PADICONS: the pad's real button icons in the game's text (docs/CONTROLS.md "Button prompts").
//
// CFont draws a button token (~x~, ~k~ ...) as a sprite of MODELS/PS2BTNS.TXD, one of 14 pictures. The buttons of an Xbox
// or Nintendo pad sit at the same 14 places, so the game keeps drawing its sprite - measured, wrapped and placed by its
// own code - and the renderer draws another picture in its stead: icons made here in code (a coloured disc and letter,
// LB / RB tabs, LT / RT triggers, pressed sticks), no image file. The disc's pictures are recognised by the content hash
// of their upload, read from the player's own disc at run time. A mod that replaces these textures keeps priority. The
// D-pad's arrows stay the game's.
//
// Setting controls.prompt_icons (SA_PROMPT_ICONS); off, or without the dictionary: names in the text, "(A)", as before.
#pragma once

#include "game/sa_glyphs.h"

namespace gtasa::padicons
{
    void setOn(bool on); // any thread
    // Main thread, once per host frame: the icons of the pad whose prompts are shown (none: the game's pictures).
    void frame(glyphs::Device d);
    // Any thread: the sprites show `d`'s buttons now, so the text can keep its tokens.
    bool showing(glyphs::Device d);
    // The state for the `glyphs` command: "off", "unavailable", "game" or the device's name.
    const char *iconState();
}
