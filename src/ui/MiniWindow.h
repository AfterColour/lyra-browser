// Lyra — мини-окно: ссылка из другой программы открывается в маленьком отдельном окне.
#pragma once

#include "common/Platform.h"

struct Tab;

// With Settings > Tabs > "Links from other programs in a small window" a link another program hands
// over opens in a window of its own: the page under a thin header (back, title, site, "open in a
// tab", close). The main window stays where it is. Every link gets its own window.
bool MiniWindowTakes(const std::wstring& input);         // the setting is on and it is a web address
bool MiniWindowOpen(const std::wstring& url);            // false: nothing opened (use a tab)
// A tab of the main window goes over into a window of its own, the page as it is (dragged out, the tab
// menu). `at`: the pointer on the screen, the window's header comes under it; null: near the main one.
// The header dragged back onto the tab list makes it a tab again.
bool MiniWindowDetachTab(unsigned long long tabId, const POINT* at);
bool MiniWindowDetachActive();
// A site kept as an app (browser/WebApps): a window with back, reload, the title and a menu. Asked for
// again, the window it has comes to the front.
bool MiniWindowOpenApp(const std::wstring& appId);
void MiniWindowCloseApp(const std::wstring& appId);
bool MiniWindowAppsOpen();
bool MiniWindowsOpen();                                  // any of them
int  MiniWindowHeaderHeight(HWND h);                     // px, 0 in full screen
bool MiniWindowCloseTab(unsigned long long tabId);       // window.close(), a link that became a download
void MiniWindowsCloseAll(bool keepApps = false);         // Lyra closes; keepApps: only the main window does
void MiniWindowsThemeChanged();
bool MiniWindowHandleKey(const MSG& m);                  // before dispatch: Esc, Ctrl+W, Ctrl+Enter, F5...
