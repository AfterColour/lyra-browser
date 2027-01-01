// Lyra - several full windows (see FullWindows.h).
#include "ui/FullWindows.h"
#include "app/Log.h"
#include "app/Profiles.h"
#include "browser/StartPage.h"
#include "browser/Extensions.h"
#include "browser/Tab.h"
#include "browser/TabGroups.h"
#include "browser/TabManager.h"
#include "browser/Workspaces.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/Dialogs.h"
#include "ui/MainWindow.h"
#include "ui/Sidebar.h"
#include "ui/WindowFrame.h"
#include "ui/WindowPlace.h"
#include "ui/Windows.h"

namespace {

constexpr size_t kMaxWindows = 20;
constexpr ULONGLONG kJustClosedMs = 3000;

std::wstring Shortened(std::wstring s, size_t n) {
    if (s.size() > n) s = s.substr(0, n - 1) + L"\x2026";
    return s;
}

// Where a new window goes: as big as the current one, not over it.
WindowPlaceData NextPlace(const POINT* under) {
    WindowPlaceData p;
    const HMONITOR mon = under ? MonitorFromPoint(*under, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(g_hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    const RECT& wa = mi.rcWork;
    const int ww = wa.right - wa.left, wh = wa.bottom - wa.top;
    WindowPlaceData cur;
    const bool known = WindowPlaceGet(cur);
    const float scale = (float)cur.dpi / 96.f;           // (another screen's scale: WindowPlacePut)
    int w = ww * 7 / 10, h = wh * 8 / 10;
    if (known && !cur.max) {
        w = cur.r.right - cur.r.left;
        h = cur.r.bottom - cur.r.top;
    }
    w = std::clamp(w, std::min(ww, (int)(720 * scale)), ww);
    h = std::clamp(h, std::min(wh, (int)(420 * scale)), wh);
    int x = known ? cur.r.left : wa.left, y = known ? cur.r.top : wa.top;
    if (under) {
        x = under->x - std::min(w / 3, (int)(200 * scale));
        y = under->y - (int)(22 * scale);
    } else {
        const int step = (int)(32 * scale);
        auto taken = [&] {                               // (exactly over another window that one is not seen)
            for (LyraWindow* o : OpenWindows()) {
                RECT r;
                if (GetWindowRect(WindowHandle(o), &r) && std::abs(r.left - x) < step / 2 && std::abs(r.top - y) < step / 2) return true;
            }
            return false;
        };
        do { x += step; y += step; } while (taken() && x + w + step <= wa.right && y + h + step <= wa.bottom);
    }
    x = std::clamp<int>(x, wa.left, std::max<int>(wa.left, wa.right - w));
    y = std::clamp<int>(y, wa.top, std::max<int>(wa.top, wa.bottom - h));
    p.r = { x, y, x + w, y + h };
    p.max = known && cur.max && !under;
    p.dpi = cur.dpi;
    return p;
}

HWND CreateFullWindow() {
    const HINSTANCE hi = GetModuleHandleW(nullptr);
    HWND wnd = CreateWindowExW(0, g_lyraWindowClass, kAppName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                               CW_USEDEFAULT, CW_USEDEFAULT, 1180, 780, nullptr, nullptr, hi, nullptr);
    if (!wnd) return nullptr;
    for (WPARAM size : { ICON_BIG, ICON_SMALL }) SendMessageW(wnd, WM_SETICON, size, SendMessageW(g_appWnd, WM_GETICON, size, 0));
    FrameApply(wnd);
    ProfileSetupWindow(wnd);
    SidebarInit();
    return wnd;
}

bool IsEmptyStart(const Tab& t) { return t.lazyPending ? t.lazyUrl == kStartAlias : IsStartPageUrl(t.url); }

// The tabs [0, end) of the current list that are `workspace`'s, as they would come back.
void Record(unsigned workspace, ClosedTab* out) {
    const Workspace* ws = FindWorkspace(workspace);
    const unsigned long long open = workspace == g_workspace && ActiveTab() ? ActiveTab()->id : ws ? ws->lastTab : 0;
    out->window = true;
    out->workspace = workspace;
    out->closedAt = GetTickCount64();
    bool worth = false;
    for (int i = 0; i < (int)g_tabs.size(); ++i) {
        const Tab& t = *g_tabs[i];
        ClosedTab c;
        if (t.workspace != workspace || t.state != TabState::Live || !ClosedTabOf(t, i, &c)) continue;
        if (IsEmptyStart(t)) c.url = kStartAlias; else worth = true;
        if (t.id == open) out->active = (int)out->tabs.size();
        if (const TabGroup* g = FindTabGroup(t.group))
            if (std::none_of(out->groups.begin(), out->groups.end(), [&](const TabGroup& x) { return x.id == g->id; })) out->groups.push_back(*g);
        out->tabs.push_back(std::move(c));
    }
    if (!worth) { out->tabs.clear(); return; }
    const ClosedTab& a = out->tabs[std::min((size_t)std::max(0, out->active), out->tabs.size() - 1)];
    out->url = a.url;
    out->title = std::wstring(Tr(L"Window: ", L"Окно: ")) + Shortened(ws && !ws->unnamed ? ws->name : a.title.empty() ? HostOf(a.url) : a.title, 40);
    if ((!ws || ws->unnamed) && out->tabs.size() > 1) out->title += L" (+" + std::to_wstring(out->tabs.size() - 1) + L")";
}

void Remember(ClosedTab c) {
    g_closedTabs.push_back(std::move(c));
    if (g_closedTabs.size() > 25) g_closedTabs.erase(g_closedTabs.begin());
}

// The tabs again, not loaded, in the current window. `into`: their workspace. Returns the open one's id.
unsigned long long Unfold(const ClosedTab& w, unsigned into) {
    std::vector<std::pair<Tab*, unsigned>> grouped;
    std::vector<Tab*> made;
    unsigned long long open = 0;
    for (size_t i = 0; i < w.tabs.size(); ++i) {
        const ClosedTab& c = w.tabs[i];
        Tab* t = CreateLazyTab(c);
        if (!t) { Remember(c); continue; }               // (the tab limit: one by one with Ctrl+Shift+T)
        t->pinned = c.pinned;
        made.push_back(t);
        if (c.group) grouped.push_back({ t, c.group });
        if ((int)i == w.active || !open) open = t->id;
    }
    for (Tab* t : made) t->workspace = into;             // (once all are there: each goes after the open workspace's tabs)
    for (auto& [t, group] : grouped) t->group = group;
    TabGroupsRestore(w.groups);
    WorkspacesNormalize();
    return open;
}

}  // namespace

LyraWindow* WorkspaceWindow(unsigned workspace) {
    for (LyraWindow* w : OpenWindows()) if (ValueIn(w, g_workspace) == workspace) return w;
    return nullptr;
}

bool PrivateWindow() {
    const Workspace* ws = FindWorkspace(g_workspace);
    return ws && ws->privateOnly;
}

bool WindowIsPrivate(LyraWindow* w) {
    const Workspace* ws = w ? FindWorkspace(ValueIn(w, g_workspace)) : nullptr;
    return ws && ws->privateOnly;
}

std::wstring FullWindowName(LyraWindow* w) {
    WindowScope scope(w);
    const Workspace& ws = ActiveWorkspace();
    if (!ws.unnamed || ws.privateOnly) return ws.name;
    const Tab* t = ActiveTab();
    return t && !t->title.empty() ? Shortened(t->title, 32) : ws.name;
}

LyraWindow* FullWindowOpen(unsigned workspace, const WindowPlaceData* place, const POINT* under, bool activate, bool privateOnly) {
    if (g_closing || g_tabOp || !g_appWnd || AllWindows().size() > kMaxWindows) return nullptr;
    const WindowPlaceData p = place ? *place : NextPlace(under);
    const HWND before = GetForegroundWindow();
    LyraWindow* host = AllWindows().front();
    // The first window, closed by the user, is only hidden: it is the next one opened.
    const bool reuse = WindowIsAway(host);
    LyraWindow* w = reuse ? host : WindowAdd();
    const unsigned own = workspace ? 0 : WorkspaceAddUnnamed(privateOnly);
    WindowScope scope(w);
    g_workspace = workspace ? workspace : own;
    if (reuse) {
        MainWindowSetAway(false);
    } else if (!CreateFullWindow()) {
        Log("window: could not be made, error %lu", GetLastError());
        WindowRemove(w);
        if (own) WorkspaceForget(own);
        return nullptr;
    }
    WindowPlacePut(g_hWnd, p);
    if (!activate && before) SetWindowPos(g_hWnd, before, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    WindowPlaceShow(g_hWnd, activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
    if (activate) { WindowActivated(w); SetForegroundWindow(g_hWnd); }
    RefreshLayout();
    ScheduleSpareTab(3000);
    Log("window %d: open%s, workspace %u (%zu open)", WindowId(w), reuse ? " again" : "", g_workspace, OpenWindows().size());
    return w;
}

void FullWindowShow(LyraWindow* w) {
    if (!w) return;
    WindowScope scope(w);
    MainWindowForward();
}

bool FullWindowNew() {
    LyraWindow* w = FullWindowOpen(0, nullptr, nullptr, true);
    if (!w) { MessageBeep(MB_ICONWARNING); return false; }
    WindowScope scope(w);
    RunCommand(CMD_NEWTAB);
    return true;
}

void FullWindowNewPrivate() {
    LyraWindow* w = FullWindowOpen(0, nullptr, nullptr, true, true);
    if (!w) { MessageBeep(MB_ICONWARNING); return; }
    WindowScope scope(w);
    RunCommand(CMD_NEWTAB);
}

LyraWindow* FullWindowFor(bool privateTab) {
    if (PrivateWindow() == privateTab && !MainWindowAway()) return CurrentWindow();
    for (LyraWindow* w : OpenWindows()) if (WindowIsPrivate(w) == privateTab) return w;
    if (privateTab) return FullWindowOpen(0, nullptr, nullptr, true, true);
    // Only private ones are open: a workspace's window comes back, with its tabs.
    const std::vector<unsigned> named = NamedWorkspaces();
    LyraWindow* w = FullWindowOpen(named.empty() ? 0 : named.front(), nullptr, nullptr, true);
    if (w && !named.empty()) {
        WindowScope scope(w);
        TabsGather(g_workspace);
    }
    return w;
}

void FullWindowFill() {
    TabsGather(g_workspace);
    const Workspace& ws = ActiveWorkspace();
    int at = -1;
    if (ws.lastTab && FindTabHere(ws.lastTab, &at) && at < WsTabEnd()) SelectTab(at);
    else if (WsTabEnd() > 0) SelectTab(0);
    else RunCommand(CMD_NEWTAB);
    RefreshLayout(false);
    InvalidateChrome();
}

void FullWindowOpenWorkspace(unsigned workspace, const WindowPlaceData* place) {
    if (!FindWorkspace(workspace)) return;
    if (LyraWindow* w = WorkspaceWindow(workspace)) { FullWindowShow(w); return; }
    LyraWindow* w = FullWindowOpen(workspace, place, nullptr, true);
    if (!w) { MessageBeep(MB_ICONWARNING); return; }
    WindowScope scope(w);
    FullWindowFill();
}

bool FullWindowShowTab(unsigned long long tabId) {
    int index = -1;
    TabHere t = FindTab(tabId, &index);
    if (!t || index < 0) return false;
    MainWindowForward();
    SelectTab(index);
    return true;
}

bool TabToNewWindow(unsigned long long tabId, const POINT* under) {
    int index = -1;
    TabHere t = FindTab(tabId, &index);
    if (!t || !TabCanLeave(index) || index >= WsTabEnd()) { MessageBeep(MB_ICONWARNING); return false; }
    if (WsTabEnd() == 1) {                               // the only one: the window goes there
        if (!under) return false;
        const WindowPlaceData p = NextPlace(under);
        if (IsZoomed(g_hWnd)) ShowWindow(g_hWnd, SW_RESTORE);
        SetWindowPos(g_hWnd, nullptr, p.r.left, p.r.top, p.r.right - p.r.left, p.r.bottom - p.r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        WindowPlaceSave();
        return true;
    }
    LyraWindow* to = FullWindowOpen(0, nullptr, under, true, t->privateTab);
    if (!to) { MessageBeep(MB_ICONWARNING); return false; }
    TabToWindow(tabId, to);
    return true;
}

void TabToWindow(unsigned long long tabId, LyraWindow* to, int insertAt) {
    int index = -1;
    TabHere t = FindTab(tabId, &index);
    if (!t || !to || to == CurrentWindow()) return;
    if (t->privateTab != WindowIsPrivate(to)) { MessageBeep(MB_ICONWARNING); return; }
    const bool last = WsTabEnd() == 1;
    const HWND from = g_hWnd;
    std::unique_ptr<Tab> tab = TabTakeOut(index, WindowHandle(to));
    if (!tab) { MessageBeep(MB_ICONWARNING); return; }
    if (last) {                                          // nothing is left in it
        g_closeRequested = true;
        ShowWindow(from, SW_HIDE);
        PostMessageW(from, WM_CLOSE, kCloseLastTab, 0);
    }
    WindowScope scope(to);
    TabPutIn(std::move(tab), insertAt);
    MainWindowForward();
    FocusWebView();
}

void FullWindowClose(bool lastTab) {
    LyraWindow* self = CurrentWindow();
    LyraWindow* other = nullptr;
    for (LyraWindow* w : OpenWindows()) if (w != self && (!other || (WindowIsPrivate(other) && !WindowIsPrivate(w)))) other = w;
    if (!other) return;
    const HWND wnd = g_hWnd;
    const unsigned workspace = g_workspace;
    const bool unnamed = ActiveWorkspace().unnamed;
    Log("window %d: closes (tabs=%d, workspace %u%s)", WindowId(self), WsTabEnd(), workspace, unnamed ? ", without a name" : "");
    ClosedTab record;
    if (!lastTab) Record(workspace, &record);
    WindowPlaceData place;
    if (WindowPlaceGet(place)) { record.place = place.r; record.maximized = place.max; record.dpi = place.dpi; }
    ShowWindow(wnd, SW_HIDE);
    MainWindowSetAway(true);                             // (not one of the open ones from here on)
    TabsHandOver(other);                                 // the workspaces open nowhere stay loaded
    if (!unnamed && !record.tabs.empty()) {
        WindowScope scope(other);
        const unsigned long long open = Unfold(record, workspace);
        if (Workspace* ws = FindWorkspace(workspace)) ws->lastTab = open;
        RefreshLayout(false);
    }
    for (auto& t : g_tabs) ExtensionsOnTabRemoved(t->id);
    CloseAllTabs();
    CloseTabsPrivateDone();
    if (!record.tabs.empty()) {
        if (!unnamed) record.tabs.clear();               // (they are in the workspace)
        Remember(std::move(record));
    }
    if (unnamed) WorkspaceForget(workspace);
    g_closeRequested = false;
    if (wnd != g_appWnd) DestroyWindow(wnd);
}

void FullWindowReopen(const ClosedTab& c) {
    WindowPlaceData p;
    p.r = c.place;
    p.max = c.maximized;
    p.dpi = c.dpi;
    const bool placed = c.place.right > c.place.left;
    if (c.tabs.empty()) { FullWindowOpenWorkspace(c.workspace, placed ? &p : nullptr); return; }
    LyraWindow* w = FullWindowOpen(0, placed ? &p : nullptr, nullptr, true);
    if (!w) { Remember(c); MessageBeep(MB_ICONWARNING); return; }
    WindowScope scope(w);
    const unsigned long long open = Unfold(c, g_workspace);
    int at = -1;
    if (FindTabHere(open, &at)) SelectTab(at);
    else RunCommand(CMD_NEWTAB);
    RefreshLayout(false);
    FocusWebView();
}

void FullWindowsTidy() {
    if (g_closing) return;
    if (g_tabOp || g_modalDepth > 0) {
        WindowTimer(200, [](HWND, UINT, UINT_PTR id, DWORD) { KillTimer(nullptr, id); FullWindowsTidy(); });
        return;
    }
    std::vector<unsigned> loose;
    for (const Workspace& ws : g_workspaces) if (ws.unnamed && !WorkspaceWindow(ws.id)) loose.push_back(ws.id);
    for (unsigned id : loose) {
        bool priv = false;
        for (Tab* t : AllTabs()) priv = priv || (t->workspace == id && t->privateTab);
        if (priv) {                                      // these could not come back: the window stays
            if (LyraWindow* w = FullWindowOpen(id, nullptr, nullptr, false)) { WindowScope scope(w); FullWindowFill(); }
            continue;
        }
        EachWindow([id] {
            ClosedTab record;
            Record(id, &record);
            WindowPlaceData p;
            if (WindowPlaceGet(p)) { record.place = p.r; record.maximized = p.max; record.dpi = p.dpi; }
            std::vector<unsigned long long> tabs;
            for (auto& t : g_tabs) if (t->workspace == id) tabs.push_back(t->id);
            for (unsigned long long t : tabs) { int at = -1; if (FindTabHere(t, &at)) CloseTab(at, false); }
            if (!record.tabs.empty()) Remember(std::move(record));
        });
        WorkspaceForget(id);
    }
}

std::vector<const ClosedTab*> FullWindowsJustClosed() {
    std::vector<const ClosedTab*> out;
    const ULONGLONG now = GetTickCount64();
    for (const ClosedTab& c : g_closedTabs) if (c.window && now - c.closedAt < kJustClosedMs) out.push_back(&c);
    return out;
}
