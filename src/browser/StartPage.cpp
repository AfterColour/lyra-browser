// Lyra — стартовая страница и экран первого запуска; команды lyra://… от этих страниц.
#include "browser/StartPage.h"
#include "browser/Reader.h"
#include "browser/Wallpaper.h"
#include "ui/Glass.h"
#include "browser/Bookmarks.h"
#include "browser/ClearData.h"
#include "browser/Downloads.h"
#include "browser/Favicons.h"
#include "browser/History.h"
#include "app/Log.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Localization.h"
#include "core/QrCode.h"
#include "browser/ExtensionStore.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "sync/Sync.h"
#include "ui/Chrome.h"
#include "ui/DownloadsPopup.h"
#include "ui/LayoutMorph.h"
#include "ui/MainWindow.h"
#include "ui/Sidebar.h"
#include "ui/Theme.h"
#include "ui/Dialogs.h"
#include "ui/FullWindows.h"
#include "ui/UiLayout.h"
#include "ui/Windows.h"
#include "ui/settings/SettingsPages.h"     // kEngines
#include "ui/settings/SettingsWindow.h"

#include <bcrypt.h>
#include <functional>

static bool SystemRussian() { return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN; }

static bool SystemDark() {
    DWORD v = 1, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
        return v == 0;
    return false;
}

// Lyra's pages may give it commands (open a download, clear the history), and what they show comes
// in their address. The address therefore carries a secret of this profile: a page somebody saved
// to the disk cannot open Lyra's start page with parameters of its own. Kept between runs, so that
// "Back" in a restored tab still works.
static const std::wstring& PageKey() {
    static const std::wstring key = [] {
        wchar_t buf[64] = {};
        GetPrivateProfileStringW(L"Browser", L"PageKey", L"", buf, 64, g_settingsFile.c_str());
        std::wstring k = buf;
        if (k.size() == 32 && k.find_first_not_of(L"0123456789abcdef") == std::wstring::npos) return k;
        unsigned char b[16] = {};
        BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        k.clear();
        for (unsigned char c : b) { k += L"0123456789abcdef"[c >> 4]; k += L"0123456789abcdef"[c & 15]; }
        SettingsFlush();
        WritePrivateProfileStringW(L"Browser", L"PageKey", k.c_str(), g_settingsFile.c_str());
        return k;
    }();
    return key;
}

// Parameters every internal page reads: language, theme, accent.
static std::wstring LookParams() {
    wchar_t accent[8];
    const Color& a = g_th.accent;
    swprintf(accent, 8, L"%02X%02X%02X", a.GetR(), a.GetG(), a.GetB());
    std::wstring p = L"language=" + std::to_wstring(g_prefs.language);
    p += L"&themeMode=" + std::to_wstring(g_prefs.themeMode);
    p += L"&sysru=" + std::wstring(SystemRussian() ? L"1" : L"0");
    p += L"&sysdark=" + std::wstring(SystemDark() ? L"1" : L"0");
    p += L"&accent=" + std::wstring(accent);
    p += L"&" + L10nParams() + L"&key=" + PageKey();
    p += L"&icons=" + ToWide(UrlEncode(ToUtf8(FaviconFolderUrl())));   // cached site icons
    return p;
}

// [{"u":...,"t":...}, ...] as JSON (JsString escapes are valid JSON)
static std::wstring EntriesJson(const std::vector<HistoryEntry>& list, bool withTimes) {
    std::wstring json = L"[";
    for (size_t i = 0; i < list.size(); ++i) {
        const HistoryEntry& e = list[i];
        if (i) json += L",";
        json += L"{\"u\":" + JsString(e.url) + L",\"t\":" + JsString(e.title);
        if (withTimes) json += L",\"l\":" + std::to_wstring(e.lastVisit) + L",\"v\":" + std::to_wstring(e.visits);
        json += L"}";
    }
    return json + L"]";
}

// Bookmark importers found on this PC as [{"k":key,"n":name}] (the bookmarks page, the welcome).
static std::wstring ImportersJson() {
    std::wstring importers = L"[";
    for (auto& [key, name] : BookmarkImporters()) {
        if (importers.size() > 1) importers += L",";
        importers += L"{\"k\":" + JsString(key) + L",\"n\":" + JsString(name) + L"}";
    }
    return importers + L"]";
}

// Lyra is registered as a browser (by the installer): Windows can make it the default.
static bool RegisteredAsBrowser() {
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", L"Lyra", RRF_RT_REG_SZ,
                        nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

// Where Lyra for Android is, as a QR code for the welcome page: "<size>.<hex digits, row by row>".
static std::wstring AndroidQr() {
    const QrCode code = QrEncode("https://aftercolour.github.io/lyra-browser/#android");
    std::wstring out = std::to_wstring(code.size) + L".";
    for (size_t i = 0; i < code.dark.size(); i += 4) {
        int digit = 0;
        for (size_t k = 0; k < 4; ++k) digit = digit * 2 + (i + k < code.dark.size() && code.dark[i + k] ? 1 : 0);
        out += L"0123456789abcdef"[digit];
    }
    return out;
}

// The titles of the first `max` bookmarks in the newest folder under Bookmarks (what was just imported).
static std::wstring ImportedTitles(size_t max) {
    std::wstring json = L"[";
    size_t count = 0;
    std::function<void(long long)> walk = [&](long long folder) {
        for (const Bookmark& b : BookmarkChildren(folder)) {
            if (count >= max) return;
            if (b.folder) { walk(b.id); continue; }
            json += (count++ ? L"," : L"") + JsString(b.title.empty() ? UrlHost(b.url) : b.title);
        }
    };
    long long newest = 0;
    for (const Bookmark& b : BookmarkChildren(kBookmarksFolder)) if (b.folder) newest = std::max(newest, (long long)b.id);
    if (newest) walk(newest);
    return json + L"]";
}

// Tells the welcome page (or another one of Lyra's) something: runs `script` in it.
static void TellWelcome(unsigned long long tabId, const std::wstring& script, bool (*isPage)(const std::wstring&) = IsWelcomePageUrl) {
    int index = -1;
    TabHere t = FindTab(tabId, &index);
    if (!t || !t->page || !isPage(t->url)) return;
    WKStringRef js = WKStringCreateWithUTF8CString(ToUtf8(script).c_str());
    WKPageEvaluateJavaScriptInMainFrame(t->page, js, nullptr, nullptr);
    WKRelease(js);
}

std::wstring StartPageUrl(bool welcome) {
    std::wstring url = welcome ? WelcomePageFileUrl() : StartPageFileUrl();
    url += L"?" + LookParams();
    url += L"&layout=" + std::to_wstring(UiActive().mode);
    url += L"&density=" + std::to_wstring(g_prefs.density);
    if (GetEnvironmentVariableW(L"LYRA_PAGE_PERF", nullptr, 0)) url += L"&perf=1";   // the page's smoothness log
    url += L"&fav=" + std::wstring(g_prefs.startFavorites ? L"1" : L"0");
    url += L"&freq=" + std::wstring(g_prefs.startFrequent ? L"1" : L"0");
    if (g_prefs.startFrequent && !welcome)
        url += L"&top=" + ToWide(UrlEncode(ToUtf8(EntriesJson(HistoryTopSites(12), false))));
    if (!welcome) {
        // Favorites = the bookmarks in the Favorites folder (sub-folders are not shown).
        std::wstring favs = L"[";
        for (const Bookmark& b : BookmarkChildren(kFavoritesFolder)) {
            if (b.folder) continue;
            if (favs.size() > 1) favs += L",";
            favs += L"{\"i\":" + std::to_wstring(b.id) + L",\"u\":" + JsString(b.url) + L",\"t\":" + JsString(b.title) + L"}";
        }
        url += L"&favs=" + ToWide(UrlEncode(ToUtf8(favs + L"]")));
        // Suggestions for the Favorites widget's "Add" (the sites visited most).
        url += L"&sugg=" + ToWide(UrlEncode(ToUtf8(EntriesJson(HistoryTopSites(40), false))));
        // The widgets' layout and settings, and the wallpaper pictures (browser/Wallpaper.cpp).
        url += L"&cfg=" + ToWide(UrlEncode(ToUtf8(StartConfigJson()))) + WallpaperParams();
        url += L"&ins=" + GlassInsets(nullptr);           // (last: RefreshStartPages compares without it)
        WallpaperBingEnsure();
    }
    if (welcome) {
        LayoutMorphWarm();                                // the layouts are tried out in it: no wait at the first
        url += L"&welcome=1&anim=" + std::wstring(g_prefs.animations ? L"1" : L"0");
        url += L"&canDefault=" + std::wstring(RegisteredAsBrowser() ? L"1" : L"0");
        int engine = -1;                                 // the search engine step: which one is chosen now
        for (int i = 0; i < kEngineCount; ++i) if (g_searchEngine == kEngines[i].url) engine = i;
        url += L"&engine=" + std::to_wstring(engine);
        url += L"&importers=" + ToWide(UrlEncode(ToUtf8(ImportersJson())));
        url += L"&pm=" + std::to_wstring(ExtensionPasswordManagerChoice());   // the passwords step: what is in use now
        url += L"&sidebar=" + std::wstring(!g_prefs.sidebar ? L"2" : g_prefs.sidebarRight ? L"0" : L"1");
        wchar_t windows[8];
        const Color w = WindowsAccentColor();
        swprintf(windows, 8, L"%02X%02X%02X", w.GetR(), w.GetG(), w.GetB());
        url += L"&acc=" + std::to_wstring(g_prefs.accent) + L"&wacc=" + windows;
        url += L"&qr=" + AndroidQr();                    // the sync step: Lyra for the phone
    }
    return url;
}

static std::string ReadFileUtf8(const std::wstring& path) {
    std::string data;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return data;
    LARGE_INTEGER size = {};
    GetFileSizeEx(f, &size);
    data.resize((size_t)std::min<long long>(size.QuadPart, 8LL << 20));
    DWORD read = 0;
    if (!data.empty()) ReadFile(f, &data[0], (DWORD)data.size(), &read, nullptr);
    CloseHandle(f);
    data.resize(read);
    return data;
}

// resources\<name> (next to start.html) with `json` in place of the LYRA_DATA marker, written to
// `out`; returns the file URL of `out` (without parameters).
static std::wstring WriteGeneratedPage(const wchar_t* name, const std::wstring& out, const std::wstring& json) {
    std::wstring tpl = StartPagePath();
    tpl.replace(tpl.size() - wcslen(L"start.html"), wcslen(L"start.html"), name);
    std::string page = ReadFileUtf8(tpl);
    const std::string marker = "/*LYRA_DATA*/[]";
    const size_t at = page.find(marker);
    if (at != std::string::npos) page.replace(at, marker.size(), ToUtf8(json));
    HANDLE f = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        if (!page.empty()) WriteFile(f, page.data(), (DWORD)page.size(), &written, nullptr);
        CloseHandle(f);
    } else {
        Log("internal page: cannot write %ls", out.c_str());
    }
    wchar_t url[2084] = {};
    DWORD len = ARRAYSIZE(url);
    if (FAILED(UrlCreateFromPathW(out.c_str(), url, &len, 0))) return std::wstring();
    return url;
}

std::wstring HistoryPageUrl() {
    const std::wstring url = WriteGeneratedPage(L"history.html", HistoryPagePath(), EntriesJson(HistoryNewest(5000), true));
    return url.empty() ? url : url + L"?" + LookParams();
}

// [{"i":id,"p":parent,"f":1,"t":title,"u":url}] in tree order
static std::wstring BookmarksJson() {
    std::wstring json = L"[";
    for (const Bookmark& b : BookmarksAll()) {
        if (json.size() > 1) json += L",";
        json += L"{\"i\":" + std::to_wstring(b.id) + L",\"p\":" + std::to_wstring(b.parent);
        if (b.folder) json += L",\"f\":1";
        json += L",\"t\":" + JsString(b.title);
        if (!b.folder) json += L",\"u\":" + JsString(b.url);
        json += L"}";
    }
    return json + L"]";
}

std::wstring BookmarksPageUrl() {
    const std::wstring url = WriteGeneratedPage(L"bookmarks.html", BookmarksPagePath(), BookmarksJson());
    if (url.empty()) return url;
    return url + L"?" + LookParams() + L"&importers=" + ToWide(UrlEncode(ToUtf8(ImportersJson())));
}

static void LoadInTab(Tab& t, const std::wstring& url) {
    if (WKURLRef u = WKURLCreateWithUTF8CString(ToUtf8(url).c_str())) {
        WKPageLoadURL(t.page, u);
        WKRelease(u);
    }
}

static void RefreshHistoryPages() {
    std::wstring fresh;
    for (Tab* tp : AllTabs()) {
        Tab& t = *tp;
        if (t.state != TabState::Live || !t.page || !IsHistoryPageUrl(t.url)) continue;
        if (fresh.empty()) fresh = HistoryPageUrl();       // rewrites the file once
        if (fresh == t.url) WKPageReload(t.page);
        else LoadInTab(t, fresh);
    }
}

// Rewrites the bookmarks page (a tab restored later must not show old bookmarks) and reloads the
// open ones, except the tab `skip` (it changed itself).
static void RefreshBookmarksPages(unsigned long long skip = 0, const std::wstring& extra = L"") {
    // The page is written (bookmarks, importers) only when a tab shows it: an extension changing
    // bookmarks one by one wrote it for every change, ~25 ms each.
    std::wstring fresh;
    for (Tab* tp : AllTabs()) {
        Tab& t = *tp;
        if (t.state != TabState::Live || !t.page || !IsBookmarksPageUrl(t.url)) continue;
        if (t.id == skip) continue;
        if (fresh.empty()) fresh = BookmarksPageUrl();
        if (fresh == t.url && extra.empty()) WKPageReload(t.page);
        else LoadInTab(t, fresh + extra);
    }
}

// These pages are not for a private window: another one shows them.
static bool InOrdinaryWindow(void (*open)()) {
    if (!PrivateWindow()) return false;
    LyraWindow* w = FullWindowFor(false);
    if (!w) { MessageBeep(MB_ICONWARNING); return true; }
    WindowScope scope(w);
    MainWindowForward();
    open();
    return true;
}

void OpenBookmarks() {
    if (InOrdinaryWindow(OpenBookmarks)) return;
    for (int i = 0; i < (int)g_tabs.size(); ++i) {
        if (g_tabs[i]->state == TabState::Live && IsBookmarksPageUrl(g_tabs[i]->url)) {
            SelectTab(i);
            RefreshBookmarksPages();
            return;
        }
    }
    CreateTab(kBookmarksAlias);
}

// [{"i":id,"s":state,"n":name,"u":url,"r":received,"t":total,"a":started,"x":exists,"e":status}]
static std::wstring DownloadsJson() {
    std::wstring json = L"[";
    for (const DownloadItem& d : DownloadsList()) {
        if (json.size() > 1) json += L",";
        json += L"{\"i\":" + std::to_wstring(d.id) + L",\"s\":" + std::to_wstring((int)d.state) +
                L",\"n\":" + JsString(d.name) + L",\"u\":" + JsString(d.url) +
                L",\"r\":" + std::to_wstring(d.received) + L",\"t\":" + std::to_wstring(d.total) +
                L",\"a\":" + std::to_wstring(d.started) + L",\"x\":" + (DownloadFileExists(d) ? L"1" : L"0") +
                L",\"e\":" + JsString(DownloadStatusText(d.id)) + L"}";
    }
    return json + L"]";
}

std::wstring DownloadsPageUrl() {
    const std::wstring url = WriteGeneratedPage(L"downloads.html", DownloadsPagePath(), DownloadsJson());
    return url.empty() ? url : url + L"?" + LookParams();
}

static void IgnoreScriptResult(WKTypeRef, WKErrorRef, void*) {}

void PushDownloadsToPages() {
    std::string script;
    for (Tab* tp : AllTabs()) {
        Tab& t = *tp;
        if (t.state != TabState::Live || !t.page || !IsDownloadsPageUrl(t.url)) continue;
        if (script.empty()) script = "window.lyraDownloads && lyraDownloads(" + ToUtf8(DownloadsJson()) + ")";
        if (WKStringRef s = WKStringCreateWithUTF8CString(script.c_str())) {
            WKPageEvaluateJavaScriptInMainFrame(t.page, s, nullptr, IgnoreScriptResult);
            WKRelease(s);
        }
    }
}

void OpenDownloads() {
    if (InOrdinaryWindow(OpenDownloads)) return;
    for (int i = 0; i < (int)g_tabs.size(); ++i) {
        if (g_tabs[i]->state == TabState::Live && IsDownloadsPageUrl(g_tabs[i]->url)) {
            SelectTab(i);
            PushDownloadsToPages();
            return;
        }
    }
    CreateTab(kDownloadsAlias);
}

void OpenHistory() {
    if (InOrdinaryWindow(OpenHistory)) return;
    for (int i = 0; i < (int)g_tabs.size(); ++i) {
        if (g_tabs[i]->state == TabState::Live && IsHistoryPageUrl(g_tabs[i]->url)) {
            SelectTab(i);
            RefreshHistoryPages();
            return;
        }
    }
    CreateTab(kHistoryAlias);
}

std::wstring PrivatePageUrl() {
    return StartPageFileUrl() + L"?" + LookParams() + L"&private=1";
}

std::string ResolveNavigation(const std::wstring& input) {
    std::wstring s = TrimWs(input);
    if (_wcsicmp(s.c_str(), kStartAlias) == 0 || _wcsicmp(s.c_str(), L"lyra://start/") == 0)
        return ToUtf8(StartPageUrl());
    if (_wcsicmp(s.c_str(), kHistoryAlias) == 0 || _wcsicmp(s.c_str(), L"lyra://history/") == 0)
        return ToUtf8(HistoryPageUrl());
    if (_wcsicmp(s.c_str(), kBookmarksAlias) == 0 || _wcsicmp(s.c_str(), L"lyra://bookmarks/") == 0)
        return ToUtf8(BookmarksPageUrl());
    if (_wcsicmp(s.c_str(), kDownloadsAlias) == 0 || _wcsicmp(s.c_str(), L"lyra://downloads/") == 0)
        return ToUtf8(DownloadsPageUrl());
    return ResolveInput(s);
}

std::wstring InternalPageInstead(const Tab& t, const std::wstring& url) {
    const size_t q = url.find(L'?');
    const std::wstring query = q == std::wstring::npos ? std::wstring() : L"&" + url.substr(q + 1, url.find(L'#', q) - q - 1) + L"&";
    if (query.find(L"&key=" + PageKey() + L"&") != std::wstring::npos) return std::wstring();
    if (IsHistoryPageUrl(url)) return HistoryPageUrl();
    if (IsBookmarksPageUrl(url)) return BookmarksPageUrl();
    if (IsDownloadsPageUrl(url)) return DownloadsPageUrl();
    return t.privateTab ? PrivatePageUrl() : StartPageUrl();
}

bool LyraCommandAllowed(const std::wstring& pageUrl, const std::wstring& command, bool userGesture) {
    auto is = [&](const wchar_t* prefix) { return _wcsnicmp(command.c_str(), prefix, wcslen(prefix)) == 0; };
    if (ReaderIsReaderUrl(pageUrl)) return is(L"lyra://reader-");
    if (IsDownloadsPageUrl(pageUrl)) return is(L"lyra://downloads-open") ? userGesture : is(L"lyra://downloads");
    if (IsHistoryPageUrl(pageUrl)) return is(L"lyra://clear-data") ? userGesture : is(L"lyra://history") || is(L"lyra://favicons");
    if (IsBookmarksPageUrl(pageUrl)) return is(L"lyra://bookmarks") || is(L"lyra://favicons");
    if (IsWelcomePageUrl(pageUrl)) return is(L"lyra://setup") || is(L"lyra://welcome-") || is(L"lyra://favicons");
    if (IsStartPageUrl(pageUrl)) return is(L"lyra://start-") || is(L"lyra://go") || is(L"lyra://bookmarks") || is(L"lyra://favicons") || is(L"lyra://perf");
    return false;
}

static void ReloadStartPages(unsigned long long skip) {
    for (Tab* tp : AllTabs()) {
        WindowScope scope(tp->home);             // (the address tells where the page lies in its window)
        Tab& t = *tp;
        if (t.state != TabState::Live || !t.page || !IsStartPageUrl(t.url) || t.id == skip) continue;
        if (t.url.find(L"welcome=1") != std::wstring::npos) continue;
        const std::wstring fresh = t.privateTab ? PrivatePageUrl() : StartPageUrl();
        if (fresh != t.url) LoadInTab(t, fresh);
    }
}

// A page that changed bookmarks itself (removed, renamed, moved one) already shows the change:
// it is not reloaded, so it keeps its scroll position and search.
static unsigned long long s_quietTab = 0;

static void OnBookmarksChanged() {
    ReloadStartPages(s_quietTab);
    RefreshBookmarksPages(s_quietTab);
    InvalidateChromeAll();                       // the star in the address field
}
static const bool s_hooked = (g_bookmarksChanged = &OnBookmarksChanged, true);

// Where the page lies in the window is told to an open page by a script (ui/Glass): no reason to load it again.
static std::wstring WithoutInsets(const std::wstring& url) { return url.substr(0, url.rfind(L"&ins=")); }

void RefreshStartPages() {
    GlassRefresh();
    for (Tab* tp : AllTabs()) {
        WindowScope scope(tp->home);             // (the address tells where the page lies in its window)
        Tab& t = *tp;
        if (t.state != TabState::Live || !t.page || !IsStartPageUrl(t.url)) continue;
        if (t.url.find(L"welcome=1") != std::wstring::npos) continue;   // restyles itself as you choose
        const std::wstring fresh = t.privateTab ? PrivatePageUrl() : StartPageUrl();
        if (WithoutInsets(fresh) == WithoutInsets(t.url)) continue;
        LoadInTab(t, fresh);
    }
    RefreshHistoryPages();
    RefreshBookmarksPages();
    // The downloads page follows the look too.
    std::wstring fresh;
    for (Tab* tp : AllTabs()) {
        Tab& t = *tp;
        if (t.state != TabState::Live || !t.page || !IsDownloadsPageUrl(t.url)) continue;
        if (fresh.empty()) fresh = DownloadsPageUrl();
        if (fresh != t.url) LoadInTab(t, fresh);
    }
}

// Value of `key` in "a=1&b=x" (still URL-encoded)
static std::wstring QueryString(const std::wstring& query, const wchar_t* key) {
    const std::wstring k = std::wstring(key) + L"=";
    size_t p = 0;
    while (p < query.size()) {
        size_t e = query.find(L'&', p);
        if (e == std::wstring::npos) e = query.size();
        if (query.compare(p, k.size(), k) == 0) return query.substr(p + k.size(), e - p - k.size());
        p = e + 1;
    }
    return std::wstring();
}

// "a=1&b=2" -> value of `key`, or -1
static int QueryInt(const std::wstring& query, const wchar_t* key) {
    const std::wstring k = std::wstring(key) + L"=";
    size_t p = 0;
    while (p < query.size()) {
        size_t e = query.find(L'&', p);
        if (e == std::wstring::npos) e = query.size();
        if (query.compare(p, k.size(), k) == 0) return _wtoi(query.substr(p + k.size(), e - p - k.size()).c_str());
        p = e + 1;
    }
    return -1;
}

static long long QueryId(const std::wstring& query, const wchar_t* key) {
    const std::wstring v = QueryString(query, key);
    return v.empty() ? -1 : _wtoi64(v.c_str());
}

// lyra://bookmarks-<verb>?... from the start page or the bookmarks page.
static void HandleBookmarksCommand(unsigned long long tabId, const std::wstring& verb, const std::wstring& query) {
    const bool quiet = verb == L"remove" || verb == L"rename" || verb == L"move";
    s_quietTab = quiet ? tabId : 0;
    if (verb == L"add") {
        const long long folder = QueryId(query, L"folder");
        const long long index = QueryId(query, L"index");
        std::wstring u = UrlDecode(QueryString(query, L"u"));
        if (!u.empty()) BookmarkAdd(folder > 0 ? folder : kFavoritesFolder, UrlDecode(QueryString(query, L"t")), u, (int)index);
    } else if (verb == L"folder") {
        const long long parent = QueryId(query, L"parent");
        BookmarkAddFolder(parent > 0 ? parent : kBookmarksFolder, UrlDecode(QueryString(query, L"t")));
    } else if (verb == L"remove") {
        BookmarkRemove(QueryId(query, L"id"));
    } else if (verb == L"rename") {
        const long long id = QueryId(query, L"id");
        const std::wstring u = UrlDecode(QueryString(query, L"u"));
        if (!u.empty()) BookmarkSetUrl(id, u);
        BookmarkRename(id, UrlDecode(QueryString(query, L"t")));
    } else if (verb == L"move") {
        BookmarkMove(QueryId(query, L"id"), QueryId(query, L"folder"), (int)QueryId(query, L"index"));
    } else if (verb == L"export") {
        // Save As, then the page says how many were written.
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t name[64];
        swprintf_s(name, L"bookmarks_%04u_%02u_%02u.html", st.wYear, st.wMonth, st.wDay);
        const std::wstring path = PickSaveFile(g_hWnd, Tr(L"Export bookmarks", L"Экспорт закладок"), name,
                                               Tr(L"Bookmarks file (HTML)", L"Файл закладок (HTML)"), L"*.html;*.htm", L"html");
        if (path.empty()) return;
        const int n = BookmarkExportHtml(path);
        int index = -1;
        if (TabHere t = FindTab(tabId, &index)) LoadInTab(*t, BookmarksPageUrl() + L"&exported=" + std::to_wstring(n));
    } else if (verb == L"import" && QueryString(query, L"from") == L"html") {
        const std::wstring path = PickOpenFile(g_hWnd, Tr(L"Import bookmarks", L"Импорт закладок"),
                                               Tr(L"Bookmarks file (HTML)", L"Файл закладок (HTML)"), L"*.html;*.htm");
        if (path.empty()) return;
        const int n = BookmarkImportHtml(path);
        int index = -1;
        if (TabHere t = FindTab(tabId, &index)) LoadInTab(*t, BookmarksPageUrl() + L"&imported=" + std::to_wstring(n));
    } else if (verb == L"import") {
        const int n = BookmarkImport(UrlDecode(QueryString(query, L"from")));
        // The page that asked shows how many came in.
        int index = -1;
        if (TabHere t = FindTab(tabId, &index)) LoadInTab(*t, BookmarksPageUrl() + L"&imported=" + std::to_wstring(n));
    } else if (verb == L"favs") {
        // The start page used to keep Favorites itself: it hands them over once (t=..&u=.. pairs).
        std::vector<std::pair<std::wstring, std::wstring>> list;
        std::wstring title;
        size_t p = 0;
        while (p < query.size()) {
            size_t e = query.find(L'&', p);
            if (e == std::wstring::npos) e = query.size();
            if (query.compare(p, 2, L"t=") == 0) title = UrlDecode(query.substr(p + 2, e - p - 2));
            else if (query.compare(p, 2, L"u=") == 0) { list.emplace_back(title, UrlDecode(query.substr(p + 2, e - p - 2))); title.clear(); }
            p = e + 1;
        }
        BookmarkReplaceFavorites(list);
    }
    s_quietTab = 0;
}

void HandleLyraUrl(unsigned long long tabId, const std::wstring& url) {
    Log("lyra url: %ls", url.c_str());
    const size_t q = url.find(L'?');
    std::wstring command = url.substr(0, q), query = q == std::wstring::npos ? L"" : url.substr(q + 1);
    while (!command.empty() && command.back() == L'/') command.pop_back();
    CharLowerBuffW(&command[0], (DWORD)command.size());

    if (command.rfind(L"lyra://reader-", 0) == 0) {    // the reader page's close button and Aa panel
        ReaderLyraUrl(tabId, command, query);
        return;
    }
    if (command == L"lyra://settings") {
        ShowSettingsWindow();
        return;
    }
    if (command == L"lyra://favicons") {             // the start page lists sites without a cached icon
        size_t p = 0;
        while (p < query.size()) {
            size_t e = query.find(L'&', p);
            if (e == std::wstring::npos) e = query.size();
            if (query.compare(p, 2, L"u=") == 0) FaviconFor(UrlDecode(query.substr(p + 2, e - p - 2)));
            p = e + 1;
        }
        return;
    }
    if (command == L"lyra://history") {
        OpenHistory();
        return;
    }
    if (command == L"lyra://bookmarks") {
        OpenBookmarks();
        return;
    }
    if (command == L"lyra://downloads") {
        OpenDownloads();
        return;
    }
    if (command.compare(0, 17, L"lyra://downloads-") == 0) {
        const std::wstring verb = command.substr(17);
        const std::wstring idText = QueryString(query, L"id");
        const long long id = idText.empty() ? 0 : _wtoi64(idText.c_str());
        if (verb == L"open") DownloadOpen(id);
        else if (verb == L"show") DownloadShowInFolder(id);
        else if (verb == L"cancel") DownloadCancel(id);
        else if (verb == L"retry") DownloadRetry(id);
        else if (verb == L"remove") DownloadRemove(id);
        else if (verb == L"clear") DownloadsClear();
        else if (verb == L"folder") OpenDownloadsFolder();
        return;
    }
    if (command.compare(0, 17, L"lyra://bookmarks-") == 0) {
        HandleBookmarksCommand(tabId, command.substr(17), query);
        return;
    }
    if (command == L"lyra://history-remove") {
        HistoryRemove(UrlDecode(QueryString(query, L"url")));
        HistorySave();
        return;                                  // the page already hid the row
    }
    if (command == L"lyra://clear-data") {           // the history page's "Clear..."
        const std::wstring what = L"," + QueryString(query, L"what") + L",", range = QueryString(query, L"range");
        auto has = [&](const wchar_t* kind) { return what.find(L"," + std::wstring(kind) + L",") != std::wstring::npos; };
        if (range.size() != 1 || range[0] < L'0' || range[0] >= L'0' + (int)ClearDataRanges().size()) return;
        ClearDataChoice c;
        c.range = range[0] - L'0';
        c.history = has(L"history");
        c.cookies = has(L"cookies");
        c.cache = has(L"cache");
        c.downloads = has(L"downloads");
        c.permissions = has(L"permissions");
        c.passwords = has(L"passwords");
        if (!ClearDataConfirmPasswords(g_hWnd, c)) {
            TellWelcome(tabId, L"lyraClearCancelled()", IsHistoryPageUrl);
            return;
        }
        ClearBrowsingData(c, []() { if (!g_closing) RefreshHistoryPages(); });
        return;
    }
    if (command == L"lyra://perf") {                 // the page's smoothness log (resources/start.html)
        Log("page frames: %ls", query.c_str());
        return;
    }
    if (command == L"lyra://start-save") {           // the start page's layout changed
        StartConfigSave(ToUtf8(UrlDecode(QueryString(query, L"cfg"))));
        WallpaperBingEnsure();
        return;
    }
    if (command == L"lyra://start-wallpaper-file") { // "Your own picture": the file dialog
        if (WallpaperPickFile()) {
            int index = -1;
            if (TabHere t = FindTab(tabId, &index)) LoadInTab(*t, StartPageUrl() + L"&picked=1");
        }
        return;
    }
    if (command == L"lyra://go") {                   // the search widget: like typing into the address field
        const std::wstring text = UrlDecode(QueryString(query, L"q"));
        int index = -1;
        if (!text.empty())
            if (TabHere t = FindTab(tabId, &index)) LoadInTab(*t, ToWide(ResolveInput(text)));
        return;
    }
    if (command == L"lyra://welcome-import") {        // the welcome's bookmarks step
        const std::wstring from = UrlDecode(QueryString(query, L"from"));
        const int n = BookmarkImport(from);
        TellWelcome(tabId, L"welcomeImported(" + JsString(from) + L"," + std::to_wstring(n) + L"," + (n > 0 ? ImportedTitles(8) : L"[]") + L")");
        return;
    }
    if (command == L"lyra://welcome-sync") { OpenSyncSettings(); return; }
    if (command == L"lyra://welcome-syncstate") {    // asked for again when the page gets the focus back
        TellWelcome(tabId, SyncOn() ? L"welcomeSync(true)" : L"welcomeSync(false)");
        return;
    }
    if (command != L"lyra://setup") return;
    if (QueryInt(query, L"defaultBrowser") == 1)    // Windows decides; this opens Lyra's page in Default apps
        ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps?registeredAppUser=Lyra", nullptr, nullptr, SW_SHOWNORMAL);

    auto pick = [&](const wchar_t* key, int& field, int maxValue) {
        const int v = QueryInt(query, key);
        if (v >= 0 && v <= maxValue) field = v;
    };
    const int oldLanguage = g_prefs.language;
    const int oldTheme = g_prefs.themeMode, oldLayout = g_prefs.tabLayout, oldDensity = g_prefs.density;
    const int oldAccent = g_prefs.accent;
    const bool oldSavePasswords = g_prefs.savePasswords;
    bool sidebarChanged = false;
    pick(L"language", g_prefs.language, kUiLangCount);
    pick(L"themeMode", g_prefs.themeMode, 2);
    pick(L"layout", g_prefs.tabLayout, 2);
    pick(L"density", g_prefs.density, 2);
    pick(L"accent", g_prefs.accent, kAccentCount - 1);
    if (oldLayout != g_prefs.tabLayout && !UiActiveIsBuiltin()) UiSelectBuiltin(g_prefs.tabLayout);
    const int fav = QueryInt(query, L"fav");
    if (fav >= 0) g_prefs.startFavorites = fav != 0;
    const int freq = QueryInt(query, L"freq");
    if (freq >= 0) g_prefs.startFrequent = freq != 0;
    // The tab layout step's sidebar choice: 0 on the right, 1 on the left, 2 off.
    const int side = QueryInt(query, L"sidebar");
    if (side >= 0 && side <= 2) {
        const bool on = side != 2, right = side == 2 ? g_prefs.sidebarRight : side == 0;
        if (on != g_prefs.sidebar || right != g_prefs.sidebarRight) {
            g_prefs.sidebar = on;
            g_prefs.sidebarRight = right;
            sidebarChanged = true;
        }
    }
    const int engine = QueryInt(query, L"engine");     // the welcome's search engine step
    if (engine >= 0 && engine < kEngineCount) g_searchEngine = kEngines[engine].url;
    // The passwords step: Lyra's own saving only with Lyra chosen; an extension is added (asking first)
    // when the step is left with it chosen.
    const int pm = QueryInt(query, L"pm");
    if (pm == 0 || pm == 3) g_prefs.savePasswords = pm == 0;
    if (QueryInt(query, L"pmInstall") == 1 && pm >= 0 && pm <= 3) ExtensionSetPasswordManager(pm);
    const bool done = QueryInt(query, L"done") == 1;
    if (done) g_prefs.onboarded = true;
    SaveSettings();

    // The window's look only when it changed: ApplyChromeSettings dissolves the whole window, and the
    // welcome sends every choice here (a search engine or password manager clicked made it stutter).
    // Only what changed: a new theme dissolves in the frame alone (the welcome spreads its new paper
    // itself), a new layout moves the parts. Both at once lay over each other and the page stuttered.
    const bool look = oldTheme != g_prefs.themeMode || oldAccent != g_prefs.accent;
    if (look) ApplyTheme(ResolveDark(), true, false);
    if (oldLayout != g_prefs.tabLayout || oldDensity != g_prefs.density || oldLanguage != g_prefs.language) {
        ApplyChromeSettings();
    } else if (look) {
        InvalidateChromeAll();
    } else if (oldSavePasswords != g_prefs.savePasswords && g_hWnd) {
        InvalidateChromeAll();                      // (the key in the address field)
    }
    if (sidebarChanged) {                           // the page slides aside for it
        EachWindow([] { if (g_hWnd) LayoutMorphBegin(); });
        SidebarSettingsChanged();
        EachWindow([] { if (g_hWnd) LayoutMorphGo(); });
    }
    if (oldLanguage != g_prefs.language) {
        SettingsLanguageChanged();
        EachWindow([] { InvalidateRect(g_hWnd, nullptr, FALSE); });
    }
    if (done) {
        int index = -1;
        if (TabHere t = FindTab(tabId, &index)) {
            if (WKURLRef u = WKURLCreateWithUTF8CString(ToUtf8(StartPageUrl()).c_str())) {
                WKPageLoadURL(t->page, u);
                WKRelease(u);
            }
        }
    }
}
