// Lyra — жесты мышью: зажать правую кнопку и провести (назад, вперёд, обновить, закрыть вкладку…).
#pragma once

#include "common/Platform.h"

// Hold the right button over a page and draw: left = back, right = forward, up-down = reload,
// down = new tab, down-right = close tab, up-left = reopen the closed tab. The trail and the
// action's name show while drawing. Without a stroke the right click goes to the page as usual
// (its menu opens on release). Settings > Tabs > Mouse (g_prefs.mouseGestures).
void MouseGesturesInit();                        // the main window exists (mouse hook)
