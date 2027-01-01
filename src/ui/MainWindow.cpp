// Lyra — главное окно: оконная процедура, размещение страниц.
#include "ui/Overview.h"
#include "ui/FullWindows.h"
#include "ui/MainWindow.h"
#include "ui/Windows.h"
#include "ui/LookPanel.h"
#include "app/Profiles.h"
#include "ui/ProfilesUi.h"
#include "ui/TabHoverCard.h"
#include "ui/BookmarksBar.h"
#include "app/SandboxCheck.h"
#include "browser/EdgeTabs.h"
#include "browser/Revocation.h"
#include "ui/EdgePanel.h"
#include "browser/Translate.h"
#include "browser/Reader.h"
#include "browser/AdBlock.h"
#include "browser/MediaControls.h"
#include "browser/PictureInPicture.h"
#include "browser/Passwords.h"
#include "browser/Permissions.h"
#include "ui/PermissionPrompt.h"
#include "ui/LinkPreview.h"
#include "ui/MiniWindow.h"
#include "ui/WindowPlace.h"
#include "ui/MouseGestures.h"
#include "ui/SiteInfo.h"
#include "ui/VpnPanel.h"
#include "browser/Vpn.h"
#include "ui/EditKeys.h"
#include "browser/Session.h"
#include "ui/FindBar.h"
#include "ui/Print.h"
#include "browser/Favicons.h"
#include "browser/History.h"
#include "ui/Suggestions.h"
#include "browser/StartPage.h"
#include "app/Log.h"
#include "app/GraphicsWatch.h"
#include "app/LaunchCheck.h"
#include "browser/WebContext.h"
#include "browser/ClearData.h"
#include "browser/Tab.h"
#include "browser/TabGroups.h"
#include "browser/SiteZoom.h"
#include "browser/SiteMute.h"
#include "core/Url.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Settings.h"
#include "ui/AddressBar.h"
#include "ui/BookmarkPopup.h"
#include "ui/DownloadsPopup.h"
#include "ui/TabTransition.h"
#include "browser/Downloads.h"
#include "browser/Extensions.h"
#include "browser/ExtensionStore.h"
#include "ui/Glass.h"
#include "ui/Previews.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/Dialogs.h"
#include "core/Localization.h"
#include "ui/FullScreen.h"
#include "ui/Crossfade.h"
#include "browser/TabSleep.h"
#include "browser/MemorySaver.h"
#include "browser/ContextMenu.h"
#include "browser/SplitView.h"
#include "browser/SystemProxy.h"
#include "ui/TabDrag.h"
#include "ui/Theme.h"
#include "ui/Menu.h"
#include "ui/Shortcuts.h"
#include "browser/CustomThemes.h"
#include "ui/WindowFrame.h"
#include "app/Updater.h"
#include "browser/Touchpad.h"
#include "ui/SwipeNav.h"
#include "browser/WebAuthn.h"
#include "app/UserCheck.h"
#include "sync/Sync.h"
#include "ui/Sidebar.h"
#include "ui/Customize.h"
#include "ui/AutoHide.h"
#include "ui/AppDialog.h"
#include "browser/WebApps.h"
#include "ui/LayoutMorph.h"
#include "ui/ThemeSchedule.h"
#include "browser/Workspaces.h"

HWND   g_hWnd = nullptr;

// Element fullscreen (video players). WebKit sends the registered message "WebKitFullScreen" to
// this window (wParam: TRUE enter / FALSE exit, lParam: the WKView's HWND); see OnFullScreenMessage.
static UINT   g_fullScreenMsg = 0;

HWND   g_fullScreenView = nullptr;      // WKView shown fullscreen, nullptr otherwise

LONG_PTR g_savedStyle = 0;

WINDOWPLACEMENT g_savedPlacement = { sizeof(WINDOWPLACEMENT) };

UINT   g_dpi = 96;

// LYRA_TEST_DPI=<96, 120...>: Lyra's own interface as at that scale (tests only).
static UINT WindowDpi(HWND wnd) {
    static const UINT forced = [] { wchar_t v[8] = {}; return GetEnvironmentVariableW(L"LYRA_TEST_DPI", v, 8) ? (UINT)_wtoi(v) : 0u; }();
    return forced >= 96 && forced <= 480 ? forced : GetDpiForWindow(wnd);
}

int    g_clientW = 0;

static int    g_tick = 0;

static bool   g_trackingMouse = false;

// A tab pressed with the left button: once the pointer has moved a few pixels it is a drag, and
// dropping it on another tab opens the two in split view (browser/SplitView).
static unsigned long long s_tabPressId = 0;
static POINT s_tabPressPt = {};
static bool s_tabDragging = false;
static bool s_pillPress = false;                 // the press is on the address field (compact layout: the open tab)
static POINT s_tabLastPt = {};
static RectF s_tabPressRect;                     // where the grabbed tab (or half) was on screen when pressed

// The pressed tab as it is drawn now (before the press selects it and the tab list moves): its
// half of the split view's tab, the address field (compact layout, open tab), or its own place.
static RectF PressedTabRect(int hitIndex, int tabIndex) {
    if (hitIndex < 0 || hitIndex >= (int)g_L.tabs.size()) return RectF();
    if (g_L.mode == kLayoutCompact && hitIndex == g_active) return g_L.pill;
    RectF r = g_L.tabs[hitIndex];
    int li = -1, ri = -1;
    if (SplitStripPair(&li, &ri) && hitIndex == li && (tabIndex == li || tabIndex == ri)) {
        const float half = std::floor(r.Width / 2);
        r = RectF(tabIndex == li ? r.X : r.X + half, r.Y, tabIndex == li ? half : r.Width - half, r.Height);
    }
    return r;
}

// The tab list as it is seen: one item per tab, the split view's two tabs one item.
struct StripItem { int first, last; RectF r; };
static std::vector<StripItem> StripItems() {
    std::vector<StripItem> items;
    int li = -1, ri = -1;
    const bool pair = SplitStripPair(&li, &ri);
    const int n = (int)std::min(g_tabs.size(), g_L.tabs.size());
    for (int i = 0; i < n; ++i) {
        if (pair && i == ri) continue;                   // (with the left half)
        if (TabHidden(i) || TabInStackRow(i)) continue;  // (another workspace's, a collapsed group's, a stack's row)
        RectF r = (g_L.mode == kLayoutCompact && i == g_active) ? g_L.pill : g_L.tabs[i];
        if (pair && i == li) {
            if (g_L.mode == kLayoutCompact && (g_active == li || g_active == ri)) r = g_L.pill;
            items.push_back({ li, ri, r });
            continue;
        }
        if (r.Width < 1.f || r.Height < 1.f) continue;
        items.push_back({ i, i, r });
    }
    return items;
}

// Where the dragged tab (index `dragged`) would go with the pointer at (x, y): on the middle of
// another tab, that tab (split view; `right`: the dragged one goes right); at a tab's edge, in a
// gap or past the tabs, before the tab at *insertAt. Neither (-1) away from the tab list or where
// nothing would change.
static void TabDropAt(int dragged, int x, int y, int* target, bool* right, int* insertAt) {
    *target = -1;
    *insertAt = -1;
    *right = false;
    const std::vector<StripItem> items = StripItems();
    if (items.empty()) return;                           // (dragged -1: a page's own window)
    const bool vertical = g_L.mode == kLayoutVertical;
    const float px = (float)x, py = (float)y;
    int li = -1, ri = -1;
    const bool pair = SplitStripPair(&li, &ri);
    const bool draggedInPair = pair && (dragged == li || dragged == ri);
    int insert = -1;
    for (const StripItem& it : items) {
        RectF hit = it.r;
        hit.Inflate(vertical ? 0.f : S(2), vertical ? S(1) : S(6));
        if (!hit.Contains(px, py)) continue;
        if (draggedInPair && it.first == li) return;     // over its own split view's tab: it stays
        if (it.first == dragged && it.last == dragged) return;   // over its own place
        const bool horiz = !vertical || g_tabs[it.first]->pinned;
        const float rel = horiz ? (px - it.r.X) / std::max(1.f, it.r.Width) : (py - it.r.Y) / std::max(1.f, it.r.Height);
        const bool canSplit = dragged >= 0 && it.first == it.last && !g_tabs[it.first]->pinned && !g_tabs[dragged]->pinned;
        if (canSplit && rel >= 0.28f && rel <= 0.72f) {
            *target = it.first;
            *right = rel >= 0.5f;
            return;
        }
        insert = rel < 0.5f ? it.first : it.last + 1;
        break;
    }
    if (insert < 0) {                                    // between the tabs or past them, still in the list
        const RectF& first = items.front().r;
        const RectF& last = items.back().r;
        if (vertical) {
            if (px < g_L.sideX || px > g_L.sideX + g_L.sideW || py < first.Y - S(4) || py > last.GetBottom() + S(40)) return;
            for (const StripItem& it : items)
                if (py < it.r.Y + it.r.Height / 2 && !g_tabs[it.first]->pinned) { insert = it.first; break; }
            if (insert < 0) insert = WsTabEnd();
        } else {
            if (py < first.Y - S(6) || py > first.GetBottom() + S(6)) return;
            if (px < first.X) insert = items.front().first;
            else if (px > last.GetRight()) insert = WsTabEnd();
            else {
                for (const StripItem& it : items)
                    if (px < it.r.X + it.r.Width / 2) { insert = it.first; break; }
                if (insert < 0) insert = WsTabEnd();
            }
        }
    }
    // Nothing would change: next to its own place (and on the same side of the pinned tabs).
    if (dragged >= 0 && !draggedInPair && (insert == dragged || insert == dragged + 1)) {
        const int pinnedOthers = PinnedTabCount() - (g_tabs[dragged]->pinned ? 1 : 0);
        const int to = insert > dragged ? insert - 1 : insert;
        const bool pinned = to < pinnedOthers || (g_tabs[dragged]->pinned && to == pinnedOthers);
        if (pinned == g_tabs[dragged]->pinned) return;
    }
    *insertAt = insert;
}

int TabStripDropIndex(POINT screen) {
    if (!g_hWnd || IsIconic(g_hWnd) || g_fullScreenView || OverviewActive()) return -1;
    ScreenToClient(g_hWnd, &screen);
    int target = -1, at = -1;
    bool right = false;
    TabDropAt(-1, screen.x, screen.y, &target, &right, &at);
    return at < 0 ? -1 : std::max(at, PinnedTabCount());
}

// Far enough from the tab list that a tab dropped there is meant to leave it: across the list (not
// along it, where a sloppy hand wanders while sorting tabs), or well outside the window.
static bool FarFromTabs(int x, int y) {
    const std::vector<StripItem> items = StripItems();
    if (items.empty()) return false;
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const float px = (float)x, py = (float)y;
    float off;
    if (g_L.mode == kLayoutVertical) {
        off = std::max(std::max(g_L.sideX - px, px - g_L.sideX - g_L.sideW), std::max(-py, py - (float)cr.bottom));
    } else {
        float top = items.front().r.Y, bottom = items.front().r.GetBottom();
        for (const StripItem& it : items) { top = std::min(top, it.r.Y); bottom = std::max(bottom, it.r.GetBottom()); }
        off = std::max(std::max(top - py, py - bottom), std::max(-px, px - (float)cr.right));
    }
    return off >= S(90);
}

// The tab is over another window's tab list: that window and the place there.
static int s_dropWindow = 0, s_dropAt = -1;              // (a drag is one for all windows)
static void DropInto(LyraWindow* w, int at) {
    if (s_dropWindow && s_dropWindow != WindowId(w))
        if (LyraWindow* old = WindowById(s_dropWindow)) { WindowScope scope(old); SetTabInsertHint(-1); }
    s_dropWindow = WindowId(w);
    s_dropAt = at;
    if (w) { WindowScope scope(w); SetTabInsertHint(at); }
}

static LyraWindow* OtherWindowAt(POINT screen) {
    const HWND under = WindowFromPoint(screen);          // (the lifted tab lets the point through)
    const HWND root = under ? GetAncestor(under, GA_ROOT) : nullptr;
    if (!root || root == g_hWnd) return nullptr;
    for (LyraWindow* w : OpenWindows()) if (WindowHandle(w) == root) return w;
    return nullptr;
}

static void TabDragMove(int x, int y) {
    if (!s_tabPressId) return;
    int pressed = -1;
    if (!FindTabHere(s_tabPressId, &pressed)) { s_tabPressId = 0; return; }
    if (!s_tabDragging) {
        if (std::abs(x - s_tabPressPt.x) < GetSystemMetrics(SM_CXDRAG) &&
            std::abs(y - s_tabPressPt.y) < GetSystemMetrics(SM_CYDRAG)) return;
        s_tabDragging = true;
        RectF from = s_tabPressRect;
        if (from.Width < 1.f) from = RectF((float)s_tabPressPt.x - S(80), (float)s_tabPressPt.y - S(16), S(160), S(32));
        TabDragStart(s_tabPressId, s_tabPressPt, from);
    }
    TabDragMoveTo({ x, y });
    s_tabLastPt = { x, y };
    const bool canLeave = TabCanLeave(pressed);
    POINT screen = { x, y };
    ClientToScreen(g_hWnd, &screen);
    LyraWindow* other = canLeave ? OtherWindowAt(screen) : nullptr;
    int there = -1;
    if (other && WindowIsPrivate(other) == PrivateWindow()) { WindowScope scope(other); there = TabStripDropIndex(screen); }
    DropInto(there >= 0 ? other : nullptr, there);
    TabDragAway(g_prefs.tabTearOff && canLeave && there < 0 && (other || FarFromTabs(x, y)));
    if (other) {                                         // (covered by that window, this one's list is not meant)
        SplitTabDragOver(s_tabPressId, -1, false);
        SetTabInsertHint(-1);
        return;
    }
    ScrollTabListAtEdge((float)x, (float)y);             // (more tabs than fit)
    int target = -1, insertAt = -1;
    bool right = false;
    TabDropAt(pressed, x, y, &target, &right, &insertAt);
    SplitTabDragOver(s_tabPressId, target, right);
    SetTabInsertHint(insertAt);
}

static bool TabDragEnd(bool drop) {
    const bool was = s_tabDragging;
    const unsigned long long pressedId = s_tabPressId;
    s_tabPressId = 0;
    s_tabDragging = false;
    if (!was) return false;
    LyraWindow* const dropTo = WindowById(s_dropWindow);
    const int dropAt = s_dropAt;
    DropInto(nullptr, -1);
    if (drop && dropTo) {                                 // into the tab list of another window
        SetTabInsertHint(-1);
        SplitTabDragEnd(false);
        TabDragDismiss();
        if (GetCapture() == g_hWnd) ReleaseCapture();
        TabToWindow(pressedId, dropTo, dropAt);
        return true;
    }
    if (drop && TabDragArmed()) {                        // pulled out: a window of its own, under the pointer
        SetTabInsertHint(-1);
        SplitTabDragEnd(false);
        TabDragDismiss();
        if (GetCapture() == g_hWnd) ReleaseCapture();
        POINT at = s_tabLastPt;
        ClientToScreen(g_hWnd, &at);
        TabToNewWindow(pressedId, &at);
        return true;
    }
    // Where the lifted tab lands: on the tab it was dropped on, or back in its place.
    RectF into;
    bool onTarget = false;
    for (int i = 0; i < (int)g_tabs.size() && i < (int)g_L.tabs.size(); ++i)
        if (drop && SplitDropHint(i, nullptr)) { into = g_L.tabs[i]; onTarget = true; break; }
    // Dropped at a place in the tab list: the tab moves there (out of its split view, if it was in one).
    const int insertAt = TabInsertHint();
    SetTabInsertHint(-1);
    bool moved = false;
    if (drop && !onTarget && insertAt >= 0) {
        int index = -1;
        if (TabHere t = FindTab(pressedId, &index)) {
            int ins = insertAt;
            if (SplitPartnerOf(*t)) {                    // keep the place once the two are ordinary tabs again
                const unsigned long long before = ins < WsTabEnd() ? g_tabs[ins]->id : 0;
                SplitDetach(pressedId);
                int b = -1;
                ins = before && FindTabHere(before, &b) ? b : WsTabEnd();
            }
            DropTabAt(pressedId, ins);
            moved = true;
        }
    }
    // A half of the split view's tab dropped away from that tab (not at a place in the list):
    // pulled out, an ordinary tab again (the copy then flies to its own place in the list).
    if (drop && !onTarget && !moved) {
        int li = -1, ri = -1, pressed = -1;
        if (SplitStripPair(&li, &ri) && FindTabHere(pressedId, &pressed) && (pressed == li || pressed == ri)) {
            const bool compactOpen = g_L.mode == kLayoutCompact && (g_active == li || g_active == ri);
            RectF whole = compactOpen ? g_L.pill : g_L.tabs[li];
            whole.Inflate(S(6), S(6));
            if (!whole.Contains((float)s_tabLastPt.x, (float)s_tabLastPt.y)) SplitDetach(pressedId);
        }
    }
    TabDragFinish(onTarget ? &into : nullptr);
    SplitTabDragEnd(drop);
    return true;
}

bool TabDragCancel() {
    if (!s_tabDragging) return false;
    TabDragEnd(false);
    g_down = Hit();
    if (GetCapture() == g_hWnd) ReleaseCapture();
    InvalidateChrome();
    return true;
}

static bool   g_trackingNc = false;      // TME_NONCLIENT tracking for the window buttons

void LayoutWebViews() {
    if (!g_hWnd) return;
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    // fullscreen: the page covers the tab strip, toolbar and vertical tab list
    int top = g_fullScreenView ? 0 : (int)g_L.pageT;
    int left = g_fullScreenView ? 0 : (int)g_L.pageL;
    int h = std::max(0, (g_fullScreenView ? (int)cr.bottom : (int)g_L.pageB) - top);
    // The active view in place; the "ready" tabs parked off-screen at the same size, the rest
    // hidden (they get the right size when they are selected, so a window resize does not send
    // resize IPC to every background page).
    const int w = std::max(0, (g_fullScreenView ? (int)cr.right : (int)g_L.pageR) - left);
    if (g_fullScreenView) SplitHidePartner();
    if (g_fullScreenView || !SplitLayout(left, top, w, h))   // split view: both halves
        if (Tab* t = ActiveTab())
            if (t->hwnd) MoveWindow(t->hwnd, left, top, w, h, TRUE);
    if (!g_fullScreenView) ParkBackgroundViews(w, h);
    SidebarPositionViews();                              // the sidebar's panel (hidden in fullscreen)
    if (g_fullScreenView) OverviewHide(); else OverviewAreaChanged();
    if (!g_fullScreenView) GlassInsetsSync();             // (a start page's wallpaper goes on under the panels)
}

void RefreshLayout(bool animate) {
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    ComputeLayout(cr.right, animate);
    UpdateMainBackdrop();
    PositionEdit();
    LayoutWebViews();
    InvalidateChrome();
    SidebarInvalidate();
}

void FocusWebView() {
    if (Tab* t = ActiveTab()) if (t->hwnd) SetFocus(t->hwnd);
}

// Re-reads the toolbar size / tab layout settings: fonts, layout and a full repaint.
void InvalidateChromeAll() { EachWindow([] { if (g_hWnd) InvalidateChrome(); }); }
void RefreshLayoutAll(bool animate) { EachWindow([animate] { if (g_hWnd) RefreshLayout(animate); }); }

void ApplyChromeSettings() {
  EachWindow([] {
    if (!g_hWnd) return;
    OverviewHide();
    if (!LayoutMorphBegin()) CrossfadeBegin();   // the parts travel to their new places, or the old look dissolves over the new one (ui/Crossfade.cpp)
    RebuildResources();
    RefreshLayout();
    InvalidateRect(g_hWnd, nullptr, FALSE);
    LayoutMorphGo();
  });
}

// ----------------------------------------------------------------------------
//  Custom title bar
//  The client area covers the whole window except the left/right/bottom resize borders, so the
//  tabs can sit where the title bar was. Empty chrome reports HTCAPTION (drag, double-click to
//  maximise, right-click system menu) and the three window buttons report HTMINBUTTON /
//  HTMAXBUTTON / HTCLOSE, which also gives the Windows 11 snap layouts flyout on maximise.
// ----------------------------------------------------------------------------
// Hover follows the pointer even when the chrome moves under a still mouse (tabs sliding after a
// close): re-run the hit test at the current cursor position.
static void RehoverFromCursor(HWND hWnd) {
    if (GetCapture()) return;
    POINT pt;
    if (!GetCursorPos(&pt) || WindowFromPoint(pt) != hWnd) return;
    ScreenToClient(hWnd, &pt);
    Hit h = HitTest(pt.x, pt.y);
    if (h.IsCaptionButton()) return;                    // handled by the non-client messages
    SetHover(h);
}

// Tabs keep their width after a close with the mouse until the pointer has been outside the tab
// strip for Settings > Animations > "Tab resize delay".
static bool s_unfreezeArmed = false;
static void CheckTabUnfreeze(HWND hWnd) {
    if (!TabWidthsFrozen()) return;
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(hWnd, &pt);
    const bool inStrip = InTabStrip((float)pt.x, (float)pt.y);
    if (inStrip) {
        if (s_unfreezeArmed) { KillTimer(hWnd, TIMER_TAB_UNFREEZE); s_unfreezeArmed = false; }
    } else if (!s_unfreezeArmed) {
        SetTimer(hWnd, TIMER_TAB_UNFREEZE, (UINT)std::max(1, g_prefs.tabResizeDelay), nullptr);
        s_unfreezeArmed = true;
    }
}

static void CloseTabWithMouse(HWND hWnd, int index) {
    FreezeTabWidths();
    // The split view's tab is one tab: both its pages close.
    int li = -1, ri = -1;
    if (SplitStripPair(&li, &ri) && (index == li || index == ri) && !(g_L.mode == kLayoutCompact && index == g_active)) {
        const unsigned long long other = g_tabs[index == li ? ri : li]->id, self = g_tabs[index]->id;
        int j = -1;
        if (FindTabHere(other, &j)) CloseTab(j);
        if (FindTabHere(self, &j)) CloseTab(j);
        RehoverFromCursor(hWnd);
        CheckTabUnfreeze(hWnd);
        return;
    }
    CloseTab(index);
    RehoverFromCursor(hWnd);
    CheckTabUnfreeze(hWnd);
}

static Hit HitFromScreen(HWND hWnd, LPARAM lParam) {
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    ScreenToClient(hWnd, &pt);
    return HitTest(pt.x, pt.y);
}

static void RunCaptionButton(HWND hWnd, Hit::Kind k) {
    switch (k) {
    case Hit::CapMin:   SendMessageW(hWnd, WM_SYSCOMMAND, SC_MINIMIZE, 0); break;
    case Hit::CapMax:   if (WindowFullScreen()) { WindowFullScreenToggle(); break; }
                        SendMessageW(hWnd, WM_SYSCOMMAND, IsZoomed(hWnd) ? SC_RESTORE : SC_MAXIMIZE, 0); break;
    case Hit::CapClose: SendMessageW(hWnd, WM_SYSCOMMAND, SC_CLOSE, 0); break;
    default: break;
    }
}

// The window minimised: the pages on screen are told they are hidden, and shown again when it
// comes back. A WebKit view learns only of its own window being hidden, not of the main window
// (WebKit's FIXME, bug 54104): a minimised page went on animating and painting - a third to half
// of a core in the page's process and as much in the GPU process for nothing. (A WM_SHOWWINDOW
// with lParam 0 is what WebKit takes as its window being hidden or shown; nothing is moved.)
static std::vector<HWND> s_hidden;
static void PagesSeeMinimized(bool minimized) {
    if (minimized) {
        if (!s_hidden.empty()) return;
        EnumChildWindows(g_hWnd, [](HWND h, LPARAM) -> BOOL {
            wchar_t cls[64] = {};
            GetClassNameW(h, cls, 64);
            if (wcscmp(cls, L"WebKit2WebViewWindowClass") == 0 && IsWindowVisible(h)) {
                s_hidden.push_back(h);
                SendMessageW(h, WM_SHOWWINDOW, FALSE, 0);
            }
            return TRUE;
        }, 0);
        if (!s_hidden.empty()) Log("minimised: %zu page(s) told they are hidden", s_hidden.size());
        return;
    }
    if (s_hidden.empty()) return;
    for (HWND h : std::exchange(s_hidden, {})) {
        if (!IsWindow(h) || !(GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE)) continue;
        SendMessageW(h, WM_SHOWWINDOW, TRUE, 0);
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE);
    }
    // (A page that was hidden paints a fresh frame; asked for at once.)
    if (Tab* t = ActiveTab()) {
        if (t->page) WKPageForceRepaint(t->page, nullptr, [](WKErrorRef, void*) {});
        if (Tab* p = SplitPartnerOf(*t)) if (p->page) WKPageForceRepaint(p->page, nullptr, [](WKErrorRef, void*) {});
    }
}

// ----------------------------------------------------------------------------
//  Window procedure
// ----------------------------------------------------------------------------
// A tab's context menu; `pt`: on the screen.
void TabContextMenu(HWND hWnd, int at, POINT pt) {
    const unsigned long long id = g_tabs[at]->id;
    enum { kSleep = 1, kSleepOthers, kClose, kSplitWith, kSplitSwap, kSplitClose, kPin, kReload, kDuplicate, kCloseOthers, kCloseRight, kMuteTab, kMuteSite, kVolume, kMakeApp, kDetach, kWindows = 700, kSend = 800, kWorkspaces = 900, kGroups = 1000 };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, kReload, at == g_active ? Keyed("reload", Tr(L"Reload\tCtrl+R", L"Обновить\tCtrl+R")).c_str() : Tr(L"Reload", L"Обновить"));
    AppendMenuW(m, MF_STRING, kDuplicate, Tr(L"Duplicate", L"Дублировать"));
    const bool canLeave = TabCanLeave(at);
    AppendMenuW(m, MF_STRING | (canLeave && WsTabEnd() > 1 ? 0 : MF_GRAYED), kDetach, Tr(L"Move to new window", L"Вкладку в новое окно"));
    std::vector<int> windows;
    for (LyraWindow* w : OpenWindows()) {
        if (w == CurrentWindow() || WindowIsPrivate(w) != PrivateWindow() || windows.size() >= 20) continue;
        std::wstring text = Fill(Tr(L"To window \x201C{name}\x201D", L"В окно \x00AB{name}\x00BB"), L"{name}", FullWindowName(w));
        for (auto& ch : text) if (ch == L'&') ch = L'+'; else if (ch == L'\t') ch = L' ';
        AppendMenuW(m, MF_STRING | (canLeave ? 0 : MF_GRAYED), kWindows + (UINT)windows.size(), text.c_str());
        MenuSetIcon(m, kWindows + (UINT)windows.size(), L"\uE8A7");
        windows.push_back(WindowId(w));
    }
    if (g_tabs[at]->page && !g_tabs[at]->lazyPending && !g_tabs[at]->privateTab && WebAppPossible(g_tabs[at]->url)) {
        AppendMenuW(m, MF_STRING, kMakeApp, Tr(L"Make it an app\x2026", L"Сделать приложением\x2026"));
        MenuSetIcon(m, kMakeApp, L"\uE7C4");
    }
    if (!g_tabs[at]->privateTab) SyncAppendSendMenu(m, kSend, g_tabs[at]->lazyPending ? g_tabs[at]->lazyUrl : g_tabs[at]->pageUrl);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    MenuSetIcon(m, kReload, L"\uE72C");
    MenuSetIcon(m, kDuplicate, L"\uE8C8");
    MenuSetIcon(m, kDetach, L"\uE8A7");
    {
        const Tab& target = *g_tabs[at];
        const bool siteMuted = SiteMuteIs(target);
        AppendMenuW(m, MF_STRING, kMuteTab, target.muted ? Tr(L"Unmute tab", L"\u0412\u043A\u043B\u044E\u0447\u0438\u0442\u044C \u0437\u0432\u0443\u043A \u0432\u043A\u043B\u0430\u0434\u043A\u0438") : Tr(L"Mute tab", L"\u0412\u044B\u043A\u043B\u044E\u0447\u0438\u0442\u044C \u0437\u0432\u0443\u043A \u0432\u043A\u043B\u0430\u0434\u043A\u0438"));
        if (!HostOf(target.lazyPending ? target.lazyUrl : target.url).empty())
            AppendMenuW(m, MF_STRING, kMuteSite, siteMuted ? Tr(L"Unmute site", L"\u0412\u043A\u043B\u044E\u0447\u0438\u0442\u044C \u0437\u0432\u0443\u043A \u0441\u0430\u0439\u0442\u0430") : Tr(L"Mute site", L"\u0412\u044B\u043A\u043B\u044E\u0447\u0438\u0442\u044C \u0437\u0432\u0443\u043A \u0441\u0430\u0439\u0442\u0430"));
        AppendMenuW(m, MF_STRING, kVolume, Tr(L"Tab volume", L"Громкость вкладки"));
        MenuSetIcon(m, kVolume, L"\uE767");
        MenuSetSlider(m, kVolume, target.volume, kMaxTabVolume, [id](int v) { if (TabHere tab = FindTab(id)) MediaSetVolume(*tab, v); });
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        MenuSetIcon(m, kMuteTab, target.muted ? L"\uE767" : L"\uE74F");
        MenuSetIcon(m, kMuteSite, siteMuted ? L"\uE767" : L"\uE74F");
    }
    {
        const Tab& target = *g_tabs[at];
        const bool split = SplitHas(target) && SplitPartnerOf(target);
        AppendMenuW(m, MF_STRING, kPin, target.pinned ? Tr(L"Unpin tab", L"Открепить вкладку")
                                      : split ? Tr(L"Pin tab (ends split view)", L"Закрепить вкладку (разделённый экран закроется)")
                                              : Tr(L"Pin tab", L"Закрепить вкладку"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        const Tab* open = ActiveTab();
        if (target.pinned || (at != g_active && open && open->pinned)) {
            // (pinned tabs do not join a split view)
        } else if (split) {
            AppendMenuW(m, MF_STRING, kSplitSwap, Tr(L"Swap sides", L"Поменять половины местами"));
            AppendMenuW(m, MF_STRING, kSplitClose, Tr(L"Close split view", L"Закрыть разделённый экран"));
        } else if (at != g_active) {
            AppendMenuW(m, MF_STRING, kSplitWith, Tr(L"Open beside current tab (split view)", L"Открыть рядом с текущей (разделённый экран)"));
        } else {
            AppendMenuW(m, MF_STRING, kSplitWith, Tr(L"Split view with new tab", L"Разделённый экран с новой вкладкой"));
        }
        if (!(target.pinned || (at != g_active && open && open->pinned))) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        if (!target.pinned) TabGroupsAppendTabMenu(m, at, kGroups);   // tab groups
        WorkspacesAppendTabMenu(m, at, kWorkspaces);
        if (!target.pinned || NamedWorkspaces().size() > 1) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    const std::wstring why = TabSleepBlocker(*g_tabs[at]);
    std::wstring sleepText = Tr(L"Put tab to sleep", L"Усыпить вкладку");
    if (!why.empty() && why != L"-") sleepText += L"  (" + why + L")";
    AppendMenuW(m, MF_STRING | (why.empty() ? 0 : MF_GRAYED), kSleep, sleepText.c_str());
    AppendMenuW(m, MF_STRING, kSleepOthers, Tr(L"Put other tabs to sleep", L"Усыпить остальные вкладки"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    if (SplitHas(*g_tabs[at]) && SplitPartnerOf(*g_tabs[at]))
        AppendMenuW(m, MF_STRING, kClose, Tr(L"Close both pages", L"Закрыть обе страницы"));
    else
        AppendMenuW(m, MF_STRING, kClose, Keyed("close-tab", Tr(L"Close tab\tCtrl+W", L"Закрыть вкладку\tCtrl+W")).c_str());
    {
        bool others = false, right = false;
        for (int i = 0; i < WsTabEnd(); ++i) {
            if (i == at || g_tabs[i]->pinned) continue;
            others = true;
            if (i > at) right = true;
        }
        AppendMenuW(m, MF_STRING | (others ? 0 : MF_GRAYED), kCloseOthers, Tr(L"Close other tabs", L"Закрыть другие вкладки"));
        AppendMenuW(m, MF_STRING | (right ? 0 : MF_GRAYED), kCloseRight, Tr(L"Close tabs to the right", L"Закрыть вкладки справа"));
    }
    MenuSetIcon(m, kPin, g_tabs[at]->pinned ? L"\uE77A" : L"\uE718");
    MenuSetIcon(m, kSplitSwap, L"\uE8AB");
    MenuSetIcon(m, kSplitClose, L"\uE8A0");
    MenuSetIcon(m, kSplitWith, L"\uE8A0");
    MenuSetIcon(m, kSleep, L"\uE708");
    MenuSetIcon(m, kSleepOthers, L"\uE708");
    MenuSetIcon(m, kClose, L"\uE711");
            ClientToScreen(hWnd, &pt);
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hWnd);
    DestroyMenu(m);
    int index = -1;
    TabHere t = FindTab(id, &index);
    if (!t) return;
    if (cmd == kReload) {                            // (a restored or sleeping one loads in place)
        if (t->lazyPending) { SessionLoadLazyTab(*t); InvalidateChrome(); }
        else if (t->page && !EdgeTabReload(*t)) WKPageReload(t->page);
    }
    else if (cmd == kDuplicate) DuplicateTab(index);
    else if (SyncSendMenuChosen((UINT)cmd, kSend, t->lazyPending ? t->lazyUrl : t->pageUrl, t->title)) {}
    else if (cmd == kDetach) TabToNewWindow(id, nullptr);
    else if (cmd >= kWindows && cmd < kWindows + (int)windows.size()) TabToWindow(id, WindowById(windows[cmd - kWindows]));
    else if (cmd == kMakeApp) AppDialogShow(id);
    else if (cmd == kMuteTab) MediaToggleMute(index);
    else if (cmd == kMuteSite) SiteMuteToggle(index);
    else if (cmd == kCloseOthers) CloseOtherTabs(index);
    else if (cmd == kCloseRight) CloseTabsToRight(index);
    else if (cmd >= kGroups) TabGroupsTabMenuCommand((UINT)cmd, index, kGroups);
    else if (cmd >= kWorkspaces) WorkspacesTabMenuCommand((UINT)cmd, index, kWorkspaces);
    else if (cmd == kPin) SetTabPinned(index, !t->pinned);
    else if (cmd == kSplitWith) { if (t == ActiveTab()) SplitWithNewTab(); else SplitWith(id); }
    else if (cmd == kSplitSwap) SplitSwap();
    else if (cmd == kSplitClose) SplitClose();
    else if (cmd == kSleep) SleepTabNow(*t);
    else if (cmd == kSleepOthers) SleepOtherTabs();
    else if (cmd == kClose) CloseTabWithMouse(hWnd, index);
}

static const ULONGLONG s_startedAt = GetTickCount64();   // (when the program started)
static bool s_away = false;
static bool s_glowing = false;            // the downloads button, as last drawn
static int s_notches = 0, s_tabNotches = 0;   // the wheel, less than a step so far
static DWORD s_lastWheel = 0;

void MainWindowSetAway(bool away) { s_away = away; WindowSetAway(CurrentWindow(), away); }
void MainWindowStartAway() { MainWindowSetAway(true); }
bool MainWindowAway() { return s_away; }

void MainWindowComeBack(bool withStartPage) {
    if (!s_away || !g_hWnd || g_closing || g_tabOp || !OpenWindows().empty()) return;
    MainWindowSetAway(false);
    Log("main window: back");
    WindowPlaceShow(g_hWnd, SW_SHOWNORMAL);
    UpdateWindow(g_hWnd);
    if (!SessionRestore(false) && withStartPage) CreateTab(g_prefs.onboarded ? g_homePage : StartPageUrl(true));
    ScheduleSpareTab(3000);
}

// The user closed the last full window (or its last tab) while app windows are open.
static void MainWindowGoAway(HWND hWnd) {
    Log("main window: away (tabs=%d), app windows stay", (int)g_tabs.size());
    WindowPlaceSave();
    if (g_fullScreenView) ExitFullScreenForTabSwitch();
    SuggestHide();
    DownloadsPopupClose();
    BookmarkPopupClose();
    SiteInfoClose();
    VpnPanelClose();
    EdgePanelClose();
    FindBarClose();
    LinkPreviewClose();
    KillTimer(hWnd, TIMER_SPARE_TAB);
    SessionSave(true);
    MainWindowSetAway(true);
    ShowWindow(hWnd, SW_HIDE);
    MiniWindowsCloseAll(true);
    CloseAllTabs();
    HistorySave();
    DownloadsSave();
    g_closeRequested = false;
    if (hWnd != g_appWnd) DestroyWindow(hWnd);           // (the first one, hidden already, comes back)
}

void MainWindowMiniClosed() {
    if (g_appWnd && !g_closing && OpenWindows().empty() && !MiniWindowsOpen()) PostMessageW(g_appWnd, WM_CLOSE, 0, 0);
}

void MainWindowForward() {
    if (!g_hWnd) return;
    if (s_away && !OpenWindows().empty()) { WindowScope scope(FrontWindow()); MainWindowForward(); return; }
    MainWindowComeBack(true);
    if (IsIconic(g_hWnd)) ShowWindow(g_hWnd, SW_RESTORE);
    SetForegroundWindow(g_hWnd);
}

// What comes to the first window for all of Lyra (from another thread, from Windows, its own timers).
static bool ForWholeApp(UINT msg, WPARAM wParam) {
    switch (msg) {
    case WM_APP_FAVICON: case WM_APP_TRANSLATE: case WM_APP_MEDIA: case WM_APP_TRAY: case WM_APP_GEO: case WM_APP_ADBLOCK:
    case WM_APP_WALLPAPER: case WM_APP_UPDATE: case WM_APP_WEBAUTHN: case WM_APP_GLASS: case WM_APP_USER_CHECK: case WM_APP_SYNC:
    case WM_APP_WEBAPP: case WM_APP_REVOCATION: case WM_APP_SANDBOX: case WM_APP_PROXY: case WM_APP_VPN: case WM_APP_PREVIEWS: case WM_APP_DNR:
    case WM_APP_EXT_INSTALL: case WM_APP_THEME: case WM_COPYDATA: case WM_APP_OPEN_URL:
        return true;
    case WM_TIMER:
        return wParam == TIMER_UPDATE || wParam == TIMER_UPDATE_PROGRESS || wParam == TIMER_LAUNCH_WATCH || wParam == TIMER_GRAPHICS_WATCH;
    }
    return false;
}

// Lyra's own ticks, once for all windows.
static void AppTick() {
    static int tick = 0;
    ++tick;
    WindowScope scope(FrontWindow());
    MediaControlsTick();                     // Windows' media flyout follows the playing tab
    TranslateTick();                         // text that appeared on translated pages
    SyncTick();                              // the other devices' bookmarks and tabs
    SessionTick();                           // saves the open tabs when they changed
    if (tick % 600 == 1) ThemeScheduleTick();
    // Title / URL / history changes arrive through the page state client; this slow
    // poll (~1 s) is only a safety net.
    HistorySaveSoon();
    DownloadsTick();
    if (tick % 32 == 16) TabSleepTick();
    if (tick % 160 == 80) MemorySaverTick();       // (about every 5 s)
}

static LRESULT WindowMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// The end of Lyra: the first window last, its WM_DESTROY ends the message loop.
static void DestroyAllWindows() {
    const std::vector<LyraWindow*> all = AllWindows();
    for (size_t i = all.size(); i-- > 0;) if (HWND h = WindowHandle(all[i]); h && IsWindow(h)) DestroyWindow(h);
}

LRESULT CALLBACK MainWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg != WM_CREATE && ForWholeApp(msg, wParam)) {
        WindowScope scope(FrontWindow());
        return WindowMessage(hWnd, msg, wParam, lParam);
    }
    return WindowMessage(hWnd, msg, wParam, lParam);
}

static LRESULT WindowMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == ProfileTaskbarCreatedMessage()) { ProfileTaskbarButtonCreated(hWnd); return 0; }   // the profile badge
    if (msg == ProfilesChangedMessage()) { ProfilesChangedHere(); return 0; }   // another window renamed or added one
    if (g_fullScreenMsg && msg == g_fullScreenMsg)
        return OnFullScreenMessage(wParam != 0, (HWND)lParam);
    if (const UINT ahTest = AutoHideTestMessage(); ahTest && msg == ahTest) { AutoHideTestPointer(wParam, lParam); return 0; }   // (tests only)
    if (const UINT sbTest = SidebarTestMessage(); sbTest && msg == sbTest) { SidebarTestPointer(wParam, lParam); return 0; }   // (tests only)
    switch (msg) {
    case WM_CREATE: {
        g_hWnd = hWnd;
        WindowSetHandle(CurrentWindow(), hWnd);
        g_fullScreenMsg = RegisterWindowMessageW(L"WebKitFullScreen");
        g_dpi = WindowDpi(hWnd);
        DragAcceptFiles(hWnd, TRUE);       // files dropped on the window open in Lyra (WM_DROPFILES)
        g_urlEdit = CreateOpaqueEdit(hWnd, ID_URL_EDIT, (HINSTANCE)GetWindowLongPtrW(hWnd, GWLP_HINSTANCE));
        g_oldEditProc = (WNDPROC)SetWindowLongPtrW(g_urlEdit, GWLP_WNDPROC, (LONG_PTR)InWindow<UrlEditProc>);
        RebuildResources();
        if (hWnd == g_appWnd) ApplyTheme(ResolveDark());
        else { ApplyDwm(hWnd); UpdateMainBackdrop(true); }
        SetTimer(hWnd, TIMER_UI, 30, nullptr);
        LinkPreviewInit();
        MouseGesturesInit();
    SiteInfoInit();
    EditKeysInit();
    if (hWnd == g_appWnd) SuggestSelfTest();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        mmi->ptMinTrackSize.x = (LONG)S(720);
        mmi->ptMinTrackSize.y = (LONG)S(420);
        return 0;
    }
    case WM_SIZE:
        UnfreezeTabWidths();
        SuggestHide();
        BookmarkPopupClose();
        DownloadsPopupClose();
        TransitionCancel();
        if (wParam == SIZE_MINIMIZED) OverviewHide();
        PagesSeeMinimized(wParam == SIZE_MINIMIZED);
        EdgeTabsMinimized(wParam == SIZE_MINIMIZED);
        if (wParam != SIZE_MINIMIZED) RefreshLayout();
        WindowPlaceSizeChanged(wParam);
        FindBarReposition();
        CustomizeReposition();
        LinkPreviewReposition();
        return 0;
    case WM_EXITSIZEMOVE:                // the user let go of the window
        WindowPlaceSave();
        break;
    case WM_ENDSESSION:                  // Windows shuts down or signs out
        if (wParam && CurrentWindow() == FrontWindow()) WindowPlaceSave();
        break;
    case WM_MOVE:
        SuggestHide();
        BookmarkPopupClose();
        DownloadsPopupClose();
        TransitionCancel();
        EdgeTabsMoved();
        OverviewAreaChanged();
        FindBarReposition();
        CustomizeReposition();
        LinkPreviewReposition();
        return 0;

    case WM_NCCALCSIZE:
        if (wParam) return FrameCalcSize(hWnd, wParam, lParam, g_fullScreenView || WindowFullScreen());
        break;

    case WM_NCHITTEST: {
        LRESULT def = DefWindowProcW(hWnd, msg, wParam, lParam);
        if (def != HTCLIENT) return def;                 // left / right / bottom resize borders
        if (g_fullScreenView) return HTCLIENT;
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hWnd, &pt);
        if (WindowFullScreen() && HitTest(pt.x, pt.y).kind == Hit::None) return HTCLIENT;
        if (LRESULT top = WindowFullScreen() ? HTNOWHERE : FrameTopResizeHit(hWnd, pt, S(5), S(16))) return top;   // top resize border
        Hit h = HitTest(pt.x, pt.y);
        // Customizing: the chrome is for dragging buttons, not the window (the window buttons still work).
        if (CustomizeActive() && !h.IsCaptionButton() && InChromeRows((float)pt.x, (float)pt.y)) return HTCLIENT;
        switch (h.kind) {
        case Hit::CapMin:   return HTMINBUTTON;
        case Hit::CapMax:   return HTMAXBUTTON;
        case Hit::CapClose: return HTCLOSE;
        case Hit::None:     if (InChromeRows((float)pt.x, (float)pt.y)) return HTCAPTION; break;
        default: break;
        }
        return HTCLIENT;
    }
    case WM_NCMOUSEMOVE: {
        Hit h = IsCaptionCode(wParam) ? HitFromScreen(hWnd, lParam) : Hit();
        SetHover(h);
        if (!g_trackingNc) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE | TME_NONCLIENT, hWnd, 0 };
            TrackMouseEvent(&t);
            g_trackingNc = true;
        }
        CheckTabUnfreeze(hWnd);
        // Over our window buttons DefWindowProc would paint the hover state of the hidden system
        // buttons on top of ours ("ghost" buttons): do not pass the message on.
        if (IsCaptionCode(wParam)) return 0;
        break;
    }
    case WM_NCMOUSELEAVE:
        g_trackingNc = false;
        if (g_hover.IsCaptionButton() || g_down.IsCaptionButton()) {
            g_down = Hit();
            SetHover(Hit());
            InvalidateChrome();
        }
        CheckTabUnfreeze(hWnd);
        break;
    case WM_NCLBUTTONDOWN:
        if (IsCaptionCode(wParam)) {
            g_down = HitFromScreen(hWnd, lParam);
            InvalidateChrome();
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (IsCaptionCode(wParam)) {
            Hit up = HitFromScreen(hWnd, lParam);
            Hit down = g_down;
            g_down = Hit();
            InvalidateChrome();
            if (up == down) RunCaptionButton(hWnd, up.kind);
            return 0;
        }
        break;
    case WM_NCLBUTTONDBLCLK:
        if (IsCaptionCode(wParam)) return 0;            // not "maximise" when double-clicking a button
        break;
    case WM_NCRBUTTONDOWN:
        if (IsCaptionCode(wParam)) return 0;
        break;
    case WM_NCRBUTTONUP:
        if (IsCaptionCode(wParam)) return 0;
        break;
    case WM_NCACTIVATE:
        // lParam -1: let Windows update the activation state without repainting a title bar.
        return DefWindowProcW(hWnd, msg, wParam, -1);

    case WM_DPICHANGED: {
        g_dpi = WindowDpi(hWnd);
        RebuildResources();
        const RECT* r = (const RECT*)lParam;
        SetWindowPos(hWnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        RefreshLayout();
        return 0;
    }
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMPOWERSTATUSCHANGE) ApplyFrameRate();   // plugged in / on battery
        break;
    case WM_SETTINGCHANGE:
        if (lParam && wcscmp((LPCWSTR)lParam, L"ImmersiveColorSet") == 0) {
            ApplyTheme(ResolveDark());
            EnableDarkMenus();
            ThemeScheduleTick();
        }
        break;
    case WM_DWMCOLORIZATIONCOLORCHANGED:              // Windows accent colour changed
        ApplyTheme(ResolveDark());
        break;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        // Only the parts that changed: the toolbar and a column at the side (the vertical tab
        // list, the sidebar) together have the whole window as their bounding box, and painting
        // that on every animation frame took the main thread (GDI+ over millions of pixels).
        HRGN rgn = CreateRectRgn(0, 0, 0, 0);
        int kind = GetUpdateRgn(hWnd, rgn, FALSE);
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hWnd, &ps);
        bool done = false;
        // What will reach the screen: without the pages and panels standing over it (their part was
        // drawn too before, millions of pixels nobody sees).
        HRGN seen = CreateRectRgn(0, 0, 0, 0);
        if (GetRandomRgn(hdc, seen, 4 /* SYSRGN: the update region cut to what is visible, on the screen */) == 1) {
            POINT o = { 0, 0 };
            ClientToScreen(hWnd, &o);
            OffsetRgn(seen, -o.x, -o.y);
            kind = CombineRgn(rgn, seen, nullptr, RGN_COPY);
            if (kind == SIMPLEREGION) GetRgnBox(rgn, &ps.rcPaint);
            else if (kind == NULLREGION) done = true;
        }
        DeleteObject(seen);
        if (kind == COMPLEXREGION) {
            const DWORD size = GetRegionData(rgn, 0, nullptr);
            std::vector<BYTE> buf(size);
            auto* rd = (RGNDATA*)buf.data();
            if (size && GetRegionData(rgn, size, rd) && rd->rdh.nCount <= 16) {
                const RECT* rs = (const RECT*)rd->Buffer;
                for (DWORD i = 0; i < rd->rdh.nCount; ++i) PaintChrome(hdc, rs[i]);
                done = true;
            }
        }
        if (!done) PaintChrome(hdc, ps.rcPaint);   // chrome + the area under the web view (seen before it paints)
        EndPaint(hWnd, &ps);
        DeleteObject(rgn);
        return 0;
    }
    case WM_CTLCOLOREDIT:
        if ((HWND)lParam == g_urlEdit || TabGroupIsEdit((HWND)lParam)) {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, ToColorRef(g_th.text));
            SetBkColor(hdc, ToColorRef(g_th.pillFocus));
            return (LRESULT)g_editBrush;
        }
        break;

    case WM_COMMAND:
        if ((HWND)lParam == g_urlEdit && HIWORD(wParam) == EN_CHANGE) {
            if (AddressFontFollow()) PositionEdit();
            if (!OverviewFilter()) SuggestUpdate();
            return 0;
        }
        // A command sent as a message (no control): the same as choosing it from the menu.
        if (lParam == 0 && LOWORD(wParam) >= CMD_NEWTAB && LOWORD(wParam) <= CMD_LAST) {
            RunCommand(LOWORD(wParam));
            return 0;
        }
        if (TabGroupIsEdit((HWND)lParam) && HIWORD(wParam) == EN_KILLFOCUS) {
            TabGroupEditFinish(true);                    // clicked away: the name stays
            return 0;
        }
        if ((HWND)lParam == g_urlEdit && HIWORD(wParam) == EN_KILLFOCUS) {
            SuggestHide();
            ShowWindow(g_urlEdit, SW_HIDE);
            InvalidateChrome();
            OverviewFieldLeft();
            return 0;
        }
        break;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == hWnd && CustomizeActive()) {
            POINT cp;
            GetCursorPos(&cp);
            ScreenToClient(hWnd, &cp);
            if (CustomizeSetCursor(cp.x, cp.y)) return TRUE;
        }
        if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == hWnd && SplitSetCursor()) return TRUE;
        if (s_tabDragging) { SetCursor(LoadCursor(nullptr, IDC_ARROW)); return TRUE; }
        if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == hWnd) {
            POINT cp;
            GetCursorPos(&cp);
            ScreenToClient(hWnd, &cp);
            if (SidebarResizing() || HitTest(cp.x, cp.y).kind == Hit::SideResize) { SetCursor(LoadCursor(nullptr, IDC_SIZEWE)); return TRUE; }
        }
        break;

    case WM_MOUSEMOVE: {
        if (CustomizeMouse(msg, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) return 0;
        if (SidebarResizing()) { SidebarResizeMove(GET_X_LPARAM(lParam)); return 0; }
        if (SplitMouse(msg, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) {
            if (!g_trackingMouse) {
                TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&t);
                g_trackingMouse = true;
            }
            SetHover(Hit());
            return 0;
        }
        if (s_tabPressId && (wParam & MK_LBUTTON)) {
            TabDragMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (s_tabDragging) return 0;
        }
        Hit h = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        SetHover(h);
        if (!g_trackingMouse) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, hWnd, 0 };
            TrackMouseEvent(&t);
            g_trackingMouse = true;
        }
        CheckTabUnfreeze(hWnd);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_trackingMouse = false;
        SplitMouse(msg, 0, 0);
        SetHover(Hit());
        CheckTabUnfreeze(hWnd);
        return 0;

    case WM_LBUTTONDOWN: {
        TabHoverCardHide();
        if (CustomizeMouse(msg, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) return 0;
        if (TabGroupEditingId()) TabGroupEditFinish(true);   // a click in the chrome ends a group's renaming
        if (SplitMouse(msg, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) return 0;   // divider / gutter
        if (HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)).kind == Hit::SideResize) {   // the sidebar's edge
            SidebarResizeBegin(GET_X_LPARAM(lParam));
            SetCapture(hWnd);
            return 0;
        }
        // The active tab is in picture-in-picture: a click on its empty page brings it back.
        if (Tab* t = ActiveTab())
            if (t->pipHwnd && GET_Y_LPARAM(lParam) >= (int)g_L.pageT && GET_Y_LPARAM(lParam) < (int)g_L.pageB && GET_X_LPARAM(lParam) >= (int)g_L.pageL && GET_X_LPARAM(lParam) < (int)g_L.pageR) {
                PipExit(false, true);
                return 0;
            }
        Hit h = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        g_down = h;
        if (h.kind == Hit::Pill) {
            g_down = Hit();
            POINT at = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            // Compact layout: the field is the open tab too. Let go in place, it is typed in; moved, it is dragged.
            if (Tab* t = ActiveTab(); t && g_L.mode == kLayoutCompact && !IsEditing()) {
                s_tabPressRect = PressedTabRect(g_active, g_active);
                s_tabPressId = t->id;
                s_tabPressPt = at;
                s_tabDragging = false;
                s_pillPress = true;
                SetCapture(hWnd);
                return 0;
            }
            ShowUrlEdit(g_prefs.fieldSelectAll ? nullptr : &at);
            return 0;
        }
        if (h.kind == Hit::TabBody) {
            const int hitIndex = h.index;
            h.index = SplitTabAt(h.index, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));   // a split view's half
            s_tabPressRect = PressedTabRect(hitIndex, h.index);
            g_down = h;
            if (h.index >= 0 && h.index < (int)g_tabs.size()) {
                s_tabPressId = g_tabs[h.index]->id;
                s_tabPressPt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                s_tabDragging = false;
                // It opens at once, not a tenth of a second later when the button comes up; dragging goes on from
                // there. (Compact layout: the tab would turn into the address field under the pointer, so on release.)
                if (g_L.mode != kLayoutCompact) SelectTab(h.index);
            }
        }
        if (h.kind != Hit::None) SetCapture(hWnd);
        InvalidateChrome();
        return 0;
    }
    case WM_LBUTTONUP: {
        if (CustomizeMouse(msg, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) return 0;
        if (SidebarResizing()) { SidebarResizeEnd(); if (GetCapture() == hWnd) ReleaseCapture(); return 0; }
        if (SplitMouse(msg, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) return 0;
        const bool pill = std::exchange(s_pillPress, false);
        if (TabDragEnd(true)) {                          // a tab dropped (on another tab: split view)
            g_down = Hit();
            if (GetCapture() == hWnd) ReleaseCapture();
            InvalidateChrome();
            return 0;
        }
        if (pill) {
            if (GetCapture() == hWnd) ReleaseCapture();
            POINT at = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ShowUrlEdit(g_prefs.fieldSelectAll ? nullptr : &at);
            return 0;
        }
        Hit up = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        Hit down = g_down;
        g_down = Hit();
        if (GetCapture() == hWnd) ReleaseCapture();
        // A click on a tab (released where it was pressed, not dragged) opens it.
        if (down.kind == Hit::TabBody && up.kind == Hit::TabBody &&
            SplitTabAt(up.index, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)) == down.index && down.index != g_active)
            SelectTab(down.index);
        if (up == down) {
            switch (up.kind) {
            case Hit::Back:     GoBack(); break;
            case Hit::Forward:  GoForward(); break;
            case Hit::Reload:   ReloadActive(true); break;
            case Hit::Star:     BookmarkCurrentPage(); break;
            case Hit::Downloads: DownloadsPopupToggle(); break;
            case Hit::ExtAction: ExtensionButtonClick(up.index); break;
            case Hit::More:     ShowMoreMenu(); break;
            case Hit::Update:   RunCommand(CMD_UPDATE); break;
            case Hit::NewTab:   RunCommand(CMD_NEWTAB); break;
            case Hit::Home:     NavigateActive(g_homePage); break;
            case Hit::SidebarBtn: RunCommand(CMD_SIDEBAR); break;
            case Hit::OverviewBtn: RunCommand(CMD_OVERVIEW); break;
            case Hit::WorkspacesBtn: {                   // the switcher, under the button
                const RectF& r = g_L.inField[kItemWorkspaces] ? g_L.pill : g_L.workspacesBtn;
                POINT p = { (LONG)r.X, (LONG)r.GetBottom() + 2 };
                ClientToScreen(hWnd, &p);
                WorkspaceMenu(p);
                break;
            }
            case Hit::ProfileBtn: {                      // the profiles, under the button
                const RectF& r = g_L.inField[kItemProfile] ? g_L.pill : g_L.profileBtn;
                POINT p = { (LONG)r.GetRight(), (LONG)r.GetBottom() + 2 };
                ClientToScreen(hWnd, &p);
                ProfilesButtonMenu(p);
                break;
            }
            case Hit::TabClose: CloseTabWithMouse(hWnd, up.index); break;
            case Hit::TabAudio:
                if (up.index >= 0 && up.index < (int)g_tabs.size() && g_tabs[up.index]->capture) {
                    POINT p;
                    GetCursorPos(&p);
                    MediaCaptureMenu(up.index, p);
                } else MediaToggleMute(up.index);
                break;
            case Hit::Key:      PasswordsSiteMenu(); break;
            case Hit::Reader:   ReaderToggle(); break;
            case Hit::Translate: TranslateToggle(); break;
            case Hit::Zoom:     SiteZoomReset(); break;
            case Hit::Edge:     EdgePanelToggle(); break;
            case Hit::Look:     LookPanelToggle(); break;
            case Hit::SiteInfo: SiteInfoToggle(); break;
            case Hit::VpnBtn: VpnPanelToggle(); break;
            case Hit::BookmarkItem: BookmarksBarClick(up.index, (GetKeyState(VK_CONTROL) & 0x8000) != 0); break;
            case Hit::SideItem: SidebarItemClick(up.index); break;
            case Hit::SideButton: SidebarButtonClick(up.index); break;
            case Hit::GroupLabel:
                if (up.index >= 0 && up.index < (int)g_L.groupIds.size()) TabGroupLabelClick(g_L.groupIds[up.index]);
                break;
            default: break;
            }
        }
        InvalidateChrome();
        return 0;
    }
    case WM_CAPTURECHANGED:
        CustomizeMouse(msg, 0, 0);
        SidebarResizeEnd();
        SplitMouse(msg, 0, 0);
        TabDragEnd(false);
        g_down = Hit();
        InvalidateChrome();
        return 0;

    case WM_RBUTTONUP: {                                 // the tab menu
        TabHoverCardHide();
        Hit h = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (h.kind == Hit::ExtAction) { ExtensionButtonMenu(h.index); return 0; }
        if (h.kind == Hit::SideItem) {
            POINT sp = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ClientToScreen(hWnd, &sp);
            SidebarItemMenu(h.index, sp);
            return 0;
        }
        if (h.kind == Hit::BookmarkItem) {
            POINT bp = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ClientToScreen(hWnd, &bp);
            BookmarksBarContextMenu(h.index, bp);
            return 0;
        }
        if (h.kind == Hit::GroupLabel) {
            if (h.index >= 0 && h.index < (int)g_L.groupIds.size()) {
                POINT gp = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                ClientToScreen(hWnd, &gp);
                TabGroupMenu(g_L.groupIds[h.index], gp);
            }
            return 0;
        }
        if (h.kind != Hit::TabBody && h.kind != Hit::TabClose && h.kind != Hit::TabAudio) break;
        if (h.index < 0 || h.index >= (int)g_tabs.size()) return 0;
        POINT tp = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(hWnd, &tp);
        TabContextMenu(hWnd, h.index, tp);
        return 0;
    }
    case WM_MOUSEWHEEL:
        // Ctrl + wheel over the page or the chrome: the site's zoom (WebKit leaves Ctrl + wheel to
        // the browser: the page window passes it on to us). High-resolution wheels send smaller
        // steps: they add up to one notch (120) per zoom step.
        if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
            s_notches += GET_WHEEL_DELTA_WPARAM(wParam);
            while (s_notches >= WHEEL_DELTA) { s_notches -= WHEEL_DELTA; SiteZoomStep(1); }
            while (s_notches <= -WHEEL_DELTA) { s_notches += WHEEL_DELTA; SiteZoomStep(-1); }
            return 0;
        }
        // The wheel over the tabs switches tabs: down (towards you) to the next one, up to the
        // previous one, without wrapping around at the ends. A notch per tab.
        if (!(GET_KEYSTATE_WPARAM(wParam) & (MK_SHIFT | MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hWnd, &pt);
            const Hit h = HitTest(pt.x, pt.y);
            if (h.kind == Hit::TabBody || h.kind == Hit::TabClose || h.kind == Hit::TabAudio || h.kind == Hit::GroupLabel) {
                const DWORD now = GetTickCount();
                // More tabs than fit: the wheel scrolls their list, like in other browsers.
                if (ScrollTabListBy(-(float)GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA)) {
                    TabHoverCardHide();
                    return 0;
                }
                if (now - s_lastWheel > 400) s_tabNotches = 0;     // a new gesture starts from zero
                s_lastWheel = now;
                s_tabNotches += GET_WHEEL_DELTA_WPARAM(wParam);
                const int n = WsTabEnd();
                int target = g_active;
                while (s_tabNotches >= WHEEL_DELTA) { s_tabNotches -= WHEEL_DELTA; --target; }
                while (s_tabNotches <= -WHEEL_DELTA) { s_tabNotches += WHEEL_DELTA; ++target; }
                target = std::clamp(target, 0, n - 1);
                if (n > 0 && target != g_active) {
                    TabHoverCardHide();
                    SelectTab(target);
                }
                return 0;
            }
        }
        break;
    case WM_DROPFILES: {
        // Files dragged from Explorer (the page window passes on those that the page does not take):
        // dropped on the page, the first one opens in the open tab, like in other browsers; on the
        // tab list (or the rest of them) in new tabs. PDFs, pictures, pages and videos show in
        // the tab, anything else downloads.
        HDROP drop = (HDROP)wParam;
        POINT at = {};
        DragQueryPoint(drop, &at);
        const bool onPage = at.y >= (LONG)g_L.pageT && at.y < (LONG)g_L.pageB && at.x >= (LONG)g_L.pageL && at.x < (LONG)g_L.pageR;
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> urls;
        for (UINT i = 0; i < count && urls.size() < 20; ++i) {
            const UINT len = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring path(len + 1, L'\0');
            DragQueryFileW(drop, i, &path[0], len + 1);
            path.resize(len);
            const DWORD attr = GetFileAttributesW(path.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) continue;   // (folders: no listing)
            wchar_t url[2084] = {};
            DWORD n = ARRAYSIZE(url);
            if (SUCCEEDED(UrlCreateFromPathW(path.c_str(), url, &n, 0))) urls.push_back(url);
        }
        DragFinish(drop);
        if (urls.empty()) return 0;
        Log("drop: %u file(s) on the %s", (unsigned)urls.size(), onPage ? "page" : "tab list");
        SetForegroundWindow(hWnd);
        const Tab* cur = ActiveTab();
        const bool priv = cur && cur->privateTab;
        size_t first = 0;
        if (onPage && cur) { NavigateActive(urls[0]); first = 1; }
        for (size_t i = first; i < urls.size(); ++i) OpenInNewTab(urls[i], i != first || onPage, priv);
        return 0;
    }
    case WM_APPCOMMAND:
        // The mouse's side buttons (Windows turns them into these), and the keyboard's browser keys.
        switch (GET_APPCOMMAND_LPARAM(lParam)) {
        case APPCOMMAND_BROWSER_BACKWARD: GoBack(); return TRUE;
        case APPCOMMAND_BROWSER_FORWARD:  GoForward(); return TRUE;
        case APPCOMMAND_BROWSER_REFRESH:  ReloadActive(false); return TRUE;
        case APPCOMMAND_BROWSER_STOP:     if (Tab* t = ActiveTab()) if (t->loading && t->page && !EdgeTabReload(*t, true)) WKPageStopLoading(t->page); return TRUE;
        default: break;
        }
        break;
    case WM_MBUTTONUP: {
        TabHoverCardHide();
        Hit h = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (h.kind == Hit::TabBody || h.kind == Hit::TabClose) CloseTabWithMouse(hWnd, h.index);
        else if (h.kind == Hit::BookmarkItem && h.index >= 0) BookmarksBarMiddleClick(h.index);
        else if (h.kind == Hit::SideItem) SidebarItemMiddleClick(h.index);
        return 0;
    }
    case WM_APP_ANIM_FRAME:
        AnimOnFrame();
        EachWindow([] { if (g_hWnd) RehoverFromCursor(g_hWnd); });
        return 0;

    case WM_TIMER: {
        if (wParam == TIMER_UPDATE) {
            UpdaterTimer();
            return 0;
        }
        if (wParam == TIMER_UPDATE_PROGRESS) {
            UpdaterProgressTimer();
            return 0;
        }
        if (wParam == TIMER_LAUNCH_WATCH) {
            LaunchWatchTimer();
            return 0;
        }
        if (wParam == TIMER_GRAPHICS_WATCH) {
            GraphicsWatchTimer();
            return 0;
        }
        if (wParam == TIMER_TRANSITION) {
            TransitionTick();
            return 0;
        }
        if (wParam == TIMER_SPLIT_COVER) {
            SplitCoverTimer();
            return 0;
        }
        if (wParam == TIMER_SPLIT_REPAINT) {
            SplitRepaintTimer();
            return 0;
        }
        if (wParam == TIMER_EXIT_CLEAR) {
            KillTimer(hWnd, TIMER_EXIT_CLEAR);
            Log("exit: clearing is taking too long, closing");
            DestroyAllWindows();
            return 0;
        }
        if (wParam == TIMER_SPARE_TAB) {
            KillTimer(hWnd, TIMER_SPARE_TAB);
            if (g_tabOp || g_modalDepth > 0) ScheduleSpareTab(1000);
            else PrepareSpareTab();
            return 0;
        }
        if (wParam == TIMER_TAB_UNFREEZE) {
            KillTimer(hWnd, TIMER_TAB_UNFREEZE);
            s_unfreezeArmed = false;
            UnfreezeTabWidths();
            RefreshLayout(true);
            RehoverFromCursor(hWnd);
            return 0;
        }
        if (wParam != TIMER_UI) break;
        if (g_closing || g_tabOp) return 0;      // never poll tabs while one is being created/destroyed
        FindBarTabChanged();                     // the find panel follows the active tab
        LinkPreviewTick();                       // a link preview belongs to the tab it was opened over
        PermissionPromptUpdate();                // so does the permission bubble
        if (hWnd == g_appWnd) AppTick();
        bool dirty = false;
        ++g_tick;
        AutoHideTick();                          // panels that hide until the pointer comes to the edge
        Tab* act = ActiveTab();
        for (auto& tp : g_tabs) {
            Tab& t = *tp;
            if (g_prefs.animations && &t == act) {       // (on the frame clock: ChromeAnimStep)
                if ((t.loading && t.page) || t.fade > 0.f) AnimRequest();
                continue;
            }
            if (t.loading && t.page) {
                float target = std::max(0.08f, (float)EdgeTabProgress(t));
                target = std::min(target, 0.92f);
                if (t.progress < target) { t.progress += (target - t.progress) * 0.25f; if (&t == act) dirty = true; }
            } else if (t.fade > 0.f) {
                t.progress += (1.f - t.progress) * 0.4f;
                t.fade = std::max(0.f, t.fade - 0.07f);
                if (&t == act) dirty = true;
            }
        }
        {
            // The downloads button: the finished glow goes off. (Moving parts run on the
            // animation clock, see ChromeAnimStep; without animations they step here.)
            const bool glow = DownloadsJustFinished();
            const bool sliding = DownloadsRunning() > 0 && DownloadsProgress() < 0;
            if (glow != s_glowing) { dirty = true; s_glowing = glow; }
            if (sliding && g_tick % 3 == 0) {
                if (!g_prefs.animations) dirty = true;
                DownloadsPopupRefresh();
            }
            if (g_prefs.animations && (sliding || (g_prefs.loadIndicator == 0 && act && act->loading))) AnimRequest();
        }
        if (g_tick % 32 == 0) ExpireReadyTabs();
        if (g_tick % 32 == 0) {
            for (auto& tp : g_tabs)
                if (SyncTab(*tp)) dirty = true;
        }
        if (dirty) InvalidateChrome();
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE) WindowActivated(CurrentWindow());
        if (LOWORD(wParam) == WA_INACTIVE) { SuggestHide(); TabHoverCardHide(); }
        else {
            SyncWindowActivated();
            if (!IsEditing() && !OverviewRefocus()) FocusWebView();
            return 0;                    // (DefWindowProc would move the focus to this window again)
        }
        break;

    // This window has no use for the keyboard: whatever gives it the focus (a hidden field, a tool that
    // brings windows to the front), typing goes on in the page.
    case WM_SETFOCUS:
        if (!CustomizeActive() && !OverviewActive() && !g_closing) {
            if (IsEditing()) SetFocus(g_urlEdit);
            else FocusWebView();
        }
        return 0;

    case WM_APP_LINK_PREVIEW: {          // Alt+click on a link
        std::unique_ptr<std::wstring> url((std::wstring*)lParam);
        if (url && !g_closing) LinkPreviewOpen(*url);
        return 0;
    }
    case WM_APP_CLOSE_TAB: {             // window.close(), or an empty popup that became a download
        int index = -1;
        if (TabHere t = FindTab((unsigned long long)wParam, &index); t && index >= 0) CloseTab(index);
        else MiniWindowCloseTab((unsigned long long)wParam);
        return 0;
    }
    case WM_APP_TAB_PAINTED:
        TransitionPainted((unsigned long long)wParam);
        return 0;
    case WM_APP_TAB_PICTURE:
        TransitionPictureTaken(lParam);
        return 0;
    case WM_APP_SWIPE_PAINTED:
        SwipeNavPainted((unsigned long long)wParam);
        return 0;
    case WM_APP_REVOCATION:
        RevocationResult(lParam);
        return 0;
    case WM_APP_SANDBOX:
        SandboxWarn();
        return 0;
    case WM_APP_WEBAUTHN:
        WebAuthnDone(lParam);
        return 0;
    case WM_APP_PRINT:
        if (Tab* t = ActiveTab()) if (t->id == (unsigned long long)wParam && !g_closing) PrintActivePage();
        return 0;
    case WM_APP_ADBLOCK:
        AdBlockListsReady(lParam);
        return 0;
    case WM_APP_TRANSLATE:
        TranslateResult(lParam);
        return 0;
    case WM_APP_SPLIT_FOCUS:
        SplitFocusTab((unsigned long long)wParam);
        return 0;
    case WM_APP_CONTEXT_MENU:
        ContextMenuCommand(wParam);
        return 0;
    case WM_APP_PAGE_MENU:
        ContextMenuShow();
        return 0;
    case WM_APP_SCREEN_SHARE:
        PermissionsScreenSharePicker();
        return 0;
    case WM_APP_THEME:
        CustomThemeDownloaded(wParam, lParam);
        return 0;
    case WM_APP_EXT_INSTALL:
        ExtensionStoreMessage(wParam, lParam);
        return 0;
    case WM_APP_DNR:
        ExtensionsDnrReady(lParam);
        return 0;
    case WM_APP_GLASS:
        GlassPictureReady();
        return 0;
    case WM_APP_PREVIEWS:
        PreviewsReady();
        return 0;
    case WM_APP_PIP:
        PipMessage(wParam, lParam);
        return 0;
    case WM_APP_MEDIA:
        MediaControlsButton(wParam);
        return 0;
    case WM_APP_TRAY:
        PermissionsTrayMessage(wParam, lParam);
        return 0;
    case WM_APP_GEO:
        PermissionsGeolocationResult(lParam);
        return 0;
    case WM_APP_FAVICON:
        FaviconArrived(lParam);
        EachWindow([] { InvalidateChrome(); SidebarInvalidate(); });      // (web panels' icons on the strip)
        return 0;
    case WM_APP_LYRA_URL: {
        std::unique_ptr<std::wstring> url((std::wstring*)lParam);
        if (url && !g_closing) HandleLyraUrl((unsigned long long)wParam, *url);
        return 0;
    }
    case WM_APP_TAB_CRASHED:
        HandleTabCrashed((unsigned long long)wParam, (int)lParam);
        return 0;

    case WM_COPYDATA: {                  // a second Lyra.exe started: open its URL here (main.cpp)
        const auto* cds = (const COPYDATASTRUCT*)lParam;
        if (!cds || (cds->dwData != kOpenUrlCopyData && cds->dwData != kOpenAppCopyData)) break;
        std::wstring url;
        if (cds->lpData && cds->cbData >= sizeof(wchar_t))
            url.assign((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t));
        while (!url.empty() && url.back() == L'\0') url.pop_back();
        if (cds->dwData == kOpenAppCopyData) {               // a site kept as an app: its window
            PostMessageW(hWnd, WM_APP_OPEN_URL, 2, (LPARAM)new std::wstring(url));
            return TRUE;
        }
        if (MiniWindowTakes(url)) {      // in a small window of its own: this one stays where it is
            PostMessageW(hWnd, WM_APP_OPEN_URL, 1, (LPARAM)new std::wstring(url));
            return TRUE;
        }
        if (url.empty()) PostMessageW(hWnd, WM_APP_OPEN_URL, 3, 0);
        // (with an address the main window comes to the front as well, but without a start page)
        if (!MainWindowAway()) MainWindowForward();
        // Not inside the other process's SendMessage: the tab is created on our own turn.
        // Several links come one per line (main.cpp StartInputs), a tab for each.
        for (size_t start = 0; start <= url.size() && !g_closing;) {
            size_t end = url.find(L'\n', start);
            if (end == std::wstring::npos) end = url.size();
            if (end > start) PostMessageW(hWnd, WM_APP_OPEN_URL, 0, (LPARAM)new std::wstring(url.substr(start, end - start)));
            start = end + 1;
        }
        return TRUE;
    }
    case WM_APP_USER_CHECK:
        UserCheckDone(lParam);
        return 0;
    case WM_APP_SYNC:
        SyncStepDone(lParam);
        return 0;
    case WM_APP_UPDATE:
        UpdaterChanged();
        return 0;
    case WM_APP_WEBAPP:
        WebAppAnswered(lParam);
        return 0;
    case WM_APP_WALLPAPER:
        RefreshStartPages();
        return 0;
    case WM_APP_PROXY:
        SystemProxyChanged(lParam);
        return 0;
    case WM_APP_VPN:
        VpnEvent(wParam, lParam);
        return 0;
    case WM_APP_OPEN_URL: {
        std::unique_ptr<std::wstring> url((std::wstring*)lParam);
        if (g_closing) return 0;
        if (g_tabOp) {                   // (from a nested message loop: once that is over)
            PostMessageW(hWnd, msg, wParam, (LPARAM)url.release());
            return 0;
        }
        if (wParam == 3) {               // the shortcut once more: a new window, as other browsers do
            // (not for a second impatient click while the first window is still coming up, nor during the
            // welcome or a dialog)
            if (MainWindowAway() || !g_prefs.onboarded || g_modalDepth || GetTickCount64() - s_startedAt < 5000 || !FullWindowNew())
                MainWindowForward();
            return 0;
        }
        if (!url || url->empty()) return 0;
        if (wParam == 2) {
            if (!MiniWindowOpenApp(*url)) MainWindowForward();
            return 0;
        }
        if (wParam == 1 && MiniWindowOpen(*url)) return 0;
        // (a link from another program does not become a private one)
        const bool leaves = PrivateWindow();
        WindowScope normal(leaves ? FullWindowFor(false) : nullptr);
        if (wParam || leaves || MainWindowAway()) {
            MainWindowComeBack(false);
            MainWindowForward();
        }
        CreateTab(*url);
        return 0;
    }

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_CLOSE) {     // the user, not an update or the installer: apps may stay
            PostMessageW(hWnd, WM_CLOSE, kCloseByUser, 0);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (g_closing) return 0;         // repeated Ctrl+W / extra WM_CLOSE must not run teardown twice
        if (g_tabOp) {                   // arrived from a nested message loop inside a tab operation
            Log("WM_CLOSE during a tab operation -> re-posted");
            PostMessageW(hWnd, WM_CLOSE, wParam, 0);
            return 0;
        }
        if (g_modalDepth > 0) {          // a page dialog (alert, file chooser...) is still open
            Log("WM_CLOSE while a page dialog is open -> ignored");
            g_closeRequested = false;
            return 0;
        }
        if (wParam == kCloseLastTab && WsTabEnd() > 1) { // (another one opened meanwhile)
            g_closeRequested = false;
            return 0;
        }
        if (wParam && !s_away && OpenWindows().size() > 1) {
            FullWindowClose(wParam == kCloseLastTab);
            return 0;
        }
        if (wParam && !s_away && MiniWindowAppsOpen()) {
            MainWindowGoAway(hWnd);
            return 0;
        }
        if (const int running = UpdaterRestarting() ? 0 : DownloadsRunning()) {
            // Closing stops them: ask first.
            std::wstring msg = std::wstring(Tr(L"Downloads in progress: ", L"Идут загрузки: ")) + std::to_wstring(running) +
                               Tr(L".\n\nClose Lyra and stop them?", L".\n\nЗакрыть Lyra и прервать их?");
            int r;
            { ModalScope modal; r = MessageDialog(hWnd, msg.c_str(), kAppName, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2); }
            if (r != IDYES) {
                g_closeRequested = false;
                if (OpenWindows().empty() && !MiniWindowsOpen()) MainWindowForward();   // (Lyra must not stay without any window)
                return 0;
            }
        }
        Log("WM_CLOSE: shutting down (tabs=%d active=%d)", (int)g_tabs.size(), g_active);
        g_closing = true;
        EachWindow([] {
            KillTimer(g_hWnd, TIMER_UI);
            SuggestHide();
            DownloadsPopupClose();
            BookmarkPopupClose();
            FindBarClose();
            LinkPreviewClose();
        });
        {
            WindowScope front(FrontWindow());
            WindowPlaceSave();
            SessionSave(true);           // the tabs, for the next start
        }
        MiniWindowsCloseAll();
        EachWindow([] { CloseAllTabs(); });
        HistorySave();
        DownloadsSave();
        if (g_prefs.clearExitHistory || g_prefs.clearExitCookies || g_prefs.clearExitCache || g_prefs.clearExitDownloads) {
            // Settings > Privacy > "When Lyra closes, clear": all time. The window goes at once; it is
            // destroyed when the engine has removed its part (at most a few seconds).
            EachWindow([] { ShowWindow(g_hWnd, SW_HIDE); });
            ClearDataChoice c;
            c.range = (int)ClearDataRanges().size() - 1;   // all time
            c.history = g_prefs.clearExitHistory;
            c.cookies = g_prefs.clearExitCookies;
            c.cache = g_prefs.clearExitCache;
            c.downloads = g_prefs.clearExitDownloads;
            c.permissions = c.passwords = false;
            Log("exit: clearing%s%s%s%s", c.history ? " history" : "", c.cookies ? " cookies" : "", c.cache ? " cache" : "", c.downloads ? " downloads" : "");
            SetTimer(g_appWnd, TIMER_EXIT_CLEAR, 6000, nullptr);
            ClearBrowsingData(c, []() {
                Log("exit: cleared");
                DestroyAllWindows();
            });
            return 0;
        }
        DestroyAllWindows();
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_UI);
        KillTimer(hWnd, TIMER_TAB_UNFREEZE);
        SwipeNavCancel();
        SidebarShutdown();
        ChromeWindowGone();
        if (g_editFont) { DeleteObject(g_editFont); g_editFont = nullptr; }
        if (hWnd != g_appWnd) return 0;
        AnimShutdown();
        TouchpadShutdown();
        if (g_editBrush) { DeleteObject(g_editBrush); g_editBrush = nullptr; }
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (hWnd == g_appWnd) break;
        Log("window %d: closed", WindowId(CurrentWindow()));
        g_hWnd = nullptr;
        WindowRemove(CurrentWindow());
        break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(g_hWnd, g_fullScreenView, g_savedStyle, g_savedPlacement, g_dpi, g_clientW, g_tick,
                  g_trackingMouse, s_tabPressId, s_tabPressPt, s_tabDragging, s_pillPress, s_tabLastPt, s_tabPressRect,
                  g_trackingNc, s_unfreezeArmed, s_away,
                  s_hidden,
                  s_glowing, s_notches, s_tabNotches, s_lastWheel);
