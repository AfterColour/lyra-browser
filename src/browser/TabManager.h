// Lyra — список вкладок: создание, закрытие, переключение, навигация, восстановление.
#pragma once

#include "common/Platform.h"
#include "browser/TabGroups.h"
#include "browser/Tab.h"

// Closed tabs for Ctrl+Shift+T and the menu's "Recently closed" (most recent last): enough to
// bring one back as it was - its back/forward list, its place, its group, pinned or not.
struct ClosedTab {
    std::wstring url, title;
    std::string  state;          // WebKit's session state, raw (may be empty)
    int          index = -1;     // where it stood
    unsigned     group = 0;
    std::wstring groupName;      // to make the group again if it is gone
    int          groupColor = 0;
    bool         groupCollapsed = false;
    bool         pinned = false;
    // A closed window (ui/FullWindows): title is what the menu says. Its own tabs come back with it;
    // a workspace's (`workspace`) stayed in the workspace.
    bool         window = false;
    unsigned     workspace = 0;
    std::vector<ClosedTab> tabs;
    std::vector<TabGroup> groups;
    int          active = 0;     // which of `tabs` was open
    RECT         place = {};
    bool         maximized = false;
    int          dpi = 96;
    ULONGLONG    closedAt = 0;
};
struct LyraWindow;
extern std::vector<ClosedTab> g_closedTabs;

extern std::vector<std::unique_ptr<Tab>> g_tabs;
extern int g_active;

extern std::vector<std::unique_ptr<TabCtx>> g_ctxs;
extern bool g_closing;
extern bool g_tabOp;
extern bool g_closeRequested;
struct TabOpGuard {
    TabOpGuard()  { g_tabOp = true; }
    ~TabOpGuard() { g_tabOp = false; }
};

Tab* ActiveTab();
bool SyncTab(Tab& t);
// Loads `url` instead of `from`, which the tab was about to open (https for http, no tracking
// parameters). If the page went there, not the user, the address bar waits for the new page.
void LoadInstead(Tab& t, const std::wstring& from, const std::wstring& url);
// The address for the address bar. A page can go to any site and stay on screen meanwhile, or stop
// the load: its own address stays until the next page is there. Only the user's address shows at once.
std::wstring TabAddress(Tab& t);
void UpdateWindowTitle();              // the active tab's title (and the profile's name) on the window
void SelectTab(int i);
TabHere ResolveTab(const void* clientInfo, const char* what);
// In any window (the current one first). `index` is its place in the list of ITS window: only valid
// while the TabHere lives, unless that is the current one anyway.
TabHere FindTab(unsigned long long id, int* index = nullptr);
bool FindTabHere(unsigned long long id, int* index);   // only in the current window's list
std::vector<Tab*> AllTabs();                           // of every window (not the mini windows'), this one's first
TabHere FindTabOfPage(WKPageRef page);                // the mini windows' too
void NavigateActive(const std::wstring& input);
// `select` = false: the tab is added hidden, the active tab stays (session restore).
Tab* CreateTabWithConfiguration(WKPageConfigurationRef conf, bool openedByPage, bool select = true);
WKPageConfigurationRef CreatePageConfigurationForTab();   // the settings every tab gets (caller releases)
void CreateTab(const std::wstring& input);
WKWebsiteDataStoreRef PrivateDataStore();        // the private tabs' store; null without them
void CreatePrivateTab();             // Ctrl+Shift+N: a private (incognito) tab
// The page's context menu: `input` (an address or a search) in a new tab, in the background (the
// open tab stays) or in front, and private or not.
Tab* OpenInNewTab(const std::wstring& input, bool background, bool privateTab);
void ReopenClosedTab(int which = -1);   // an index into g_closedTabs; -1: the last closed
bool ClosedTabOf(const Tab& t, int index, ClosedTab* out);     // false: nothing to bring back (private, empty)
Tab* CreateLazyTab(const ClosedTab& c); // hidden, at the end of the list; loads when it is shown
// The tab menu: a copy of the tab (with its back/forward list) right after it, opened; closing
// the others (pinned tabs stay) or the ones after it.
void DuplicateTab(int index);
void CloseOtherTabs(int index);
void CloseTabsToRight(int index);
// Moves the tab at `from` so that it ends up at index `to` (the others keep their order).
void MoveTab(int from, int to);
// Pinned tabs stay at the start of the list, narrow (only the site icon), and come back after a
// restart. Pinning moves the tab after the pinned ones, unpinning right after them.
void SetTabPinned(int index, bool pinned);
int PinnedTabCount();
// A tab dragged in the tab list and dropped before the tab at `insertAt` (g_tabs.size(): at the
// end): it moves there; among the pinned tabs it becomes pinned, past them it is unpinned.
void DropTabAt(unsigned long long id, int insertAt);
void CloseTab(int i, bool remember = true);     // remember: for Ctrl+Shift+T
void CloseTabsPrivateDone();             // after CloseAllTabs: the private tabs' data goes with the last of them
void CloseAllTabs();
void HandleTabCrashed(unsigned long long id, int reason);
// Unloads a background tab (browser/TabSleep.cpp): its page and web process go away, a new empty
// page takes their place and loads `state` / its address when the tab is shown again, like a
// restored tab. False if it cannot be done now.
bool UnloadTab(Tab& t, const std::string& state);

// Tabs used recently stay rendered off-screen (Settings > Tabs > "Ready tabs"), so switching
// back to them is instant: only the active view is in place, the "ready" ones are parked
// outside the window (WebKit still sees them as visible), the rest are hidden.
// LayoutWebViews calls this after placing the active view; w x h is the page area.
void ParkBackgroundViews(int w, int h);
// A parked tab is kept ready for 20 s, then hidden like the rest (main timer, once a second).
void ExpireReadyTabs();

// A start page loaded in the background for the next new tab (Settings > Tabs), so Ctrl+T
// shows it at once. PrepareSpareTab() is run by TIMER_SPARE_TAB; DiscardSpareTab() drops it.
void PrepareSpareTab();
void TabsApplyAppearance();          // page light/dark appearance = the browser theme
void DiscardSpareTab();
void ScheduleSpareTab(UINT delayMs = 1500);

// Link preview (ui/LinkPreview.cpp): a page in its own window, not in the tab list; callbacks
// reach no tab until it is adopted (then it is a normal tab, in front, after the open one).
std::unique_ptr<Tab> CreatePreviewTab(HWND parent, const RECT& r, bool privateTab);
Tab* AdoptPreviewTab(std::unique_ptr<Tab> tab);
void DestroyPreviewTab(std::unique_ptr<Tab> tab);
// ...except in a mini window (ui/MiniWindow.cpp): its callbacks do reach it, and FindTab without an
// index finds it. It stays out of g_tabs until it is adopted.
void TabFloat(Tab& t, HWND window);
const std::vector<Tab*>& FloatingTabs();
// Between full windows (ui/FullWindows.cpp): the live page goes over as it is.
bool TabCanLeave(int index);             // not in picture-in-picture, not a video in full screen
std::unique_ptr<Tab> TabTakeOut(int index, HWND window);      // `window`: where it goes; another tab opens here, if there is one
// Into the current window's open workspace, before the tab at `insertAt` (-1: at the end), and opened.
void TabPutIn(std::unique_ptr<Tab> tab, int insertAt);
void TabsHandOver(LyraWindow* to);       // the current window's tabs of workspaces that are not open go there
void TabsGather(unsigned workspace);     // the workspace's tabs that other windows hold come to this one, not opened
bool IsPreviewContext(const void* clientInfo, unsigned long long id);   // a callback of preview tab `id`
