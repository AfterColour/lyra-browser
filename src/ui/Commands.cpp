// Lyra — команды браузера, горячие клавиши и меню «Ещё».
#include "browser/EdgeTabs.h"
#include "browser/SiteZoom.h"
#include "ui/FullWindows.h"
#include "ui/Overview.h"
#include "ui/Commands.h"
#include "ui/FullScreen.h"
#include "browser/Translate.h"
#include "browser/Reader.h"
#include "browser/PictureInPicture.h"
#include "ui/settings/SettingsPages.h"
#include "browser/AdBlock.h"
#include "ui/FindBar.h"
#include "ui/Print.h"
#include "browser/StartPage.h"
#include "core/CleanUrl.h"
#include "core/Url.h"
#include "core/Localization.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Settings.h"
#include "ui/AddressBar.h"
#include "ui/BookmarkPopup.h"
#include "ui/Chrome.h"
#include "ui/AutoHide.h"
#include "ui/Customize.h"
#include "browser/Workspaces.h"
#include "ui/CommandPalette.h"
#include "ui/Screenshot.h"
#include "ui/LookPanel.h"
#include "ui/QrPopup.h"
#include "browser/DarkPages.h"
#include "ui/Dialogs.h"
#include "browser/Bookmarks.h"
#include "app/Log.h"
#include "ui/BookmarksBar.h"
#include "sync/Sync.h"
#include "ui/Sidebar.h"
#include "browser/SplitView.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/Shortcuts.h"
#include "ui/Theme.h"
#include "ui/TabTransition.h"
#include "ui/settings/SettingsWindow.h"
#include "app/Updater.h"
#include "ui/ProfilesUi.h"
#include "ui/Windows.h"

static void ShowWebInspector();

static void ShowWebInspector() {
    Tab* t = ActiveTab();
    if (!t || !t->page) return;
    if (g_prefs.devExtras && EdgeTabInspect()) return;
    if (!g_prefs.devExtras) {
        MessageDialog(g_hWnd, Tr(L"Developer tools are turned off. Turn them on in Settings \x2192 Webpages.", L"Инструменты разработчика выключены. Включите их в «Настройки \x2192 Веб-страницы»."),
                    kAppName, MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (WKInspectorRef insp = WKPageGetInspector(t->page)) WKInspectorShow(insp);
}

void SetZoom(double z) {
    z = std::round(z * 100.0) / 100.0;
    g_zoom = std::max(0.25, std::min(5.0, z));
    SiteZoomDefaultChanged();            // (sites with their own zoom keep it)
    SaveSettings();
}

void GoBack()    { if (Tab* t = ActiveTab()) if (!EdgeTabGoBack(*t) && WKPageCanGoBack(t->page))    WKPageGoBack(t->page); }

void GoForward() { if (Tab* t = ActiveTab()) if (!EdgeTabGoForward(*t) && WKPageCanGoForward(t->page)) WKPageGoForward(t->page); }

void ReloadActive(bool stopIfLoading) {
    Tab* t = ActiveTab();
    if (!t || EdgeTabReload(*t, stopIfLoading && t->loading)) return;
    if (stopIfLoading && t->loading) WKPageStopLoading(t->page);
    else WKPageReload(t->page);
}

void CopyToClipboard(const std::wstring& s) {
    if (!OpenClipboard(g_hWnd)) return;
    EmptyClipboard();
    size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (h) {
        memcpy(GlobalLock(h), s.c_str(), bytes);
        GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
}

// Every tab of the open workspace that has a web address, into a new folder in Bookmarks.
// Private tabs stay out: they leave nothing behind on purpose.
static void BookmarkAllTabs() {
    std::vector<std::pair<std::wstring, std::wstring>> pages;
    for (int i = 0; i < WsTabEnd() && i < (int)g_tabs.size(); ++i) {
        const Tab& t = *g_tabs[i];
        if (t.privateTab) continue;
        const std::wstring url = ReaderShownUrl(t.url);
        if (!CanBookmark(url)) continue;
        pages.push_back({ t.title.empty() ? url : t.title, url });
    }
    if (pages.empty()) { MessageBeep(MB_ICONWARNING); return; }
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t date[32];
    swprintf_s(date, L"%02u.%02u.%04u", st.wDay, st.wMonth, st.wYear);
    PromptState ps;
    ps.message = Tr(L"Folder name for the open tabs", L"Название папки для открытых вкладок");
    ps.value = std::wstring(Tr(L"Tabs ", L"Вкладки ")) + date;
    if (!PromptDialog(g_hWnd, Tr(L"Bookmark all tabs", L"Все вкладки в закладки"), ps) || !ps.ok) return;
    std::wstring name = ps.value;
    while (!name.empty() && iswspace(name.back())) name.pop_back();
    while (!name.empty() && iswspace(name.front())) name.erase(name.begin());
    if (name.empty()) name = std::wstring(Tr(L"Tabs ", L"Вкладки ")) + date;
    const long long folder = BookmarkAddFolder(kBookmarksFolder, name);
    if (!folder) return;
    for (const auto& p : pages) BookmarkAdd(folder, p.first, p.second);
    Log("bookmarks: %zu tabs into folder %lld", pages.size(), folder);
    ShowToast(std::wstring(Tr(L"Bookmarked tabs: ", L"Вкладок добавлено в закладки: ")) + std::to_wstring(pages.size()));
}

void RunCommand(int cmd) {
    switch (cmd) {                                       // (what works on WebKit's pages only)
    case CMD_PIP: case CMD_READER: case CMD_TRANSLATE: case CMD_SCREENSHOT: case CMD_SITELOOK: case CMD_DARKSITE: case CMD_ADBLOCK_SITE:
        if (EdgeTabUnable()) return;
        break;
    case CMD_FIND:  if (EdgeTabFind()) return; break;
    case CMD_PRINT: if (EdgeTabPrint()) return; break;
    }
    switch (cmd) {
    case CMD_NEWTAB:
        if (PrivateWindow()) {
            CreatePrivateTab();
            if (g_prefs.newTabFocus) ShowUrlEdit();
            break;
        }
        CreateTab(g_prefs.newTabMode == 1 ? std::wstring(L"about:blank")
                  : g_prefs.newTabMode == 2 ? g_homePage : std::wstring(kStartAlias));
        if (g_prefs.newTabFocus && g_prefs.newTabMode != 2) ShowUrlEdit();   // type right away
        break;
    case CMD_NEWPRIVATE:
        FullWindowNewPrivate();
        break;
    case CMD_PIP:       PipToggleActive(); break;
    case CMD_READER:    ReaderToggle(); break;
    case CMD_TRANSLATE: TranslateToggle(); break;
    case CMD_PALETTE:   CommandPaletteShow(); break;
    case CMD_FULLWINDOW: WindowFullScreenToggle(); break;
    case CMD_TABSEARCH: CommandPaletteShowTabs(); break;
    case CMD_OVERVIEW: OverviewToggle(); break;
    case CMD_SCREENSHOT: ScreenshotMenu(); break;
    case CMD_BOOKMARKSBAR: BookmarksBarToggle(); break;
    case CMD_SIDEBAR: SidebarToggle(); break;
    case CMD_READINGLIST: SidebarAddCurrentToReadingList(); SidebarOpen(2); break;
    case CMD_CUSTOMIZE: if (CustomizeActive()) CustomizeEnd(); else CustomizeBegin(); break;
    case CMD_SPLIT:     SplitToggle(); break;
    case CMD_UPDATE:    UpdaterRestartAndInstall(); break;
    case CMD_SETTINGS:  ShowSettingsWindow(); break;
    case CMD_CLOSETAB:  CloseTab(g_active); break;
    case CMD_COPYURL:   if (Tab* t = ActiveTab()) CopyToClipboard(CopiedUrl(t->url)); break;
    case CMD_ZOOMIN:    SiteZoomStep(1); break;           // the open tab's site (browser/SiteZoom)
    case CMD_ZOOMOUT:   SiteZoomStep(-1); break;
    case CMD_ZOOMRESET: SiteZoomReset(); break;
    case CMD_SETHOME:
        if (Tab* t = ActiveTab()) { g_homePage = IsStartPageUrl(t->url) ? std::wstring(kStartAlias) : t->url; SaveSettings(); }
        break;
    case CMD_REOPENTAB: ReopenClosedTab(); break;
    case CMD_NEWWINDOW: FullWindowNew(); break;
    case CMD_DEVTOOLS:  ShowWebInspector(); break;
    case CMD_HISTORY:   OpenHistory(); break;
    case CMD_BOOKMARKS: OpenBookmarks(); break;
    case CMD_DOWNLOADS: OpenDownloads(); break;
    case CMD_BOOKMARK_PAGE: BookmarkCurrentPage(); break;
    case CMD_BOOKMARK_ALL: BookmarkAllTabs(); break;
    case CMD_QRCODE:    QrPopupShow(); break;
    case CMD_SITELOOK:  LookPanelToggle(); break;
    case CMD_DARKSITE:  if (Tab* t = ActiveTab()) DarkPagesToggle(*t); break;
    case CMD_FIND:      FindBarShow(); break;
    case CMD_PRINT:     PrintActivePage(); break;
    case CMD_PASSWORDS: OpenPasswordsSettings(); break;
    case CMD_ADBLOCK_SITE:
        if (Tab* t = ActiveTab()) {
            AdBlockSetAllowedOn(t->url, !AdBlockAllowedOn(t->url));
            WKPageReload(t->page);
        }
        break;
    }
}

// A submenu of the main menu, with an icon.
static void AppendSubmenu(HMENU menu, HMENU sub, const wchar_t* text, const wchar_t* glyph) {
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, text);
    MENUITEMINFOW mi = { sizeof(mi) };
    mi.fMask = MIIM_DATA;
    mi.dwItemData = (ULONG_PTR)glyph;
    SetMenuItemInfoW(menu, GetMenuItemCount(menu) - 1, TRUE, &mi);
}

// Everything in one list was taller than a 1080p screen: what belongs to the tabs, the bookmarks, the
// page and the site has a submenu of its own.
void ShowMoreMenu() {
    HMENU m = CreatePopupMenu();
    if (UpdaterReady()) {                // a downloaded update: first in the menu
        const std::wstring label = std::wstring(Tr(L"Restart to Update to ", L"Перезапустить и обновить до ")) + UpdaterReadyVersion();
        AppendMenuW(m, MF_STRING, CMD_UPDATE, label.c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(m, MF_STRING, CMD_NEWTAB,    Keyed("new-tab", Tr(L"New Tab\tCtrl+T", L"Новая вкладка\tCtrl+T")).c_str());
    AppendMenuW(m, MF_STRING, CMD_NEWWINDOW, Keyed("new-window", Tr(L"New Window\tCtrl+N", L"Новое окно\tCtrl+N")).c_str());
    AppendMenuW(m, MF_STRING, CMD_NEWPRIVATE, Keyed("private-tab", Tr(L"New Private Window\tCtrl+Shift+N", L"Новое приватное окно\tCtrl+Shift+N")).c_str());
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);

    HMENU tabs = CreatePopupMenu();
    AppendMenuW(tabs, MF_STRING, CMD_CLOSETAB,  Keyed("close-tab", Tr(L"Close Tab\tCtrl+W", L"Закрыть вкладку\tCtrl+W")).c_str());
    AppendMenuW(tabs, MF_STRING | (g_closedTabs.empty() ? MF_GRAYED : 0), CMD_REOPENTAB,
                Keyed("reopen-tab", Tr(L"Reopen Closed Tab\tCtrl+Shift+T", L"Вернуть закрытую вкладку\tCtrl+Shift+T")).c_str());
    // The last closed tabs, newest first (a click brings that one back).
    constexpr UINT kClosedBase = 6000;
    const int closedShown = std::min<int>((int)g_closedTabs.size(), 10);
    std::vector<std::wstring> closedLabels;
    if (closedShown > 1) {
        HMENU list = CreatePopupMenu();
        for (int k = 0; k < closedShown; ++k) {
            const ClosedTab& c = g_closedTabs[g_closedTabs.size() - 1 - k];
            std::wstring label = c.title.empty() ? c.url : c.title;
            if (label.size() > 60) label = label.substr(0, 57) + L"\x2026";
            for (auto& ch : label) if (ch == L'&') ch = L'+';
            closedLabels.push_back(label);
            AppendMenuW(list, MF_STRING, kClosedBase + k, closedLabels.back().c_str());
        }
        AppendMenuW(tabs, MF_POPUP, (UINT_PTR)list, Tr(L"Recently Closed", L"Недавно закрытые"));
    }
    AppendMenuW(tabs, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tabs, MF_STRING, CMD_OVERVIEW, Keyed("overview", Tr(L"Tab Overview\tCtrl+Shift+Space", L"Обзор вкладок\tCtrl+Shift+Пробел")).c_str());
    AppendMenuW(tabs, MF_STRING, CMD_TABSEARCH, Keyed("search-tabs", Tr(L"Search Tabs\x2026\tCtrl+Shift+A", L"Поиск по вкладкам\x2026\tCtrl+Shift+A")).c_str());
    AppendMenuW(tabs, MF_STRING | (SplitShown() ? MF_CHECKED : 0), CMD_SPLIT, Tr(L"Split View", L"Разделённый экран"));
    AppendSubmenu(m, tabs, Tr(L"Tabs", L"Вкладки"), L"\uE7C4");

    HMENU marks = CreatePopupMenu();
    AppendMenuW(marks, MF_STRING, CMD_BOOKMARKS, Keyed("bookmarks", Tr(L"Bookmarks\tCtrl+Shift+O", L"Закладки\tCtrl+Shift+O")).c_str());
    {
        const Tab* t = ActiveTab();
        AppendMenuW(marks, MF_STRING | ((t && CanBookmark(t->url)) ? 0 : MF_GRAYED), CMD_BOOKMARK_PAGE,
                    (t && IsBookmarkedCached(t->url)) ? Keyed("bookmark", Tr(L"Edit Bookmark\tCtrl+D", L"Изменить закладку\tCtrl+D")).c_str()
                                                      : Keyed("bookmark", Tr(L"Bookmark This Page\tCtrl+D", L"Добавить в закладки\tCtrl+D")).c_str());
        AppendMenuW(marks, MF_STRING, CMD_BOOKMARK_ALL, Keyed("bookmark-all", Tr(L"Bookmark All Tabs\x2026\tCtrl+Shift+D", L"Все вкладки в закладки\x2026\tCtrl+Shift+D")).c_str());
        AppendMenuW(marks, MF_STRING | ((t && CanBookmark(t->url)) ? 0 : MF_GRAYED), CMD_READINGLIST,
                    Tr(L"Add to Reading List", L"Добавить в список для чтения"));
    }
    AppendMenuW(marks, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(marks, MF_STRING | (BookmarksBarShown() ? MF_CHECKED : 0), CMD_BOOKMARKSBAR,
                Keyed("bookmarks-bar", Tr(L"Show Bookmarks Bar\tCtrl+Shift+B", L"Панель закладок\tCtrl+Shift+B")).c_str());
    AppendSubmenu(m, marks, Tr(L"Bookmarks", L"Закладки"), L"\uE728");
    AppendMenuW(m, MF_STRING, CMD_HISTORY,   Keyed("history", Tr(L"History\tCtrl+H", L"История\tCtrl+H")).c_str());
    AppendMenuW(m, MF_STRING, CMD_DOWNLOADS, Keyed("downloads", Tr(L"Downloads\tCtrl+J", L"Загрузки\tCtrl+J")).c_str());
    AppendMenuW(m, MF_STRING, CMD_PASSWORDS, Tr(L"Passwords", L"Пароли"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);

    HMENU page = CreatePopupMenu();
    AppendMenuW(page, MF_STRING, CMD_COPYURL,   Tr(L"Copy Address", L"Копировать адрес"));
    constexpr UINT kSendBase = 6500;            // "Send to Device" (sync/Sync)
    if (const Tab* t = ActiveTab(); t && !t->privateTab) SyncAppendSendMenu(page, kSendBase, t->pageUrl);
    AppendMenuW(page, MF_STRING | (QrPopupCanShow() ? 0 : MF_GRAYED), CMD_QRCODE, Tr(L"QR Code for This Page", L"QR-код страницы"));
    AppendMenuW(page, MF_SEPARATOR, 0, nullptr);
    {
        Tab* rt = ActiveTab();
        const bool inReader = rt && ReaderIsReaderUrl(rt->url);
        AppendMenuW(page, MF_STRING | (inReader ? MF_CHECKED : 0) | ((rt && (rt->readerable || inReader)) ? 0 : MF_GRAYED), CMD_READER,
                    Keyed("reader", Tr(L"Reader View\tF9", L"Режим чтения\tF9")).c_str());
    }
    {
        Tab* tt = ActiveTab();
        const bool web = tt && (tt->url.compare(0, 7, L"http://") == 0 || tt->url.compare(0, 8, L"https://") == 0);
        const std::wstring label = (tt && tt->translated) ? std::wstring(Tr(L"Show Original", L"Показать оригинал"))
            : std::wstring(Tr(L"Translate to ", L"Перевести: ")) + TranslateTargetName();
        AppendMenuW(page, MF_STRING | (web ? 0 : MF_GRAYED), CMD_TRANSLATE, label.c_str());
    }
    AppendMenuW(page, MF_STRING | (PipActive() ? MF_CHECKED : 0), CMD_PIP, Tr(L"Picture in Picture", L"Картинка в картинке"));
    AppendMenuW(page, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(page, MF_STRING, CMD_SCREENSHOT, Keyed("screenshot", Tr(L"Screenshot\x2026\tCtrl+Shift+S", L"Снимок страницы\x2026\tCtrl+Shift+S")).c_str());
    AppendMenuW(page, MF_STRING, CMD_SETHOME,   Tr(L"Set Current Page as Home Page", L"Сделать эту страницу домашней"));
    AppendSubmenu(m, page, Tr(L"Page", L"Страница"), L"\uE8A5");

    HMENU site = CreatePopupMenu();
    if (g_prefs.adBlock) {
        const Tab* t = ActiveTab();
        bool web = t && (t->url.compare(0, 7, L"http://") == 0 || t->url.compare(0, 8, L"https://") == 0);
        AppendMenuW(site, MF_STRING | (web ? 0 : MF_GRAYED) | (web && AdBlockAllowedOn(t->url) ? MF_CHECKED : 0), CMD_ADBLOCK_SITE,
                    Tr(L"Block Ads on This Site", L"\u0411\u043b\u043e\u043a\u0438\u0440\u043e\u0432\u0430\u0442\u044c \u0440\u0435\u043a\u043b\u0430\u043c\u0443 \u043d\u0430 \u044d\u0442\u043e\u043c \u0441\u0430\u0439\u0442\u0435"));
    }
    {
        const Tab* t = ActiveTab();
        const bool web = t && DarkPagesCan(*t);
        AppendMenuW(site, MF_STRING | (web ? 0 : MF_GRAYED) | (web && DarkPagesOn(*t) ? MF_CHECKED : 0), CMD_DARKSITE,
                    Tr(L"Dark Theme on This Site", L"Тёмная тема на этом сайте"));
    }
    AppendMenuW(site, MF_STRING | (LookPanelAvailable() ? 0 : MF_GRAYED), CMD_SITELOOK, Keyed("site-look", Tr(L"Look of This Site\x2026", L"Вид сайта\x2026")).c_str());
    AppendSubmenu(m, site, Tr(L"Site", L"Сайт"), L"\uE774");

    HMENU zoom = CreatePopupMenu();
    AppendMenuW(zoom, MF_STRING, CMD_ZOOMIN,    Keyed("zoom-in", Tr(L"Zoom In\tCtrl++", L"Увеличить\tCtrl++")).c_str());
    AppendMenuW(zoom, MF_STRING, CMD_ZOOMOUT,   Keyed("zoom-out", Tr(L"Zoom Out\tCtrl+-", L"Уменьшить\tCtrl+-")).c_str());
    AppendMenuW(zoom, MF_STRING, CMD_ZOOMRESET, Keyed("zoom-reset", Tr(L"Actual Size\tCtrl+0", L"Исходный размер\tCtrl+0")).c_str());
    AppendSubmenu(m, zoom, Tr(L"Zoom", L"Масштаб"), L"\uE8A3");
    AppendMenuW(m, MF_STRING, CMD_FIND,      Keyed("find", Tr(L"Find on Page\x2026\tCtrl+F", L"Найти на странице\x2026\tCtrl+F")).c_str());
    AppendMenuW(m, MF_STRING | (PrintInProgress() ? MF_GRAYED : 0), CMD_PRINT,
                Keyed("print", Tr(L"Print\x2026\tCtrl+P", L"Печать\x2026\tCtrl+P")).c_str());
    AppendMenuW(m, MF_STRING | (WindowFullScreen() ? MF_CHECKED : 0), CMD_FULLWINDOW, Keyed("full-screen", Tr(L"Full Screen\tF11", L"Во весь экран\tF11")).c_str());
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(m, MF_STRING | (SidebarPanelOpen() ? MF_CHECKED : 0), CMD_SIDEBAR,
                Keyed("sidebar", Tr(L"Sidebar\tCtrl+Shift+E", L"Боковая панель\tCtrl+Shift+E")).c_str());
    AppendMenuW(m, MF_STRING, CMD_PALETTE,   Keyed("palette", Tr(L"Command Palette\x2026\tCtrl+K", L"Палитра команд\x2026\tCtrl+K")).c_str());
    constexpr UINT kProfilesBase = 6100;            // the "Profiles" submenu (ui/ProfilesUi)
    ProfilesMenuAppend(m, kProfilesBase);
    if (g_prefs.devExtras) AppendMenuW(m, MF_STRING, CMD_DEVTOOLS, Keyed("devtools", Tr(L"Developer Tools\tF12", L"Инструменты разработчика\tF12")).c_str());
    AppendMenuW(m, MF_STRING | (CustomizeActive() ? MF_CHECKED : 0), CMD_CUSTOMIZE, Tr(L"Customize Toolbar\x2026", L"Настроить интерфейс\x2026"));
    AppendMenuW(m, MF_STRING, CMD_SETTINGS,  Keyed("settings", Tr(L"Settings\x2026\tCtrl+,", L"Настройки\x2026\tCtrl+,")).c_str());
    static const struct { UINT id; const wchar_t* glyph; } icons[] = {
        { CMD_UPDATE, L"\uE72C" }, { CMD_NEWTAB, L"\uE710" }, { CMD_NEWWINDOW, L"\uE8A7" }, { CMD_NEWPRIVATE, L"\uED1A" }, { CMD_CLOSETAB, L"\uE711" },
        { CMD_REOPENTAB, L"\uE7A7" }, { CMD_HISTORY, L"\uE81C" }, { CMD_BOOKMARKS, L"\uE728" }, { CMD_SIDEBAR, L"\uE8A0" }, { CMD_PASSWORDS, L"\uE8D7" },
        { CMD_DOWNLOADS, L"\uE896" }, { CMD_BOOKMARK_PAGE, L"\uE734" }, { CMD_ADBLOCK_SITE, L"\uE72E" }, { CMD_COPYURL, L"\uE71B" },
        { CMD_SETHOME, L"\uE80F" }, { CMD_READER, L"\uE736" }, { CMD_TRANSLATE, L"\uE8C1" }, { CMD_PIP, L"\uE8B9" },
        { CMD_SPLIT, L"\uE8A0" }, { CMD_FULLWINDOW, L"\uE740" }, { CMD_PALETTE, L"\uE765" }, { CMD_TABSEARCH, L"\uE773" }, { CMD_OVERVIEW, L"\uE7C4" }, { CMD_SCREENSHOT, L"\uE722" }, { CMD_FIND, L"\uE721" }, { CMD_PRINT, L"\uE749" },
        { CMD_ZOOMIN, L"\uE8A3" }, { CMD_ZOOMOUT, L"\uE71F" }, { CMD_ZOOMRESET, L"\uE71E" }, { CMD_DEVTOOLS, L"\uE943" },
        { CMD_CUSTOMIZE, L"\uE771" }, { CMD_BOOKMARK_ALL, L"\uE8A4" }, { CMD_QRCODE, L"\uED14" }, { CMD_DARKSITE, L"\uE708" }, { CMD_SITELOOK, L"\uE790" }, { CMD_SETTINGS, L"\uE713" },
    };
    for (auto& i : icons) MenuSetIcon(m, i.id, i.glyph);
    const RectF anchor = ChromeMenuAnchor();
    POINT pt = { (LONG)anchor.GetRight(), (LONG)(anchor.GetBottom() + S(4)) };
    ClientToScreen(g_hWnd, &pt);
    int cmd = MenuTrack(m, TPM_RIGHTALIGN | TPM_TOPALIGN, pt.x, pt.y, g_hWnd);
    DestroyMenu(m);
    if (cmd >= (int)kClosedBase && cmd < (int)kClosedBase + closedShown)
        ReopenClosedTab((int)g_closedTabs.size() - 1 - (cmd - (int)kClosedBase));
    else if (ProfilesMenuCommand(cmd, kProfilesBase)) {}
    else if (const Tab* t = ActiveTab(); t && SyncSendMenuChosen((UINT)cmd, kSendBase, t->pageUrl, t->title)) {}
    else if (cmd) RunCommand(cmd);
}

// ----------------------------------------------------------------------------
//  Keyboard shortcuts (handled before dispatch so they work while the web
//  view or the address field has focus)
// ----------------------------------------------------------------------------
bool HandleShortcut(const MSG& m) {
    if (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN) return false;
    if (!g_hWnd || !(m.hwnd == g_hWnd || IsChild(g_hWnd, m.hwnd))) return false;
    // Ctrl may be the start of Ctrl+T, Ctrl+W or Ctrl+Tab: the tab's picture is taken meanwhile, so
    // that the switch does not wait for it. (Not over something that plays: a game's own key.)
    if (m.wParam == VK_CONTROL && !(m.lParam & (1 << 30))) {
        const Tab* a = ActiveTab();
        if (a && !a->audible) TransitionPrepare();
    }

    const bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const WPARAM k = m.wParam;

    // Esc leaves element fullscreen (video players). WebKit leaves this to the app: on Windows
    // nothing else does it, and the page never sees the key as a way out.
    // While a page holds the mouse, the first Esc only releases it: the web view handles that.
    if (k == VK_ESCAPE && TabDragCancel()) return true;  // a tab being dragged goes back
    if (!ctrl && !alt && !shift && k == VK_ESCAPE) if (Tab* t = ActiveTab(); t && t->pointerLocked) return false;
    if (!ctrl && !alt && !shift && k == VK_ESCAPE && g_fullScreenView) { ExitFullScreenForTabSwitch(); return true; }
    if (!ctrl && !alt && !shift && k == VK_ESCAPE && CustomizeActive()) { CustomizeEnd(); return true; }

    return RunLyraKey(ctrl, alt, shift, k);
}

bool LyraKeyIs(bool ctrl, bool alt, bool shift, WPARAM k) {
    return (ctrl && !(alt && shift) && k >= '1' && k <= '9') || ShortcutsKnow(ctrl, alt, shift, k);
}

bool RunLyraKey(bool ctrl, bool alt, bool shift, WPARAM k) {
    const bool altGr = alt && (GetKeyState(VK_RMENU) & 0x8000);      // (it types a character: "{" on a German keyboard)
    if (ctrl && alt && !shift && !altGr && k >= '1' && k <= '9') { WorkspaceSwitchByIndex((int)(k - '1')); return true; }
    if (ctrl && !alt && k >= '1' && k <= '9') {
        const int n = WsTabEnd(), want = k == '9' ? n - 1 : (int)(k - '1');
        if (want < n) SelectTab(want);
        return true;
    }
    return ShortcutsRun(ctrl, alt, shift, k);            // everything else: ui/Shortcuts.cpp
}
