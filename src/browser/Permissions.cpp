// Lyra — разрешения сайтов: уведомления и местоположение (запрос, запоминание, показ).
#include "browser/Permissions.h"
#include "ui/Windows.h"
#include <functional>
#include "app/Log.h"
#include "browser/GeoLocation.h"
#include "browser/Location.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/WebContext.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/PermissionPrompt.h"

#include <WebKit/WKContext.h>
#include <WebKit/WKGeolocationManager.h>
#include <WebKit/WKGeolocationPermissionRequest.h>
#include <WebKit/WKGeolocationPosition.h>
#include <WebKit/WKUserMediaPermissionRequest.h>
#include <WebKit/WKMutableArray.h>
#include <WebKit/WKMutableDictionary.h>
#include <WebKit/WKNotification.h>
#include <WebKit/WKNotificationManager.h>
#include <WebKit/WKNotificationPermissionRequest.h>
#include <WebKit/WKNotificationProvider.h>
#include <WebKit/WKNumber.h>

#include <atomic>
#include <fstream>
#include <thread>

namespace {

// ---------------------------------------------------------------------------------------------
//  Remembered answers: "<kind> <origin> allow|deny" per line.
// ---------------------------------------------------------------------------------------------
std::map<std::string, bool> s_answers;          // "notifications https://site" -> allowed

std::wstring File() { return g_settingsDir + L"\\permissions.txt"; }

void Load() {
    s_answers.clear();
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t a = line.find(' '), b = line.rfind(' ');
        if (a == std::string::npos || b == a) continue;
        s_answers[line.substr(0, b)] = line.substr(b + 1) == "allow";
    }
}

void Save() {
    std::string text;
    for (auto& [key, allowed] : s_answers) text += key + (allowed ? " allow\n" : " deny\n");
    std::ofstream f(File(), std::ios::binary | std::ios::trunc);
    f << text;
}

std::string OriginKey(WKSecurityOriginRef origin) {
    std::string s;
    if (origin) if (WKStringRef o = WKSecurityOriginCopyToString(origin)) { s = WKStrUtf8(o); WKRelease(o); }
    return s;
}

// -1 not asked yet, 0 denied, 1 allowed. "camera+microphone": both remembered on their own -
// allowed when both are, denied when either is.
int Lookup(const char* kind, const std::string& origin) {
    if (std::string(kind) == "camera+microphone") {
        const int c = Lookup("camera", origin), m = Lookup("microphone", origin);
        if (c == 0 || m == 0) return 0;
        return c == 1 && m == 1 ? 1 : -1;
    }
    auto it = s_answers.find(std::string(kind) + " " + origin);
    return it == s_answers.end() ? -1 : it->second ? 1 : 0;
}

void Remember(const std::string& kind, const std::string& origin, bool allowed) {
    if (kind == "camera+microphone") { Remember("camera", origin, allowed); Remember("microphone", origin, allowed); return; }
    s_answers[kind + " " + origin] = allowed;
}

// The strings of a WebKit array (device UIDs or names); takes the array's reference.
std::vector<std::string> Strings(WKArrayRef list) {
    std::vector<std::string> out;
    if (!list) return out;
    for (size_t i = 0; i < WKArrayGetSize(list); ++i) {
        WKTypeRef v = WKArrayGetItemAtIndex(list, i);
        out.push_back(v && WKGetTypeID(v) == WKStringGetTypeID() ? WKStrUtf8((WKStringRef)v) : std::string());
    }
    WKRelease(list);
    return out;
}

// The devices of a camera / microphone ask. WebKit's lists start with the system's default
// device; the one chosen last in the bubble (settings.ini) is picked when it is still there.
void FillDevices(PermissionAsk& ask, WKUserMediaPermissionRequestRef r) {
    ask.wantsCamera = WKUserMediaPermissionRequestRequiresCameraCapture(r);
    ask.wantsMic = WKUserMediaPermissionRequestRequiresMicrophoneCapture(r);
    auto fill = [](std::vector<std::string> ids, std::vector<std::string> names, const std::wstring& preferred,
                   std::vector<std::string>& outIds, std::vector<std::wstring>& outNames, int& chosen) {
        outIds = std::move(ids);
        outNames.clear();
        for (size_t i = 0; i < outIds.size(); ++i) {
            std::wstring n = i < names.size() ? ToWide(names[i]) : std::wstring();
            outNames.push_back(n.empty() ? ToWide(outIds[i]) : n);
        }
        chosen = 0;
        const std::string want = ToUtf8(preferred);
        for (size_t i = 0; i < outIds.size(); ++i) if (!want.empty() && outIds[i] == want) chosen = (int)i;
    };
    if (ask.wantsCamera)
        fill(Strings(WKUserMediaPermissionRequestVideoDeviceUIDs(r)), Strings(WKUserMediaPermissionRequestVideoDeviceLabels(r)),
             g_preferredCamera, ask.cameraIds, ask.cameraNames, ask.camera);
    if (ask.wantsMic)
        fill(Strings(WKUserMediaPermissionRequestAudioDeviceUIDs(r)), Strings(WKUserMediaPermissionRequestAudioDeviceLabels(r)),
             g_preferredMic, ask.micIds, ask.micNames, ask.mic);
}

// ---------------------------------------------------------------------------------------------
//  Questions waiting for an answer (one bubble per tab, see PermissionPrompt.cpp).
// ---------------------------------------------------------------------------------------------
struct Pending { PermissionAsk ask; WKTypeRef request = nullptr; };
std::vector<Pending> s_pending;
unsigned long long s_nextSeq = 1;

void Resolve(const Pending& p, bool allowed) {
    if (p.ask.kind == "cookies") {
        Log("permission cookies %s: %s", p.ask.origin.c_str(), allowed ? "allowed" : "denied");
        WKPageRequestStorageAccessConfirmResultListenerCall((WKPageRequestStorageAccessConfirmResultListenerRef)p.request, allowed);
        WKRelease(p.request);
        return;
    }
    if (p.ask.kind == "geolocation") {
        if (allowed) WKGeolocationPermissionRequestAllow((WKGeolocationPermissionRequestRef)p.request);
        else WKGeolocationPermissionRequestDeny((WKGeolocationPermissionRequestRef)p.request);
    } else if (p.ask.kind == "camera" || p.ask.kind == "microphone" || p.ask.kind == "camera+microphone") {
        auto r = (WKUserMediaPermissionRequestRef)p.request;
        const PermissionAsk& k = p.ask;
        const bool hasMic = k.wantsMic && k.mic >= 0 && k.mic < (int)k.micIds.size();
        const bool hasCam = k.wantsCamera && k.camera >= 0 && k.camera < (int)k.cameraIds.size();
        const std::string micId = hasMic ? k.micIds[k.mic] : std::string(), camId = hasCam ? k.cameraIds[k.camera] : std::string();
        WKStringRef a = hasMic ? WKStringCreateWithUTF8CString(micId.c_str()) : nullptr;
        WKStringRef v = hasCam ? WKStringCreateWithUTF8CString(camId.c_str()) : nullptr;
        if (allowed && (a || v)) WKUserMediaPermissionRequestAllow(r, a, v);
        else WKUserMediaPermissionRequestDeny(r, allowed ? kWKNoCaptureDevices : kWKPermissionDenied);
        Log("permission %s %s: %s (audio %s, video %s)", k.kind.c_str(), k.origin.c_str(), allowed ? "allowed" : "denied",
            hasMic ? micId.c_str() : "-", hasCam ? camId.c_str() : "-");
        if (a) WKRelease(a);
        if (v) WKRelease(v);
    } else {
        if (allowed) WKNotificationPermissionRequestAllow((WKNotificationPermissionRequestRef)p.request);
        else WKNotificationPermissionRequestDeny((WKNotificationPermissionRequestRef)p.request);
    }
    WKRelease(p.request);
}

std::wstring SiteName(const std::string& origin) {
    std::string s = origin;
    const size_t scheme = s.find("://");
    if (scheme != std::string::npos) s = s.substr(scheme + 3);
    if (s.rfind("www.", 0) == 0) s = s.substr(4);
    return ToWide(s);
}

// In front of the user: the open tab, or a page whose own window is the active one.
bool InFront(const Tab* t) { return t && (t == ActiveTab() || (t->window && GetForegroundWindow() == t->window)); }

// Answers at once when the site was answered before, otherwise queues the question.
void Decide(const char* kind, WKPageRef page, WKSecurityOriginRef originRef, WKTypeRef request) {
    Pending p;
    p.ask.kind = kind;
    p.ask.origin = OriginKey(originRef);
    p.request = WKRetain(request);
    if (p.ask.kind == "camera" || p.ask.kind == "microphone" || p.ask.kind == "camera+microphone")
        FillDevices(p.ask, (WKUserMediaPermissionRequestRef)request);
    TabHere t = FindTabOfPage(page);
    const int known = p.ask.origin.empty() || p.ask.origin == "null" || !t ? 0 : Lookup(kind, p.ask.origin);
    if (known >= 0) { Resolve(p, known == 1); return; }
    p.ask.tabId = t->id;
    p.ask.site = SiteName(p.ask.origin);
    p.ask.seq = s_nextSeq++;
    s_pending.push_back(std::move(p));
    PermissionPromptUpdate();
}

// Questions of closed tabs are declined.
void Prune() {
    for (size_t i = 0; i < s_pending.size();) {
        bool live = false;
        if (TabHere t = FindTab(s_pending[i].ask.tabId)) live = t->state == TabState::Live;
        if (live) { ++i; continue; }
        Resolve(s_pending[i], false);
        s_pending.erase(s_pending.begin() + i);
    }
}

// ---------------------------------------------------------------------------------------------
//  Notifications: a tray icon shows each one as a Windows notification (balloon -> toast).
// ---------------------------------------------------------------------------------------------
constexpr UINT kTrayId = 1;
bool s_trayAdded = false;
struct Shown {
    uint64_t id = 0; WKNotificationManagerRef manager = nullptr; WKPageRef page = nullptr;   // a site's
    std::function<void()> click; std::function<void(bool)> closed;                        // Lyra's own (extensions)
};
Shown s_last;                                    // the notification on screen now (one at a time)
std::vector<WKNotificationManagerRef> s_managers;

NOTIFYICONDATAW TrayData() {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_appWnd;
    nid.uID = kTrayId;
    return nid;
}

void TrayRemove() {
    if (!s_trayAdded) return;
    NOTIFYICONDATAW nid = TrayData();
    Shell_NotifyIconW(NIM_DELETE, &nid);
    s_trayAdded = false;
}

// The one notification on screen goes: an extension's is told it closed.
void ReplaceShown() {
    if (s_last.closed) { auto closed = std::move(s_last.closed); s_last = {}; closed(false); }
    s_last = {};
}

bool ShowBalloon(const std::wstring& title, const std::wstring& body) {
    NOTIFYICONDATAW nid = TrayData();
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_INFO;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = (HICON)SendMessageW(g_appWnd, WM_GETICON, ICON_SMALL2, 0);
    if (!nid.hIcon) nid.hIcon = (HICON)GetClassLongPtrW(g_appWnd, GCLP_HICONSM);
    if (!nid.hIcon) nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(nid.szTip, kAppName, _TRUNCATE);
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, body.empty() ? L" " : body.c_str(), _TRUNCATE);
    // The large picture in the notification needs Lyra's big icon: with the small one Windows refused
    // the whole notification (ERROR_TIMEOUT) and nothing was shown.
    HICON big = (HICON)SendMessageW(g_appWnd, WM_GETICON, ICON_BIG, 0);
    if (!big) big = (HICON)GetClassLongPtrW(g_appWnd, GCLP_HICON);
    nid.dwInfoFlags = big ? (NIIF_USER | NIIF_LARGE_ICON) : NIIF_INFO;
    nid.hBalloonIcon = big;
    BOOL ok = Shell_NotifyIconW(s_trayAdded ? NIM_MODIFY : NIM_ADD, &nid);
    if (!ok) {                                     // then a plain one
        nid.dwInfoFlags = NIIF_INFO;
        nid.hBalloonIcon = nullptr;
        ok = Shell_NotifyIconW(s_trayAdded ? NIM_MODIFY : NIM_ADD, &nid);
    }
    if (!s_trayAdded && ok) s_trayAdded = true;
    if (!ok) Log("notification: Shell_NotifyIcon failed (error %lu)", GetLastError());
    return ok != FALSE;
}

void OnShow(WKPageRef page, WKNotificationRef n, const void* ci) {
    auto manager = (WKNotificationManagerRef)ci;
    std::wstring title, body;
    if (WKStringRef s = WKNotificationCopyTitle(n)) { title = WKStr(s); WKRelease(s); }
    if (WKStringRef s = WKNotificationCopyBody(n))  { body = WKStr(s);  WKRelease(s); }
    std::wstring site = ToWide(OriginKey(WKNotificationGetSecurityOrigin(n)));
    if (body.empty()) body = site;
    else if (!site.empty()) body += L"\n" + site;
    ReplaceShown();
    if (!ShowBalloon(title, body)) return;

    s_last = { WKNotificationGetID(n), manager, page };
    WKNotificationManagerProviderDidShowNotification(manager, s_last.id);
}

void OnCancel(WKNotificationRef n, const void*) {
    if (WKNotificationGetID(n) == s_last.id) { TrayRemove(); s_last = {}; }
}

void OnDestroyed(WKNotificationRef n, const void*) {
    if (WKNotificationGetID(n) == s_last.id) s_last.page = nullptr;
}

void OnAddManager(WKNotificationManagerRef m, const void*) { s_managers.push_back(m); }
void OnRemoveManager(WKNotificationManagerRef m, const void*) {
    s_managers.erase(std::remove(s_managers.begin(), s_managers.end(), m), s_managers.end());
}

WKDictionaryRef OnPermissions(const void*) {
    WKMutableDictionaryRef d = WKMutableDictionaryCreate();
    for (auto& [key, allowed] : s_answers) {
        if (key.rfind("notifications ", 0) != 0) continue;
        WKStringRef origin = WKStringCreateWithUTF8CString(key.c_str() + 14);
        WKBooleanRef value = WKBooleanCreate(allowed);
        WKDictionarySetItem(d, origin, value);
        WKRelease(value);
        WKRelease(origin);
    }
    return (WKDictionaryRef)d;
}

void SetNotificationProvider(WKNotificationManagerRef manager) {
    if (!manager) return;
    WKNotificationProviderV0 p = {};
    p.base.version = 0;
    p.base.clientInfo = manager;
    p.show = OnShow;
    p.cancel = OnCancel;
    p.didDestroyNotification = OnDestroyed;
    p.addNotificationManager = OnAddManager;
    p.removeNotificationManager = OnRemoveManager;
    p.notificationPermissions = OnPermissions;
    WKNotificationManagerSetProvider(manager, &p.base);
}

void BringTabForward(WKPageRef page) {
    TabHere tab = FindTabOfPage(page);                   // (its window)
    if (IsIconic(g_hWnd)) ShowWindow(g_hWnd, SW_RESTORE);
    SetForegroundWindow(g_hWnd);
    if (!page) return;
    if (tab && tab->window) { SetForegroundWindow(tab->window); return; }
    for (int i = 0; i < (int)g_tabs.size(); ++i)
        if (g_tabs[i]->page == page) { if (i != g_active) SelectTab(i); break; }
}

// ---------------------------------------------------------------------------------------------
//  Geolocation: a worker asks Windows while a page watches the position (every 15 s).
// ---------------------------------------------------------------------------------------------
WKGeolocationManagerRef s_geoManager = nullptr;
std::atomic<unsigned> s_geoGeneration{ 0 };
std::atomic<bool> s_geoHigh{ false };
bool s_geoUpdating = false;

struct GeoMessage { unsigned generation; GeoFix fix; };

void GeoWorker(unsigned generation) {
    while (s_geoGeneration.load() == generation) {
        GeoFix fix;
        if (!LocationOverride(fix)) fix = GeoLocateNow(s_geoHigh.load());
        if (s_geoGeneration.load() != generation) break;
        if (!PostMessageW(g_appWnd, WM_APP_GEO, 0, (LPARAM)new GeoMessage{ generation, fix })) break;
        for (int i = 0; i < 150 && s_geoGeneration.load() == generation; ++i) Sleep(100);
    }
}

void OnGeoStart(WKGeolocationManagerRef, const void*) {
    s_geoUpdating = true;
    const unsigned generation = ++s_geoGeneration;
    std::thread(GeoWorker, generation).detach();
}

void OnGeoStop(WKGeolocationManagerRef, const void*) {
    s_geoUpdating = false;
    ++s_geoGeneration;
}

void OnGeoHighAccuracy(WKGeolocationManagerRef, bool enabled, const void*) { s_geoHigh = enabled; }

} // namespace

void PermissionsInit() {
    Load();
    SetNotificationProvider(WKContextGetNotificationManager(g_context));
    SetNotificationProvider(WKNotificationManagerGetSharedServiceWorkerNotificationManager());

    s_geoManager = WKContextGetGeolocationManager(g_context);
    if (s_geoManager) {
        WKGeolocationProviderV1 g = {};
        g.base.version = 1;
        g.startUpdating = OnGeoStart;
        g.stopUpdating = OnGeoStop;
        g.setEnableHighAccuracy = OnGeoHighAccuracy;
        WKGeolocationManagerSetProvider(s_geoManager, &g.base);
    }
}

void PermissionsShutdown() {
    PermissionPromptClose();
    for (auto& p : s_pending) Resolve(p, false);
    s_pending.clear();
    ++s_geoGeneration;
    TrayRemove();
}

void PermissionsDecideNotifications(WKPageRef page, WKSecurityOriginRef origin, WKNotificationPermissionRequestRef request) {
    Decide("notifications", page, origin, request);
}

void PermissionsDecideGeolocation(WKPageRef page, WKSecurityOriginRef origin, WKGeolocationPermissionRequestRef request) {
    Decide("geolocation", page, origin, request);
}

void PermissionsDecideStorageAccess(WKPageRef page, WKStringRef domain, WKPageRequestStorageAccessConfirmResultListenerRef listener) {
    Pending p;
    p.ask.kind = "cookies";
    p.ask.origin = WKStrUtf8(domain);
    p.request = WKRetain(listener);
    TabHere t = FindTabOfPage(page);
    if (!t || p.ask.origin.empty()) { Resolve(p, false); return; }
    p.ask.tabId = t->id;
    p.ask.site = ToWide(p.ask.origin);
    p.ask.seq = s_nextSeq++;
    s_pending.push_back(std::move(p));
    PermissionPromptUpdate();
}

namespace {

// The screen sharing request waiting for the picker (one at a time).
struct ScreenShareAsk { WKUserMediaPermissionRequestRef request = nullptr; unsigned long long tabId = 0; std::wstring site; };
ScreenShareAsk s_screenShare;

// WebKit's IDs for what can be shared: "screen:<HMONITOR>" / "window:<HWND>" in hex.
bool ParseShareTarget(const std::string& uid, bool& isWindow, uintptr_t& handle) {
    const size_t colon = uid.find(':');
    if (colon == std::string::npos) return false;
    const std::string kind = uid.substr(0, colon);
    if (kind != "screen" && kind != "window") return false;
    isWindow = kind == "window";
    handle = (uintptr_t)strtoull(uid.c_str() + colon + 1, nullptr, 16);
    return handle != 0;
}

std::wstring Shorten(std::wstring s, size_t max) {
    if (s.size() > max) s = s.substr(0, max - 1) + L"\u2026";
    return s;
}

} // namespace

void PermissionsDecideUserMedia(WKPageRef page, WKSecurityOriginRef origin, WKUserMediaPermissionRequestRef request) {
    // Sharing the screen: a picker of screens and windows, shown outside this WebKit callback.
    if (WKUserMediaPermissionRequestRequiresDisplayCapture(request)) {
        TabHere t = FindTabOfPage(page);
        const std::string originKey = OriginKey(origin);
        if (!InFront(t) || s_screenShare.request || originKey.empty() || originKey == "null") {
            Log("permission: screen sharing %s denied (%s)", originKey.c_str(), s_screenShare.request ? "a picker is open" : "not the active tab");
            WKUserMediaPermissionRequestDeny(request, kWKPermissionDenied);
            return;
        }
        s_screenShare.request = (WKUserMediaPermissionRequestRef)WKRetain(request);
        s_screenShare.tabId = t->id;
        s_screenShare.site = SiteName(originKey);
        PostMessageW(g_hWnd, WM_APP_SCREEN_SHARE, 0, 0);
        return;
    }
    const bool cam = WKUserMediaPermissionRequestRequiresCameraCapture(request);
    const bool mic = WKUserMediaPermissionRequestRequiresMicrophoneCapture(request);
    Decide(cam && mic ? "camera+microphone" : cam ? "camera" : "microphone", page, origin, request);
}

void PermissionsScreenSharePicker() {
    ScreenShareAsk ask = std::move(s_screenShare);
    s_screenShare = {};
    if (!ask.request) return;
    auto r = ask.request;
    TabHere t = FindTab(ask.tabId);
    HWND view = t ? t->hwnd : nullptr;
    WKArrayRef uids = WKUserMediaPermissionRequestVideoDeviceUIDs(r);
    std::vector<std::string> ids;
    for (size_t i = 0, n = uids ? WKArrayGetSize(uids) : 0; i < n; ++i) {
        WKTypeRef v = WKArrayGetItemAtIndex(uids, i);
        if (v && WKGetTypeID(v) == WKStringGetTypeID()) ids.push_back(WKStrUtf8((WKStringRef)v));
    }
    if (uids) WKRelease(uids);
    // The system audio comes as an audio device when the page asked for audio (WebKit offers one).
    std::string audioUid;
    if (WKArrayRef audio = WKUserMediaPermissionRequestAudioDeviceUIDs(r)) {
        if (WKArrayGetSize(audio)) {
            WKTypeRef v = WKArrayGetItemAtIndex(audio, 0);
            if (v && WKGetTypeID(v) == WKStringGetTypeID()) audioUid = WKStrUtf8((WKStringRef)v);
        }
        WKRelease(audio);
    }
    if (!t || !view || !IsWindow(view) || !InFront(t) || ids.empty() || MenuActive()) {
        Log("permission: screen sharing %ls not offered (%zu sources)", ask.site.c_str(), ids.size());
        WKUserMediaPermissionRequestDeny(r, ids.empty() ? kWKNoCaptureDevices : kWKPermissionDenied);
        WKRelease(r);
        return;
    }

    // Screens first, then windows, in WebKit's order. Command ids are 1 + the index in `ids`.
    // The system audio item only flips its check mark, so the menu opens again after it.
    constexpr size_t kMaxWindows = 30;
    constexpr UINT kCancel = 0xFFFF, kSystemAudio = 0xFFFE;
    bool shareAudio = !audioUid.empty();
    int cmd = 0;
    for (;;) {
        HMENU m = CreatePopupMenu();
        const std::wstring header = Tr(L"Share with ", L"\u041F\u043E\u043A\u0430\u0437\u0430\u0442\u044C \u0441\u0430\u0439\u0442\u0443 ") + ask.site;
        AppendMenuW(m, MF_STRING | MF_GRAYED, 0, header.c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        int screenNumber = 0;
        size_t windows = 0;
        bool separated = false;
        std::vector<std::wstring> labels;
        labels.reserve(ids.size());
        for (size_t i = 0; i < ids.size(); ++i) {
            bool isWindow = false;
            uintptr_t handle = 0;
            if (!ParseShareTarget(ids[i], isWindow, handle)) continue;
            std::wstring label;
            if (!isWindow) {
                MONITORINFOEXW mi = {};
                mi.cbSize = sizeof(mi);
                label = Tr(L"Entire screen", L"\u0412\u0435\u0441\u044C \u044D\u043A\u0440\u0430\u043D");
                label += L" " + std::to_wstring(++screenNumber);
                if (GetMonitorInfoW((HMONITOR)handle, &mi)) {
                    label += L" (" + std::to_wstring(mi.rcMonitor.right - mi.rcMonitor.left) + L"\u00D7" + std::to_wstring(mi.rcMonitor.bottom - mi.rcMonitor.top) + L")";
                    if (mi.dwFlags & MONITORINFOF_PRIMARY) label += Tr(L", main", L", \u043E\u0441\u043D\u043E\u0432\u043D\u043E\u0439");
                }
            } else {
                HWND w = (HWND)handle;
                if (!IsWindow(w) || windows >= kMaxWindows) continue;
                wchar_t title[512] = {};
                GetWindowTextW(w, title, 512);
                if (!*title) continue;
                if (!separated) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); separated = true; }
                label = Shorten(title, 70);
                ++windows;
            }
            // An '&' would underline the next letter.
            std::wstring escaped;
            for (wchar_t c : label) { escaped += c; if (c == L'&') escaped += L'&'; }
            labels.push_back(escaped);
            AppendMenuW(m, MF_STRING, (UINT_PTR)(i + 1), labels.back().c_str());
            MenuSetIcon(m, (UINT)(i + 1), isWindow ? L"\uE737" : L"\uE7F4");
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        const std::wstring audioLabel = Tr(L"Share system audio", L"\u041F\u0435\u0440\u0435\u0434\u0430\u0432\u0430\u0442\u044C \u0437\u0432\u0443\u043A \u0441\u0438\u0441\u0442\u0435\u043C\u044B");
        if (!audioUid.empty()) {
            AppendMenuW(m, MF_STRING | (shareAudio ? MF_CHECKED : MF_UNCHECKED), kSystemAudio, audioLabel.c_str());
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        const std::wstring cancel = Tr(L"Cancel", L"\u041E\u0442\u043C\u0435\u043D\u0430");
        AppendMenuW(m, MF_STRING, kCancel, cancel.c_str());

        RECT rc = {};
        GetWindowRect(view, &rc);
        // Test hook: LYRA_TEST_SHARE=<n> shares the n-th source (screens first) without the menu.
        wchar_t test[8];
        if (GetEnvironmentVariableW(L"LYRA_TEST_SHARE", test, 8)) cmd = _wtoi(test);
        else cmd = MenuTrack(m, TPM_CENTERALIGN | TPM_TOPALIGN, (rc.left + rc.right) / 2, rc.top + 12, g_hWnd);
        DestroyMenu(m);
        if (cmd != (int)kSystemAudio || !FindTab(ask.tabId)) break;
        shareAudio = !shareAudio;
    }

    if (cmd > 0 && cmd != (int)kCancel && (size_t)cmd <= ids.size() && FindTab(ask.tabId)) {
        const std::string& uid = ids[cmd - 1];
        WKStringRef video = WKStringCreateWithUTF8CString(uid.c_str());
        WKStringRef audio = shareAudio ? WKStringCreateWithUTF8CString(audioUid.c_str()) : nullptr;
        WKUserMediaPermissionRequestAllow(r, audio, video);
        if (audio) WKRelease(audio);
        WKRelease(video);
        Log("permission: screen sharing %ls: %s%s", ask.site.c_str(), uid.c_str(), shareAudio ? " + system audio" : "");
    } else {
        WKUserMediaPermissionRequestDeny(r, kWKPermissionDenied);
        Log("permission: screen sharing %ls: cancelled", ask.site.c_str());
    }
    WKRelease(r);
}

const PermissionAsk* PermissionsPendingForTab(unsigned long long tabId) {
    Prune();
    for (auto& p : s_pending) if (p.ask.tabId == tabId) return &p.ask;
    return nullptr;
}

void PermissionsChooseDevice(unsigned long long seq, bool camera, int index) {
    for (auto& p : s_pending) {
        if (p.ask.seq != seq) continue;
        if (camera && index >= 0 && index < (int)p.ask.cameraIds.size()) p.ask.camera = index;
        if (!camera && index >= 0 && index < (int)p.ask.micIds.size()) p.ask.mic = index;
    }
}

void PermissionsAnswer(unsigned long long seq, int answer) {
    auto it = std::find_if(s_pending.begin(), s_pending.end(), [seq](const Pending& p) { return p.ask.seq == seq; });
    if (it == s_pending.end()) return;
    const PermissionAsk ask = it->ask;
    if (answer >= 0) {
        Remember(ask.kind, ask.origin, answer == 1);
        Save();
        if (ask.kind == "notifications") {
            WKStringRef s = WKStringCreateWithUTF8CString(ask.origin.c_str());
            WKSecurityOriginRef origin = WKSecurityOriginCreateFromString(s);
            if (WKNotificationManagerRef m = WKContextGetNotificationManager(g_context))
                WKNotificationManagerProviderDidUpdateNotificationPolicy(m, origin, answer == 1);
            WKRelease(origin);
            WKRelease(s);
        }
    }
    Log("permission %s %s: %s", ask.kind.c_str(), ask.origin.c_str(), answer == 1 ? "allow" : answer == 0 ? "block" : "not now");
    // The devices chosen in the bubble become the preferred ones (later asks and sites already allowed).
    const std::string camId = ask.wantsCamera && ask.camera < (int)ask.cameraIds.size() ? ask.cameraIds[ask.camera] : std::string();
    const std::string micId = ask.wantsMic && ask.mic < (int)ask.micIds.size() ? ask.micIds[ask.mic] : std::string();
    if (answer == 1 && (!camId.empty() || !micId.empty())) {
        if (!camId.empty()) g_preferredCamera = ToWide(camId);
        if (!micId.empty()) g_preferredMic = ToWide(micId);
        SaveSettings();
    }
    // The same question asked again by the page (or by its other frames) gets the same answer.
    for (size_t i = 0; i < s_pending.size();) {
        PermissionAsk& a = s_pending[i].ask;
        if (a.tabId == ask.tabId && a.kind == ask.kind && a.origin == ask.origin) {
            for (size_t d = 0; d < a.cameraIds.size(); ++d) if (a.cameraIds[d] == camId) a.camera = (int)d;
            for (size_t d = 0; d < a.micIds.size(); ++d) if (a.micIds[d] == micId) a.mic = (int)d;
            Resolve(s_pending[i], answer == 1);
            s_pending.erase(s_pending.begin() + i);
        } else ++i;
    }
    PermissionPromptUpdate();
}

void NotificationShow(const std::wstring& title, const std::wstring& body, std::function<void()> click, std::function<void(bool)> closed) {
    ReplaceShown();
    if (!ShowBalloon(title, body)) { if (closed) closed(false); return; }
    s_last.click = std::move(click);
    s_last.closed = std::move(closed);
}

void NotificationHide() {
    if (!s_last.click) return;          // (only Lyra's own)
    TrayRemove();
    s_last = {};
}

void PermissionsTrayMessage(WPARAM, LPARAM lParam) {
    switch (LOWORD(lParam)) {
    case NIN_BALLOONUSERCLICK:
    case WM_LBUTTONUP: {
        Shown shown = std::move(s_last);
        s_last = {};
        if (shown.click) {
            TrayRemove();
            shown.click();
            if (shown.closed) shown.closed(true);
            break;
        }
        BringTabForward(shown.page);
        if (shown.manager && shown.id) WKNotificationManagerProviderDidClickNotification(shown.manager, shown.id);
        TrayRemove();
        s_last = {};
        break;
    }
    case NIN_BALLOONTIMEOUT:
        TrayRemove();
        if (s_last.closed) { auto closed = std::move(s_last.closed); s_last = {}; closed(false); }
        break;
    }
}

// Another place for sites, or the real one again: pages that watch the position get it now.
void PermissionsLocationChanged() {
    if (!s_geoUpdating) return;
    const unsigned generation = ++s_geoGeneration;
    std::thread(GeoWorker, generation).detach();
}

void PermissionsGeolocationResult(LPARAM lParam) {
    std::unique_ptr<GeoMessage> m((GeoMessage*)lParam);
    if (!s_geoManager || !s_geoUpdating || m->generation != s_geoGeneration.load()) return;
    LocationOverride(m->fix);                            // (switched on while Windows was looking)
    if (m->fix.ok) {
        WKGeolocationPositionRef p = WKGeolocationPositionCreate(m->fix.timestamp, m->fix.latitude,
                                                                 m->fix.longitude, m->fix.accuracy);
        WKGeolocationManagerProviderDidChangePosition(s_geoManager, p);
        WKRelease(p);
    } else {
        WKStringRef msg = WKStringCreateWithUTF8CString(
            "Location is unavailable (Windows Settings > Privacy > Location)");
        WKGeolocationManagerProviderDidFailToDeterminePositionWithErrorMessage(s_geoManager, msg);
        WKRelease(msg);
    }
}

void PermissionsReset() {
    std::vector<std::string> notified;
    for (auto& [key, allowed] : s_answers)
        if (key.rfind("notifications ", 0) == 0) notified.push_back(key.substr(14));
    s_answers.clear();
    Save();
    if (notified.empty()) return;
    WKMutableArrayRef origins = WKMutableArrayCreate();
    for (auto& o : notified) {
        WKStringRef s = WKStringCreateWithUTF8CString(o.c_str());
        WKSecurityOriginRef origin = WKSecurityOriginCreateFromString(s);
        WKArrayAppendItem(origins, origin);
        WKRelease(origin);
        WKRelease(s);
    }
    WKNotificationManagerRef managers[] = { WKContextGetNotificationManager(g_context),
                                            WKNotificationManagerGetSharedServiceWorkerNotificationManager() };
    for (auto m : managers) if (m) WKNotificationManagerProviderDidRemoveNotificationPolicies(m, (WKArrayRef)origins);
    WKRelease(origins);
}

size_t PermissionsCount() { return s_answers.size(); }

std::vector<SitePermissions> PermissionsList() {
    std::vector<SitePermissions> out;
    std::map<std::string, size_t> at;                    // origin -> index in out
    for (auto& [key, allowed] : s_answers) {
        const size_t space = key.find(' ');
        if (space == std::string::npos) continue;
        const std::string kind = key.substr(0, space), origin = key.substr(space + 1);
        auto it = at.find(origin);
        if (it == at.end()) {
            SitePermissions s;
            s.origin = origin;
            std::string host = origin;
            const size_t scheme = host.find("://");
            if (scheme != std::string::npos) host = host.substr(scheme + 3);
            s.site = ToWide(host);
            it = at.emplace(origin, out.size()).first;
            out.push_back(std::move(s));
        }
        out[it->second].answers.push_back({ kind, allowed });
    }
    std::sort(out.begin(), out.end(), [](const SitePermissions& a, const SitePermissions& b) { return a.site < b.site; });
    return out;
}

void PermissionsForgetSite(const std::string& origin) {
    bool notifications = false;
    for (auto it = s_answers.begin(); it != s_answers.end();) {
        const size_t space = it->first.find(' ');
        if (space != std::string::npos && it->first.substr(space + 1) == origin) {
            if (it->first.compare(0, space, "notifications") == 0) notifications = true;
            it = s_answers.erase(it);
        } else ++it;
    }
    Save();
    Log("permissions: %s forgotten", origin.c_str());
    if (!notifications) return;
    // WebKit keeps its own copy of the notification policy: drop that site's too.
    WKMutableArrayRef origins = WKMutableArrayCreate();
    WKStringRef s = WKStringCreateWithUTF8CString(origin.c_str());
    WKSecurityOriginRef o = WKSecurityOriginCreateFromString(s);
    WKArrayAppendItem(origins, o);
    WKRelease(o);
    WKRelease(s);
    WKNotificationManagerRef managers[] = { WKContextGetNotificationManager(g_context),
                                            WKNotificationManagerGetSharedServiceWorkerNotificationManager() };
    for (auto m : managers) if (m) WKNotificationManagerProviderDidRemoveNotificationPolicies(m, (WKArrayRef)origins);
    WKRelease(origins);
}

std::string PermissionsOriginOfUrl(const std::wstring& url) {
    std::string out;
    WKStringRef s = WKStringCreateWithUTF8CString(ToUtf8(url).c_str());
    if (WKSecurityOriginRef o = WKSecurityOriginCreateFromString(s)) {
        out = OriginKey(o);
        WKRelease(o);
    }
    WKRelease(s);
    return out == "null" ? std::string() : out;
}

int PermissionsGet(const std::string& origin, const char* kind) { return Lookup(kind, origin); }

void PermissionsSet(const std::string& origin, const char* kind, int state) {
    if (origin.empty()) return;
    const std::string key = std::string(kind) + " " + origin;
    if (state < 0) s_answers.erase(key);
    else s_answers[key] = state == 1;
    Save();
    Log("permission %s %s: %s (site panel)", kind, origin.c_str(), state == 1 ? "allow" : state == 0 ? "block" : "ask");
    if (std::string(kind) != "notifications") return;
    // WebKit keeps its own copy of the notification policy.
    WKStringRef s = WKStringCreateWithUTF8CString(origin.c_str());
    WKSecurityOriginRef o = WKSecurityOriginCreateFromString(s);
    WKNotificationManagerRef managers[] = { WKContextGetNotificationManager(g_context),
                                            WKNotificationManagerGetSharedServiceWorkerNotificationManager() };
    for (auto m : managers) {
        if (!m) continue;
        if (state < 0) {
            WKMutableArrayRef origins = WKMutableArrayCreate();
            WKArrayAppendItem(origins, o);
            WKNotificationManagerProviderDidRemoveNotificationPolicies(m, (WKArrayRef)origins);
            WKRelease(origins);
        } else WKNotificationManagerProviderDidUpdateNotificationPolicy(m, o, state == 1);
    }
    WKRelease(o);
    WKRelease(s);
}
