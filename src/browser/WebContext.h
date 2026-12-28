// Lyra — контекст WebKit, профиль (cookies, хранилище) и применение настроек к движку.
#pragma once

#include "common/Platform.h"

extern WKContextRef g_context;
extern WKPreferencesRef g_preferences;
extern WKWebsiteDataStoreRef g_dataStore;

WKWebsiteDataStoreRef CreateWebsiteDataStore();
void ApplyWebPrefs();
// WebRTC talks to the other side directly and shows it the real address: off while the VPN is on.
void WebRtcApply();
// Settings > Performance > Frame rate, and the power source: pages draw at the display's rate or
// at about 60 fps (on battery with "Auto"). Called again when the power source changes.
void ApplyFrameRate();
// A page's own set of preferences (not the tabs' ones) follows that frame rate too.
void FollowFrameRate(WKPreferencesRef prefs);
// The wheel scrolls in a glide, not in steps. Off in fresh preferences: every set needs it.
void ScrollSmoothly(WKPreferencesRef prefs);
bool OnBatteryPower();
