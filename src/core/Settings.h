// Lyra — настройки браузера: значения, загрузка и сохранение settings.ini, пути профиля.
#pragma once

#include "common/Platform.h"

extern std::wstring g_settingsDir, g_settingsFile;

constexpr int kAccentLyra = 9;         // Lyra's own accent colour among kAccents (below): the one a new profile has

extern double g_zoom;
extern std::wstring g_homePage;
extern std::wstring g_searchEngine;
extern std::wstring g_downloadDir;      // Settings > Downloads; empty = the Windows Downloads folder
extern std::wstring g_activeTheme;     // the custom theme that is on (browser/CustomThemes.cpp); empty: Lyra's own look
extern std::wstring g_dayTheme, g_nightTheme;   // the theme schedule: a custom theme's id, or ":light" / ":dark" (Lyra's own)
extern std::wstring g_ctrlEnterSuffix;  // what Ctrl+Enter adds to a word in the address field (".com")
extern std::wstring g_preferredCamera;  // the camera / microphone chosen last in the permission bubble (device UIDs;
extern std::wstring g_preferredMic;     // empty or missing: the system's default one)
extern std::wstring g_printPrinter;     // the printer chosen last in the print preview (empty: the Windows default)

struct Prefs {
    int  language = 0;           // 0 as in Windows, else 1 + index into kUiLangs (1 English, 2 Russian)
    int  themeMode = 0;          // 0 system, 1 light, 2 dark
    int  accent = kAccentLyra;   // index into kAccents (0 = the Windows accent colour)
    int  density = 0;            // toolbar size: 0 compact, 1 normal, 2 large
    int  tabLayout = 0;          // index into the built-in layouts (ui/UiLayout, kBuiltinLayouts)
    // Parts of the window that hide until the pointer comes to the window's edge (ui/AutoHide)
    bool autoHide = false;
    int  autoHideParts = 0;      // 0 all, 1 address field and bookmarks, 2 vertical tab list, 3 bookmarks bar
    bool autoHideFull = true;    // always in full screen (F11)
    // Theme schedule (ui/ThemeSchedule): 0 off, 1 with Windows' light and dark, 2 by the time of day
    int  themeSchedule = 0;
    int  dayFrom = 7 * 60, nightFrom = 21 * 60;   // minutes after midnight
    // Address field (Settings > Address bar)
    bool fieldSelectAll = true;      // a click selects the whole address
    bool fieldComplete = true;       // Enter opens the known page whose address begins like the text
    bool fieldDomain = true;         // the site's name stands out from the rest of the address
    bool fieldCopyReadable = false;  // copied addresses with readable letters instead of %D0%..
    bool fieldStripJs = true;        // "javascript:" is dropped from pasted text
    bool suggest = true;             // the list under the field while typing
    bool suggestBookmarks = true, suggestHistory = true, suggestCalc = true, suggestKeywords = true;
    bool suggestBookmarksFirst = true;
    int  suggestMax = 8;             // rows at most
    // Animations (Settings > Animations)
    bool animations = true;      // master switch
    int  animSpeed = 100;        // percent: 200 = twice as fast
    bool animTabs = true;        // tabs slide / grow instead of jumping
    bool animHover = true;       // hover highlights fade in and out
    int  tabResizeDelay = 350;   // ms after the mouse leaves the tab strip before tabs widen again (0 = never wait)
    bool showFullUrl = false;
    bool closeAlways = false;
    bool startFavorites = true;  // start page shows Favorites
    bool startFrequent = false;  // start page shows frequently visited sites
    bool recordHistory = true;
    bool panelWallpaper = false; // the start page's wallpaper behind the panels instead (ui/Glass)
    int  panelClear = 55;        // ... how much of it shows, %
    int  panelBlur = 16;         // ... its blur, px
    bool mica = true;            // Windows 11 Mica behind the tab strip and toolbar   // remember visited pages (Settings > Privacy)
    bool onboarded = false;      // the first-run welcome screen was completed
    int  newTabMode = 0;         // 0 start page, 1 blank page, 2 home page
    bool newTabFocus = true;     // a new tab (start or blank page) puts the caret in the address field
    bool askDownload = false;    // Save As dialog for every download (Settings > Downloads)
    bool downloadsPopup = true;  // show the downloads list when a download starts
    int  loadIndicator = 0;      // page loading in the address field: 0 glowing line, 1 fill (Safari)
    int  warmTabs = 2;           // recently used tabs kept rendered for instant switching (0..4)
    bool spareTab = true;
    bool plainFrames = false;       // the page's frames are copied to the window: with a driver that never shows the others (app/GraphicsWatch.cpp)
    bool softwareRendering = false; // pages drawn without the graphics card (app/Environment.cpp)
    bool memorySaver = true;     // idle WebKit processes give their memory back (browser/MemorySaver.cpp)        // a start page is prepared in the background for the next new tab
    bool tabTearOff = true;        // a tab dragged away from the tab list gets a window of its own
    bool miniWindow = false;       // links from other programs open in a small window (ui/MiniWindow)
    int  miniW = 920, miniH = 680; // its last size, at 100 % scale
    bool linkPreview = true;       // Alt+click on a link opens it in a floating card (ui/LinkPreview)
    bool mouseGestures = true;     // right button held + a stroke: back, forward, reload, close (ui/MouseGestures)
    bool swipeNav = true;          // two-finger swipe on a touchpad goes back / forward (ui/SwipeNav)
    bool pinchZoom = true;         // pinching on a touchpad zooms the page (browser/Touchpad)
    bool pinchOverview = true;     // fingers together on a page at 100 %: the tab overview (ui/Overview)
    bool sidebar = true;           // the sidebar's strip of icons beside the page (ui/Sidebar)
    bool sidebarRight = true;      // on the right (Edge) or the left (Vivaldi)
    int  sidebarMode = 0;          // 0 beside the page, 1 over the page, 2 auto-hide, 3 on hover (ui/Sidebar)
    bool bookmarksBar = false;   // the bookmarks bar under the toolbar (ui/BookmarksBar)
    int  frameRate = 2;          // pages' frame rate: 0 the display's, 1 about 60 fps, 2 about 60 on battery
    bool restoreSession = true;  // reopen the last session's tabs at startup (always after a crash)
    // Reader view: text size (px), 0 sans / 1 serif, 0 auto / 1 light / 2 sepia / 3 dark, 0 narrow / 1 normal / 2 wide
    int  readerSize = 19, readerFont = 1, readerTheme = 0, readerWidth = 1;
    int  translateService = 0;   // 0 Google (no key), 1 DeepL (own API key)
    int  translateTarget = 0;    // index into TranslateLanguages(); 0 = Lyra's language
    bool savePasswords = true;   // offer to save passwords and fill them in (browser/Passwords.cpp)
    // Cleared when Lyra closes (Settings > Privacy): visited pages, cookies and site data, cache, the downloads list.
    bool clearExitHistory = false, clearExitCookies = false, clearExitCache = false, clearExitDownloads = false;
    bool adBlock = true;         // block ads and trackers (Settings > Privacy, browser/AdBlock.cpp)
    int  darkPages = 0;          // dark theme for sites: 0 off, 1 with Lyra's dark theme, 2 always (browser/DarkPages)
    bool hideFromTrackers = true; // no cookies for other sites' content, a changed fingerprint, GPC (browser/TrackingProtection)
    bool otherPlace = false;     // sites are told another place (browser/Location): coordinates, time zone
    std::string placeZone = "Europe/Amsterdam";   // which one of resources\places.json
    std::wstring placeCoords;    // coordinates typed by hand, or empty
    bool placeLanguage = false;  // ...and its language
    std::string vpnServer;       // the chosen server (browser/Vpn), its id in vpn.dat
    bool vpnStart = false;       // the VPN goes on with Lyra
    bool vpnPlace = true;        // while it is on, sites are told the place of its server
    bool stripTracking = true;   // utm_*, fbclid, gclid ... dropped from opened and copied links (core/CleanUrl)
    bool httpsOnly = true;       // http:// pages open as https://, with a warning before plain HTTP (browser/SiteWarnings)
    bool revokedCertificates = true;  // look pages' certificates up in the issuers' revocation lists (browser/Revocation)
    bool sandboxWarningOff = false;   // "Don't show again" (app/SandboxCheck)
    bool dangerousSites = true;  // warn before phishing sites on the downloaded list (browser/DangerousSites)
    bool isolateFrames = false;  // frames of other sites in processes of their own, from the next start (browser/WebContext)
    bool js = true, images = true, localStorage = true, databases = true;
    bool devExtras = true, fullscreen = true, webAudio = true;
    int  defaultFont = 16, minFont = 0;
    // Print preview (ui/PrintPreview.cpp): margins 0 default / 1 minimum / 2 none / 3 wide,
    // scale in percent, header and footer, background colours and images
    int  printMargins = 0, printScale = 100;
    // Sleeping tabs (browser/TabSleep.cpp): on/off, after 0 5 / 1 15 / 2 30 / 3 60 / 4 120 minutes
    bool sleepTabs = true;
    bool autoUpdate = true;         // look for updates once a day and install them on restart
    bool syncBookmarks = true, syncTabs = true;   // what the synchronization takes along (sync/Sync)
    bool syncHistory = false, syncSettings = false, syncPasswords = false;
    bool spellCheck = true;         // underline misspelled words in text fields (Windows dictionaries)
    int  sleepAfter = 2;
    bool printHeaders = false, printBackground = false;
};
extern Prefs g_prefs;

// Entry 0 is a placeholder for the accent colour chosen in Windows (see WindowsAccentColor).
struct AccentDef { const wchar_t* name; BYTE r, g, b; };
static const AccentDef kAccents[] = {
    { L"Windows accent", 0, 103, 192 },
    { L"Blue", 10, 124, 255 },  { L"Purple", 122, 82, 204 }, { L"Pink", 194, 56, 158 },
    { L"Red", 209, 52, 56 },    { L"Orange", 194, 94, 10 },  { L"Yellow", 154, 123, 0 },
    { L"Green", 44, 138, 62 },  { L"Graphite", 105, 112, 122 },
    { L"Indigo", 84, 98, 181 },          // kAccentLyra: of the welcome and the website
};
constexpr int kAccentCount = (int)(sizeof(kAccents) / sizeof(kAccents[0]));

void InitPaths();
void LoadSettings();
void SaveSettings();
// Writes to settings.ini that must not hold up the window go through here, in order.
void SettingsWriteLater(std::function<void()> write);
void SettingsFlush();                // waits until they are in the file (closing, before another process reads it)
