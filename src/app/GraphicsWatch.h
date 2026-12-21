// Lyra - do the pages reach the screen?
//
// Lyra's own window is drawn with GDI, the pages by the graphics card in the engine's GPU process.
// With some graphics drivers (seen on Windows 10) nothing the card draws there gets to the screen:
// tabs and buttons are fine, every page is black, the settings with the switch for it included. So
// Lyra looks for itself: a while after the first page has loaded, the page's area on the screen
// must not be empty while the page has text to show. If it is, pages are drawn another
// way, one step at a time: frames copied to the window (the blit model), then without the graphics
// card. The step that helped is kept in the settings.
#pragma once

#include "common/Platform.h"

struct Tab;

// Before the engine starts: listens for GPU processes that crash.
void GraphicsWatchInit();

// A tab's page has loaded.
void GraphicsWatchPageLoaded(const Tab& t);

void GraphicsWatchTimer();
