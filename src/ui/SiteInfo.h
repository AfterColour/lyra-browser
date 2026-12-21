// Lyra — панель сайта по клику на замок: соединение и сертификат, разрешения, масштаб, реклама, данные.
#pragma once

#include "common/Platform.h"

// The lock (or the warning sign) in the address field opens a panel under it with everything
// Lyra keeps for the open page's site: the connection and its certificate (the Windows
// certificate viewer), the site's permissions (ask / allow / block), ad blocking, zoom, hidden
// elements, saved passwords, and the site's cookies and data with their size and a delete
// button. For http and https pages only.
void SiteInfoInit();                // the main window exists (test hook LYRA_TEST_SITEINFO)
void SiteInfoToggle();              // the lock, Ctrl+K "Site information"
bool SiteInfoVisible();
void SiteInfoClose();
void SiteInfoBlockedChanged();      // the ad blocker stopped something more

bool SiteInfoAvailable();           // the active tab shows an http(s) page
