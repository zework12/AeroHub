#include "Overlay.hpp"

#include <GL/gl.h>

#include <algorithm>
using std::max;
using std::min;
#include <objidl.h>
#include <gdiplus.h>

#include <cstring>
#include <memory>

#include <string>
#include <unordered_map>
#include <vector>

#include "Log.hpp"

#ifndef GL_CONTEXT_PROFILE_MASK
#define GL_CONTEXT_PROFILE_MASK 0x9126
#define GL_CONTEXT_CORE_PROFILE_BIT 0x1
#endif
#ifndef GL_CURRENT_PROGRAM
#define GL_CURRENT_PROGRAM 0x8B8D
#endif
#ifndef GL_BGRA_EXT
#define GL_BGRA_EXT 0x80E1
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace forts {
namespace {

using PfnUseProgram = void(__stdcall*)(unsigned);
using PfnActiveTexture = void(__stdcall*)(unsigned);
PfnUseProgram g_useProgram = nullptr;
PfnActiveTexture g_activeTexture = nullptr;
GLint g_prevProgram = 0;
bool g_active = false;
bool g_warned = false;

// The menu texture belongs to one GL context; recreated if the game recreates its context.
struct Texture {
    HGLRC context = nullptr;
    GLuint id = 0;
    int w = 0, h = 0;
};
std::unordered_map<std::string, Texture> g_textures;

// ---- capture-safe backend: a layered, click-through window owned by the game window, excluded from capture.
bool g_safe = false;        // requested mode
bool g_safeActive = false;  // this frame draws on the CPU canvas
bool g_drewThisFrame = false;
HWND g_layer = nullptr, g_layerOwner = nullptr;
bool g_layerShown = false;
bool g_affinityWarned = false;
HDC g_memDc = nullptr;
HBITMAP g_dib = nullptr;
HGDIOBJ g_oldBmp = nullptr;
void* g_bits = nullptr;
int g_cw = 0, g_ch = 0;
POINT g_origin{};
// Plain pointers on purpose: no destructor runs at process exit, when GDI+ may already be gone.
Gdiplus::Bitmap* g_canvas = nullptr;
Gdiplus::Graphics* g_gfx = nullptr;

void FreeCanvas() {
    delete g_gfx;
    g_gfx = nullptr;
    delete g_canvas;
    g_canvas = nullptr;
    if (g_memDc) {
        if (g_oldBmp) SelectObject(g_memDc, g_oldBmp);
        DeleteDC(g_memDc);
    }
    if (g_dib) DeleteObject(g_dib);
    g_memDc = nullptr;
    g_dib = nullptr;
    g_oldBmp = nullptr;
    g_bits = nullptr;
    g_cw = g_ch = 0;
}

bool EnsureCanvas(int w, int h) {
    if (g_dib && g_cw == w && g_ch == h) return true;
    FreeCanvas();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_memDc = CreateCompatibleDC(nullptr);
    g_dib = CreateDIBSection(g_memDc, &bi, DIB_RGB_COLORS, &g_bits, nullptr, 0);
    if (!g_memDc || !g_dib || !g_bits) {
        FreeCanvas();
        return false;
    }
    g_oldBmp = SelectObject(g_memDc, g_dib);
    g_cw = w;
    g_ch = h;
    g_canvas = new Gdiplus::Bitmap(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(g_bits));
    g_gfx = new Gdiplus::Graphics(g_canvas);
    g_gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g_gfx->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g_gfx->SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
    g_gfx->SetCompositingMode(Gdiplus::CompositingModeSourceOver);
    return true;
}

void HideLayer() {
    if (g_layer && g_layerShown) ShowWindow(g_layer, SW_HIDE);
    g_layerShown = false;
}

void DestroyLayer() {
    if (g_layer) DestroyWindow(g_layer);
    g_layer = nullptr;
    g_layerOwner = nullptr;
    g_layerShown = false;
}

bool EnsureLayer(HWND owner) {
    if (g_layer && g_layerOwner == owner && IsWindow(g_layer)) return true;
    DestroyLayer();
    static bool registered = false;
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = inst;
        wc.lpszClassName = L"AeroHubCaptureSafeLayer";
        RegisterClassW(&wc);
        registered = true;
    }
    g_layer = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"AeroHubCaptureSafeLayer", L"",
                              WS_POPUP, 0, 0, 1, 1, owner, nullptr, inst, nullptr);
    if (!g_layer) {
        Logf("capture-safe layer: CreateWindowEx failed (%lu)", GetLastError());
        return false;
    }
    g_layerOwner = owner;
    constexpr DWORD kExcludeFromCapture = 0x11;
    if (!SetWindowDisplayAffinity(g_layer, kExcludeFromCapture) && !g_affinityWarned) {
        g_affinityWarned = true;
        Logf("capture-safe layer: SetWindowDisplayAffinity failed (%lu); needs Windows 10 2004 or newer", GetLastError());
    } else {
        Logf("capture-safe layer: created, excluded from capture");
    }
    return true;
}

void PumpLayer() {
    MSG m;
    while (g_layer && PeekMessageW(&m, g_layer, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

void WarnOnce(const char* why) {
    if (!g_warned) {
        g_warned = true;
        Logf("overlay unavailable: %s", why);
    }
}

}  // namespace

bool Overlay::Begin(HDC dc, int& w, int& h) {
    if (g_safe) {
        HWND game = WindowFromDC(dc);
        RECT rc{};
        if (!game || !GetClientRect(game, &rc) || IsIconic(game)) return false;
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
        if (!EnsureLayer(game) || !EnsureCanvas(w, h)) return false;
        PumpLayer();
        g_origin = {0, 0};
        ClientToScreen(game, &g_origin);
        std::memset(g_bits, 0, static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        g_safeActive = true;
        g_drewThisFrame = true;
        return true;
    }
    HGLRC context = wglGetCurrentContext();
    if (!context) {
        WarnOnce("no current GL context in SwapBuffers");
        return false;
    }
    while (glGetError() != GL_NO_ERROR) {}
    GLint profile = 0;
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
    if (glGetError() == GL_NO_ERROR && (profile & GL_CONTEXT_CORE_PROFILE_BIT)) {
        WarnOnce("core-profile context (immediate mode unavailable)");
        return false;
    }
    if (!g_useProgram) g_useProgram = reinterpret_cast<PfnUseProgram>(wglGetProcAddress("glUseProgram"));
    if (!g_activeTexture) g_activeTexture = reinterpret_cast<PfnActiveTexture>(wglGetProcAddress("glActiveTexture"));

    GLint vp[4]{};
    glGetIntegerv(GL_VIEWPORT, vp);
    w = vp[2];
    h = vp[3];
    if (w <= 0 || h <= 0) return false;

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    g_prevProgram = 0;
    if (g_useProgram) {
        glGetIntegerv(GL_CURRENT_PROGRAM, &g_prevProgram);
        g_useProgram(0);
    }
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0, w, h, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    g_active = true;
    return true;
}

void Overlay::Line(const float* xy, int n, float r, float g, float b, float a, float width) {
    if (g_safeActive) {
        if (n < 2) return;
        std::vector<Gdiplus::PointF> pts(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) pts[static_cast<std::size_t>(i)] = Gdiplus::PointF(xy[2 * i], xy[2 * i + 1]);
        auto c = [](float v) { return static_cast<BYTE>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        Gdiplus::Pen pen(Gdiplus::Color(c(a), c(r), c(g), c(b)), width);
        g_gfx->DrawLines(&pen, pts.data(), n);
        return;
    }
    if (!g_active || n < 2) return;
    glLineWidth(width);
    glColor4f(r, g, b, a);
    glBegin(GL_LINE_STRIP);
    for (int i = 0; i < n; ++i) glVertex2f(xy[2 * i], xy[2 * i + 1]);
    glEnd();
}

void Overlay::Rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    if (g_safeActive) {
        auto c = [](float v) { return static_cast<BYTE>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        Gdiplus::SolidBrush brush(Gdiplus::Color(c(a), c(r), c(g), c(b)));
        g_gfx->FillRectangle(&brush, x, y, w, h);
        return;
    }
    if (!g_active) return;
    glColor4f(r, g, b, a);
    glBegin(GL_QUADS);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w, y + h);
    glVertex2f(x, y + h);
    glEnd();
}

void Overlay::Image(const char* key, const void* bgra, int w, int h, bool changed, float x, float y) {
    if (g_safeActive) {
        if (!bgra || w <= 0 || h <= 0) return;
        Gdiplus::Bitmap img(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(const_cast<void*>(bgra)));
        g_gfx->DrawImage(&img, Gdiplus::RectF(x, y, static_cast<float>(w), static_cast<float>(h)), 0.0f, 0.0f, static_cast<float>(w),
                         static_cast<float>(h), Gdiplus::UnitPixel);
        return;
    }
    if (!g_active || !key || !bgra || w <= 0 || h <= 0) return;
    Texture& tex = g_textures[key];
    if (g_activeTexture) g_activeTexture(GL_TEXTURE0);
    glEnable(GL_TEXTURE_2D);

    HGLRC context = wglGetCurrentContext();
    bool upload = changed;
    if (!tex.id || tex.context != context) {
        glGenTextures(1, &tex.id);
        tex.context = context;
        upload = true;
    }
    if (tex.w != w || tex.h != h) upload = true;
    glBindTexture(GL_TEXTURE_2D, tex.id);
    if (upload) {
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, bgra);
        glPopClientAttrib();
        tex.w = w;
        tex.h = h;
    }
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // premultiplied alpha
    glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f(x, y);
    glTexCoord2f(1, 0); glVertex2f(x + static_cast<float>(w), y);
    glTexCoord2f(1, 1); glVertex2f(x + static_cast<float>(w), y + static_cast<float>(h));
    glTexCoord2f(0, 1); glVertex2f(x, y + static_cast<float>(h));
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

void Overlay::End() {
    if (g_safeActive) {
        g_safeActive = false;
        g_gfx->Flush(Gdiplus::FlushIntentionSync);
        POINT src{0, 0};
        SIZE size{g_cw, g_ch};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        // Keep the layer above the game window. Passing the game as hWndInsertAfter put the layer BELOW it (measured with
        // EnumWindows on a running game: Forts first, the layer second), so the menu was invisible while still eating the cursor.
        SetWindowPos(g_layer, HWND_TOP, g_origin.x, g_origin.y, g_cw, g_ch, SWP_NOACTIVATE);
        UpdateLayeredWindow(g_layer, nullptr, &g_origin, &size, g_memDc, &src, 0, &blend, ULW_ALPHA);
        if (!g_layerShown) {
            ShowWindow(g_layer, SW_SHOWNOACTIVATE);
            g_layerShown = true;
        }
        return;
    }
    if (!g_active) return;
    g_active = false;
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    if (g_useProgram) g_useProgram(static_cast<unsigned>(g_prevProgram));
    glPopAttrib();
}

void Overlay::SetCaptureSafe(bool on) {
    if (on == g_safe) return;
    g_safe = on;
    Logf("overlay: capture-safe mode %d", on ? 1 : 0);
    if (!on) {
        DestroyLayer();
        FreeCanvas();
    }
}

bool Overlay::CaptureSafe() const { return g_safe; }

void Overlay::FrameDone() {
    if (g_safe && !g_drewThisFrame) HideLayer();
    if (g_safe && g_layerOwner && (!IsWindowVisible(g_layerOwner) || IsIconic(g_layerOwner))) HideLayer();
    PumpLayer();
    g_drewThisFrame = false;
}

void Overlay::Shutdown() {
    DestroyLayer();
    FreeCanvas();
}

}  // namespace forts
