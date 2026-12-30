// Lyra - several full windows: opening, closing, bringing back, tabs from one to another.
//
// Each window has a workspace open (browser/Workspaces.h), and a workspace is open in one window only.
// A private window (Ctrl+Shift+N) is one whose tabs are all private, and private tabs are only in such
// windows. Nothing of it is kept: not its tabs, not the window.
// A window opened with Ctrl+N, or by a tab pulled out, gets a workspace of its own without a name
// (Workspace::unnamed): it lives as long as the window and is in no list. Closing a window loses
// nothing: a workspace's tabs stay in the workspace, the others come back with Ctrl+Shift+T.
#pragma once

#include "common/Platform.h"

struct ClosedTab;
struct LyraWindow;
struct WindowPlaceData;

LyraWindow* WorkspaceWindow(unsigned workspace);         // where it is open, null: nowhere
std::wstring FullWindowName(LyraWindow* w);              // for menus

// A window with the workspace open (0: a new one without a name), shown, still without tabs of its own.
// `place` null: like the current window, a little lower and to the right. `under`: its tab list comes
// under this point of the screen. Null: it could not be opened.
LyraWindow* FullWindowOpen(unsigned workspace, const WindowPlaceData* place, const POINT* under, bool activate, bool privateOnly = false);
void FullWindowShow(LyraWindow* w);                      // to the front
void FullWindowNew();                                    // Ctrl+N
void FullWindowNewPrivate();                             // Ctrl+Shift+N
bool PrivateWindow();                                    // the current one is private
bool WindowIsPrivate(LyraWindow* w);
// Where a tab that is private, or is not, belongs: the current window, else the one of the kind used last,
// else a new one, which is still without tabs then. Null: it could not be opened.
LyraWindow* FullWindowFor(bool privateTab);
void FullWindowOpenWorkspace(unsigned workspace, const WindowPlaceData* place = nullptr);   // or to the front, if it is open
void FullWindowFill();                                   // the current window's workspace: its tabs come, the last one opens (or a new tab)

bool FullWindowShowTab(unsigned long long tabId);        // whichever window it is in
// The tab goes into a window of its own / into another one, the page as it is. `under` as above; the only
// tab of a window: the window itself goes there.
bool TabToNewWindow(unsigned long long tabId, const POINT* under);
void TabToWindow(unsigned long long tabId, LyraWindow* to, int insertAt = -1);

// WM_CLOSE of the current window while others stay open. lastTab: its last tab closed or went away.
void FullWindowClose(bool lastTab);
void FullWindowReopen(const ClosedTab& window);
// Workspaces without a name that no window has open any more go among the closed windows.
void FullWindowsTidy();
// Windows closed in the last seconds: "close all windows" closes one after another, the next start
// brings back all of them (browser/Session.cpp).
std::vector<const ClosedTab*> FullWindowsJustClosed();
