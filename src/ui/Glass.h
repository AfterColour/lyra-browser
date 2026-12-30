// Lyra - the start page's wallpaper behind the panels (Settings > Appearance > Panel background).
//
// Mica needs Windows 11 22H2 and shows the desktop. This look is Lyra's own and works everywhere: the
// tab strip, toolbar, vertical tab list and sidebar strip are painted over a blurred copy of the
// start page's wallpaper, mixed with the theme's frame colour. The picture covers the whole window
// and the start page places its own the same way (its "ins"), so on a start page both are one picture.
#pragma once

#include "common/Platform.h"

struct Tab;

bool GlassActive();                       // chosen, and Windows is not in a high contrast mode
// The wallpaper, the theme or a setting may have changed: loads what is needed (a picture is read
// in the background) and repaints.
void GlassRefresh();
void GlassPictureReady();                 // WM_APP_GLASS (main window)
// Fills `r` (main window client coordinates) with the backdrop, or `plain` when there is none.
void GlassFill(UiGraphics& g, const RectF& r, const Color& plain);
// The backdrop of the whole window (LayoutMorph); null when there is none.
std::unique_ptr<Bitmap> GlassPicture();

// Where the page lies in the window, for the start page: "left,top,right,bottom" in the page's CSS
// pixels - what the window has beside it; "0,0,0,0" when the look is off. (Not the page's size: this
// stays the same while the window is resized, so nothing has to be told then.)
std::wstring GlassInsets(const Tab* t);
void GlassInsetsSync(Tab* only = nullptr);     // tells the open start pages when it changed (layout, zoom; `only`: just loaded)
