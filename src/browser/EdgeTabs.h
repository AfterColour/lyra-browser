// Lyra - tabs shown by the engine of Microsoft Edge (WebView2), for sites whose video is protected.
//
// Netflix and its like play only with a licensed DRM module (Widevine, PlayReady), which Lyra's engine
// does not have. Windows' own WebView2 has them, so such a site can be shown by it, inside the tab: the
// engine's window lies over the page's own (t.hwnd) and moves with it, so the split view, windows and
// parked tabs need nothing of their own. WebKit's page under it is a page of Lyra's that carries the
// site's address for the back/forward list.
//
// It never happens by itself: the user is asked once per site, on the way to a site known to need it, or
// when a page asked for a DRM module and plays nothing. What Lyra does for pages (ad blocking, tracking
// protection, another location, the VPN) is not there, and the cookies are the engine's own; the badge in
// the address field and its panel (ui/EdgePanel) say so. Not in private tabs, nor in windows of one page.
#pragma once

#include "common/Platform.h"

struct Tab;
struct EdgeView;

struct EdgeState {
    std::wstring url, title;
};
const EdgeState* EdgeTabState(const Tab& t);            // null: WebKit shows the tab

void EdgeTabsInit();                                    // after AdBlockInit: the script that notices DRM
void EdgeTabsShutdown(bool cookies, bool cache);       // closing; what of its data goes too

// decidePolicyForNavigationAction, main frame, after the warnings: true when the site opens in the other
// engine, or a page of Lyra's asks about it, and the listener must ignore the navigation. history: it
// goes back or forward.
bool EdgeTabDecide(Tab& t, const std::wstring& url, const std::wstring& method, bool history);
void EdgeTabCommitted(Tab& t);                          // WebKit shows another page: the engine goes
void EdgeTabClose(Tab& t);                              // before the tab's window goes

bool EdgeTabCanGo(const Tab& t, bool back);
bool EdgeTabGoBack(Tab& t);                             // these: false if WebKit is to do it
bool EdgeTabGoForward(Tab& t);
bool EdgeTabReload(Tab& t, bool stop = false);
void EdgeTabMute(Tab& t, bool muted);
void EdgeTabVolume(Tab& t);
void EdgeTabZoom(Tab& t, double zoom);
void EdgeTabExitFullScreen(Tab& t);
double EdgeTabProgress(const Tab& t);                   // the loading line: the tab's page, whoever shows it

bool EdgeTabFind();                                     // the open tab, if it is one of these
bool EdgeTabPrint();
bool EdgeTabInspect();
bool EdgeTabUnable();                                   // ... says that this does not work here

void EdgeTabsMoved();                                   // the window moved: the engine's menus follow
void EdgeTabsMinimized(bool minimized);
void EdgeTabsAppearance();                              // light or dark
void EdgeTabsVpnChanged();
void EdgeTabsClearData(bool cookies, bool cache, double since);   // since: Unix seconds, 0: all

// The panel and the site panel: is the site one of those, and changing the engine of the open tab.
bool EdgeTabOffers(const Tab& t);
void EdgeTabSwitch(Tab& t, bool edge);                  // remembered for the site
void EdgeTabDeleteSiteData(Tab& t);

// The question of a page that asked for DRM (ui/PermissionPrompt).
struct EdgeAsk {
    unsigned long long seq = 0;
    std::wstring site;
};
const EdgeAsk* EdgeAskForTab(unsigned long long tabId);
void EdgeAskAnswer(unsigned long long seq, int answer); // 1 yes, 0 no (both remembered), -1 not now
