// Lyra — общие константы: размеры, идентификаторы, сообщения окна, команды меню.
#pragma once

#include "common/Platform.h"

// Sizes of the window chrome depend on the toolbar size setting: see ChromeDims in ui/Chrome.h.
namespace metrics {
constexpr int kMaxTabs = 500;            // in a workspace; tabs brought back or moved there may be more
}  // namespace metrics

constexpr int   ID_URL_EDIT = 1001;
constexpr UINT_PTR TIMER_UI = 1;
constexpr UINT_PTR TIMER_TAB_UNFREEZE = 2;   // tabs may widen again after a close (see FreezeTabWidths)
constexpr UINT_PTR TIMER_SPARE_TAB = 3;      // prepare the next new tab in the background (see PrepareSpareTab)
constexpr UINT_PTR TIMER_SPLIT_COVER = 6;    // split view: the divider picture waits for the halves, then fades
constexpr UINT_PTR TIMER_SPLIT_REPAINT = 5;  // split view: both halves draw again after a resize (see SplitView)
constexpr UINT_PTR TIMER_EXIT_CLEAR = 8;      // closing: data clearing took too long, close anyway
constexpr UINT_PTR TIMER_UPDATE = 7;          // look for an update (app/Updater.cpp)
constexpr UINT_PTR TIMER_UPDATE_PROGRESS = 11;  // an update downloads: its percentage (app/Updater.cpp)
constexpr UINT_PTR TIMER_LAUNCH_WATCH = 9;    // 20 s after the start: are the engine processes there? (app/LaunchCheck.cpp)
constexpr UINT_PTR TIMER_GRAPHICS_WATCH = 10; // do the pages reach the screen? (app/GraphicsWatch.cpp)
constexpr UINT_PTR TIMER_TAB_PICTURE = 0x7E1;   // the tab's picture for the next switch, once nothing moves (see TabTransition)
constexpr UINT_PTR TIMER_TRANSITION = 4;     // the tab switch cover fades (see TabTransition)

// Display name used in the window title, dialogs and the About page.
static const wchar_t kAppName[] = L"Lyra";
// The project on GitHub. SUPPORT.md lists the ways to support Lyra (donations among them): the
// links are changed there, without a new version of Lyra.
static const wchar_t kRepoUrl[] = L"https://github.com/AfterColour/lyra-browser";
static const wchar_t kSupportUrl[] = L"https://github.com/AfterColour/lyra-browser/blob/main/SUPPORT.md";
static const wchar_t kIssuesUrl[] = L"https://github.com/AfterColour/lyra-browser/issues";

// Appended to WebKit's standard Windows user agent. Without a "Version/... Safari/..."
// token many sites (Google, YouTube, ...) treat the browser as unknown and serve a
// degraded page. This is the same token GNOME Web / WebKitGTK use.
static const char kUserAgentAppName[] = "Version/26.0 Safari/605.1.15";

// Work that must not run inside a WebKit callback is posted back to the main window.
// wParam = tab id.
constexpr UINT WM_APP_CLOSE_TAB    = WM_APP + 1;   // window.close() from a page
constexpr UINT WM_APP_TAB_CRASHED  = WM_APP + 2;   // lParam = WKProcessTerminationReason
constexpr UINT WM_APP_ANIM_FRAME   = WM_APP + 3;   // next animation frame (posted once per display refresh)
constexpr UINT WM_APP_FAVICON      = WM_APP + 5;   // a site icon download finished; lParam see Favicons.cpp
constexpr UINT WM_APP_PRINT        = WM_APP + 8;   // window.print(); wParam tab id
constexpr UINT WM_APP_TRANSLATE    = WM_APP + 13;
constexpr UINT WM_APP_SPLIT_FOCUS  = WM_APP + 15;  // a click into the other half of the split view; wParam tab id
constexpr UINT WM_APP_CONTEXT_MENU = WM_APP + 14;  // a Lyra item of a page's context menu was chosen; wParam its tag  // a translation batch came back; lParam see Translate.cpp
constexpr UINT WM_APP_PIP          = WM_APP + 12;  // a page asked for picture-in-picture; wParam tab id, lParam 1 enter / 0 exit
constexpr UINT WM_APP_MEDIA        = WM_APP + 11;  // a media key / Windows media flyout button; wParam see SystemMedia.h
constexpr UINT WM_APP_TRAY         = WM_APP + 9;   // the notifications tray icon (Permissions.cpp)
constexpr UINT WM_APP_GEO          = WM_APP + 10;  // a location fix arrived; lParam see Permissions.cpp
constexpr UINT WM_APP_TAB_PICTURE  = WM_APP + 73;  // a tab's picture was taken on another thread; lParam see TabTransition.cpp
constexpr UINT WM_APP_ADBLOCK      = WM_APP + 7;   // a filter list was converted; lParam see AdBlock.cpp
constexpr UINT WM_APP_TAB_PAINTED  = WM_APP + 6;   // a switched-to tab has drawn; wParam tab id (TabTransition)
constexpr UINT WM_APP_WALLPAPER    = WM_APP + 18;  // the picture of the day arrived: start pages show it
constexpr UINT WM_APP_UPDATE       = WM_APP + 17;  // the update state changed (app/Updater.cpp)
constexpr UINT WM_APP_WEBAUTHN     = WM_APP + 26;  // a passkey request finished; lParam see browser/WebAuthn.cpp
constexpr UINT WM_APP_GLASS        = WM_APP + 32;  // the wallpaper for the panels was read (ui/Glass.cpp)
constexpr UINT WM_APP_USER_CHECK   = WM_APP + 34;  // Windows Hello has answered (app/UserCheck.cpp)
constexpr UINT WM_APP_SYNC         = WM_APP + 33;  // a step of the synchronization is done (sync/Sync.cpp)
constexpr UINT WM_APP_WEBAPP       = WM_APP + 31;  // a site told its name and icon; lParam see browser/WebApps.cpp
constexpr UINT WM_APP_REVOCATION    = WM_APP + 29;  // certificates were looked up; lParam see browser/Revocation.cpp
constexpr UINT WM_APP_SANDBOX       = WM_APP + 30;  // an engine process runs without the sandbox (app/SandboxCheck.cpp)
constexpr UINT WM_APP_LINK_PREVIEW = WM_APP + 28;  // Alt+click on a link (ui/LinkPreview); lParam new std::wstring* (the link)
constexpr UINT WM_APP_SCREEN_SHARE = WM_APP + 27;  // a page asked to share the screen: show the picker (Permissions.cpp)
constexpr UINT WM_APP_SWIPE_PAINTED = WM_APP + 25; // swiping: the new page has drawn under the picture; wParam tab id (ui/SwipeNav)
constexpr UINT WM_APP_VPN          = WM_APP + 0x60;  // the VPN connected, or lost its server; see browser/Vpn.cpp
constexpr UINT WM_APP_PROXY        = WM_APP + 24;  // the Windows proxy setting changed; lParam see browser/SystemProxy.cpp
constexpr UINT WM_APP_PREVIEWS     = WM_APP + 23;  // small copies of pictures are ready (ui/Previews.cpp)
constexpr UINT WM_APP_DNR          = WM_APP + 22;  // an extension's network rules were converted (browser/Extensions.cpp)
constexpr UINT WM_APP_EXT_INSTALL  = WM_APP + 21;  // an extension was downloaded; lParam see browser/ExtensionStore.cpp
constexpr UINT WM_APP_THEME        = WM_APP + 20;  // a theme was downloaded; wParam ok, lParam new std::wstring* (the .zip)
constexpr UINT WM_APP_PAGE_MENU    = WM_APP + 19;  // a page's context menu is ready to be shown (browser/ContextMenu.cpp)
constexpr UINT WM_APP_OPEN_URL     = WM_APP + 16;  // a second Lyra.exe handed over a URL; lParam new std::wstring*
// WM_COPYDATA tag of that hand-over (main.cpp -> MainWindow.cpp): 'LYRA'
constexpr WPARAM kCloseLastTab = 2;                 // WM_CLOSE: its last tab closed or went to another window
constexpr WPARAM kCloseByUser = 1;                  // WM_CLOSE: the user closed the main window (or its last tab)
constexpr ULONG_PTR kOpenUrlCopyData = 0x4C595241;
constexpr ULONG_PTR kOpenAppCopyData = 0x4C595242;   // the same for "--app=<id>" (browser/WebApps)
constexpr UINT WM_APP_LYRA_URL     = WM_APP + 4;   // a start page asked for lyra://...; wParam tab id, lParam new std::wstring*

enum Cmd {
    CMD_NEWTAB = 301, CMD_CLOSETAB, CMD_COPYURL,
    CMD_ZOOMIN, CMD_ZOOMOUT, CMD_ZOOMRESET, CMD_SETHOME, CMD_SETTINGS,
    CMD_REOPENTAB, CMD_DEVTOOLS, CMD_HISTORY, CMD_BOOKMARKS, CMD_BOOKMARK_PAGE, CMD_DOWNLOADS, CMD_ADBLOCK_SITE, CMD_FIND, CMD_PRINT, CMD_PASSWORDS, CMD_NEWPRIVATE, CMD_PIP, CMD_READER, CMD_TRANSLATE, CMD_PALETTE, CMD_SPLIT, CMD_UPDATE, CMD_TABSEARCH, CMD_SCREENSHOT, CMD_BOOKMARKSBAR, CMD_SIDEBAR, CMD_READINGLIST, CMD_CUSTOMIZE, CMD_BOOKMARK_ALL, CMD_QRCODE, CMD_DARKSITE, CMD_FULLWINDOW, CMD_OVERVIEW, CMD_SITELOOK, CMD_NEWWINDOW,
    CMD_LAST = CMD_NEWWINDOW                 // the end of the range WM_COMMAND takes as a command
};
