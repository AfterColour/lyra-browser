// Lyra — защита от слежки: чужие куки, цифровой отпечаток, просьба не продавать данные (GPC).
#pragma once

#include "common/Platform.h"
#include <WebKit/WebKit2_C.h>
#include <WebKit/WKWebsitePolicies.h>

// Settings > Privacy > "Protect from tracking" (on by default). Content embedded from other sites
// gets no cookies (it may ask for them: PermissionsDecideStorageAccess), what a page reads back
// from canvases and audio is a little different on every site, the screen looks as large as the
// page, and sites are asked not to sell or share data (Sec-GPC).
void TrackingProtectionInit();                                   // reads the sites it is off for
void TrackingProtectionApplyTo(WKWebsiteDataStoreRef store);     // the cookies' part; null does nothing
void TrackingProtectionApply();                                  // after the setting changed: all open stores

// The fingerprint's part can be off for a site (the site panel); it counts from the next load.
bool TrackingProtectionOn(const std::wstring& url);
void TrackingProtectionSet(const std::wstring& url, bool on);
// Main frame navigations to `url`.
void TrackingProtectionAddTo(WKWebsitePoliciesRef policies, const std::wstring& url);
