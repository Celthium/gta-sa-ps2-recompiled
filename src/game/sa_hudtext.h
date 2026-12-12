// [sa] HUDTEXT: the help box, the subtitles and the names in a picture wider than 4:3 with HUD "Screen edges" (docs/SETTINGS.md "HUD").
//
// Help box (CHud's help text, 0x2ADE60: the dark box at the top left, x 29..235 in 640x448 units, also the stat-change
// line with its bar): its draws have no GS state of their own, and sat in the middle 4:3 area with the radio name, which
// shares their rows. The hook notes that the box is drawn this frame and how far down it goes; the classifier (sa_hud.cpp)
// then gives its draws the left edge, the box's side in line with the radar's. The radio name stays in the middle.
//
// Subtitles (0x2AED80): the game centres them on x 380 (420 with CJ's stats box open), not 320, to clear the radar of a
// 4:3 picture. With the radar at the edge of a wider picture that room is there already: they are centred on the picture,
// or as near to it as the radar lets the longest line. Cutscene subtitles are centred by the game and not touched.
//
// Vehicle and area names (bottom right, right-aligned on x 608): they were squeezed into the middle 4:3 area; the
// classifier gives their glyphs the right edge, in line with the clock and the money. Not while a HUD block sits in the
// bottom right corner or the touch controls are in use (they are there).
//
// Settings display.help_left (SA_HUD_HELP), display.subtitles_centre (SA_HUD_SUBTITLES) and display.names_right (SA_HUD_NAMES). `hudtext` command.
#pragma once

class PS2Runtime;

namespace gtasa::hudtext
{
    void install(PS2Runtime &runtime); // main thread, before runtime.run()
    void setHelpLeft(bool on);
    void setSubtitlesCentre(bool on);
    void setNamesRight(bool on);
    bool helpLeft(); // the setting
    // GS thread: is this in-game 2D draw (4:3 bounds) a piece of the help box on the screen now?
    bool helpPiece(bool text, float x0, float y0, float x1, float y1);
    // GS thread: is this in-game text draw (4:3 rows) a glyph of the vehicle's or the area's name on the screen now?
    bool namePiece(float y0, float y1);
    constexpr float kHelpShift = 7.0f; // the box's side (x 29) onto the radar ring's (x 36)
}
