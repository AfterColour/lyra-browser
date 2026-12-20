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
void MainWindowForward();                                // restored if minimised, in front
void TabContextMenu(HWND hWnd, int index, POINT screen);
void ApplyChromeSettings();
LRESULT CALLBACK MainWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Tabs dragged with the mouse.
bool TabDragCancel();                    // Esc: back to its place
int TabStripDropIndex(POINT screen);     // where a page's own window would go in the tab list, -1: not over it
