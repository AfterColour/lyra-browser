// Lyra - the tab overview: the page shrinks to a card and all tabs of the workspace lie beside it.
#pragma once
#include "common/Platform.h"
#include <memory>

struct Tab;

// A small picture of a tab's page (premultiplied BGRA), kept for its card.
struct TabThumb {
    int w = 0, h = 0;
    std::vector<DWORD> px;
    ULONGLONG at = 0;
};
// Makes one of a whole page picture (a DIB section); on any thread. `maxW`: OverviewThumbWidth().
std::unique_ptr<TabThumb> ThumbOf(HBITMAP picture, int maxW);
int  OverviewThumbWidth();
void OverviewKeepThumb(unsigned long long tabId, std::unique_ptr<TabThumb> thumb);
void OverviewForget(unsigned long long tabId);

void OverviewToggle();
void OverviewClose();                // back to the open tab
void OverviewHide();                 // at once (the window closes, another layout)
bool OverviewActive();               // open, or on its way in or out
HWND OverviewWindow();               // while it is shown; null otherwise
void OverviewShutdown();

// The address field filters the cards while the overview is open.
bool OverviewFilter();                                  // its text changed; false: not the overview's
bool OverviewTakesField();                              // ShowUrlEdit: the field is the search field now
bool OverviewFieldKey(UINT msg, WPARAM w, LPARAM l);    // true: the key was the overview's
void OverviewFieldLeft();                               // it lost the focus
bool OverviewRefocus();                                 // Lyra is the active window again
bool OverviewCloseChosen();                             // Ctrl+W: the chosen card's tab
void OverviewTabSelected();                             // SelectTab: that tab's card grows into the page
void OverviewAreaChanged();                             // the page area moved or has another size
