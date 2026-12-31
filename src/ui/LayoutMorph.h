// Lyra - a change of layout as one movement: tabs, buttons, the address field and the page travel
// from their old places to the new ones (the same motion as the demo on Lyra's site).
#pragma once

#include "common/Platform.h"

// Something that has a place in both layouts (or appears / goes with one of them).
struct MorphPart {
    enum Kind { Item, Tab, Group, Pill, Bookmarks, Stack } kind = Item;
    unsigned long long id = 0;      // the item, the tab's id, the group's id
    RectF r;
    float radius = 0;
    bool  drawn = true;             // false: its picture belongs to another part (the compact active tab: the field)
};
struct ChromeShot {                 // ui/Chrome: ChromeShotTake
    int w = 0, h = 0;
    std::unique_ptr<Bitmap> pic;    // the chrome on a transparent background, client size
    std::vector<MorphPart> parts;
    RectF content;                  // the page
};

// Before the layout changes. False: no animation possible (off, window hidden, no graphics card);
// the caller falls back to a crossfade (ui/Crossfade).
bool LayoutMorphBegin();
// After the new layout is in place: starts the movement. Nothing without a Begin.
// Settings or the layout editor opened: the graphics device is made on another thread meanwhile.
void LayoutMorphWarm();
void LayoutMorphStep(const char* what);     // (timing, LYRA_ANIM_FPS=1)
void LayoutMorphGo();

// The client area as it is seen now (from the screen while the window is the active one, otherwise
// what Windows gives: often without the page - pageThere false - and with Mica black in the frame).
bool WindowPicture(std::vector<DWORD>& px, int w, int h, const RectF& page, bool& pageThere);
bool WindowInFront();                // the active window: its picture can be copied from the screen
