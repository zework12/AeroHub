#pragma once
#include <windows.h>

namespace forts {

// Drawing inside the game's SwapBuffers call. Two backends:
// - OpenGL immediate mode into the game's own frame (compatibility contexts only);
// - "capture-safe": the same calls are drawn on the CPU into a transparent click-through window that sits on top of
//   the game and is excluded from screen capture (SetWindowDisplayAffinity WDA_EXCLUDEFROMCAPTURE), so OBS, Discord
//   and screenshots never see the menu, panels or lines. Game capture in OBS only sees the game's own frames.
class Overlay {
public:
    // Saves GL state and sets a pixel-space ortho projection (origin top-left, y down).
    // False if drawing is not possible (no context, core profile, empty viewport).
    bool Begin(HDC dc, int& viewportWidth, int& viewportHeight);
    void Line(const float* xy, int pointCount, float r, float g, float b, float a, float width);
    void Rect(float x, float y, float w, float h, float r, float g, float b, float a);
    // Draws a premultiplied-alpha BGRA image (row 0 = top) at (x, y). Every `key` owns one GL texture; it
    // is (re)uploaded only when `changed` is true, the size changed, or the game recreated its GL context.
    void Image(const char* key, const void* bgra, int w, int h, bool changed, float x, float y);
    void End();

    // Switches between the two backends (takes effect at the next Begin).
    void SetCaptureSafe(bool on);
    bool CaptureSafe() const;
    // Call once per game frame after drawing: hides the capture-safe window when nothing was drawn this frame.
    void FrameDone();
    // Destroys the capture-safe window (module unload).
    void Shutdown();
};

}  // namespace forts
