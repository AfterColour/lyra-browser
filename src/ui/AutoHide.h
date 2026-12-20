// Lyra - panels that hide until the pointer comes to the window's edge, and the F11 full screen.
#pragma once

#include "common/Platform.h"

enum AutoHidePart { kHideAll = 0, kHideAddress, kHideTabs, kHideBookmarks };   // g_prefs.autoHideParts

// What the layout needs (ui/Chrome, ComputeTarget): which parts hide, and how much of the ones
// above, below and beside the page is out now (0 hidden .. 1 shown).
struct AutoHideState {
    bool  on = false;
    int   parts = kHideAll;
    float top = 1, bottom = 1, side = 1;
};
AutoHideState AutoHideNow();
bool AutoHideSidebar();             // all panels hide: the sidebar takes its own auto-hide mode

void AutoHideTick();                // main window: every TIMER_UI tick (30 ms) follows the pointer
void AutoHideSettingsChanged();     // turned on / off or other parts: the panels show, then go
// The whole window over the screen (F11), as opposed to a page's element (ui/FullScreen).
bool WindowFullScreen();
WINDOWPLACEMENT WindowFullScreenPlacement();     // the window as it was before
void WindowFullScreenToggle();
// Tests (LYRA_TEST_AUTOHIDE=1): a pretend pointer, set by the message this returns (wParam 0; lParam:
// client coordinates), never the real one. wParam 1: the built-in layout lParam, 2: F11, 3: a command. 0 without the variable.
UINT AutoHideTestMessage();
void AutoHideTestPointer(WPARAM what, LPARAM lp);
