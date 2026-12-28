// Lyra — разрешения сайтов: уведомления и местоположение (запрос, запоминание, показ).
#pragma once

#include "common/Platform.h"
#include <functional>

// A site asks to show notifications or to know the location: Lyra asks once per site (origin)
// (a bubble under the address field) and remembers the answer in %LOCALAPPDATA%\Lyra\permissions.txt. Notifications appear as
// Windows notifications (a click brings Lyra and the tab forward); the location comes from
// Windows' location service (Settings > Privacy > Location must allow desktop apps).

// A question waiting for the user (shown by PermissionPrompt for the active tab).
struct PermissionAsk {
    unsigned long long seq = 0;      // unique per question
    unsigned long long tabId = 0;
    std::string kind;                // "notifications" | "geolocation" | "camera" | "microphone" | "camera+microphone" | "cookies"
    std::string origin;              // "https://example.com"
    std::wstring site;               // "example.com"
    // Camera / microphone asks: the devices WebKit offers (UIDs and names, same order) and the
    // chosen one of each (an index; the preferred device from settings.ini, else the first).
    std::vector<std::string> cameraIds, micIds;
    std::vector<std::wstring> cameraNames, micNames;
    int camera = 0, mic = 0;
    bool wantsCamera = false, wantsMic = false;
};
const PermissionAsk* PermissionsPendingForTab(unsigned long long tabId);
// answer: 1 allow (remembered), 0 block (remembered), -1 not now (asked again next time)
void PermissionsAnswer(unsigned long long seq, int answer);
// The device menu in the bubble: picks the camera (camera true) or microphone of the ask `seq`.
void PermissionsChooseDevice(unsigned long long seq, bool camera, int index);

void PermissionsInit();                               // after g_context
void PermissionsShutdown();

// UI client callbacks (PageClients.cpp).
void PermissionsDecideNotifications(WKPageRef page, WKSecurityOriginRef origin, WKNotificationPermissionRequestRef request);
void PermissionsDecideGeolocation(WKPageRef page, WKSecurityOriginRef origin, WKGeolocationPermissionRequestRef request);
// getUserMedia: the camera, the microphone or both; remembered per site for each device kind.
void PermissionsDecideUserMedia(WKPageRef page, WKSecurityOriginRef origin, WKUserMediaPermissionRequestRef request);

// document.requestStorageAccess: embedded content of another site (`domain`) wants its cookies here.
// WebKit remembers a yes; a no counts once.
void PermissionsDecideStorageAccess(WKPageRef page, WKStringRef domain, WKPageRequestStorageAccessConfirmResultListenerRef listener);

// getDisplayMedia: the picker of screens and windows (WM_APP_SCREEN_SHARE, main window). Not
// remembered: every request asks.
void PermissionsScreenSharePicker();

void PermissionsTrayMessage(WPARAM wParam, LPARAM lParam);   // WM_APP_TRAY (main window)
// Lyra's own notification (extensions'), shown the way sites' are; one at a time: a new one
// replaces it (`closed(false)`). A click calls `click`, then `closed(true)`; timing out `closed(false)`.
void NotificationShow(const std::wstring& title, const std::wstring& body, std::function<void()> click, std::function<void(bool)> closed);
void NotificationHide();                              // takes Lyra's own notification away (no callback)
void PermissionsLocationChanged();                   // sites are given another place (browser/Location)
void PermissionsGeolocationResult(LPARAM lParam);              // WM_APP_GEO (main window)
void PermissionsReset();                              // Settings > Privacy: forget every answer
// The remembered answers by site (Settings > Site permissions): kind -> allowed.
struct SitePermissions {
    std::string  origin;             // "https://example.com"
    std::wstring site;               // "example.com"
    std::vector<std::pair<std::string, bool>> answers;   // ("camera", true), ("notifications", false)...
};
std::vector<SitePermissions> PermissionsList();
void PermissionsForgetSite(const std::string& origin);   // that site asks again
// One kind for one site (the site panel): "notifications", "geolocation", "camera", "microphone".
// -1 asks (not remembered), 0 blocked, 1 allowed. The origin of a page address: "https://site".
std::string PermissionsOriginOfUrl(const std::wstring& url);
int  PermissionsGet(const std::string& origin, const char* kind);
void PermissionsSet(const std::string& origin, const char* kind, int state);
size_t PermissionsCount();
