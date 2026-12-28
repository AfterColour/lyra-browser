// Lyra - panels that hide until the pointer comes to the window's edge, and the F11 full screen.
//
// The hidden parts stay where they are in the window; the page, which is a child window, covers
// them (ComputeTarget gives it the room). Showing a part moves the page away from that edge without
// changing the page's size: nothing in it is laid out again, and the buttons, menus and the
// address field work as always because they are the real ones.
#include "ui/AutoHide.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/SplitView.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Settings.h"
#include "ui/AddressBar.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Customize.h"
#include "ui/Draw.h"
#include "ui/FindBar.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/Sidebar.h"
#include "ui/TabHoverCard.h"
#include "ui/Theme.h"
#include "ui/UiLayout.h"
#include "ui/Commands.h"

namespace {

enum Edge { kTop, kBottom, kSide, kEdges };

struct Slide {
    float now = 1, from = 1, to = 1;
    double start = 0;
    ULONGLONG near_ = 0;            // since when the pointer waits at the edge
    ULONGLONG left = 0;             // since when it is away from the part
};
Slide s_e[kEdges];

constexpr ULONGLONG kDwellMs = 90, kLeaveMs = 450;
constexpr float kSlideMs = 190.f;

bool      s_full = false;
LONG_PTR  s_fullStyle = 0;
WINDOWPLACEMENT s_fullPlacement = { sizeof(WINDOWPLACEMENT) };

bool TestOn() {
    static const bool on = [] { wchar_t v[4] = {}; return GetEnvironmentVariableW(L"LYRA_TEST_AUTOHIDE", v, 4) && v[0] == L'1'; }();
    return on;
}
POINT s_testPt = { 400, 400 };

void PagesRepaint() {               // what the page shows again after it was outside the window
    Tab* t = ActiveTab();
    if (!t) return;
    auto again = [](Tab* p) {
        if (!p || !p->hwnd) return;
        RedrawWindow(p->hwnd, nullptr, nullptr, RDW_INVALIDATE);
        if (p->page) WKPageForceRepaint(p->page, nullptr, [](WKErrorRef, void*) {});
    };
    again(t);
    again(SplitPartnerOf(*t));
}

void Apply() {                      // one step of a slide: the page moves, the chrome itself stays
    if (!g_hWnd || IsIconic(g_hWnd)) return;
    ComputeLayout(g_clientW, true);
    LayoutWebViews();
    PositionEdit();
    FindBarReposition();
    SidebarInvalidate();
    InvalidateChrome();
}

bool SlideTick() {
    bool moving = false;
    const float ms = kSlideMs * 100.f / (float)std::max(25, g_prefs.animSpeed);
    for (Slide& e : s_e) {
        if (e.now == e.to) continue;
        const float t = g_prefs.animations ? std::min(1.f, (float)(AnimMs() - e.start) / ms) : 1.f;
        const float k = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
        e.now = t >= 1.f ? e.to : e.from + (e.to - e.from) * k;
        if (e.now != e.to) moving = true;
    }
    Apply();
    if (!moving) PagesRepaint();
    return moving;
}

void Go(Edge i, float to) {
    Slide& e = s_e[i];
    if (e.to == to) return;
    e.from = e.now;
    e.to = to;
    e.start = AnimMs();
    if (to == 0) TabHoverCardHide();
    Log("autohide: %s %s", i == kTop ? "top" : i == kBottom ? "bottom" : "side", to > 0 ? "shown" : "hidden");
    AnimAddTicker(SlideTick);
}

// A popup that hangs from a button or the address field is open.
bool PopupOpen() {
    if (MenuActive()) return true;
    bool open = false;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM out) -> BOOL {
        if (!IsWindowVisible(h)) return TRUE;
        wchar_t cls[64] = {};
        GetClassNameW(h, cls, 64);
        for (const wchar_t* c : { L"LyraBookmarkPopup", L"LyraDownloadsPopup", L"LyraSiteInfo", L"LyraVpnPanel", L"LyraSuggestions",
                                  L"LyraPermissionPrompt", L"LyraQrPopup", L"LyraExtensionPopup", L"LyraTabGhost" })
            if (!wcscmp(cls, c)) { *(bool*)out = true; return FALSE; }
        return TRUE;
    }, (LPARAM)&open);
    return open;
}

}  // namespace

AutoHideState AutoHideNow() {
    AutoHideState s;
    s.on = (g_prefs.autoHide || (s_full && g_prefs.autoHideFull)) && !g_fullScreenView;
    if (!s.on) return s;
    s.parts = s_full && g_prefs.autoHideFull ? kHideAll : g_prefs.autoHideParts;
    s.top = s_e[kTop].now; s.bottom = s_e[kBottom].now; s.side = s_e[kSide].now;
    return s;
}

bool AutoHideSidebar() {
    return (g_prefs.autoHide && g_prefs.autoHideParts == kHideAll) || (s_full && g_prefs.autoHideFull);
}

void AutoHideTick() {
    if (!g_hWnd || !AutoHideNow().on || IsIconic(g_hWnd)) return;
    const Layout& L = g_L;
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    POINT p;
    bool over = true;
    if (TestOn()) p = s_testPt;
    else {
        GetCursorPos(&p);
        const HWND w = WindowFromPoint(p);
        const HWND root = w ? GetAncestor(w, GA_ROOT) : nullptr;
        over = root == g_hWnd;
        if (!over && root && GetWindow(root, GW_OWNER) == g_hWnd) return;    // on a popup of Lyra's: nothing changes
        ScreenToClient(g_hWnd, &p);
    }
    const float x = (float)p.x, y = (float)p.y, w = (float)cr.right, h = (float)cr.bottom;
    const bool pressed = !TestOn() && ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
    const bool hold = GetCapture() == g_hWnd;            // something is being dragged
    const bool popup = PopupOpen();
    const bool custom = CustomizeActive();
    const bool bottomRows = L.footH > 0;                 // where the address field is
    const ULONGLONG now = GetTickCount64();
    const float edge = S(4), slack = S(10);

    for (int i : { (int)kSide, (int)kTop, (int)kBottom }) {
        Slide& e = s_e[i];
        const float hide = i == kTop ? L.hideTop : i == kBottom ? L.hideFoot : L.hideSide;
        if (hide <= 0) { e.near_ = e.left = 0; e.now = e.from = e.to = 1; continue; }
        // Distance into the window from the part's edge, and the part's whole depth.
        const float d = i == kTop ? y : i == kBottom ? h - y : L.sideX > 0 ? w - x : x;
        const float full = i == kTop ? L.chromeH : i == kBottom ? L.footH : L.sideW;
        const bool shown = e.to > 0;
        const bool inside = over && x >= 0 && x < w && y >= 0 && y < h;
        const bool near_ = inside && d < full - hide + edge;
        const bool on = inside && d < full + slack;
        const bool field = (i == kBottom) == bottomRows && i != kSide;
        // The list beside the page stands under the top row: without it a cut piece of the row
        // would show over the list, so the row comes along.
        const bool withSide = i == kTop && L.hideSide > 0 && s_e[kSide].to > 0;
        const bool force = custom || withSide || (field && (IsEditing() || popup));
        if (force) { e.near_ = e.left = 0; Go((Edge)i, 1); continue; }
        if (!shown) {
            if (!near_ || (pressed && !hold)) { e.near_ = 0; continue; }
            if (!e.near_) e.near_ = now;
            if (now - e.near_ >= kDwellMs) { e.near_ = e.left = 0; Go((Edge)i, 1); }
        } else {
            if (on || hold || popup) { e.left = 0; continue; }
            if (!e.left) e.left = now;
            if (now - e.left >= kLeaveMs) { e.left = 0; Go((Edge)i, 0); }
        }
    }
}

void AutoHideSettingsChanged() {
    for (Slide& e : s_e) { e = Slide(); }
    if (g_hWnd) {
        SidebarSettingsChanged();              // (its mode, and the layout)
        PagesRepaint();
    }
}

bool WindowFullScreen() { return s_full; }
WINDOWPLACEMENT WindowFullScreenPlacement() { return s_fullPlacement; }

void WindowFullScreenToggle() {
    if (!g_hWnd || g_fullScreenView) return;
    s_full = !s_full;
    for (Slide& e : s_e) e = Slide();
    if (s_full) {
        s_fullStyle = GetWindowLongPtrW(g_hWnd, GWL_STYLE);
        s_fullPlacement.length = sizeof(s_fullPlacement);
        GetWindowPlacement(g_hWnd, &s_fullPlacement);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(g_hWnd, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT& m = mi.rcMonitor;
        SetWindowLongPtrW(g_hWnd, GWL_STYLE, (s_fullStyle & ~(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE)) | WS_POPUP);
        SetWindowPos(g_hWnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        SetWindowLongPtrW(g_hWnd, GWL_STYLE, s_fullStyle);
        SetWindowPlacement(g_hWnd, &s_fullPlacement);
        SetWindowPos(g_hWnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    Log("window full screen: %s", s_full ? "on" : "off");
    AutoHideSettingsChanged();
}

UINT AutoHideTestMessage() {
    static const UINT m = TestOn() ? RegisterWindowMessageW(L"LyraAutoHideTestPointer") : 0;
    return m;
}

void AutoHideTestPointer(WPARAM what, LPARAM lp) {
    if (what == 1) { UiSelectBuiltin((int)lp); return; }
    if (what == 2) { WindowFullScreenToggle(); return; }
    if (what == 3) { RunCommand((int)lp); return; }
    s_testPt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_e, s_full, s_fullStyle, s_fullPlacement);
