// Lyra - the main window opens where and as big as it was closed.
//
// window.txt: "<left> <top> <right> <bottom> <maximised 0|1> <dpi>", screen coordinates of the
// window when it is not maximised, and the scale of the screen it was on.
#include "ui/WindowPlace.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "core/Settings.h"
#include "ui/AutoHide.h"
#include "ui/FullScreen.h"
#include "ui/MainWindow.h"

#include <algorithm>
#include <cstdio>

namespace {

using Place = WindowPlaceData;

bool s_ready = false;          // the window is shown: from now on its changes are the user's
bool s_max = false;            // opens maximised / was maximised at the last look
Place s_saved;
bool s_hasSaved = false;

std::wstring File() { return g_settingsDir + L"\\window.txt"; }

bool Read(Place& p) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, File().c_str(), L"r") || !f) return false;
    int max = 0;
    const int n = fscanf_s(f, "%ld %ld %ld %ld %d %d", &p.r.left, &p.r.top, &p.r.right, &p.r.bottom, &max, &p.dpi);
    fclose(f);
    p.max = max != 0;
    auto sane = [](LONG v) { return v > -100000 && v < 100000; };
    return n == 6 && sane(p.r.left) && sane(p.r.top) && sane(p.r.right) && sane(p.r.bottom) &&
        p.r.right - p.r.left >= 200 && p.r.bottom - p.r.top >= 150 && p.dpi >= 48 && p.dpi <= 960;
}

MONITORINFO MonitorOf(const RECT& r) {
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    return mi;
}

// On a screen that is there, no bigger than it, with the tab strip within reach. The few pixels of
// invisible frame around a window beside the screen's edge may stay outside.
void Fit(RECT& r) {
    constexpr LONG kFrame = 16;
    const RECT wa = MonitorOf(r).rcWork;
    LONG w = r.right - r.left, h = r.bottom - r.top;
    const bool big = w > wa.right - wa.left + kFrame * 2 || h > wa.bottom - wa.top + kFrame * 2;
    if (big) { w = std::min(w, wa.right - wa.left); h = std::min(h, wa.bottom - wa.top); }
    const LONG reach = std::min<LONG>(w, 200);           // at least so much of the strip is seen
    const bool lost = big || r.left + w < wa.left + reach || r.left > wa.right - reach || r.top < wa.top - kFrame || r.top > wa.bottom - 80;
    if (lost) {
        r.left = std::clamp(r.left, wa.left, std::max(wa.left, wa.right - w));
        r.top = std::clamp(r.top, wa.top, std::max(wa.top, wa.bottom - h));
    }
    r.right = r.left + w;
    r.bottom = r.top + h;
}

// A WINDOWPLACEMENT's rectangle counts from the work area, not from the screen.
RECT FromPlacement(const WINDOWPLACEMENT& wp) {
    RECT r = wp.rcNormalPosition;
    const MONITORINFO mi = MonitorOf(r);
    OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    return r;
}

bool Current(Place& p) {
    WINDOWPLACEMENT wp = { sizeof(wp) };
    const bool full = g_fullScreenView || WindowFullScreen();
    if (WindowFullScreen()) wp = WindowFullScreenPlacement();      // as it was before full screen
    else if (g_fullScreenView) wp = g_savedPlacement;
    else if (!GetWindowPlacement(g_hWnd, &wp)) return false;
    p.max = wp.showCmd == SW_SHOWMAXIMIZED || (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED));
    p.r = FromPlacement(wp);
    // Beside another window (Windows' snapping) the placement still holds the place before it.
    if (!full && !p.max && !IsIconic(g_hWnd)) GetWindowRect(g_hWnd, &p.r);
    p.dpi = (int)GetDpiForWindow(g_hWnd);
    return p.r.right > p.r.left && p.r.bottom > p.r.top;
}

}  // namespace

void WindowPlaceRestore(HWND wnd) {
    Place p;
    if (!Read(p)) return;
    s_saved = p;
    s_hasSaved = true;
    WindowPlacePut(wnd, p);
}

bool WindowPlaceGet(WindowPlaceData& place) { return g_hWnd && Current(place); }

void WindowPlacePut(HWND wnd, WindowPlaceData p) {
    s_max = p.max;
    Fit(p.r);
    auto put = [&] {
        SetWindowPos(wnd, nullptr, p.r.left, p.r.top, p.r.right - p.r.left, p.r.bottom - p.r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    };
    put();
    const int dpi = (int)GetDpiForWindow(wnd);
    if (dpi != p.dpi) {                                  // the screen's scale is another one now: the same size to the eye
        p.r.right = p.r.left + MulDiv(p.r.right - p.r.left, dpi, p.dpi);
        p.r.bottom = p.r.top + MulDiv(p.r.bottom - p.r.top, dpi, p.dpi);
        Fit(p.r);
    }
    put();                                               // (WM_DPICHANGED on the way may have resized it)
    Log("window: %ld,%ld %ldx%ld%s", p.r.left, p.r.top, p.r.right - p.r.left, p.r.bottom - p.r.top, p.max ? " maximised" : "");
}

void WindowPlaceShow(HWND wnd, int cmdShow) {
    const bool minimised = cmdShow == SW_SHOWMINIMIZED || cmdShow == SW_MINIMIZE || cmdShow == SW_SHOWMINNOACTIVE;
    s_ready = false;                                     // (the sizes on the way are not the user's)
    if (s_max && minimised) {                            // a shortcut that starts it minimised: maximised once opened
        WINDOWPLACEMENT wp = { sizeof(wp) };
        GetWindowPlacement(wnd, &wp);
        wp.showCmd = cmdShow;
        wp.flags |= WPF_RESTORETOMAXIMIZED;
        SetWindowPlacement(wnd, &wp);
    } else {
        ShowWindow(wnd, s_max ? SW_SHOWMAXIMIZED : cmdShow);
    }
    s_max = IsZoomed(wnd) != FALSE;
    s_ready = true;
}

void WindowPlaceSave() {
    Place p;
    if (!s_ready || !g_hWnd || !Current(p)) return;
    if (s_hasSaved && EqualRect(&p.r, &s_saved.r) && p.max == s_saved.max && p.dpi == s_saved.dpi) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, File().c_str(), L"w") || !f) return;
    fprintf(f, "%ld %ld %ld %ld %d %d\n", p.r.left, p.r.top, p.r.right, p.r.bottom, p.max ? 1 : 0, p.dpi);
    fclose(f);
    s_saved = p;
    s_hasSaved = true;
}

void WindowPlaceSizeChanged(WPARAM sizeType) {
    if (!s_ready || sizeType == SIZE_MINIMIZED || g_fullScreenView || WindowFullScreen()) return;
    const bool max = sizeType == SIZE_MAXIMIZED;
    if (max == s_max) return;
    s_max = max;
    WindowPlaceSave();
}

// The state of one window (ui/Windows.h). window.txt is the place of the one used last; those of the
// others are in the session.
LYRA_WINDOW_STATE(s_ready, s_max);
