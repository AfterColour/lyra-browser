// Lyra — контекст WebKit, профиль (cookies, хранилище) и применение настроек к движку.
#include "browser/WebContext.h"
#include "browser/Vpn.h"
#include "app/Log.h"
#include "core/Settings.h"
#include "core/StringUtils.h"

#include <algorithm>
#include <vector>

WKContextRef          g_context = nullptr;

WKPreferencesRef      g_preferences = nullptr;

WKWebsiteDataStoreRef g_dataStore = nullptr;   // cookies, storage, cache under %LOCALAPPDATA%\Lyra

// Without an explicit data store WebKit keeps cookies, localStorage, IndexedDB and the
// HTTP cache in %LOCALAPPDATA%\Apple Computer\WebKit - shared with MiniBrowser and any
// other WebKit app. Give the browser its own profile folder instead.
WKWebsiteDataStoreRef CreateWebsiteDataStore() {
    const std::wstring root = g_settingsDir + L"\\WebsiteData";
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    CreateDirectoryW(root.c_str(), nullptr);

    WKWebsiteDataStoreConfigurationRef conf = WKWebsiteDataStoreConfigurationCreate();
    auto set = [&](void (*setter)(WKWebsiteDataStoreConfigurationRef, WKStringRef), const wchar_t* sub) {
        std::wstring path = root + L"\\" + sub;
        WKStringRef s = WKStringCreateWithUTF8CString(ToUtf8(path).c_str());
        setter(conf, s);
        WKRelease(s);
    };
    set(WKWebsiteDataStoreConfigurationSetCookieStorageFile,                L"Cookies.db");
    set(WKWebsiteDataStoreConfigurationSetNetworkCacheDirectory,            L"Cache");
    set(WKWebsiteDataStoreConfigurationSetLocalStorageDirectory,            L"LocalStorage");
    set(WKWebsiteDataStoreConfigurationSetIndexedDBDatabaseDirectory,       L"IndexedDB");
    set(WKWebsiteDataStoreConfigurationSetWebSQLDatabaseDirectory,          L"WebSQL");
    set(WKWebsiteDataStoreConfigurationSetCacheStorageDirectory,            L"CacheStorage");
    set(WKWebsiteDataStoreConfigurationSetGeneralStorageDirectory,          L"Storage");
    set(WKWebsiteDataStoreConfigurationSetServiceWorkerRegistrationDirectory, L"ServiceWorkers");
    set(WKWebsiteDataStoreConfigurationSetMediaKeysStorageDirectory,        L"MediaKeys");
    set(WKWebsiteDataStoreConfigurationSetResourceLoadStatisticsDirectory,  L"ResourceLoadStatistics");
    WKWebsiteDataStoreRef store = WKWebsiteDataStoreCreateWithConfiguration(conf);
    WKRelease(conf);
    Log("website data store: %ls (%p)", root.c_str(), (void*)store);
    return store;
}

// ============================================================================
//  Web preferences + Settings window
//  (Vivaldi-style: category sidebar, searchable, scrollable pages with
//   toggles / dropdowns / sliders / text fields; everything is persisted)
// ============================================================================
void ApplyWebPrefs() {
    if (!g_preferences) return;
    WKPreferencesSetJavaScriptEnabled(g_preferences, g_prefs.js);
    // Pop-ups only after a click or a key press in the page (WebKit's default on Windows lets any script open them).
    WKPreferencesSetJavaScriptCanOpenWindowsAutomatically(g_preferences, false);
    // Spelling: pasted text and whole fields are checked in the background (WebCore asks for the
    // whole field after a paste only with asynchronous checking; typing checks the word either way).
    WKPreferencesSetAsynchronousSpellCheckingEnabled(g_preferences, true);
    WKPreferencesSetLoadsImagesAutomatically(g_preferences, g_prefs.images);
    WKPreferencesSetLocalStorageEnabled(g_preferences, g_prefs.localStorage);
    WKPreferencesSetDatabasesEnabled(g_preferences, g_prefs.databases);
    WKPreferencesSetDeveloperExtrasEnabled(g_preferences, g_prefs.devExtras);
    WKPreferencesSetFullScreenEnabled(g_preferences, g_prefs.fullscreen);
    WKPreferencesSetWebAudioEnabled(g_preferences, g_prefs.webAudio);
    WKPreferencesSetDefaultFontSize(g_preferences, (uint32_t)g_prefs.defaultFont);
    WKPreferencesSetMinimumFontSize(g_preferences, (uint32_t)g_prefs.minFont);
    // Pages not on screen (background tabs, the window minimised) stop their CSS animations and run
    // their timers less often, as WebKit does on macOS and Linux (off by default on Windows: a
    // hidden page with an endless animation, Wikipedia's pulsing dot, kept a third of a core and as
    // much of the GPU process busy). Extensions' background pages keep their own preferences.
    WKPreferencesSetHiddenPageCSSAnimationSuspensionEnabled(g_preferences, true);
    WKPreferencesSetHiddenPageDOMTimerThrottlingEnabled(g_preferences, true);
    WKPreferencesSetHiddenPageDOMTimerThrottlingAutoIncreases(g_preferences, true);
    // Camera and microphone (navigator.mediaDevices), on secure sites only, as in other browsers.
    WKPreferencesSetMediaDevicesEnabled(g_preferences, true);
    WKPreferencesSetMediaCaptureRequiresSecureConnection(g_preferences, true);
    // Tests: WebKit's pretend camera and microphone instead of the real ones.
    wchar_t mock[4] = {};
    if (GetEnvironmentVariableW(L"LYRA_MOCK_CAPTURE", mock, 4) && mock[0] == L'1') WKPreferencesSetMockCaptureDevicesEnabled(g_preferences, true);

    // Canvas 2D is drawn by the CPU. A GPU canvas (Skia on ANGLE in the GPU process) never reached
    // the GPU-painted page tiles: canvases stayed empty on screen - PDF pages (PDF.js draws them on
    // canvases), charts, games - while a snapshot of the page showed them. MYBROWSER_GPU_CANVAS=1
    // turns the GPU canvas back on (for working on that); it also needs the GPU-painted tiles.
    wchar_t noGpuRaster[4] = {}, gpuCanvas[4] = {};
    const bool cpuRaster = GetEnvironmentVariableW(L"MYBROWSER_DISABLE_GPU_RASTER", noGpuRaster, 4) && noGpuRaster[0] == L'1';
    const bool wantGpuCanvas = GetEnvironmentVariableW(L"MYBROWSER_GPU_CANVAS", gpuCanvas, 4) && gpuCanvas[0] == L'1';
    WKPreferencesSetCanvasUsesAcceleratedDrawing(g_preferences, wantGpuCanvas && !cpuRaster);

    ScrollSmoothly(g_preferences);
    // navigator.storage (how much a site keeps, how much it may): in Safari and Chrome, off by default in the
    // Windows port. Editors and offline apps ask before they save.
    // The rest is in Safari too and works here, only the port's list of defaults has no Windows in it: fields
    // for dates, times and colors, suggestions of a field, the Navigation API, files of a site (OPFS), and two
    // properties of CSS. Without them sites show plain text fields or take slower ways.
    for (const char* name : { "StorageAPIEnabled", "StorageAPIEstimateEnabled",
                              "InputTypeDateEnabled", "InputTypeMonthEnabled", "InputTypeTimeEnabled",
                              "InputTypeDateTimeLocalEnabled", "DateTimeInputsEditableComponentsEnabled",
                              "InputTypeColorEnabled", "DataListElementEnabled",
                              "NavigationAPIEnabled", "NavigationAPIPrecommitHandlerEnabled",
                              "FileSystemEnabled", "AccessHandleEnabled", "FileSystemWritableStreamEnabled",
                              "CSSScrollbarColorEnabled", "CSSFontVariantEmojiEnabled" }) {
        WKStringRef key = WKStringCreateWithUTF8CString(name);
        WKPreferencesSetBoolValueForKeyForTesting(g_preferences, true, key);
        WKRelease(key);
    }
    // Frames of other sites in processes of their own (Settings > Security). Open pages could not follow a change.
    static const bool isolateFrames = g_prefs.isolateFrames;
    if (isolateFrames) {
        WKStringRef key = WKStringCreateWithUTF8CString("SiteIsolationEnabled");
        WKPreferencesSetBoolValueForKeyForTesting(g_preferences, true, key);
        WKRelease(key);
    }
    // For comparing engine settings: LYRA_ENGINE_PREFS="+SomeFeatureEnabled,-OtherFeatureEnabled".
    char extra[512] = {};
    if (DWORD n = GetEnvironmentVariableA("LYRA_ENGINE_PREFS", extra, sizeof(extra)); n && n < sizeof(extra)) {
        char* next = nullptr;
        for (char* t = strtok_s(extra, ",", &next); t; t = strtok_s(nullptr, ",", &next)) {
            if (*t != '+' && *t != '-') continue;
            WKStringRef key = WKStringCreateWithUTF8CString(t + 1);
            WKPreferencesSetBoolValueForKeyForTesting(g_preferences, *t == '+', key);
            WKRelease(key);
        }
    }
    WebRtcApply();
    ApplyFrameRate();
}

bool OnBatteryPower() {
    SYSTEM_POWER_STATUS ps = {};
    return GetSystemPowerStatus(&ps) && ps.ACLineStatus == 0;
}

// Pages render at the display's refresh rate (120/144/240 Hz), or at the nearest 60 fps divisor to
// spare the GPU and the battery (the engine reads the preference in DrawingAreaWC).
// Pages with preferences of their own (the settings window, extension pages, the sidebar's page)
// follow the same frame rate: the preference is ON by default in WebKit, so a fresh set of
// preferences left those pages at 60 fps on a 240 Hz display.
static std::vector<WKPreferencesRef>& FollowingPrefs() {
    static std::vector<WKPreferencesRef> list;
    return list;
}

static bool Near60() { return g_prefs.frameRate == 1 || (g_prefs.frameRate == 2 && OnBatteryPower()); }

static void SetNear60(WKPreferencesRef p, bool near60) {
    WKStringRef near60Key = WKStringCreateWithUTF8CString("PreferPageRenderingUpdatesNear60FPSEnabled");
    WKPreferencesSetBoolValueForKeyForTesting(p, near60, near60Key);
    WKRelease(near60Key);
}

// Animated mouse-wheel scrolling, as in other browsers (WebKit's Windows port has it off and
// there is no C API for it; the preference key is the generated one).
void ScrollSmoothly(WKPreferencesRef prefs) {
    WKStringRef key = WKStringCreateWithUTF8CString("ScrollAnimatorEnabled");
    WKPreferencesSetBoolValueForKeyForTesting(prefs, true, key);
    WKRelease(key);
}

void WebRtcApply() {
    if (!g_preferences) return;
    const bool on = VpnNow() == VpnState::Off;
    WKPreferencesSetPeerConnectionEnabled(g_preferences, on);
    for (WKPreferencesRef p : FollowingPrefs()) WKPreferencesSetPeerConnectionEnabled(p, on);
}

void FollowFrameRate(WKPreferencesRef prefs) {
    if (!prefs) return;
    WKPreferencesSetPeerConnectionEnabled(prefs, VpnNow() == VpnState::Off);
    auto& list = FollowingPrefs();
    if (std::find(list.begin(), list.end(), prefs) == list.end()) list.push_back((WKPreferencesRef)WKRetain(prefs));
    SetNear60(prefs, Near60());
}

void ApplyFrameRate() {
    if (!g_preferences) return;
    const bool near60 = Near60();
    static int applied = -1;
    if (applied == (int)near60) return;
    applied = near60;
    SetNear60(g_preferences, near60);
    for (WKPreferencesRef p : FollowingPrefs()) SetNear60(p, near60);
    Log("frame rate: %s", near60 ? "about 60 fps" : "the display's");
}
