// [sa] HUDTEXT: the help box and the subtitles in a picture wider than 4:3 with HUD "Screen edges" (docs/SETTINGS.md "HUD").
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
// Settings display.help_left (SA_HUD_HELP) and display.subtitles_centre (SA_HUD_SUBTITLES). `hudtext` command.
#pragma once

class PS2Runtime;

namespace gtasa::hudtext
{
    void install(PS2Runtime &runtime); // main thread, before runtime.run()
    void setHelpLeft(bool on);
    void setSubtitlesCentre(bool on);
    bool helpLeft(); // the setting
    // GS thread: is this in-game 2D draw (4:3 bounds) a piece of the help box on the screen now?
    bool helpPiece(bool text, float x0, float y0, float x1, float y1);
    constexpr float kHelpShift = 7.0f; // the box's side (x 29) onto the radar ring's (x 36)
}
