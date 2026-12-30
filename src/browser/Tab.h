// Lyra — описание вкладки и контекста колбэков WebKit.
#pragma once

#include "common/Platform.h"
#include "ui/Windows.h"

enum class TabState { Live, Closing, Closed };
struct TabCtx;
struct EdgeView;

struct Tab {
    unsigned long long id = 0;      // for logging / identification only; never given to WebKit
    TabState     state = TabState::Live;
    TabCtx*      ctx  = nullptr;    // callback context registered with WebKit (see TabCtx)
    WKViewRef    view = nullptr;
    WKPageRef    page = nullptr;
    HWND         hwnd = nullptr;
    LyraWindow*  home = nullptr;    // the full window whose tab list it is in; null: none (spare, preview, mini window)
    HWND         window = nullptr;  // the mini window it is in (ui/MiniWindow); null: a full window
    bool         moved = false;     // it came from another window and has not been shown in this one yet (SelectTab)
    HWND         pipHwnd = nullptr; // the view while it is in the picture-in-picture window (hwnd is null then)
    std::wstring title = L"New Tab";
    std::wstring url;               // what the address bar shows: pageUrl, or askedUrl until it loads
    std::wstring pageUrl;           // of the page on screen: for anything that trusts an address
    std::wstring askedUrl;          // where the user goes, not loaded yet; empty if the page itself leaves
    std::wstring instead;           // loaded by Lyra instead of an address the page went to (LoadInstead)
    bool  loading = false;
    DWORD navStart = 0;            // GetTickCount at didStart (timings in tabs.log)
    bool  canBack = false;
    bool  canFwd  = false;
    float progress = 0.f;   // animated 0..1
    float fade     = 0.f;   // progress bar opacity 0..1
    // Translation (browser/Translate.cpp): offered, shown translated, keep translating new pages
    bool  translatable = false, translated = false, autoTranslate = false;
    bool  translateCollecting = false, translateErrorShown = false;
    unsigned translateGen = 0;      // results of an older page or state are dropped
    int   translatePending = 0;     // batches at the service
    bool  readerable = false;       // the page looks like an article (reader view, browser/Reader.cpp)
    bool  privateTab = false;       // private (incognito): own memory-only cookies/storage, no history, not in the session
    bool  audible = false;          // the page plays sound (speaker on the tab)
    bool  muted = false;            // muted with the tab's speaker
    bool  siteMuted = false;        // muted because its site is muted (Mute site)
    int   volume = 100;             // per cent, the slider in its menu (browser/MediaControls.cpp)
    std::wstring appUrl;             // the page of an app window (browser/WebApps): links to other sites open in Lyra
    int   blockedAds = 0;           // requests the ad blocking lists stopped on this page
    bool  errorPage = false, errorPageComing = false;   // Lyra's own page shows why the address did not open
    unsigned capture = 0;           // what the page captures: kCapture* bits (MediaControls.h)
    std::wstring hoverLink;         // the link under the pointer (mouseDidMoveOverElement), for Alt+click
    bool  pointerLocked = false;    // the page holds the mouse (Pointer Lock); Esc goes to the view to release it
    bool  openedByPage = false;     // created by window.open / target=_blank
    bool  pinned = false;           // pinned: a narrow icon at the start of the tab list, kept across restarts
    unsigned group = 0;             // the tab group it is in (browser/TabGroups.cpp), 0: none
    unsigned workspace = 0;         // the workspace it belongs to (browser/Workspaces.cpp)
    // Restored from the last session and not shown yet: nothing is loaded until it is selected
    // (Session.cpp). url / title hold the saved ones meanwhile.
    bool  lazyPending = false;
    std::wstring lazyUrl;
    std::string  lazyState;         // WebKit session state (back/forward list), may be empty
    // Put to sleep (browser/TabSleep.cpp): unloaded like a restored tab (lazyPending), drawn faded.
    bool  sleeping = false;
    ULONGLONG hiddenSince = 0;      // GetTickCount64 when the tab stopped being the active one (0: active)
    // The address when its page process died, until the crash page is shown: WebKit reports an empty
    // address for a page without a process, and the crash page needs this one for "Try again".
    std::wstring crashedUrl;
    // HTTPS-only mode (browser/HttpsOnly.cpp): the http address last upgraded in this tab, its host,
    // when and how many times in a row (a site that sends https back to http is caught by the count).
    std::wstring httpsFrom, httpsHost;
    ULONGLONG httpsTick = 0;
    int httpsCount = 0;
    // A warning page shown in place of an address (browser/SiteWarnings.cpp): what it is about, the
    // address "Continue" opens, and the one-time token its buttons must carry.
    int warnKind = 0;               // 0 while no warning page is on screen
    bool warnCommitPending = false; // the warning page has not committed yet
    std::wstring warnUrl, warnToken;
    std::shared_ptr<EdgeView> edge;  // the Edge engine shows the page (browser/EdgeTabs.cpp); null: WebKit does
    std::wstring skipPolicyUrl;     // loaded by Lyra itself (a warning page): passes the checks once
};

// Callback context handed to WebKit as `clientInfo`.
// Lifetime rule: the WebKit C API gives no notification when it stops using a client
// pointer, so a context is NEVER freed while the WebKit context is alive. When a tab
// closes, the context is only detached (tab = nullptr); the owning list g_ctxs is
// cleared in wWinMain after the last WebKit object has been released. A late callback
// therefore always dereferences valid memory and finds `tab == nullptr`.
struct TabCtx {
    unsigned long long id  = 0;
    Tab*               tab = nullptr;   // nullptr once the tab is closing/closed
};

// What ResolveTab and FindTab return: the tab, with its window entered for as long as this lives (see
// ui/Windows.h), so g_tabs, g_L and the rest are those of the tab's own window. Keep it in a
// variable while working on the tab; a bare pointer is .get().
class TabHere {
public:
    TabHere(Tab* t = nullptr) : m_scope(t ? t->home : nullptr), m_tab(t) {}
    Tab* get() const { return m_tab; }
    Tab* operator->() const { return m_tab; }
    Tab& operator*() const { return *m_tab; }
    explicit operator bool() const { return m_tab != nullptr; }
    operator Tab*() const & { return m_tab; }
    operator Tab*() const && = delete;                 // (the window would be left at once)
private:
    WindowScope m_scope;
    Tab* m_tab;
};
