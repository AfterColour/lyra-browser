// Lyra - the main window opens where and as big as it was closed (window.txt in the profile).
#pragma once

#include "common/Platform.h"

// After the window is made, before it is shown: its size and place from the last time.
// A place on a screen that is gone moves to the nearest one.
void WindowPlaceRestore(HWND wnd);
// The first ShowWindow: maximised if it was.
void WindowPlaceShow(HWND wnd, int cmdShow);
// Moved, resized, maximised or closing (does nothing before WindowPlaceShow).
void WindowPlaceSave();
void WindowPlaceSizeChanged(WPARAM sizeType);    // WM_SIZE: saves when maximised or restored
