// Lyra - muting a whole site: the tab menu's "Mute site" keeps every tab of that site silent,
// now and on later visits, until it is unmuted (the same menu item, or the tab's speaker).
//
// site-mute.txt (UTF-8): one site per line, its host without "www.". Private tabs' changes last
// for the session only.
#pragma once
#include <string>

struct Tab;

bool SiteMuteIs(const Tab& t);           // the tab's site is muted
void SiteMuteToggle(int index);          // the tab menu: mute / unmute the site of g_tabs[index]
void SiteMuteApply(Tab& t);              // the tab committed a page: mute it (or undo the site's mute)
