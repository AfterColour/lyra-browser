// Lyra — главное окно: оконная процедура, размещение страниц.
#pragma once

#include "common/Platform.h"

extern HWND g_hWnd;

extern HWND g_fullScreenView;
extern LONG_PTR g_savedStyle;
extern WINDOWPLACEMENT g_savedPlacement;

extern UINT g_dpi;
extern int g_clientW;

void LayoutWebViews();
void RefreshLayout(bool animate = false);
void FocusWebView();
void MainWindowForward();               // shows it too if only app windows were open
// The main window can be away while sites kept as apps (browser/WebApps) are open: Lyra started for one
// of them, or the user closed the main window and they stay. Its tabs are saved and closed then; it
// comes back with them when it is needed, and Lyra ends with the last small window.
void MainWindowStartAway();             // before it is ever shown
bool MainWindowAway();                  // (also the first window, closed while others are open: ui/FullWindows)
void MainWindowSetAway(bool away);
void MainWindowComeBack(bool withStartPage);   // withStartPage: no tab is about to be opened
void MainWindowMiniClosed();                                // restored if minimised, in front
void TabContextMenu(HWND hWnd, int index, POINT screen);
void ApplyChromeSettings();
// In every window (a setting, a bookmark, a download changed).
void InvalidateChromeAll();
void RefreshLayoutAll(bool animate = false);
LRESULT CALLBACK MainWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Tabs dragged with the mouse.
bool TabDragCancel();                    // Esc: back to its place
int TabStripDropIndex(POINT screen);     // where a page's own window would go in the tab list, -1: not over it
