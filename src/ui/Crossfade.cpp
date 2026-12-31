// Lyra - smooth changes of the whole window: the old picture dissolves over the new one.
//
// Changing the toolbar size, the tab layout or the theme rebuilds the window in one go and the
// pages are laid out again at their new size: without help that is a jump with a short freeze.
// Here the window's current picture (ui/LayoutMorph: WindowPicture) goes into a layered, click-through window placed exactly over the main
// window's client area and just above it in the z-order (so it never covers the settings
// window). It stays opaque for a moment while the new look is drawn underneath, then fades out.
// Quick changes one after another keep the picture already shown (the last settled look) instead
// of taking a new one mid-redraw, which could catch the empty window: it comes back to opaque if
// it had begun to fade, waits again, and dissolves once, straight to the final look.
#include "ui/Crossfade.h"
#include "ui/Chrome.h"
#include "ui/LayoutMorph.h"
#include "ui/Sidebar.h"
#include "ui/Theme.h"
#include "ui/Windows.h"
#include "core/Settings.h"
#include "ui/MainWindow.h"
#include "ui/Animation.h"

#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

static HWND    s_wnd = nullptr;
static HDC     s_dc = nullptr;
static HBITMAP s_bmp = nullptr, s_oldBmp = nullptr;
static double  s_start = 0;
static double  s_hold = 0, s_fade = 0, s_rise = 0;   // milliseconds
static double  s_alpha = 255, s_from = 255;      // shown now / where the rise back to opaque starts
static bool    s_period = false;                 // timeBeginPeriod(1) active (smooth timer steps)

static void Finish() {
    if (s_wnd) { KillTimer(s_wnd, 1); DestroyWindow(s_wnd); s_wnd = nullptr; }
    if (s_dc) { SelectObject(s_dc, s_oldBmp); DeleteDC(s_dc); s_dc = nullptr; }
    if (s_bmp) { DeleteObject(s_bmp); s_bmp = nullptr; }
    if (s_period) { timeEndPeriod(1); s_period = false; }
}

static void SetAlpha(BYTE a) {
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, a, AC_SRC_ALPHA };
    UpdateLayeredWindow(s_wnd, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &bf, ULW_ALPHA);
}

// One frame of the fade, on the frame clock (each refresh of the display); false when done.
static bool CrossfadeTick() {
    if (!s_wnd) return false;
    {
        const double ms = AnimMs() - s_start;
        if (ms < s_rise) {                       // a new change came during the fade: back to opaque
            const double t = ms / s_rise;
            s_alpha = s_from + (255.0 - s_from) * (1.0 - (1.0 - t) * (1.0 - t));
            SetAlpha((BYTE)std::lround(s_alpha));
            return true;
        }
        if (ms < s_rise + s_hold) {
            if (s_alpha < 255) { s_alpha = 255; SetAlpha(255); }
            return true;
        }
        const double t = std::min(1.0, (ms - s_rise - s_hold) / s_fade);
        if (t >= 1.0) { Finish(); return false; }
        const double e = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);     // ease out
        s_alpha = 255.0 * (1.0 - e);
        SetAlpha((BYTE)std::lround(s_alpha));
        return true;
    }
}

static LRESULT CALLBACK CrossfadeProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

bool ChromeShotTake(ChromeShot& out);       // ui/Chrome.cpp

// The picture into s_bmp's pixels. Where there is no true picture nothing is put over the window (a
// black page would flash): the page when Windows leaves it out or `page` is false.
static bool TakePicture(DWORD* bits, int w, int h, bool page) {
    const RectF area = g_fullScreenView ? RectF(0, 0, (REAL)w, (REAL)h) : RectF(g_L.pageL, g_L.pageT, g_L.pageR - g_L.pageL, g_L.pageB - g_L.pageT);
    std::vector<DWORD> px;
    bool there = false;
    if (!WindowPicture(px, w, h, area, there)) return false;
    if (!WindowInFront() && MicaActive() && !g_fullScreenView) {
        // Windows gives the frame without its Mica: the parts are drawn on the frame's colour instead.
        ChromeShot shot;
        BitmapData d = {};
        const Rect all(0, 0, w, h);
        if (!ChromeShotTake(shot) || shot.w != w || shot.h != h || shot.pic->LockBits(&all, ImageLockModeRead, PixelFormat32bppPARGB, &d) != Ok) return false;
        const RectF panel = SidebarPanelRect();
        const DWORD f[3] = { g_th.frame.GetB(), g_th.frame.GetG(), g_th.frame.GetR() };
        for (int y = 0; y < h; ++y) {
            const DWORD* s = (const DWORD*)((const BYTE*)d.Scan0 + (ptrdiff_t)y * d.Stride);
            for (int x = 0; x < w; ++x) {
                if (area.Contains((REAL)x, (REAL)y) || (panel.Width > 0 && panel.Contains((REAL)x, (REAL)y))) continue;
                const DWORD a = 255 - (s[x] >> 24);
                DWORD v = 0xFF000000u;
                for (int c = 0; c < 3; ++c) v |= std::min<DWORD>(255, ((s[x] >> (8 * c)) & 255) + f[c] * a / 255) << (8 * c);
                px[(size_t)y * w + x] = v;
            }
        }
        shot.pic->UnlockBits(&d);
    }
    if (!page || !there) {
        const int x0 = std::max(0, (int)std::floor(area.X)), x1 = std::min(w, (int)std::ceil(area.GetRight()));
        const int y0 = std::max(0, (int)std::floor(area.Y)), y1 = std::min(h, (int)std::ceil(area.GetBottom()));
        for (int y = y0; y < y1; ++y) std::fill(px.begin() + (size_t)y * w + x0, px.begin() + (size_t)y * w + std::max(x0, x1), 0u);
    }
    memcpy(bits, px.data(), px.size() * 4);
    return true;
}

static void Timing() {
    const double speed = std::max(25, g_prefs.animSpeed) / 100.0;   // Settings > Animations > Speed
    s_hold = 140.0 / speed;                      // the new look gets drawn underneath meanwhile
    s_fade = 340.0 / speed;
    s_start = AnimMs();
}

void CrossfadeBegin(bool page) {
    if (s_wnd) {
        // Already showing a settled picture: keep it, rise back to opaque, wait for this change too.
        Timing();
        s_from = s_alpha;
        s_rise = s_alpha < 250 ? 110.0 * (255.0 - s_alpha) / 255.0 + 40.0 : 0.0;
        AnimAddTicker(CrossfadeTick);
        return;
    }
    if (!g_hWnd || !g_prefs.animations || !IsWindowVisible(g_hWnd) || IsIconic(g_hWnd)) return;

    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const int w = cr.right, h = cr.bottom;
    if (w <= 0 || h <= 0) return;
    POINT origin = { 0, 0 };
    ClientToScreen(g_hWnd, &origin);

    HDC screen = GetDC(nullptr);
    s_dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    s_bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!s_dc || !s_bmp) { Finish(); return; }
    s_oldBmp = (HBITMAP)SelectObject(s_dc, s_bmp);
    if (!TakePicture((DWORD*)bits, w, h, page)) { Finish(); return; }

    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = InWindow<CrossfadeProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraCrossfade";
        if (!RegisterClassW(&wc)) { Finish(); return; }
        registered = true;
    }
    s_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            L"LyraCrossfade", L"", WS_POPUP, origin.x, origin.y, w, h, g_hWnd, nullptr, hi, nullptr);
    if (!s_wnd) { Finish(); return; }

    POINT src = { 0, 0 }, dst = origin;
    SIZE size = { w, h };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(s_wnd, nullptr, &dst, &size, s_dc, &src, 0, &bf, ULW_ALPHA);
    // Just above the main window: under whatever is above it (the settings window, other apps).
    HWND above = GetWindow(g_hWnd, GW_HWNDPREV);
    while (above == s_wnd) above = GetWindow(above, GW_HWNDPREV);
    SetWindowPos(s_wnd, above ? above : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    Timing();
    s_alpha = s_from = 255;
    s_rise = 0;
    AnimAddTicker(CrossfadeTick);
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_wnd, s_dc, s_bmp, s_oldBmp, s_start, s_hold, s_fade, s_rise, s_alpha, s_from, s_period);
