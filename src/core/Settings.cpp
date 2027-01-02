// Lyra — настройки браузера: значения, загрузка и сохранение settings.ini, пути профиля.
#include "core/Settings.h"
#include "core/Localization.h"
#include "core/StringUtils.h"
#include "app/Profiles.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

// Settings
std::wstring g_settingsDir, g_settingsFile;

double       g_zoom = 1.0;

std::wstring g_homePage = L"lyra://start";
std::wstring g_downloadDir;
std::wstring g_printPrinter;
std::wstring g_preferredCamera;
std::wstring g_preferredMic;
std::wstring g_activeTheme;
std::wstring g_dayTheme = L":light", g_nightTheme = L":dark";
std::wstring g_ctrlEnterSuffix = L".com";

std::wstring g_searchEngine = L"https://duckduckgo.com/?q=";

Prefs g_prefs;

// ----------------------------------------------------------------------------
//  Settings
// ----------------------------------------------------------------------------
void InitPaths() {
    wchar_t base[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        GetTempPathW(MAX_PATH, base);
    }
    std::wstring dir = base;
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    g_appDir = dir + L"\\Lyra";

    // The browser used to be called MyBrowser: take its profile (settings, cookies, history)
    // along the first time Lyra starts.
    std::wstring oldDir = dir + L"\\MyBrowser";
    if (GetFileAttributesW(g_appDir.c_str()) == INVALID_FILE_ATTRIBUTES
        && GetFileAttributesW(oldDir.c_str()) != INVALID_FILE_ATTRIBUTES)
        MoveFileW(oldDir.c_str(), g_appDir.c_str());

    // The profile's own folder (app/Profiles.h): the main profile keeps %LOCALAPPDATA%\Lyra.
    g_settingsDir = ProfileDir(g_profileId);
    g_settingsFile = g_settingsDir + L"\\settings.ini";
    if (!g_profileId.empty()) {
        CreateDirectoryW(g_appDir.c_str(), nullptr);
        CreateDirectoryW((g_appDir + L"\\Profiles").c_str(), nullptr);
        CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    }
}

void LoadSettings() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    wchar_t buf[512] = {};
    GetPrivateProfileStringW(L"Browser", L"Scale", L"1.0", buf, 512, g_settingsFile.c_str());
    g_zoom = _wtof(buf);
    if (g_zoom < 0.25 || g_zoom > 5.0) g_zoom = 1.0;
    GetPrivateProfileStringW(L"Browser", L"HomePage", L"lyra://start", buf, 512, g_settingsFile.c_str());
    g_homePage = buf;
    if (g_homePage == L"https://example.com") g_homePage = L"lyra://start";   // the old placeholder default
    GetPrivateProfileStringW(L"Browser", L"SearchEngine", L"https://duckduckgo.com/?q=", buf, 512, g_settingsFile.c_str());
    g_searchEngine = buf;
    GetPrivateProfileStringW(L"Browser", L"DownloadFolder", L"", buf, 512, g_settingsFile.c_str());
    g_downloadDir = buf;
    GetPrivateProfileStringW(L"Browser", L"Printer", L"", buf, 512, g_settingsFile.c_str());
    g_printPrinter = buf;
    GetPrivateProfileStringW(L"Browser", L"Camera", L"", buf, 512, g_settingsFile.c_str());
    g_preferredCamera = buf;
    GetPrivateProfileStringW(L"Browser", L"Microphone", L"", buf, 512, g_settingsFile.c_str());
    g_preferredMic = buf;
    GetPrivateProfileStringW(L"Browser", L"ActiveTheme", L"", buf, 512, g_settingsFile.c_str());
    g_activeTheme = buf;
    GetPrivateProfileStringW(L"Browser", L"ThemeDay", L":light", buf, 512, g_settingsFile.c_str());
    g_dayTheme = buf;
    GetPrivateProfileStringW(L"Browser", L"ThemeNight", L":dark", buf, 512, g_settingsFile.c_str());
    g_nightTheme = buf;
    GetPrivateProfileStringW(L"Browser", L"CtrlEnterSuffix", L".com", buf, 64, g_settingsFile.c_str());
    g_ctrlEnterSuffix = buf;

    auto geti = [&](const wchar_t* k, int d) {
        return (int)GetPrivateProfileIntW(L"Browser", k, d, g_settingsFile.c_str());
    };
    g_prefs.language    = std::max(0, std::min(kUiLangCount, geti(L"Language", 0)));
    g_prefs.themeMode   = std::max(0, std::min(2, geti(L"Theme", 0)));
    // "AccentColor" replaced "Accent" when the Windows accent became option 0. Lyra's own colour is for new
    // profiles: who had Lyra before keeps the Windows accent.
    g_prefs.accent      = std::max(0, std::min(kAccentCount - 1, geti(L"AccentColor", geti(L"Onboarded", 0) ? 0 : kAccentLyra)));
    g_prefs.density     = std::max(0, std::min(2, geti(L"Density", 0)));
    g_prefs.tabLayout   = std::max(0, std::min(5, geti(L"TabLayout", 0)));
    g_prefs.animations  = geti(L"Animations", 1) != 0;
    g_prefs.animSpeed   = std::max(25, std::min(300, geti(L"AnimationSpeed", 100)));
    g_prefs.autoHide = geti(L"AutoHide", 0) != 0;
    g_prefs.autoHideParts = std::max(0, std::min(3, geti(L"AutoHideParts", 0)));
    g_prefs.autoHideFull = geti(L"AutoHideFullScreen", 1) != 0;
    g_prefs.themeSchedule = std::max(0, std::min(2, geti(L"ThemeSchedule", 0)));
    g_prefs.dayFrom = std::max(0, std::min(1439, geti(L"ThemeDayFrom", 7 * 60)));
    g_prefs.nightFrom = std::max(0, std::min(1439, geti(L"ThemeNightFrom", 21 * 60)));
    g_prefs.fieldSelectAll = geti(L"FieldSelectAll", 1) != 0;
    g_prefs.fieldComplete = geti(L"FieldComplete", 1) != 0;
    g_prefs.fieldDomain = geti(L"FieldDomain", 1) != 0;
    g_prefs.fieldCopyReadable = geti(L"FieldCopyReadable", 0) != 0;
    g_prefs.fieldStripJs = geti(L"FieldStripJs", 1) != 0;
    g_prefs.suggest = geti(L"Suggest", 1) != 0;
    g_prefs.suggestBookmarks = geti(L"SuggestBookmarks", 1) != 0;
    g_prefs.suggestHistory = geti(L"SuggestHistory", 1) != 0;
    g_prefs.suggestCalc = geti(L"SuggestCalc", 1) != 0;
    g_prefs.suggestKeywords = geti(L"SuggestKeywords", 1) != 0;
    g_prefs.suggestBookmarksFirst = geti(L"SuggestBookmarksFirst", 1) != 0;
    g_prefs.suggestMax = std::max(3, std::min(16, geti(L"SuggestMax", 8)));
    g_prefs.animTabs    = geti(L"AnimateTabs", 1) != 0;
    g_prefs.animHover   = geti(L"AnimateHover", 1) != 0;
    g_prefs.tabResizeDelay = std::max(0, std::min(2000, geti(L"TabResizeDelay", 350)));
    g_prefs.showFullUrl = geti(L"FullUrl", 0) != 0;
    g_prefs.closeAlways = geti(L"CloseAlways", 0) != 0;
    // "NewTabPage" replaced "NewTabMode" (0 home page, 1 blank) when the start page arrived.
    g_prefs.newTabMode  = std::max(0, std::min(2, geti(L"NewTabPage", 0)));
    g_prefs.newTabFocus = geti(L"NewTabFocus", 1) != 0;
    g_prefs.startFavorites = geti(L"StartFavorites", 1) != 0;
    g_prefs.startFrequent  = geti(L"StartFrequent", 0) != 0;
    g_prefs.recordHistory  = geti(L"RecordHistory", 1) != 0;
    g_prefs.mica           = geti(L"Mica", 1) != 0;
    g_prefs.panelWallpaper = geti(L"PanelWallpaper", 0) != 0;
    g_prefs.panelClear     = std::max(10, std::min(90, geti(L"PanelClear", 55)));
    g_prefs.panelBlur      = std::max(0, std::min(40, geti(L"PanelBlur", 16)));
    g_prefs.onboarded   = geti(L"Onboarded", 0) != 0;
    g_prefs.askDownload = geti(L"AskDownloadFolder", 0) != 0;
    g_prefs.downloadsPopup = geti(L"ShowDownloads", 1) != 0;
    g_prefs.loadIndicator = std::max(0, std::min(1, geti(L"LoadIndicator", 0)));
    g_prefs.warmTabs = std::max(0, std::min(4, geti(L"ReadyTabs", 2)));
    g_prefs.spareTab = geti(L"PrepareNewTab", 1) != 0;
    g_prefs.memorySaver = geti(L"MemorySaver", 1) != 0;
    g_prefs.plainFrames = geti(L"PlainFrames", 0) != 0;
    g_prefs.softwareRendering = geti(L"SoftwareRendering", 0) != 0;
    g_prefs.frameRate = std::max(0, std::min(2, geti(L"FrameRate", 2)));
    g_prefs.bookmarksBar = geti(L"BookmarksBar", 0) != 0;
    g_prefs.sidebar = geti(L"Sidebar", 1) != 0;
    g_prefs.sidebarRight = geti(L"SidebarRight", 1) != 0;
    g_prefs.sidebarMode = std::max(0, std::min(3, geti(L"SidebarMode", 0)));
    g_prefs.swipeNav = geti(L"SwipeNavigation", 1) != 0;
    g_prefs.linkPreview = geti(L"LinkPreview", 1) != 0;
    g_prefs.tabTearOff = geti(L"TabTearOff", 1) != 0;
    g_prefs.miniWindow = geti(L"MiniWindow", 0) != 0;
    g_prefs.miniW = std::clamp(geti(L"MiniWindowWidth", 920), 360, 4000);
    g_prefs.miniH = std::clamp(geti(L"MiniWindowHeight", 680), 260, 4000);
    g_prefs.mouseGestures = geti(L"MouseGestures", 1) != 0;
    g_prefs.pinchZoom = geti(L"PinchZoom", 1) != 0;
    g_prefs.pinchOverview = geti(L"PinchOverview", 1) != 0;
    g_prefs.clearExitHistory = geti(L"ClearOnExitHistory", 0) != 0;
    g_prefs.clearExitCookies = geti(L"ClearOnExitCookies", 0) != 0;
    g_prefs.clearExitCache = geti(L"ClearOnExitCache", 0) != 0;
    g_prefs.clearExitDownloads = geti(L"ClearOnExitDownloads", 0) != 0;
    g_prefs.adBlock  = geti(L"AdBlock", 1) != 0;
    g_prefs.otherPlace = geti(L"OtherPlace", 0) != 0;
    g_prefs.vpnStart = geti(L"VpnAtStart", 0) != 0;
    g_prefs.vpnPlace = geti(L"VpnPlace", 1) != 0;
    g_prefs.placeLanguage = geti(L"PlaceLanguage", 0) != 0;
    {
        wchar_t text[128] = {};
        GetPrivateProfileStringW(L"Browser", L"PlaceZone", L"Europe/Amsterdam", text, ARRAYSIZE(text), g_settingsFile.c_str());
        g_prefs.placeZone = ToUtf8(text);
        GetPrivateProfileStringW(L"Browser", L"PlaceCoordinates", L"", text, ARRAYSIZE(text), g_settingsFile.c_str());
        g_prefs.placeCoords = text;
        GetPrivateProfileStringW(L"Browser", L"VpnServer", L"", text, ARRAYSIZE(text), g_settingsFile.c_str());
        g_prefs.vpnServer = ToUtf8(text);
    }
    g_prefs.stripTracking = geti(L"StripTracking", 1) != 0;
    g_prefs.hideFromTrackers = geti(L"HideFromTrackers", 1) != 0;
    g_prefs.httpsOnly = geti(L"HttpsOnly", 1) != 0;
    g_prefs.revokedCertificates = geti(L"RevokedCertificates", 1) != 0;
    g_prefs.sandboxWarningOff = geti(L"SandboxWarningOff", 0) != 0;
    g_prefs.dangerousSites = geti(L"DangerousSites", 1) != 0;
    g_prefs.isolateFrames = geti(L"IsolateFrames", 0) != 0;
    g_prefs.darkPages = std::min(2, std::max(0, geti(L"DarkPages", 0)));
    g_prefs.savePasswords = geti(L"SavePasswords", 1) != 0;
    g_prefs.translateService = geti(L"TranslateService", 0) ? 1 : 0;
    g_prefs.translateTarget = std::max(0, geti(L"TranslateTarget", 0));
    g_prefs.readerSize = std::min(30, std::max(14, geti(L"ReaderSize", 19)));
    g_prefs.readerFont = geti(L"ReaderFont", 1) ? 1 : 0;
    g_prefs.readerTheme = std::min(3, std::max(0, geti(L"ReaderTheme", 0)));
    g_prefs.readerWidth = std::min(2, std::max(0, geti(L"ReaderWidth", 1)));
    g_prefs.printMargins = std::min(3, std::max(0, geti(L"PrintMargins", 0)));
    g_prefs.printScale = std::min(200, std::max(25, geti(L"PrintScale", 100)));
    g_prefs.printHeaders = geti(L"PrintHeaders", 0) != 0;
    g_prefs.sleepTabs = geti(L"SleepTabs", 1) != 0;
    g_prefs.syncBookmarks = geti(L"SyncBookmarks", 1) != 0;
    g_prefs.syncTabs = geti(L"SyncTabs", 1) != 0;
    g_prefs.syncHistory = geti(L"SyncHistory", 0) != 0;
    g_prefs.syncSettings = geti(L"SyncSettings", 0) != 0;
    g_prefs.syncPasswords = geti(L"SyncPasswords", 0) != 0;
    g_prefs.spellCheck = geti(L"SpellCheck", 1) != 0;
    g_prefs.autoUpdate = geti(L"AutoUpdate", 1) != 0;
    g_prefs.sleepAfter = std::min(4, std::max(0, geti(L"SleepTabsAfter", 2)));
    g_prefs.printBackground = geti(L"PrintBackground", 0) != 0;
    g_prefs.restoreSession = geti(L"RestoreSession", 1) != 0;
    g_prefs.js          = geti(L"JavaScript", 1) != 0;
    g_prefs.images      = geti(L"Images", 1) != 0;
    g_prefs.localStorage= geti(L"LocalStorage", 1) != 0;
    g_prefs.databases   = geti(L"Databases", 1) != 0;
    g_prefs.devExtras   = geti(L"DevTools", 1) != 0;
    g_prefs.fullscreen  = geti(L"Fullscreen", 1) != 0;
    g_prefs.webAudio    = geti(L"WebAudio", 1) != 0;
    g_prefs.defaultFont = std::max(9, std::min(32, geti(L"DefaultFont", 16)));
    g_prefs.minFont     = std::max(0, std::min(24, geti(L"MinFont", 0)));
}

// The [Browser] section, changed as a whole. WritePrivateProfileString reads and writes the whole file
// each time: with over a hundred values a switch in the settings held the window for 60 ms, the first
// one after the start for 650 ms.
static void WriteValues(const std::wstring& file, const std::vector<std::pair<std::wstring, std::wstring>>& values) {
    std::vector<wchar_t> raw(1 << 15);
    DWORD n;
    while ((n = GetPrivateProfileSectionW(L"Browser", raw.data(), (DWORD)raw.size(), file.c_str())) + 2 >= raw.size() && raw.size() < (1u << 22))
        raw.resize(raw.size() * 2);
    std::vector<std::wstring> lines;
    std::map<std::wstring, size_t> at;                     // the key in lower case -> its line
    auto lower = [](std::wstring k) { CharLowerBuffW(k.data(), (DWORD)k.size()); return k; };
    for (const wchar_t* p = raw.data(); n && *p; p += wcslen(p) + 1) {
        const std::wstring line = p;
        at.emplace(lower(TrimWs(line.substr(0, line.find(L'=')))), lines.size());   // (the first one counts, as when reading)
        lines.push_back(line);
    }
    std::vector<const std::pair<std::wstring, std::wstring>*> changed;
    for (const auto& v : values) {
        const auto it = at.find(lower(v.first));
        if (it != at.end()) {
            const std::wstring& line = lines[it->second];
            const size_t eq = line.find(L'=');
            if (eq != std::wstring::npos && line.compare(eq + 1, std::wstring::npos, v.second) == 0) continue;
            lines[it->second] = v.first + L"=" + v.second;
        } else {
            lines.push_back(v.first + L"=" + v.second);
        }
        changed.push_back(&v);
    }
    if (changed.size() <= 2) {                             // (leaves the rest of the file as it is)
        for (const auto* v : changed) WritePrivateProfileStringW(L"Browser", v->first.c_str(), v->second.c_str(), file.c_str());
        return;
    }
    std::wstring all;
    for (const std::wstring& line : lines) { all += line; all += L'\0'; }
    all += L'\0';
    WritePrivateProfileSectionW(L"Browser", all.c_str(), file.c_str());
}

// Writing the file takes 10 - 30 ms, in the middle of whatever animation the change started: it is
// done on a thread of its own, one write after another, in the order they were asked for.
static std::mutex s_writeLock;
static std::condition_variable s_writeIdle;
static std::deque<std::function<void()>> s_writes;
static bool s_writing = false;                             // the thread is there and has not run out of work

void SettingsWriteLater(std::function<void()> write) {
    std::lock_guard<std::mutex> hold(s_writeLock);
    s_writes.push_back(std::move(write));
    if (s_writing) return;
    s_writing = true;
    std::thread([] {
        std::unique_lock<std::mutex> hold(s_writeLock);
        while (!s_writes.empty()) {
            auto next = std::move(s_writes.front());
            s_writes.pop_front();
            hold.unlock();
            next();
            next = nullptr;
            hold.lock();
        }
        s_writing = false;
        s_writeIdle.notify_all();
    }).detach();
}

void SettingsFlush() {
    std::unique_lock<std::mutex> hold(s_writeLock);
    s_writeIdle.wait_for(hold, std::chrono::seconds(5), [] { return !s_writing; });
}

void SaveSettings() {
    std::vector<std::pair<std::wstring, std::wstring>> values;
    auto put = [&](const wchar_t* k, const wchar_t* v) { values.emplace_back(k, v); };
    wchar_t buf[64];
    swprintf(buf, 64, L"%.2f", g_zoom);
    put(L"Scale", buf);
    put(L"HomePage", g_homePage.c_str());
    put(L"SearchEngine", g_searchEngine.c_str());
    put(L"DownloadFolder", g_downloadDir.c_str());
    put(L"Printer", g_printPrinter.c_str());
    put(L"Camera", g_preferredCamera.c_str());
    put(L"Microphone", g_preferredMic.c_str());
    put(L"ActiveTheme", g_activeTheme.c_str());

    put(L"ThemeDay", g_dayTheme.c_str());
    put(L"ThemeNight", g_nightTheme.c_str());
    put(L"CtrlEnterSuffix", g_ctrlEnterSuffix.c_str());

    auto puti = [&](const wchar_t* k, int v) {
        put(k, std::to_wstring(v).c_str());
    };
    puti(L"Language", g_prefs.language);
    puti(L"AutoHide", g_prefs.autoHide); puti(L"AutoHideParts", g_prefs.autoHideParts); puti(L"AutoHideFullScreen", g_prefs.autoHideFull);
    puti(L"ThemeSchedule", g_prefs.themeSchedule); puti(L"ThemeDayFrom", g_prefs.dayFrom); puti(L"ThemeNightFrom", g_prefs.nightFrom);
    puti(L"FieldSelectAll", g_prefs.fieldSelectAll); puti(L"FieldComplete", g_prefs.fieldComplete); puti(L"FieldDomain", g_prefs.fieldDomain);
    puti(L"FieldCopyReadable", g_prefs.fieldCopyReadable); puti(L"FieldStripJs", g_prefs.fieldStripJs);
    puti(L"Suggest", g_prefs.suggest); puti(L"SuggestBookmarks", g_prefs.suggestBookmarks); puti(L"SuggestHistory", g_prefs.suggestHistory);
    puti(L"SuggestCalc", g_prefs.suggestCalc); puti(L"SuggestKeywords", g_prefs.suggestKeywords);
    puti(L"SuggestBookmarksFirst", g_prefs.suggestBookmarksFirst); puti(L"SuggestMax", g_prefs.suggestMax);
    puti(L"Theme", g_prefs.themeMode);   puti(L"AccentColor", g_prefs.accent);
    puti(L"Density", g_prefs.density);   puti(L"TabLayout", g_prefs.tabLayout);
    puti(L"Animations", g_prefs.animations); puti(L"AnimationSpeed", g_prefs.animSpeed);
    puti(L"AnimateTabs", g_prefs.animTabs);  puti(L"AnimateHover", g_prefs.animHover);
    puti(L"TabResizeDelay", g_prefs.tabResizeDelay);
    puti(L"FullUrl", g_prefs.showFullUrl);
    puti(L"CloseAlways", g_prefs.closeAlways); puti(L"NewTabPage", g_prefs.newTabMode); puti(L"NewTabFocus", g_prefs.newTabFocus);
    puti(L"StartFavorites", g_prefs.startFavorites); puti(L"StartFrequent", g_prefs.startFrequent);
    puti(L"RecordHistory", g_prefs.recordHistory); puti(L"Mica", g_prefs.mica);
    puti(L"PanelWallpaper", g_prefs.panelWallpaper); puti(L"PanelClear", g_prefs.panelClear); puti(L"PanelBlur", g_prefs.panelBlur); puti(L"Onboarded", g_prefs.onboarded);
    puti(L"JavaScript", g_prefs.js);     puti(L"Images", g_prefs.images);
    puti(L"LocalStorage", g_prefs.localStorage); puti(L"Databases", g_prefs.databases);
    puti(L"DevTools", g_prefs.devExtras); puti(L"Fullscreen", g_prefs.fullscreen);
    puti(L"WebAudio", g_prefs.webAudio);
    puti(L"AskDownloadFolder", g_prefs.askDownload); puti(L"ShowDownloads", g_prefs.downloadsPopup);
    puti(L"LoadIndicator", g_prefs.loadIndicator); puti(L"ReadyTabs", g_prefs.warmTabs);
    puti(L"PrepareNewTab", g_prefs.spareTab); puti(L"MemorySaver", g_prefs.memorySaver); puti(L"SoftwareRendering", g_prefs.softwareRendering); puti(L"PlainFrames", g_prefs.plainFrames); puti(L"FrameRate", g_prefs.frameRate); puti(L"BookmarksBar", g_prefs.bookmarksBar);
    puti(L"Sidebar", g_prefs.sidebar); puti(L"SidebarRight", g_prefs.sidebarRight); puti(L"SidebarMode", g_prefs.sidebarMode);
    puti(L"SwipeNavigation", g_prefs.swipeNav); puti(L"LinkPreview", g_prefs.linkPreview);
    puti(L"TabTearOff", g_prefs.tabTearOff);
    puti(L"MiniWindow", g_prefs.miniWindow); puti(L"MiniWindowWidth", g_prefs.miniW); puti(L"MiniWindowHeight", g_prefs.miniH);
    puti(L"MouseGestures", g_prefs.mouseGestures); puti(L"PinchZoom", g_prefs.pinchZoom); puti(L"PinchOverview", g_prefs.pinchOverview);
    puti(L"ClearOnExitHistory", g_prefs.clearExitHistory); puti(L"ClearOnExitCookies", g_prefs.clearExitCookies);
    puti(L"HideFromTrackers", g_prefs.hideFromTrackers);
    puti(L"OtherPlace", g_prefs.otherPlace); puti(L"PlaceLanguage", g_prefs.placeLanguage);
    puti(L"VpnAtStart", g_prefs.vpnStart); puti(L"VpnPlace", g_prefs.vpnPlace); put(L"VpnServer", ToWide(g_prefs.vpnServer).c_str());
    put(L"PlaceZone", ToWide(g_prefs.placeZone).c_str()); put(L"PlaceCoordinates", g_prefs.placeCoords.c_str());
    puti(L"RevokedCertificates", g_prefs.revokedCertificates); puti(L"SandboxWarningOff", g_prefs.sandboxWarningOff); puti(L"ClearOnExitCache", g_prefs.clearExitCache); puti(L"ClearOnExitDownloads", g_prefs.clearExitDownloads); puti(L"AdBlock", g_prefs.adBlock); puti(L"StripTracking", g_prefs.stripTracking); puti(L"HttpsOnly", g_prefs.httpsOnly); puti(L"DangerousSites", g_prefs.dangerousSites); puti(L"IsolateFrames", g_prefs.isolateFrames); puti(L"DarkPages", g_prefs.darkPages); puti(L"SavePasswords", g_prefs.savePasswords);
    puti(L"TranslateService", g_prefs.translateService); puti(L"TranslateTarget", g_prefs.translateTarget);
    puti(L"ReaderSize", g_prefs.readerSize); puti(L"ReaderFont", g_prefs.readerFont);
    puti(L"ReaderTheme", g_prefs.readerTheme); puti(L"ReaderWidth", g_prefs.readerWidth); puti(L"RestoreSession", g_prefs.restoreSession);
    puti(L"DefaultFont", g_prefs.defaultFont); puti(L"MinFont", g_prefs.minFont);
    puti(L"PrintMargins", g_prefs.printMargins); puti(L"PrintScale", g_prefs.printScale);
    puti(L"SleepTabs", g_prefs.sleepTabs); puti(L"SleepTabsAfter", g_prefs.sleepAfter);
    puti(L"SyncBookmarks", g_prefs.syncBookmarks);
    puti(L"SyncTabs", g_prefs.syncTabs);
    puti(L"SyncHistory", g_prefs.syncHistory);
    puti(L"SyncSettings", g_prefs.syncSettings);
    puti(L"SyncPasswords", g_prefs.syncPasswords);
    puti(L"SpellCheck", g_prefs.spellCheck);
    puti(L"AutoUpdate", g_prefs.autoUpdate);
    puti(L"PrintHeaders", g_prefs.printHeaders); puti(L"PrintBackground", g_prefs.printBackground);
    SettingsWriteLater([file = g_settingsFile, values = std::move(values)] { WriteValues(file, values); });
}
