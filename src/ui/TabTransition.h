// Lyra — переключение вкладок без пустого экрана: последний кадр вкладки и плавный переход.
#pragma once

#include "common/Platform.h"

struct Tab;

// WebKit draws a page that comes back into view only after its next rendering update, so a
// switched-to tab shows an empty area for a moment. Lyra keeps the last picture of each recently
// used tab: on a switch that picture (or, for a tab without one, the tab being left) is shown
// over the page area at once and fades out as soon as WebKit has drawn the page.

// SelectTab, before the views change: remembers the picture of `from` and covers the page area.
// `to` gets WKPageForceRepaint; when it has drawn, the cover fades away.
void TransitionBegin(Tab* from, Tab* to);
// A new tab with one of Lyra's own pages: CreateTab covers the page area with the tab being
// left (before the new view exists), TransitionWaitLoad names the new tab once it does; the
// cover goes when that page has finished loading and drawn (TransitionLoaded from didFinish).
bool TransitionCoverFrom(Tab* from, bool startPage);   // startPage: covered by the start page's picture
void TransitionNewTab(unsigned long long tabId);       // not pictured until it has loaded
void TransitionWaitLoad(Tab* to);
void TransitionLoaded(unsigned long long tabId);
void TransitionPainted(unsigned long long tabId);   // WM_APP_TAB_PAINTED
// The pointer came to the tabs: the page's picture is taken now, without holding up the click.
void TransitionPrepare();
void TransitionPictureTaken(LPARAM lParam);          // WM_APP_TAB_PICTURE
void TransitionTick();                               // TIMER_TRANSITION
// For the tab overview (ui/Overview): the whole page as a picture (a DIB section, kept here).
HBITMAP TransitionPictureNow(const Tab& t);          // the open tab, as it is now
HBITMAP TransitionPicture(unsigned long long tabId); // what is kept of a tab; null if nothing
void TransitionInput(const MSG& msg);                 // the page is being used: no waiting for the last touches
bool TransitionCovering();                           // a cover is up over the page area
void TransitionCancel();                             // resize, move, fullscreen, closing
void TransitionForget(unsigned long long tabId);     // the tab closed
