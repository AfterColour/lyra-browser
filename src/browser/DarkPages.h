// Lyra — тёмная тема для любого сайта: светлые страницы без своей тёмной темы затемняются.
#pragma once

#include "common/Platform.h"

struct Tab;

// A light page is turned dark with a filter on its root (inverted, hues kept); photos, video,
// canvas and video players are turned back so they look as they are. A page that is dark already
// (its own dark theme, which Lyra's dark appearance asks for) is left alone.
// Settings > Appearance: off / with Lyra's dark theme / always (g_prefs.darkPages); each site can
// differ from that (dark-sites.tsv in the profile; private tabs' choices are kept in memory only).
void DarkPagesInit();                    // after AdBlockInit (the user content controller)
bool DarkPagesCan(const Tab& t);         // an http(s) page
bool DarkPagesOn(const Tab& t);          // dark pages wanted on the tab's site
void DarkPagesToggle(Tab& t);            // the site's switch (site panel, More menu, Ctrl+K)
void DarkPagesRefresh();                 // the setting or Lyra's theme changed: open pages follow
void DarkPagesCommitted(Tab& t);         // a page committed (private tabs' choices)
