// Lyra — содержимое разделов настроек и сброс к значениям по умолчанию.
#include "app/Profiles.h"
#include "ui/ProfilesUi.h"
#include "ui/settings/SettingsPages.h"
#include "ui/settings/SyncPage.h"
#include "sync/Sync.h"
#include <WebKit/WKTextChecker.h>
#include "browser/Translate.h"
#include "browser/AdBlock.h"
#include "browser/DangerousSites.h"
#include "app/SafeMode.h"
#include "browser/SiteWarnings.h"
#include "browser/ClearData.h"
#include "browser/Passwords.h"
#include "ui/Dialogs.h"
#include "browser/DarkPages.h"
#include "browser/Permissions.h"
#include "browser/Downloads.h"
#include "browser/History.h"
#include "browser/HistoryImport.h"
#include "browser/Location.h"
#include "browser/Vpn.h"
#include "core/Url.h"
#include "browser/StartPage.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/TrackingProtection.h"
#include "browser/WebContext.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/Sidebar.h"
#include "ui/Customize.h"
#include "ui/Crossfade.h"
#include "ui/UiLayout.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/Menu.h"
#include "browser/CustomThemes.h"
#include "ui/AutoHide.h"
#include "ui/ThemeSchedule.h"
#include "browser/Extensions.h"
#include "browser/WebApps.h"
#include "ui/AppDialog.h"
#include "browser/ExtensionStore.h"
#include "ui/settings/SettingsModel.h"
#include "ui/settings/SettingsWindow.h"
#include "LyraVersion.h"
#include "app/Updater.h"
#include "ui/CommandPalette.h"
#include "ui/Glass.h"
#include "ui/Shortcuts.h"
#include "app/BugReport.h"


static void ResetAllSettings() {
    const int oldLanguage = g_prefs.language;
    const bool onboarded = g_prefs.onboarded;
    g_prefs = Prefs();
    g_prefs.onboarded = onboarded;
    g_homePage = kStartAlias;
    g_downloadDir.clear();
    g_searchEngine = L"https://duckduckgo.com/?q=";
    g_dayTheme = L":light";
    g_nightTheme = L":dark";
    g_ctrlEnterSuffix = L".com";
    ShortcutReset("");
    CustomThemeActivate(L"");
    if (!UiActiveIsBuiltin()) UiSelectBuiltin(0);
    AutoHideSettingsChanged();
    ApplyWebPrefs();
    SetZoom(1.0);                         // also saves
    ApplyTheme(ResolveDark());
    ApplyChromeSettings();
    SaveSettings();
    if (oldLanguage != g_prefs.language) SettingsLanguageChanged();
    SettingsRefresh();
}

static int s_passwordsPageIndex = -1;
static int s_clearDataPageIndex = -1, s_syncPageIndex = -1;

// Clear browsing data: the choice stays for the session; the row under the button says how it went.
static ClearDataChoice s_clearChoice;
static std::wstring s_clearStatus;
static bool s_clearing = false;

// Whether what is deleted here goes on the other devices too.
static bool PasswordsEverywhere() { return SyncOn() && g_prefs.syncPasswords && g_prefs.savePasswords; }

static void ClearChosenData() {
    const ClearDataChoice& c = s_clearChoice;
    if (s_clearing) return;
    if (!c.history && !c.cookies && !c.cache && !c.downloads && !c.permissions && !c.passwords) {
        MessageDialog(g_setHwnd, Tr(L"Choose what to clear first.", L"Сначала выберите, что удалить."),
                    Tr(L"Lyra Settings", L"Настройки Lyra"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    const std::wstring range = ClearDataRanges()[c.range];
    std::wstring q = Tr(L"Clear the chosen data (", L"Удалить выбранные данные (") + range + L")?";
    if (c.cookies) q += Tr(L"\n\nYou will be signed out of most sites.", L"\n\nВы выйдете из большинства сайтов.");
    if (c.passwords) q += Tr(L"\n\nSaved passwords cannot be restored.", L"\n\nСохранённые пароли не вернуть.");
    if (c.passwords && PasswordsEverywhere()) q += Tr(L"\n\nThey will disappear on all your devices.", L"\n\nОни исчезнут на всех ваших устройствах.");
    if (MessageDialog(g_setHwnd, q.c_str(), Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    s_clearing = true;
    s_clearStatus = Tr(L"Clearing\x2026", L"Удаление\x2026");
    SettingsLanguageChanged();                           // shows the status
    ClearBrowsingData(c, [range]() {
        s_clearing = false;
        s_clearStatus = Tr(L"Done: data cleared (", L"Готово: данные удалены (") + range + L").";
        SettingsLanguageChanged();
    });
}

void OpenClearDataSettings() {
    ShowSettingsWindow();
    if (s_clearDataPageIndex < 0) return;
    SettingsOpenPage(s_clearDataPageIndex);
}

void OpenSyncSettings() {
    ShowSettingsWindow();
    SettingsOpenPage(s_syncPageIndex);
}

static void CopyText(const std::wstring& s) {
    if (!OpenClipboard(g_setHwnd)) return;
    EmptyClipboard();
    const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(h), s.c_str(), bytes);
        GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
}

// Saved passwords page: copy the name or the password, also the one before it, or delete the sign-in.
static void PasswordActions(const std::string& origin, const std::wstring& username) {
    SavedPassword saved;
    for (SavedPassword& e : PasswordsList()) if (e.origin == origin && e.username == username) saved = e;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, Tr(L"Copy username", L"Копировать имя пользователя"));
    AppendMenuW(m, MF_STRING, 2, Tr(L"Copy password", L"Копировать пароль"));
    if (!saved.old.empty()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        ULARGE_INTEGER t;
        t.QuadPart = (ULONGLONG)(saved.when + 11644473600000LL) * 10000;
        const FILETIME utc = { t.LowPart, t.HighPart };
        SYSTEMTIME st = {}, local = {};
        FileTimeToSystemTime(&utc, &st);
        SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
        wchar_t date[80] = {};
        GetDateFormatEx(UiLocaleName(), DATE_SHORTDATE, &local, nullptr, date, 80, nullptr);
        const std::wstring by = SyncDeviceName(saved.by);
        std::wstring about = Fill(by.empty() ? Tr(L"Replaced on {date}", L"Заменён {date}") : Tr(L"Replaced on {date} by \x201C{device}\x201D", L"Заменён {date} с устройства «{device}»"), L"{date}", date);
        about = Fill(about, L"{device}", by);
        for (size_t at = 0; (at = about.find(L'&', at)) != std::wstring::npos; at += 2) about.insert(at, 1, L'&');
        AppendMenuW(m, MF_STRING | MF_GRAYED, 0, about.c_str());
        AppendMenuW(m, MF_STRING, 4, Tr(L"Copy the previous password", L"Копировать прежний пароль"));
        MenuSetIcon(m, 4, L"\uE81C");
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 3, PasswordsEverywhere() ? Tr(L"Delete on all devices", L"Удалить на всех устройствах") : Tr(L"Delete", L"Удалить"));
    POINT pt;
    GetCursorPos(&pt);
    MenuSetIcon(m, 1, L"\uE8C8");
    MenuSetIcon(m, 2, L"\uE8D7");
    MenuSetIcon(m, 3, L"\uE74D");
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, g_setHwnd);
    DestroyMenu(m);
    if (cmd == 1) CopyText(username);
    else if (cmd == 2 || cmd == 4) PasswordsCopy(g_setHwnd, origin, username, cmd == 4);
    else if (cmd == 3) {
        std::wstring q = Tr(L"Delete the saved password for ", L"Удалить сохранённый пароль для ") + PasswordsSiteName(origin) + L"?";
        if (PasswordsEverywhere()) q += Tr(L"\n\nIt will disappear on all your devices.", L"\n\nОн исчезнет на всех ваших устройствах.");
        if (MessageDialog(g_setHwnd, q.c_str(), Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) == IDYES) {
            PasswordsDelete(origin, username);
            SettingsLanguageChanged();                   // rebuilds the list
        }
    }
}

// Privacy > History > Import: a menu of the browsers found on this PC, then how many came in.
static void ImportHistoryMenu() {
    const auto list = HistoryImporters();
    const wchar_t* title = Tr(L"Import history", L"Импорт истории");
    if (list.empty()) {
        MessageDialog(g_setHwnd, Tr(L"No other browser with a history was found on this PC: Chrome, Edge, Yandex Browser, Brave, Opera, Vivaldi, Firefox.",
                                  L"На этом компьютере не найден другой браузер с историей: Chrome, Edge, Яндекс Браузер, Brave, Opera, Vivaldi, Firefox."),
                    title, MB_OK | MB_ICONINFORMATION);
        return;
    }
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < list.size(); ++i) AppendMenuW(m, MF_STRING, 1 + i, list[i].second.c_str());
    POINT pt;
    GetCursorPos(&pt);
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, g_setHwnd);
    DestroyMenu(m);
    if (cmd < 1 || cmd > (int)list.size()) return;
    const auto& [key, name] = list[cmd - 1];
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    const int n = HistoryImportFrom(key);
    SetCursor(old);
    std::wstring msg;
    if (n < 0)
        msg = Fill(Tr(L"The history of {b} could not be read.", L"Не удалось прочитать историю {b}."), L"{b}", name);
    else if (n == 0)
        msg = Tr(L"Everything from ", L"Всё из ") + name + Tr(L" is already in Lyra's history.", L" уже есть в истории Lyra.");
    else
        msg = Tr(L"New addresses from ", L"Новых адресов из ") + name + L": " + std::to_wstring(n) +
              Tr(L"\n\nVisits older than half a year are left out, as in Lyra's own history.",
                 L"\n\nПосещения старше полугода не переносятся, как и в собственной истории Lyra.");
    MessageDialog(g_setHwnd, msg.c_str(), title, MB_OK | (n < 0 ? MB_ICONWARNING : MB_ICONINFORMATION));
    SettingsRebuild();
}

// Saved passwords > Import: a CSV from another browser or password manager.
static void ImportPasswordsCsv() {
    const std::wstring path = PickOpenFile(g_setHwnd, Tr(L"Import passwords", L"Импорт паролей"),
                                           Tr(L"Passwords file (CSV)", L"Файл паролей (CSV)"), L"*.csv");
    if (path.empty()) return;
    const PasswordsImportResult r = PasswordsImportCsv(path);
    std::wstring msg;
    UINT icon = MB_ICONINFORMATION;
    if (r.added < 0) {
        msg = Tr(L"This file has no passwords Lyra can read. Export them from the other browser as a CSV file "
                 L"(Chrome: Password Manager > Settings > Export passwords; Firefox: Passwords > \x2026 > Export passwords).",
                 L"В этом файле нет паролей, которые Lyra может прочитать. Экспортируйте их из другого браузера в CSV "
                 L"(Chrome: Менеджер паролей > Настройки > Экспорт паролей; Firefox: Пароли > \x2026 > Экспорт паролей).");
        icon = MB_ICONWARNING;
    } else {
        msg = Tr(L"Imported: ", L"Импортировано: ") + std::to_wstring(r.added);
        if (r.same) msg += Tr(L"\nAlready saved: ", L"\nУже были сохранены: ") + std::to_wstring(r.same);
        if (r.kept) msg += Tr(L"\nSaved in Lyra with another password (Lyra's kept): ",
                              L"\nУже сохранены в Lyra с другим паролем (оставлен пароль Lyra): ") + std::to_wstring(r.kept);
        if (r.skipped) msg += Tr(L"\nSkipped (no address or password): ", L"\nПропущено (нет адреса или пароля): ") + std::to_wstring(r.skipped);
        msg += Tr(L"\n\nThe CSV file keeps the passwords unencrypted: delete it when you no longer need it.",
                  L"\n\nВ CSV-файле пароли не зашифрованы: удалите его, когда он больше не нужен.");
    }
    MessageDialog(g_setHwnd, msg.c_str(), Tr(L"Import passwords", L"Импорт паролей"), MB_OK | icon);
    SettingsLanguageChanged();
}

void OpenPasswordsSettings() {
    ShowSettingsWindow();
    if (s_passwordsPageIndex < 0) return;
    SettingsOpenPage(s_passwordsPageIndex);
    SettingsLanguageChanged();                           // rebuilt: the list is up to date
}

static int s_permissionsPage = -1;                     // Site permissions (BuildPages)
void OpenSitePermissionsSettings() {
    ShowSettingsWindow();
    SettingsLanguageChanged();                           // rebuilt: the list is up to date
    if (s_permissionsPage >= 0) SettingsOpenPage(s_permissionsPage);
}

static int s_locationPage = -1;                        // Location (BuildPages)
void OpenLocationSettings() {
    ShowSettingsWindow();
    if (s_locationPage >= 0) SettingsOpenPage(s_locationPage);
}

static std::vector<int> s_extensionPages;              // each extension's own page (the gear)
static std::vector<int> s_themePages;                  // each theme's own page (the gear), filled in BuildPages
int SettingsExtensionPage(size_t k) { return k < s_extensionPages.size() ? s_extensionPages[k] : -1; }
int SettingsThemePage(size_t k) { return k < s_themePages.size() ? s_themePages[k] : -1; }

void BuildPages() {
    g_pages.clear();
    const std::function<void()> save    = []() { SaveSettings(); };
    const std::function<void()> web     = []() { ApplyWebPrefs(); SaveSettings(); };
    const std::function<void()> theme   = []() { ApplyTheme(ResolveDark()); SaveSettings(); };
    const std::function<void()> layout  = []() { ApplyChromeSettings(); SaveSettings(); };
    const std::function<void()> repaint = []() { InvalidateChromeAll(); SaveSettings(); };
    static int s_animationsPage = -1;
    {   // General
        SPage p; p.name = Tr(L"General", L"Основные"); p.icon = L"\uE713"; p.group = 0;
        p.rows.push_back(RHeader(Tr(L"Startup", L"Запуск")));
        p.rows.push_back(RToggle(Tr(L"Restore tabs", L"Восстанавливать вкладки"),
            Tr(L"Opens the tabs of the last session. After a crash they always come back.",
               L"Открывает вкладки прошлого сеанса. После сбоя они возвращаются всегда."),
            &g_prefs.restoreSession, []() { SaveSettings(); }));
        p.rows.push_back(RText(Tr(L"Home page", L"Домашняя страница"),
            Tr(L"Opened when the browser starts. lyra://start is the start page.",
               L"Открывается при запуске. lyra://start — стартовая страница."),
            []() { return g_homePage; },
            [](const std::wstring& s) { std::wstring t = TrimWs(s); if (!t.empty()) { g_homePage = t; SaveSettings(); } }));
        p.rows.push_back(RButton(Tr(L"Use current page", L"Текущая страница"),
            Tr(L"Make the page in the active tab your home page.", L"Сделать домашней страницу из активной вкладки."),
            Tr(L"Set", L"Выбрать"),
            []() {
                Tab* t = ActiveTab();
                if (!t || t->url.empty() || t->url == L"about:blank") return;
                g_homePage = IsStartPageUrl(t->url) ? std::wstring(kStartAlias) : t->url;
                SaveSettings();
            }));
        p.rows.push_back(RHeader(Tr(L"Language", L"Язык")));
        p.rows.push_back(RChoice(Tr(L"Interface language", L"Язык интерфейса"), L"",
            []() { std::vector<std::wstring> v = { Tr(L"As in Windows", L"Как в Windows") };
                   for (int k = 0; k < kUiLangCount; ++k) v.push_back(kUiLangs[k].name);
                   return v; }(),
            []() { return g_prefs.language; },
            [](int i) {
                g_prefs.language = i;
                SaveSettings();
                EachWindow([] { InvalidateRect(g_hWnd, nullptr, FALSE); });
                SettingsLanguageChanged();
                RefreshStartPages();
            }));
        p.rows.push_back(RHeader(Tr(L"Reset", L"Сброс")));
        p.rows.push_back(RButton(Tr(L"Reset all settings", L"Сбросить все настройки"),
            Tr(L"Every option goes back to its default. Bookmarks, history, passwords, themes and your layouts stay.",
               L"Все параметры вернутся к значениям по умолчанию. Закладки, история, пароли, темы и ваши раскладки останутся."),
            Tr(L"Reset…", L"Сбросить…"),
            []() {
                if (MessageDialog(g_setHwnd, Tr(L"Reset all settings to their defaults?", L"Сбросить все настройки?"),
                                Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) == IDYES)
                    ResetAllSettings();
            }));
        g_pages.push_back(std::move(p));
    }
    {   // Profiles: each with its own data and window (app/Profiles.h)
        SPage p; p.name = Tr(L"Profiles", L"Профили"); p.icon = L"\uE77B"; p.group = 0;
        p.rows.push_back(RHeader(Tr(L"This profile", L"Этот профиль")));
        p.rows.push_back(RText(Tr(L"Name", L"Имя"),
            Tr(L"Shown in the window title, the menu and on the taskbar button.", L"Видно в заголовке окна, в меню и на кнопке панели задач."),
            []() { return ProfileCurrent().name; },
            [](const std::wstring& s) {
                std::wstring t = TrimWs(s);
                if (t.empty()) return;
                if (t.size() > 40) t.resize(40);
                ProfileRename(g_profileId, t);
                ProfilesChangedHere();
                ProfilesTellOthers();
            }));
        std::vector<Color> colors;
        std::vector<std::wstring> colorNames;
        static const wchar_t* const kNames[][2] = { { L"Blue", L"Синий" }, { L"Purple", L"Фиолетовый" }, { L"Pink", L"Розовый" },
            { L"Red", L"Красный" }, { L"Orange", L"Оранжевый" }, { L"Yellow", L"Жёлтый" }, { L"Green", L"Зелёный" }, { L"Graphite", L"Графит" }, { L"Indigo", L"Индиго" } };
        for (int i = 1; i < kAccentCount; ++i) {
            colors.push_back(Color(kAccents[i].r, kAccents[i].g, kAccents[i].b));
            colorNames.push_back(i - 1 < (int)(sizeof(kNames) / sizeof(kNames[0])) ? Tr(kNames[i - 1][0], kNames[i - 1][1]) : kAccents[i].name);
        }
        p.rows.push_back(RSwatches(Tr(L"Color", L"Цвет"), colors, colorNames,
            []() { return ProfileCurrent().color - 1; },
            [](int i) { ProfileSetColor(g_profileId, i + 1); ProfilesChangedHere(); ProfilesTellOthers(); }));
        p.rows.push_back(RButton(Tr(L"Desktop shortcut", L"Ярлык на рабочем столе"),
            Tr(L"Starts Lyra with this profile.", L"Запускает Lyra с этим профилем."),
            Tr(L"Create", L"Создать"), []() { ProfileCreateShortcut(g_profileId); }));
        p.rows.push_back(RHeader(Tr(L"All profiles", L"Все профили")));
        for (const Profile& pr : ProfilesList()) {
            const std::wstring id = pr.id;
            const bool current = id == g_profileId;
            const std::wstring desc = current ? std::wstring(Tr(L"This window", L"Это окно"))
                : ProfileFindWindow(id) ? std::wstring(Tr(L"Open in another window", L"Открыт в другом окне"))
                : id.empty() ? std::wstring(Tr(L"The main profile", L"Основной профиль")) : std::wstring();
            p.rows.push_back(RButton(pr.name.c_str(), desc.c_str(), Tr(L"Actions\x2026", L"Действия\x2026"),
                [id]() { ProfileActionsMenu(id); }));
        }
        p.rows.push_back(RButton(Tr(L"New profile", L"Новый профиль"),
            Tr(L"Its own cookies, history, bookmarks, passwords, extensions and settings, in a window of its own.",
               L"Свои cookies, история, закладки, пароли, расширения и настройки, в отдельном окне."),
            Tr(L"Add\x2026", L"Добавить\x2026"), []() { ProfileAddAsk(); }));
        SettingsSetProfilesPage((int)g_pages.size());
        g_pages.push_back(std::move(p));
    }
    const int appearancePage = (int)g_pages.size();
    s_syncPageIndex = -1;
    {   // Synchronization
        SPage p; p.name = Tr(L"Sync", L"Синхронизация"); p.icon = L"\uE895"; p.group = 0;
        SyncPageRows(p);
        s_syncPageIndex = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
    {   // Appearance
        SPage p; p.name = Tr(L"Appearance", L"Внешний вид"); p.icon = L"\uE790"; p.group = 1;
        p.rows.push_back(RHeader(Tr(L"Theme", L"Тема")));
        p.rows.push_back(RCards(Tr(L"Theme", L"Тема"), 0,
            { Tr(L"As in Windows", L"Как в Windows"), Tr(L"Light", L"Светлая"), Tr(L"Dark", L"Тёмная") },
            []() { return g_prefs.themeMode; },
            [theme](int i) { g_prefs.themeMode = i; if (CustomThemeColorsOn()) CustomThemeActivate(L""); theme(); }));
        p.rows.push_back(RSegmented(Tr(L"Dark theme for sites", L"Тёмная тема для сайтов"),
            Tr(L"Photos and video stay as they are. For one site: the lock in the address field.",
               L"Фото и видео не меняются. Для отдельного сайта: замок в адресной строке."),
            { Tr(L"Off", L"Выкл."), Tr(L"With dark Lyra", L"С тёмной Lyra"), Tr(L"Always", L"Всегда") },
            []() { return g_prefs.darkPages; },
            [](int i) { g_prefs.darkPages = i; SaveSettings(); DarkPagesRefresh(); }));
        p.rows.push_back(RHeader(Tr(L"Accent color", L"Акцентный цвет")));
        std::vector<Color> colors;
        // Lyra's own colour first, then the one of Windows and the rest: the row's place <-> the setting.
        static const auto accentAt = [](int place) { return place == 0 ? kAccentLyra : place - 1; };
        for (int i = 0; i < kAccentCount; ++i) {
            const AccentDef& a = kAccents[accentAt(i)];
            colors.push_back(accentAt(i) ? Color(a.r, a.g, a.b) : WindowsAccentColor());
        }
        p.rows.push_back(RSwatches(Tr(L"Color", L"Цвет"), colors,
            { Tr(L"Indigo", L"Индиго"), Tr(L"As in Windows", L"Как в Windows"), Tr(L"Blue", L"Синий"), Tr(L"Purple", L"Фиолетовый"),
              Tr(L"Pink", L"Розовый"), Tr(L"Red", L"Красный"), Tr(L"Orange", L"Оранжевый"),
              Tr(L"Yellow", L"Жёлтый"), Tr(L"Green", L"Зелёный"), Tr(L"Graphite", L"Графит") },
            []() { return g_prefs.accent == kAccentLyra ? 0 : g_prefs.accent + 1; },
            [theme](int i) { g_prefs.accent = accentAt(i); if (CustomThemeAccentOn()) CustomThemeSetOption(g_activeTheme, kThemeAccent, false); theme(); }));
        p.rows.back().systemAt = 1;
        p.rows.push_back(RHeader(Tr(L"Interface", L"Интерфейс")));
        p.rows.push_back(RSegmented(Tr(L"Toolbar size", L"Размер панелей"),
            Tr(L"Compact leaves the most room for pages.", L"Компактный оставляет больше места страницам."),
            { Tr(L"Compact", L"Компактный"), Tr(L"Normal", L"Обычный"), Tr(L"Large", L"Крупный") },
            []() { return g_prefs.density; },
            [layout](int i) { g_prefs.density = i; layout(); }));
        p.rows.push_back(RToggle(Tr(L"Auto-hide interface", L"Автоскрытие интерфейса"),
            Tr(L"The page takes the whole window; panels slide out when the pointer reaches the edge.",
               L"Страница занимает всё окно, панели выезжают, когда курсор подходит к краю."),
            &g_prefs.autoHide, []() { SaveSettings(); ApplyTheme(ResolveDark()); AutoHideSettingsChanged(); SettingsRefresh(); }));
        if (g_prefs.autoHide)
            p.rows.push_back(RChoice(Tr(L"Hidden panels", L"Скрываемые панели"), L"",
                { Tr(L"All panels", L"Все панели"), Tr(L"Address and bookmarks", L"Адрес и закладки"),
                  Tr(L"Vertical tabs", L"Вертикальные вкладки"), Tr(L"Bookmarks bar", L"Панель закладок") },
                []() { return g_prefs.autoHideParts; },
                [](int i) { g_prefs.autoHideParts = i; SaveSettings(); AutoHideSettingsChanged(); }));
        p.rows.push_back(RToggle(Tr(L"Auto-hide in full screen", L"Автоскрытие во весь экран"),
            Tr(L"F11 opens Lyra on the whole screen.", L"F11 разворачивает Lyra на весь экран."),
            &g_prefs.autoHideFull, []() { SaveSettings(); AutoHideSettingsChanged(); }));
        p.rows.push_back(RButton(Tr(L"Customize toolbar", L"Настроить интерфейс"),
            Tr(L"Buttons, colors, corners and the font. Changes go to a layout of your own.",
               L"Кнопки, цвета, скругления и шрифт. Изменения сохраняются в вашу раскладку."),
            Tr(L"Customize\x2026", L"Настроить\x2026"),
            []() { if (!CustomizeActive()) CustomizeBegin(); if (g_hWnd) SetForegroundWindow(g_hWnd); }));
        {   // What is behind the panels: 0 the theme's colour, 1 Mica (where Windows has it), 2 the wallpaper
            std::vector<std::wstring> names = { Tr(L"Theme color", L"Цвет темы") };
            std::vector<int> ids = { 0 };
            if (MicaSupported()) { names.push_back(Tr(L"Desktop (Mica)", L"Рабочий стол (Mica)")); ids.push_back(1); }
            names.push_back(Tr(L"Start page wallpaper", L"Обои стартовой страницы"));
            ids.push_back(2);
            p.rows.push_back(RChoice(Tr(L"Panel background", L"Фон панелей"),
                Tr(L"What shows softly through the tabs, toolbar and sidebar. Mica needs Windows 11 22H2, the wallpaper works on any Windows.",
                   L"Что мягко просвечивает сквозь вкладки, панель инструментов и боковую панель. Для Mica нужна Windows 11 22H2, обои работают на любой Windows."),
                names,
                [ids]() {
                    const int now = g_prefs.panelWallpaper ? 2 : g_prefs.mica ? 1 : 0;
                    for (size_t i = 0; i < ids.size(); ++i) if (ids[i] == now) return (int)i;
                    return 0;
                },
                [ids, theme](int i) {
                    if (i < 0 || i >= (int)ids.size()) return;
                    g_prefs.panelWallpaper = ids[i] == 2;
                    if (ids[i] != 2) g_prefs.mica = ids[i] == 1;
                    theme();
                    SettingsRefresh();
                }));
            if (g_prefs.panelWallpaper) {
                p.rows.push_back(RSlider(Tr(L"Panel transparency", L"Прозрачность панелей"),
                    Tr(L"Text stays readable: spots of the wallpaper that are too bright or too dark for it are softened.",
                       L"Текст остаётся читаемым: слишком светлые или тёмные для него места обоев смягчаются."), 10, 90, 5,
                    []() { return g_prefs.panelClear; }, [](int v) { g_prefs.panelClear = v; SaveSettings(); GlassRefresh(); },
                    [](int v) { return std::to_wstring(v) + L"%"; }));
                p.rows.push_back(RSlider(Tr(L"Wallpaper blur", L"Размытие обоев"), L"", 0, 40, 4,
                    []() { return g_prefs.panelBlur; }, [](int v) { g_prefs.panelBlur = v; SaveSettings(); GlassRefresh(); },
                    [](int v) { return v == 0 ? std::wstring(Tr(L"Off", L"Выкл.")) : std::to_wstring(v) + L" px"; }));
            }
        }
        p.rows.push_back(RToggleGear(Tr(L"Animations", L"Анимации"),
            Tr(L"Tabs glide, highlights fade.",
               L"Вкладки плавно двигаются, подсветка плавно гаснет."),
            &g_prefs.animations, repaint,
            []() { SettingsOpenPage(s_animationsPage); }));
        g_pages.push_back(std::move(p));
    }
    const int themesPage = (int)g_pages.size();
    {   // Themes
        SPage p; p.name = Tr(L"Themes", L"Темы"); p.icon = L"\uE91B"; p.group = 1;
        p.rows.push_back(RHeader(Tr(L"Installed", L"Установленные")));
        // Drawn by settings.html from the model's "themes": a preview card per theme (SettingsWindow.cpp).
        p.rows.push_back(RCustom(L"themes", Tr(L"Installed themes", L"Установленные темы")));
        p.rows.push_back(RHeader(Tr(L"Schedule", L"Расписание")));
        p.rows.push_back(RSegmented(Tr(L"Theme schedule", L"Расписание тем"),
            Tr(L"A theme chosen by hand stays until the next switch.", L"Тема, выбранная вручную, останется до следующего переключения."),
            { Tr(L"Off", L"Выкл."), Tr(L"As in Windows", L"Как в Windows"), Tr(L"By time", L"По времени") },
            []() { return g_prefs.themeSchedule; },
            [](int i) { g_prefs.themeSchedule = i; SaveSettings(); ThemeScheduleChanged(); SettingsRefresh(); }));
        if (g_prefs.themeSchedule) {
            std::vector<std::wstring> names = { Tr(L"Light", L"Светлая"), Tr(L"Dark", L"Тёмная") }, ids = { L":light", L":dark" };
            for (const CustomTheme& t : CustomThemes()) { names.push_back(t.name); ids.push_back(t.id); }
            auto which = [&](const wchar_t* label, std::wstring* at, int missing) {
                p.rows.push_back(RChoice(label, L"", names,
                    [ids, at, missing]() { for (size_t i = 0; i < ids.size(); ++i) if (ids[i] == *at) return (int)i; return missing; },
                    [ids, at](int i) { if (i >= 0 && i < (int)ids.size()) { *at = ids[i]; SaveSettings(); ThemeScheduleChanged(); } }));
            };
            const bool clock = g_prefs.themeSchedule == 2;
            which(clock ? Tr(L"Day theme", L"Дневная тема") : Tr(L"Light theme", L"Светлая тема"), &g_dayTheme, 0);
            which(clock ? Tr(L"Night theme", L"Ночная тема") : Tr(L"Dark theme", L"Тёмная тема"), &g_nightTheme, 1);
            if (clock) {
                std::vector<std::wstring> times;
                for (int m = 0; m < 24 * 60; m += 30) {
                    wchar_t b[8];
                    swprintf_s(b, L"%02d:%02d", m / 60, m % 60);
                    times.push_back(b);
                }
                for (int k = 0; k < 2; ++k) {
                    int* v = k ? &g_prefs.nightFrom : &g_prefs.dayFrom;
                    p.rows.push_back(RChoice(k ? Tr(L"Night begins", L"Начало ночи") : Tr(L"Day begins", L"Начало дня"), L"", times,
                        [v]() { return *v / 30; }, [v](int i) { *v = i * 30; SaveSettings(); ThemeScheduleChanged(); }));
                }
            }
        }
        p.rows.push_back(RHeader(Tr(L"Add a theme", L"Добавить тему")));
        p.rows.push_back(RButton(Tr(L"Theme editor", L"Редактор тем"),
            Tr(L"A new theme starts with the colors Lyra has now.", L"Новая тема начинается с нынешних цветов Lyra."),
            Tr(L"Create", L"Создать"), []() { SettingsOpenTheme(CustomThemeCreate()); }));
        p.rows.push_back(RButton(Tr(L"Theme catalog", L"Каталог тем"),
            Tr(L"Thousands of themes by their authors open in a tab: \u201cDownload theme\u201d there adds the theme here.",
               L"Тысячи тем от авторов откроются во вкладке: кнопка «Download theme» там сразу добавит тему сюда."),
            Tr(L"Open", L"Открыть"),
            []() { CreateTab(L"https://themes.vivaldi.net/"); if (g_hWnd) SetForegroundWindow(g_hWnd); }));
        p.rows.push_back(RButton(Tr(L"Install from a file", L"Установить из файла"),
            Tr(L"A theme saved as a .zip file.", L"Тема, сохранённая как .zip-файл."),
            Tr(L"Choose\x2026", L"Выбрать\x2026"),
            []() { CustomThemePickFile(); }));
        p.rows.push_back(RCustom(L"note",
            Tr(L"Themes are made by their authors and published on themes.vivaldi.net. Lyra is not affiliated with Vivaldi Technologies.",
               L"Темы созданы их авторами и опубликованы на themes.vivaldi.net. Lyra не связана с Vivaldi Technologies.")));
        g_pages.push_back(std::move(p));
    }
    {   // Start Page
        SPage p; p.name = Tr(L"Start Page", L"Стартовая страница"); p.icon = L"\uE80F"; p.group = 1;
        p.rows.push_back(RHeader(Tr(L"Wallpaper", L"Обои")));
        p.rows.push_back(RCustom(L"start-wallpaper", Tr(L"Wallpaper", L"Обои")));
        p.rows.push_back(RHeader(Tr(L"Widgets", L"Виджеты")));
        p.rows.push_back(RCustom(L"start-layout", Tr(L"Widget layout", L"Расположение виджетов")));
        p.rows.push_back(RButton(Tr(L"Widgets", L"Виджеты"),
            Tr(L"Add, move and resize them right on the start page.", L"Добавляйте, двигайте и меняйте размер прямо на стартовой странице."),
            Tr(L"Customize\x2026", L"Настроить\x2026"),
            []() { CreateTab(StartPageUrl() + L"&edit=1"); if (g_hWnd) SetForegroundWindow(g_hWnd); }));
        p.rows.push_back(RHeader(Tr(L"First run", L"Первый запуск")));
        p.rows.push_back(RButton(Tr(L"Welcome screen", L"Экран приветствия"),
            Tr(L"The first-run setup: language, theme, tabs.", L"Первоначальная настройка: язык, тема, вкладки."),
            Tr(L"Show", L"Показать"),
            []() { CreateTab(StartPageUrl(true)); }));
        g_pages.push_back(std::move(p));
    }
    {   // Tabs
        SPage p; p.name = Tr(L"Tabs", L"Вкладки"); p.icon = L"\uE7C4"; p.group = 2;
        p.rows.push_back(RHeader(Tr(L"Tab layout", L"Расположение вкладок")));
        p.rows.push_back(RCards(Tr(L"Tab layout", L"Расположение вкладок"), 1,
            []() { std::vector<std::wstring> v; for (int i = 0; i < kBuiltinLayouts; ++i) v.push_back(UiBuiltinName(i)); return v; }(),
            []() { return UiActiveIsBuiltin() ? g_prefs.tabLayout : -1; },
            [](int i) { UiSelectBuiltin(i); SettingsRefresh(); }));
        if (!UiCustomLayouts().empty()) {
            std::vector<std::wstring> names = { Tr(L"None (built-in above)", L"Нет (встроенная выше)") };
            std::vector<std::wstring> ids = { L"" };
            for (const UiLayoutDef& d : UiCustomLayouts()) { names.push_back(d.name); ids.push_back(d.id); }
            p.rows.push_back(RChoice(Tr(L"My layouts", L"Мои раскладки"),
                Tr(L"Layouts you made with Customize toolbar.", L"Раскладки, созданные в настройке интерфейса."),
                names,
                [ids]() {
                    if (UiActiveIsBuiltin()) return 0;
                    for (size_t i = 1; i < ids.size(); ++i) if (ids[i] == UiActive().id) return (int)i;
                    return 0;
                },
                [ids](int i) {
                    if (i <= 0 || i >= (int)ids.size()) UiSelectBuiltin(g_prefs.tabLayout);
                    else UiSelectCustom(ids[i]);
                    SettingsRefresh();
                }));
        }
        p.rows.push_back(RHeader(Tr(L"New tab", L"Новая вкладка")));
        p.rows.push_back(RChoice(Tr(L"New tab opens", L"Новая вкладка открывает"),
            Tr(L"What Ctrl+T and the + button show.", L"Что показывают Ctrl+T и кнопка +."),
            { Tr(L"Start page", L"Стартовую страницу"), Tr(L"Blank page", L"Пустую страницу"),
              Tr(L"Home page", L"Домашнюю страницу") },
            []() { return g_prefs.newTabMode; },
            [save](int i) { g_prefs.newTabMode = i; save(); }));
        p.rows.push_back(RToggle(Tr(L"Type right away in a new tab", L"Сразу печатать в новой вкладке"),
            Tr(L"The caret goes to the address field, so you can type an address or a search without clicking.",
               L"Курсор встаёт в адресную строку: можно сразу вводить адрес или запрос, без клика."),
            &g_prefs.newTabFocus, []() { SaveSettings(); }));
        p.rows.push_back(RToggle(Tr(L"Links from other programs in a small window", L"Ссылки из других программ в мини-окне"),
            Tr(L"A link from a chat or an email opens over your work in its own window. Esc closes it, Ctrl+Enter turns it into a tab. If Lyra is not running, the link opens as a tab.",
               L"Ссылка из чата или письма открывается поверх ваших дел в отдельном окошке. Esc закрывает его, Ctrl+Enter превращает во вкладку. Если Lyra не запущена, ссылка откроется вкладкой."),
            &g_prefs.miniWindow, []() { SaveSettings(); }));
        p.rows.push_back(RHeader(Tr(L"Tab strip", L"Полоса вкладок")));
        p.rows.push_back(RToggle(Tr(L"Close button on every tab", L"Кнопка закрытия на всех вкладках"),
            Tr(L"Otherwise it appears on the tab under the pointer.", L"Иначе она появляется на вкладке под курсором."),
            &g_prefs.closeAlways, repaint));
        p.rows.push_back(RToggle(Tr(L"Drag a tab out into its own window", L"Вытаскивание вкладки в отдельное окно"),
            Tr(L"Pull a tab away from the tab list, hold it for a moment and let go. A short or quick pull leaves it in place. To bring it back, drag it onto the tab list of the other window.",
               L"Уведите вкладку подальше от списка вкладок, задержите на мгновение и отпустите. Короткий или быстрый рывок оставит её на месте. Чтобы вернуть вкладку, перетащите её на список вкладок другого окна."),
            &g_prefs.tabTearOff, []() { SaveSettings(); }));
        p.rows.push_back(RHeader(Tr(L"Sites as apps", L"Сайты как приложения")));
        if (WebAppsList().empty())
            p.rows.push_back(RInfo(Tr(L"None yet. Open a site, then “Make it an app” in the menu of its tab.",
                                      L"Пока нет. Откройте сайт и выберите «Сделать приложением» в меню его вкладки."), L""));
        for (const WebApp& a : WebAppsList()) {
            const std::wstring id = a.id;
            p.rows.push_back(RButton(a.name.c_str(), HostOf(a.url).c_str(), Tr(L"Remove", L"Удалить"), [id]() { WebAppAskRemove(g_setHwnd, id); }));
        }
        g_pages.push_back(std::move(p));
    }
    {   // Address Bar
        SPage p; p.name = Tr(L"Address Bar", L"Адресная строка"); p.icon = L"\uE71B"; p.group = 2;
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RToggle(Tr(L"Show full address", L"Показывать полный адрес"),
            Tr(L"Otherwise the address field shows only the site name.", L"Иначе в адресной строке видно только имя сайта."),
            &g_prefs.showFullUrl, [repaint]() { repaint(); SettingsRefresh(); }));
        if (g_prefs.showFullUrl)
            p.rows.push_back(RToggle(Tr(L"Highlight the site name", L"Выделять имя сайта"),
                Tr(L"The rest of the address is paler.", L"Остальная часть адреса бледнее."), &g_prefs.fieldDomain, repaint));
        p.rows.push_back(RSegmented(Tr(L"Page loading", L"Загрузка страницы"),
            Tr(L"How the address field shows that a page is loading.", L"Как адресная строка показывает загрузку страницы."),
            { Tr(L"Glowing line", L"Светящаяся линия"), Tr(L"Fill", L"Заливка") },
            []() { return g_prefs.loadIndicator; },
            [repaint](int i) { g_prefs.loadIndicator = i; repaint(); }));
        p.rows.push_back(RHeader(Tr(L"Typing", L"Ввод адреса")));
        p.rows.push_back(RToggle(Tr(L"Select the address on click", L"Выделять адрес по клику"),
            Tr(L"Otherwise the caret stands where you clicked.", L"Иначе курсор встаёт туда, куда вы нажали."),
            &g_prefs.fieldSelectAll, []() { SaveSettings(); }));
        p.rows.push_back(RToggle(Tr(L"Complete addresses", L"Дописывать адреса"),
            Tr(L"Adds the rest of a known site's name while you type.", L"Подставляет окончание имени знакомого сайта прямо при вводе."),
            &g_prefs.fieldComplete, []() { SaveSettings(); }));
        p.rows.push_back(RText(Tr(L"Ctrl+Enter adds", L"Ctrl+Enter добавляет"),
            Tr(L"\x201C" L"example\x201D opens www.example.com. Alt+Enter opens the address in a new tab.",
               L"«example» откроет www.example.com. Alt+Enter открывает адрес в новой вкладке."),
            []() { return g_ctrlEnterSuffix; },
            [](const std::wstring& s) {
                std::wstring t = TrimWs(s);
                if (t.empty()) t = L".com";
                if (t[0] != L'.') t = L"." + t;
                if (t.size() > 32 || t.find_first_of(L" /\\:?#@") != std::wstring::npos) return;
                g_ctrlEnterSuffix = t;
                SaveSettings();
            }));
        p.rows.push_back(RHeader(Tr(L"Suggestions", L"Подсказки")));
        p.rows.push_back(RToggle(Tr(L"Suggestions while typing", L"Подсказки при вводе"), L"",
            &g_prefs.suggest, []() { SaveSettings(); SettingsRefresh(); }));
        if (g_prefs.suggest) {
            p.rows.push_back(RToggle(Tr(L"Bookmarks", L"Закладки"), L"", &g_prefs.suggestBookmarks, []() { SaveSettings(); SettingsRefresh(); }));
            if (g_prefs.suggestBookmarks)
                p.rows.push_back(RToggle(Tr(L"Bookmarks first", L"Закладки в начале списка"), Tr(L"Above visited pages.", L"Выше посещённых страниц."),
                    &g_prefs.suggestBookmarksFirst, []() { SaveSettings(); }));
            p.rows.push_back(RToggle(Tr(L"History", L"История"), L"", &g_prefs.suggestHistory, []() { SaveSettings(); }));
            p.rows.push_back(RToggle(Tr(L"Search keywords", L"Ключи поиска"),
                Tr(L"\x201Cyt cats\x201D searches YouTube.", L"«yt котики» ищет на YouTube."), &g_prefs.suggestKeywords, []() { SaveSettings(); }));
            p.rows.push_back(RToggle(Tr(L"Calculator", L"Калькулятор"),
                Tr(L"The result of 15*1.2 right in the list.", L"Результат 15*1.2 сразу в списке."), &g_prefs.suggestCalc, []() { SaveSettings(); }));
            p.rows.push_back(RSlider(Tr(L"Rows in the list", L"Строк в списке"), L"", 3, 12, 1,
                []() { return g_prefs.suggestMax; }, [](int v) { g_prefs.suggestMax = v; SaveSettings(); },
                [](int v) { return std::to_wstring(v); }));
        }
        p.rows.push_back(RHeader(Tr(L"Copying and pasting", L"Копирование и вставка")));
        p.rows.push_back(RToggle(Tr(L"Readable letters in copied addresses", L"Буквы вместо кодов в скопированном адресе"),
            Tr(L"Non-English letters are copied as they are. Some programs cut such links off.",
               L"Русские буквы копируются как есть, без %D0%9F. Некоторые программы обрывают такие ссылки."),
            &g_prefs.fieldCopyReadable, []() { SaveSettings(); }));
        p.rows.push_back(RToggle(Tr(L"Remove scripts from pasted text", L"Убирать скрипты из вставленного текста"),
            Tr(L"Text that begins with javascript: could run on the open page and take over an account.",
               L"Текст, который начинается с javascript:, мог бы выполниться на открытой странице и увести аккаунт."),
            &g_prefs.fieldStripJs, []() { SaveSettings(); }));
        g_pages.push_back(std::move(p));
    }
    {   // Search
        SPage p; p.name = Tr(L"Search", L"Поиск"); p.icon = L"\uE721"; p.group = 2;
        p.rows.push_back(RHeader(L""));
        std::vector<std::wstring> names;
        for (int i = 0; i < kEngineCount; ++i) names.push_back(kEngines[i].name);
        names.push_back(Tr(L"Custom", L"Свой"));
        p.rows.push_back(RChoice(Tr(L"Search engine", L"Поисковая система"),
            Tr(L"Used for anything typed in the address bar that is not an address.",
               L"Для всего, что введено в адресную строку и не является адресом."),
            names,
            []() { for (int i = 0; i < kEngineCount; ++i) if (g_searchEngine == kEngines[i].url) return i; return kEngineCount; },
            [save](int i) { if (i < kEngineCount) { g_searchEngine = kEngines[i].url; save(); } }));
        p.rows.push_back(RText(Tr(L"Search address", L"Адрес поиска"),
            Tr(L"The query is added to the end of this address.", L"Запрос добавляется в конец этого адреса."),
            []() { return g_searchEngine; },
            [](const std::wstring& s) { std::wstring t = TrimWs(s); if (!t.empty()) { g_searchEngine = t; SaveSettings(); } }));
        p.rows.push_back(RHeader(Tr(L"Keywords", L"Ключи поиска")));
        p.rows.push_back(RCustom(L"keywords", Tr(L"Keywords", L"Ключи поиска")));
        p.rows.push_back(RCustom(L"note", Tr(L"Type a keyword, a space and the query in the address field to search that site: \x201Cyt cats\x201D searches YouTube.",
                                             L"Введите в адресной строке ключ, пробел и запрос, чтобы искать на этом сайте: \x00AByt котики\x00BB ищет на YouTube.")));
        g_pages.push_back(std::move(p));
    }
    {   // Bookmarks
        SPage p; p.name = Tr(L"Bookmarks", L"Закладки"); p.icon = L"\uE734"; p.group = 2;
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RToggle(Tr(L"Show bookmarks bar", L"Показывать панель закладок"),
            KeyedDesc("bookmarks-bar", Tr(L"The Favorites folder under the address field. Ctrl+Shift+B", L"Папка «Избранное» под адресной строкой. Ctrl+Shift+B")).c_str(),
            &g_prefs.bookmarksBar, []() { SaveSettings(); RefreshLayoutAll(); }));
        p.rows.push_back(RButton(Tr(L"All bookmarks", L"Все закладки"),
            KeyedDesc("bookmarks", Tr(L"Folders, import and export. Ctrl+Shift+O", L"Папки, импорт и экспорт. Ctrl+Shift+O")).c_str(), Tr(L"Open", L"Открыть"),
            []() { OpenBookmarks(); if (g_hWnd) SetForegroundWindow(g_hWnd); }));
        g_pages.push_back(std::move(p));
    }
    {   // Sidebar
        SPage p; p.name = Tr(L"Sidebar", L"Боковая панель"); p.icon = L"\uE90D"; p.group = 2;
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RToggle(Tr(L"Show sidebar", L"Показывать боковую панель"),
            KeyedDesc("sidebar", Tr(L"Bookmarks, history, downloads, notes and web panels beside the page. Ctrl+Shift+E",
               L"Закладки, история, загрузки, заметки и веб-панели рядом со страницей. Ctrl+Shift+E")).c_str(),
            &g_prefs.sidebar, []() { SaveSettings(); SidebarSettingsChanged(); }));
        p.rows.push_back(RChoice(Tr(L"Sidebar position", L"Положение боковой панели"), L"",
            { Tr(L"Right", L"Справа"), Tr(L"Left", L"Слева") },
            []() { return g_prefs.sidebarRight ? 0 : 1; },
            [](int i) { g_prefs.sidebarRight = i == 0; SaveSettings(); SidebarSettingsChanged(); }));
        p.rows.push_back(RChoice(Tr(L"Sidebar behaviour", L"Поведение боковой панели"),
            Tr(L"With “On hover”, a click on the icon keeps the panel open.",
               L"В режиме «По наведению» клик по иконке оставляет панель открытой."),
            { Tr(L"Beside the page", L"Рядом со страницей"), Tr(L"Over the page", L"Поверх страницы"),
              Tr(L"Auto-hide", L"Автоскрытие"), Tr(L"On hover", L"По наведению") },
            []() { return g_prefs.sidebarMode; },
            [](int i) { g_prefs.sidebarMode = i; SaveSettings(); SidebarSettingsChanged(); }));
        g_pages.push_back(std::move(p));
    }
    {   // Downloads
        SPage p; p.group = 2;
        p.name = Tr(L"Downloads", L"Загрузки");
        p.icon = L"\uE896";
       
        p.rows.push_back(RHeader(Tr(L"Saving", L"Сохранение")));
        static std::wstring folder;
        folder = DownloadsFolder();
        p.rows.push_back(RButton(folder.c_str(),
            g_downloadDir.empty() ? Tr(L"The Windows Downloads folder.", L"Папка «Загрузки» Windows.")
                                  : Tr(L"Chosen in Lyra.", L"Выбрана в Lyra."),
            Tr(L"Change\x2026", L"Изменить\x2026"),
            []() { if (ChooseDownloadsFolder(g_setHwnd)) SettingsLanguageChanged(); }));
        p.rows.push_back(RButton(Tr(L"Downloads folder", L"Папка загрузок"), L"", Tr(L"Open", L"Открыть"),
            []() { OpenDownloadsFolder(); }));
        p.rows.push_back(RToggle(Tr(L"Ask where to save each file", L"Спрашивать, куда сохранять"),
            Tr(L"A Save As window opens before every download.", L"Перед каждой загрузкой открывается окно «Сохранить как»."),
            &g_prefs.askDownload, save));
        p.rows.push_back(RHeader(Tr(L"Downloads list", L"Список загрузок")));
        p.rows.push_back(RToggle(Tr(L"Show the list when a download starts", L"Показывать список, когда начинается загрузка"),
            Tr(L"Otherwise only the downloads button in the toolbar shows the progress.",
               L"Иначе прогресс видно только на кнопке загрузок в панели."),
            &g_prefs.downloadsPopup, save));
        p.rows.push_back(RButton(Tr(L"All downloads", L"Все загрузки"), ShortcutText("downloads").c_str(), Tr(L"Open", L"Открыть"),
            []() { OpenDownloads(); }));
        g_pages.push_back(std::move(p));
    }
    {   // Keyboard
        SPage p; p.group = 3;
        p.name = Tr(L"Keyboard", L"Клавиатура");
        p.icon = L"\uE765";
        p.rows.push_back(RCustom(L"note", Tr(L"Click a combination and press the new keys. Keys already in use are never taken without asking.",
                                             L"Щёлкните по сочетанию и нажмите новые клавиши. Если они уже заняты, Lyra сначала спросит.")));
        for (const ShortcutGroup& g : ShortcutGroups()) {
            p.rows.push_back(RHeader(Tr(g.en, g.ru)));
            for (const char* id : g.ids)
                for (const CommandDef& c : Commands())
                    if (!strcmp(c.id, id)) { p.rows.push_back(RKeys(Tr(c.en, c.ru), id)); break; }
            if (&g == &ShortcutGroups().front()) {
                p.rows.push_back(RInfo(Tr(L"Go to tab 1-8", L"Перейти к вкладке 1–8"), L"Ctrl+1 … 8", true));
                p.rows.push_back(RInfo(Tr(L"Go to last tab", L"Последняя вкладка"), L"Ctrl+9", true));
                p.rows.push_back(RInfo(Tr(L"Go to workspace 1-9", L"Перейти к пространству 1–9"), L"Ctrl+Alt+1 … 9", true));
            }
        }
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Default shortcuts", L"Стандартные сочетания"), Tr(L"All commands get back the keys they came with.", L"Все команды получат клавиши, которые были у них сначала."),
            Tr(L"Restore", L"Вернуть"), []() { ShortcutReset(""); }));
        g_pages.push_back(std::move(p));
    }
    {   // Mouse and Touchpad
        SPage p; p.name = Tr(L"Mouse and Touchpad", L"Мышь и тачпад"); p.icon = L"\uE962"; p.group = 3;
        p.rows.push_back(RHeader(Tr(L"Mouse", L"Мышь")));
        p.rows.push_back(RToggle(Tr(L"Preview links with Alt+click", L"Предпросмотр ссылок по Alt+клику"),
            Tr(L"The link opens in a card over the page. Esc closes it.",
               L"Ссылка открывается в карточке поверх страницы. Esc закрывает её."),
            &g_prefs.linkPreview, save));
        p.rows.push_back(RToggle(Tr(L"Mouse gestures", L"Жесты мышью"),
            Tr(L"Hold the right button and draw: left — back, right — forward, up-down — reload, down — new tab, down-right — close tab, up-left — reopen closed tab.",
               L"Зажмите правую кнопку и проведите: влево — назад, вправо — вперёд, вверх-вниз — обновить, вниз — новая вкладка, вниз-вправо — закрыть вкладку, вверх-влево — вернуть закрытую."),
            &g_prefs.mouseGestures, save));
        p.rows.push_back(RHeader(Tr(L"Touchpad", L"Тачпад")));
        p.rows.push_back(RToggle(Tr(L"Swipe between pages", L"Листать страницы свайпом"),
            Tr(L"Two fingers to the right go back, to the left go forward.",
               L"Двумя пальцами вправо \x2014 назад, влево \x2014 вперёд."),
            &g_prefs.swipeNav, save));
        p.rows.push_back(RToggle(Tr(L"Pinch to zoom", L"Масштаб щипком"),
            Tr(L"Spread two fingers to magnify the page around the pointer.",
               L"Разведите два пальца, чтобы увеличить страницу вокруг курсора."),
            &g_prefs.pinchZoom, save));
        p.rows.push_back(RToggle(Tr(L"Pinch for the tab overview", L"Обзор вкладок щипком"),
            Tr(L"Bring two fingers together on a page at its normal size to see all tabs.",
               L"Сведите два пальца на странице обычного размера, чтобы увидеть все вкладки."),
            &g_prefs.pinchOverview, save));
        g_pages.push_back(std::move(p));
    }
    {   // Webpages
        SPage p; p.name = Tr(L"Webpages", L"Веб-страницы"); p.icon = L"\uE774"; p.group = 4;
        p.rows.push_back(RHeader(Tr(L"Page zoom", L"Масштаб страниц")));
        p.rows.push_back(RSlider(Tr(L"Default zoom", L"Масштаб по умолчанию"),
            Tr(L"Ctrl +, Ctrl - and Ctrl 0 change it too.", L"Также меняется сочетаниями Ctrl +, Ctrl - и Ctrl 0."),
            25, 300, 5,
            []() { return (int)std::lround(g_zoom * 100.0); },
            [](int v) { SetZoom(v / 100.0); },
            [](int v) { return std::to_wstring(v) + L"%"; }));
        p.rows.push_back(RHeader(Tr(L"Fonts", L"Шрифты")));
        p.rows.push_back(RSlider(Tr(L"Default font size", L"Размер шрифта по умолчанию"),
            Tr(L"For pages that do not set their own.", L"Для страниц, которые не задают свой."), 9, 32, 1,
            []() { return g_prefs.defaultFont; },
            [web](int v) { g_prefs.defaultFont = v; web(); },
            [](int v) { return std::to_wstring(v) + L" px"; }));
        p.rows.push_back(RSlider(Tr(L"Minimum font size", L"Наименьший размер шрифта"),
            Tr(L"Smaller text is enlarged. 0 turns it off.", L"Более мелкий текст увеличивается. 0 — выключено."), 0, 24, 1,
            []() { return g_prefs.minFont; },
            [web](int v) { g_prefs.minFont = v; web(); },
            [](int v) { return v == 0 ? std::wstring(Tr(L"Off", L"Выкл.")) : std::to_wstring(v) + L" px"; }));
        p.rows.push_back(RHeader(Tr(L"Spelling", L"Орфография")));
        p.rows.push_back(RToggle(Tr(L"Check spelling", L"Проверять орфографию"),
            WKTextCheckerIsContinuousSpellCheckingAllowed()
                ? Tr(L"Right-click a misspelled word for corrections. Uses the Windows dictionaries.",
               L"Правый клик по слову с ошибкой показывает варианты. Словари Windows.")
                : Tr(L"Windows has no spelling dictionaries here (Settings > Time & language > Language).",
                     L"В Windows не установлены словари (Параметры > Время и язык > Язык)."),
            &g_prefs.spellCheck, []() { SaveSettings(); WKTextCheckerSetContinuousSpellCheckingEnabled(g_prefs.spellCheck); }));
        p.rows.push_back(RHeader(Tr(L"Developer", L"Для разработчиков")));
        p.rows.push_back(RToggle(Tr(L"Developer tools", L"Инструменты разработчика"),
            Tr(L"F12 and Inspect Element in the page menu.", L"F12 и «Просмотреть код» в меню страницы."),
            &g_prefs.devExtras, web));
        g_pages.push_back(std::move(p));
    }
    {   // Translation
        SPage p; p.name = Tr(L"Translation", L"Перевод"); p.icon = L"\uE8C1"; p.group = 4;
        p.rows.push_back(RHeader(L""));
        {
            std::vector<std::wstring> langs;
            for (const auto& l : TranslateLanguages()) langs.push_back(l.name);
            langs[0] = Tr(L"Lyra's language", L"Язык Lyra");
            p.rows.push_back(RChoice(Tr(L"Translate into", L"Переводить на"),
                Tr(L"Pages in other languages show a translate icon in the address field.",
                   L"На страницах на других языках в адресной строке появляется значок перевода."),
                langs,
                []() { return g_prefs.translateTarget; },
                [save](int i) { g_prefs.translateTarget = i; save(); }));
        }
        p.rows.push_back(RChoice(Tr(L"Service", L"Сервис"),
            Tr(L"Google needs nothing; DeepL needs your own API key (DeepL API Free: 500,000 characters a month).",
               L"Google работает сразу; DeepL — со своим ключом API (DeepL API Free: 500 000 символов в месяц)."),
            { Tr(L"Google (no key)", L"Google (без ключа)"), Tr(L"DeepL (API key)", L"DeepL (ключ API)") },
            []() { return g_prefs.translateService; },
            [save](int i) { g_prefs.translateService = i; save(); }));
        p.rows.push_back(RText(Tr(L"DeepL API key", L"Ключ DeepL API"),
            Tr(L"Kept encrypted for your Windows account. Free keys end with :fx.",
               L"Хранится зашифрованным для вашей учётной записи Windows. Бесплатные ключи заканчиваются на :fx."),
            []() { return TranslateGetDeepLKey(); },
            [](const std::wstring& s) { TranslateSetDeepLKey(s); }));
        g_pages.push_back(std::move(p));
    }
    {   // Site permissions: the remembered answers, each can be reset; what every page may use
        SPage p; p.name = Tr(L"Site permissions", L"Разрешения сайтов"); p.icon = L"\uE72E"; p.group = 4;
        auto kindName = [](const std::string& k) -> const wchar_t* {
            if (k == "camera") return Tr(L"Camera", L"Камера");
            if (k == "microphone") return Tr(L"Microphone", L"Микрофон");
            if (k == "notifications") return Tr(L"Notifications", L"Уведомления");
            if (k == "geolocation") return Tr(L"Location", L"Местоположение");
            return L"?";
        };
        const std::vector<SitePermissions> sites = PermissionsList();
        p.rows.push_back(RHeader(Tr(L"Camera, microphone, notifications, location", L"Камера, микрофон, уведомления, местоположение")));
        if (sites.empty()) {
            p.rows.push_back(RInfo(Tr(L"No site has asked yet", L"Сайты ещё не спрашивали"), L""));
        } else {
            for (const SitePermissions& s : sites) {
                std::wstring desc;
                for (auto& [kind, allowed] : s.answers) {
                    if (!desc.empty()) desc += L"  \x00B7  ";
                    desc += std::wstring(kindName(kind)) + L": " + (allowed ? Tr(L"allowed", L"разрешено") : Tr(L"blocked", L"запрещено"));
                }
                const std::string origin = s.origin;
                p.rows.push_back(RButton(s.site.c_str(), desc.c_str(), Tr(L"Reset", L"Сбросить"),
                    [origin]() { PermissionsForgetSite(origin); SettingsLanguageChanged(); }));
            }
            p.rows.push_back(RButton(Tr(L"Reset all", L"Сбросить все"),
                Tr(L"Every site will ask again.", L"Все сайты спросят снова."), Tr(L"Reset", L"Сбросить"), []() {
                    if (MessageDialog(g_setHwnd, Tr(L"Forget every site's answer? Sites will ask again.",
                                                  L"Забыть ответы для всех сайтов? Сайты спросят снова."),
                                    Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) == IDYES) {
                        PermissionsReset();
                        SettingsLanguageChanged();
                    }
                }));
        }
        p.rows.push_back(RHeader(Tr(L"Content", L"Содержимое")));
        p.rows.push_back(RToggle(Tr(L"JavaScript", L"JavaScript"),
            Tr(L"Turning it off breaks most modern websites.", L"Без него не работает большинство современных сайтов."),
            &g_prefs.js, web));
        p.rows.push_back(RToggle(Tr(L"Load images", L"Загружать изображения"),
            Tr(L"Turn off to save data on a slow connection.", L"Отключите, чтобы экономить трафик."), &g_prefs.images, web));
        p.rows.push_back(RToggle(Tr(L"Allow full screen", L"Разрешить полноэкранный режим"),
            Tr(L"Lets pages such as video players use the whole screen.", L"Например, для видеоплееров."),
            &g_prefs.fullscreen, web));
        p.rows.push_back(RToggle(Tr(L"Web Audio", L"Web Audio"),
            Tr(L"Sound that a page makes itself: games, music services, editors.",
               L"Звук, который страница создаёт сама: игры, музыкальные сервисы, редакторы."),
            &g_prefs.webAudio, web));
        p.rows.push_back(RCustom(L"note", Tr(L"Changes apply to pages opened after them.", L"Изменения действуют для страниц, открытых после них.")));
        s_permissionsPage = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
    {   // Privacy
        SPage p; p.name = Tr(L"Privacy", L"Конфиденциальность"); p.icon = L"\uED1A"; p.group = 5;
        p.rows.push_back(RHeader(Tr(L"Ads and trackers", L"Реклама и трекеры")));
        p.rows.push_back(RToggle(Tr(L"Block ads and trackers", L"Блокировать рекламу и трекеры"),
            Tr(L"EasyList, EasyPrivacy and RU AdList. Turn it off for one site in the “More” menu.",
               L"EasyList, EasyPrivacy и RU AdList. Для отдельного сайта: меню «Ещё»."),
            &g_prefs.adBlock, [save]() { AdBlockSetEnabled(g_prefs.adBlock); save(); }));
        p.rows.push_back(RToggle(Tr(L"Protect from tracking", L"Защита от слежки"),
            Tr(L"Your computer is harder to recognize, and embedded content from other sites gets no cookies.",
               L"Узнать ваш компьютер труднее, а вставки с других сайтов не получают cookie."),
            &g_prefs.hideFromTrackers, [save]() { TrackingProtectionApply(); save(); }));
        p.rows.push_back(RToggle(Tr(L"Remove tracking from links", L"Убирать метки слежки из ссылок"),
            Tr(L"utm_source, fbclid, gclid and similar are dropped when a page opens and when a link is copied.",
               L"utm_source, fbclid, gclid и подобные убираются при открытии страницы и копировании ссылки."),
            &g_prefs.stripTracking, save));
        {
            static std::wstring status;                  // the row label must outlive the page build
            status = AdBlockStatusText();
            p.rows.push_back(RButton(Tr(L"Filter lists", L"Списки фильтров"), status.c_str(),
                Tr(L"Update", L"Обновить"), []() { AdBlockUpdateNow(); }));
        }
        p.rows.push_back(RHeader(Tr(L"Website data", L"Данные сайтов")));
        p.rows.push_back(RToggle(Tr(L"Local storage", L"Локальное хранилище"),
            Tr(L"Lets sites remember settings and sign-ins.", L"Сайты могут запоминать настройки и входы."),
            &g_prefs.localStorage, web));
        p.rows.push_back(RToggle(Tr(L"Web databases", L"Веб-базы данных"),
            Tr(L"Used by some web apps that work offline.", L"Нужны некоторым веб-приложениям для работы офлайн."),
            &g_prefs.databases, web));
        p.rows.push_back(RCustom(L"note", Tr(L"Changes apply to pages opened after them.", L"Изменения действуют для страниц, открытых после них.")));
        g_pages.push_back(std::move(p));
    }
    {   // The VPN, and what sites are told instead of the real place
        SPage p; p.name = Tr(L"VPN and location", L"VPN и место"); p.icon = L"\uE707"; p.group = 5;
        const Place* shown = LocationShown();
        const auto apply = [save]() { LocationApply(); save(); };
        p.rows.push_back(RHeader(L"VPN"));
        p.rows.push_back(RButton(Tr(L"WireGuard servers", L"Серверы WireGuard"),
            Tr(L"The .conf files of Proton and other VPN services fit. Lyra keeps them encrypted.", L"Подходят файлы .conf от Proton и других VPN. Lyra хранит их зашифрованными."),
            Tr(L"Add a file\x2026", L"Добавить файл\x2026"), [] { VpnPickFile(g_setHwnd); }));
        for (const VpnServer& server : VpnServers()) {
            const std::string id = server.id;
            const std::wstring title = VpnTitle(server);
            p.rows.push_back(RButton(title.c_str(), title == server.name ? L"" : server.name.c_str(), Tr(L"Delete", L"Удалить"), [id, title] {
                const std::wstring q = Fill(Tr(L"Delete the server \x201C{name}\x201D?\n\nIts key is deleted with it. The file can be downloaded again from the VPN service.",
                                               L"Удалить сервер «{name}»?\n\nВместе с ним удалится его ключ. Файл можно снова скачать у VPN-сервиса."), L"{name}", title);
                if (MessageDialog(g_setHwnd, q.c_str(), Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) VpnRemove(id);
            }));
        }
        std::vector<std::wstring> titles;
        for (const Place& place : Places()) titles.push_back(place.title);
        if (const VpnServer* server = VpnChosen()) {
            const std::string id = server->id;
            std::vector<std::wstring> cities = titles;
            cities.insert(cities.begin(), Tr(L"Not known", L"Неизвестен"));
            p.rows.push_back(RChoice(Tr(L"City of the chosen server", L"Город выбранного сервера"), Tr(L"Lyra finds the country by the name of the file.", L"Страну Lyra узнаёт по имени файла."), std::move(cities),
                [id]() { for (const VpnServer& s : VpnServers()) if (s.id == id) return PlaceIndex(s.zone) + 1; return 0; },
                [id](int i) { VpnSetZone(id, i > 0 && i <= (int)Places().size() ? Places()[(size_t)i - 1].zone : std::string()); }));
            p.rows.push_back(RToggle(Tr(L"Turn the VPN on with Lyra", L"Включать VPN при запуске Lyra"),
                Tr(L"Pages wait until it is connected.", L"Страницы подождут, пока он подключится."), &g_prefs.vpnStart, save));
        }
        p.rows.push_back(RHeader(Tr(L"Location", L"Местоположение")));
        {
            SRow follow = RToggle(Tr(L"Location as the VPN's", L"Местоположение как у VPN"),
                Tr(L"The coordinates and the time zone change together with the server.", L"Координаты и часовой пояс меняются вместе с сервером."), &g_prefs.vpnPlace, nullptr);
            follow.getInt = []() { return g_prefs.vpnPlace && !g_prefs.otherPlace ? 1 : 0; };
            follow.setInt = [](int on) { VpnFollowSet(on != 0); };
            p.rows.push_back(std::move(follow));
        }
        p.rows.push_back(RToggle(Tr(L"Another place for sites", L"Другое место для сайтов"),
            Tr(L"Changes the coordinates and the time zone. Your IP address stays the same, and sites can tell the country by it.",
               L"Меняет координаты и часовой пояс. IP-адрес остаётся прежним, и страну по нему всё равно видно."),
            &g_prefs.otherPlace, [apply]() { apply(); SettingsRefresh(); }));
        p.rows.push_back(RChoice(Tr(L"City", L"Город"), L"", std::move(titles),
            []() { return std::max(0, PlaceIndex(g_prefs.placeZone)); },
            [apply](int i) {
                if (i < 0 || i >= (int)Places().size()) return;
                g_prefs.placeZone = Places()[(size_t)i].zone;
                g_prefs.placeCoords.clear();             // they were of the city before
                g_prefs.otherPlace = true;               // who picks a city wants it shown
                apply();
                SettingsRefresh();
            }));
        p.rows.push_back(RToggle(Tr(L"The language of that place", L"Язык этого места"),
            Tr(L"Sites may open in the language of that country.", L"Сайты могут открыться на языке этой страны."),
            &g_prefs.placeLanguage, apply));
        if (shown) {
            wchar_t usual[64];
            swprintf(usual, 64, L"%.4f, %.4f", shown->latitude, shown->longitude);
            p.rows.push_back(RHeader(Tr(L"Details", L"Подробнее")));
            SRow coords = RText(Tr(L"Coordinates", L"Координаты"),
                Tr(L"Latitude and longitude. Empty: the middle of the city.", L"Широта и долгота. Пусто: середина города."),
                []() { return g_prefs.placeCoords; },
                [apply](const std::wstring& text) {
                    double a = 0, o = 0;
                    g_prefs.placeCoords = LocationParse(text, a, o) ? text : std::wstring();
                    apply();
                    SettingsRefresh();
                });
            coords.right = usual;
            if (g_prefs.otherPlace) p.rows.push_back(std::move(coords));
            else p.rows.push_back(RInfo(Tr(L"Coordinates", L"Координаты"), usual));
            p.rows.push_back(RInfo(Tr(L"Time zone", L"Часовой пояс"), ToWide(shown->zone)));
        }
        p.rows.push_back(RCustom(L"note", Tr(L"Sites still ask before they get the location. Open pages may need a reload.",
                                             L"Сайты по-прежнему спрашивают разрешение на местоположение. Открытые страницы, возможно, придётся обновить.")));
        s_locationPage = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
    {   // Security
        SPage p; p.name = Tr(L"Security", L"Безопасность"); p.icon = L"\uEA18"; p.group = 5;
        p.rows.push_back(RHeader(Tr(L"Connection", L"Соединение")));
        p.rows.push_back(RToggle(Tr(L"HTTPS-only mode", L"Режим «только HTTPS»"),
            Tr(L"When a site has no secure connection, Lyra asks before opening it. Local network addresses are left alone.",
               L"Если у сайта нет защищённого соединения, Lyra спросит, открывать ли его. Адреса локальной сети не затрагиваются."),
            &g_prefs.httpsOnly, save));
        {
            static std::wstring allowed;                 // the row label must outlive the page build
            const size_t n = HttpsExceptionCount();
            allowed = n ? Fill(Tr(L"Sites: {count}", L"Сайтов: {count}"), L"{count}", std::to_wstring(n))
                        : std::wstring(Tr(L"None", L"Нет"));
            p.rows.push_back(RButton(Tr(L"Sites allowed over HTTP", L"Сайты, разрешённые по HTTP"), allowed.c_str(),
                Tr(L"Clear", L"Очистить"), []() { HttpsExceptionsClear(); SettingsLanguageChanged(); }));
        }
        p.rows.push_back(RToggle(Tr(L"Check for revoked certificates", L"Проверять отозванные сертификаты"),
            Tr(L"A site whose certificate was withdrawn does not open. The issuers are not told which site you opened.",
               L"Сайт с отозванным сертификатом не откроется. Какой сайт вы открыли, центрам сертификации не сообщается."),
            &g_prefs.revokedCertificates, save));
        p.rows.push_back(RHeader(Tr(L"Deceptive sites", L"Мошеннические сайты")));
        p.rows.push_back(RToggle(Tr(L"Warn about deceptive sites", L"Предупреждать о мошеннических сайтах"),
            Tr(L"The open Phishing.Database list, updated twice a day. Addresses are checked on this computer and never sent anywhere.",
               L"Открытый список Phishing.Database, обновляется дважды в день. Адреса проверяются на этом компьютере и никуда не отправляются."),
            &g_prefs.dangerousSites, [save]() { DangerousSitesSetEnabled(g_prefs.dangerousSites); save(); }));
        {
            static std::wstring status;                  // the row label must outlive the page build
            status = DangerousSitesStatus();
            p.rows.push_back(RButton(Tr(L"Phishing list", L"Список фишинговых сайтов"), status.c_str(),
                Tr(L"Update", L"Обновить"), []() { DangerousSitesUpdateNow(); }));
        }
        p.rows.push_back(RHeader(Tr(L"Embedded content", L"Встроенное содержимое")));
        p.rows.push_back(RToggle(Tr(L"Isolate content from other sites", L"Изолировать содержимое других сайтов"),
            Tr(L"Ads, players and other frames run apart from the page, so neither can read the other's memory. Experimental: needs more memory. Takes effect after Lyra restarts.",
               L"Реклама, плееры и другие фреймы работают отдельно от страницы и не могут читать память друг друга. Экспериментально: нужно больше памяти. Вступит в силу после перезапуска Lyra."),
            &g_prefs.isolateFrames, save));
        g_pages.push_back(std::move(p));
    }
    {   // Passwords: the manager, the saved sign-ins
        SPage p; p.name = Tr(L"Passwords", L"Пароли"); p.icon = L"\uE8D7"; p.group = 5;
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RChoice(Tr(L"Password manager", L"Менеджер паролей"),
            Tr(L"Lyra keeps passwords on this computer, encrypted. To have them on your other devices, turn them on under Sync.",
               L"Lyra хранит пароли на этом компьютере в зашифрованном виде. Перенести их на другие устройства можно в разделе «Синхронизация»."),
            { Tr(L"Lyra", L"Lyra"), L"Bitwarden", L"Proton Pass", Tr(L"Don't save passwords", L"Не сохранять пароли") },
            []() { return ExtensionPasswordManagerChoice(); },
            [](int i) { ExtensionSetPasswordManager(i); }));
        const std::vector<SavedPassword> list = PasswordsList();
        p.rows.push_back(RHeader(Tr(L"Saved passwords", L"Сохранённые пароли")));
        p.rows.push_back(RButton(Tr(L"Import passwords", L"Импорт паролей"),
                                 Tr(L"From a CSV file: Chrome, Edge, Opera, Firefox, Bitwarden",
                                    L"Из CSV-файла: Chrome, Edge, Opera, Firefox, Bitwarden"),
                                 Tr(L"Choose a file\x2026", L"Выбрать файл\x2026"), []() { ImportPasswordsCsv(); }));
        if (list.empty())
            p.rows.push_back(RInfo(Tr(L"No saved passwords yet", L"Сохранённых паролей пока нет"), L""));
        for (const SavedPassword& e : list) {
            const std::wstring site = PasswordsSiteName(e.origin);
            const std::wstring user = e.username.empty() ? std::wstring(Tr(L"(no username)", L"(без имени)")) : e.username;
            const std::string origin = e.origin;
            const std::wstring username = e.username;
            p.rows.push_back(RButton(site.c_str(), user.c_str(), Tr(L"Actions\x2026", L"Действия\x2026"),
                [origin, username]() { PasswordActions(origin, username); }));
        }
        const std::vector<std::string> never = PasswordsNeverList();
        if (!never.empty()) {
            p.rows.push_back(RHeader(Tr(L"Not saved for", L"Исключения")));
            for (const std::string& o : never) {
                const std::wstring site = PasswordsSiteName(o);
                const std::string origin = o;
                p.rows.push_back(RButton(site.c_str(), L"", Tr(L"Remove", L"Убрать"),
                    [origin]() { PasswordsRemoveNever(origin); SettingsLanguageChanged(); }));
            }
        }
        s_passwordsPageIndex = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
    {   // History
        SPage p; p.name = Tr(L"History", L"История"); p.icon = L"\uE81C"; p.group = 5;
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RToggle(Tr(L"Remember history", L"Сохранять историю"),
            Tr(L"Visited pages, for the history page, suggestions and frequently visited sites.",
               L"Посещённые страницы — для истории, подсказок и часто посещаемых сайтов."),
            &g_prefs.recordHistory, save));
        p.rows.push_back(RButton(Tr(L"History", L"История"), ShortcutText("history").c_str(), Tr(L"Open", L"Открыть"),
            []() { OpenHistory(); }));
        p.rows.push_back(RButton(Tr(L"Import history", L"Импорт истории"),
            Tr(L"From Chrome, Edge, Yandex Browser, Brave, Opera, Vivaldi or Firefox on this PC.",
               L"Из Chrome, Edge, Яндекс Браузера, Brave, Opera, Vivaldi или Firefox на этом компьютере."),
            Tr(L"Choose\x2026", L"Выбрать\x2026"), []() { ImportHistoryMenu(); }));
        g_pages.push_back(std::move(p));
    }
    {   // Clear browsing data: now, and on every exit
        SPage p; p.name = Tr(L"Clear browsing data", L"Очистка данных"); p.icon = L"\uE74D"; p.group = 5;
        const std::function<void()> none = []() {};
        p.rows.push_back(RHeader(Tr(L"Period", L"Период")));
        p.rows.push_back(RChoice(Tr(L"Time range", L"Временной диапазон"),
            Tr(L"Data stored or changed in this period.", L"Данные, сохранённые или изменённые за это время."),
            ClearDataRanges(), []() { return s_clearChoice.range; }, [](int v) { s_clearChoice.range = v; }));
        p.rows.push_back(RHeader(Tr(L"Data", L"Данные")));
        p.rows.push_back(RToggle(Tr(L"Browsing history", L"История посещений"),
            Tr(L"Visited pages, address bar suggestions and recently closed tabs.",
               L"Посещённые страницы, подсказки адресной строки и недавно закрытые вкладки."),
            &s_clearChoice.history, none));
        p.rows.push_back(RToggle(Tr(L"Cookies and site data", L"Cookie и данные сайтов"),
            Tr(L"Signs you out of most sites.", L"Вы выйдете из большинства сайтов."),
            &s_clearChoice.cookies, none));
        p.rows.push_back(RToggle(Tr(L"Cached images and files", L"Изображения и файлы в кэше"),
            Tr(L"Frees space; sites load a little slower the first time.",
               L"Освобождает место; сайты в первый раз загрузятся чуть дольше."),
            &s_clearChoice.cache, none));
        p.rows.push_back(RToggle(Tr(L"Downloads list", L"Список загрузок"),
            Tr(L"The downloaded files stay on disk.", L"Сами файлы остаются на диске."),
            &s_clearChoice.downloads, none));
        p.rows.push_back(RToggle(Tr(L"Site permissions", L"Разрешения сайтов"),
            Tr(L"Camera, microphone, notifications and location: sites will ask again.",
               L"Камера, микрофон, уведомления и местоположение: сайты спросят снова."),
            &s_clearChoice.permissions, none));
        p.rows.push_back(RToggle(Tr(L"Saved passwords", L"Сохранённые пароли"),
            Tr(L"Used in this period. They cannot be restored.", L"Использованные за этот период. Вернуть их нельзя."),
            &s_clearChoice.passwords, none));
        p.rows.push_back(RButton(Tr(L"Clear the chosen data", L"Удалить выбранные данные"), s_clearStatus.c_str(),
            Tr(L"Clear", L"Удалить"), []() { ClearChosenData(); }));
        p.rows.push_back(RHeader(Tr(L"When Lyra closes", L"При закрытии Lyra")));
        p.rows.push_back(RToggle(Tr(L"Browsing history", L"История посещений"),
            Tr(L"Visited pages, address bar suggestions, recently closed tabs. The open tabs still come back.",
               L"Посещённые страницы, подсказки адресной строки, недавно закрытые вкладки. Открытые вкладки всё равно вернутся."),
            &g_prefs.clearExitHistory, save));
        p.rows.push_back(RToggle(Tr(L"Cookies and site data", L"Cookie и данные сайтов"),
            Tr(L"Signs you out of most sites.", L"Выходит из аккаунтов на большинстве сайтов."),
            &g_prefs.clearExitCookies, save));
        p.rows.push_back(RToggle(Tr(L"Cached images and files", L"Изображения и файлы в кэше"),
            Tr(L"Pages load a little slower the first time after that.", L"Страницы в первый раз после этого грузятся чуть дольше."),
            &g_prefs.clearExitCache, save));
        p.rows.push_back(RToggle(Tr(L"Downloads list", L"Список загрузок"),
            Tr(L"The downloaded files stay.", L"Сами скачанные файлы остаются."),
            &g_prefs.clearExitDownloads, save));
        s_clearDataPageIndex = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
    const int extensionsPage = (int)g_pages.size();
    {   // Extensions
        SPage p; p.name = Tr(L"Extensions", L"Расширения"); p.icon = L"\uEA86"; p.group = 6;
        p.rows.push_back(RHeader(Tr(L"Installed", L"Установленные")));
        const std::vector<ExtensionInfo>& list = ExtensionsList();
        if (list.empty())
            p.rows.push_back(RInfo(Tr(L"No extensions yet", L"Расширений пока нет"), L""));
        static bool unused = false;
        for (size_t k = 0; k < list.size(); ++k) {
            const std::wstring id = list[k].id;
            std::wstring desc = list[k].version.empty() ? L"" : Tr(L"Version ", L"Версия ") + list[k].version;
            if (!list[k].description.empty()) desc += (desc.empty() ? L"" : L" \x00B7 ") + list[k].description;
            SRow r = RToggleGear(list[k].name.c_str(), desc.c_str(), &unused, nullptr,
                [k]() { if (k < s_extensionPages.size()) SettingsOpenPage(s_extensionPages[k]); });
            r.getInt = [id]() { for (auto& e : ExtensionsList()) if (e.id == id) return e.enabled ? 1 : 0; return 0; };
            r.setInt = [id](int on) { ExtensionSetEnabled(id, on != 0); };
            p.rows.push_back(std::move(r));
        }
        p.rows.push_back(RHeader(Tr(L"Safe mode", L"Безопасный режим")));
        if (g_safeMode)
            p.rows.push_back(RButton(Tr(L"Lyra runs in safe mode", L"Lyra работает в безопасном режиме"),
                Tr(L"Until Lyra restarts, extensions are off and pages are drawn without the graphics card. Turn off or remove the extension that causes trouble, then restart.",
                   L"До перезапуска Lyra расширения выключены, а страницы рисуются без видеокарты. Выключите или удалите расширение, из-за которого были проблемы, и перезапустите Lyra."),
                Tr(L"Restart normally", L"Перезапустить как обычно"), []() { SafeModeRestart(false); }));
        else
            p.rows.push_back(RButton(Tr(L"Restart in safe mode", L"Перезапустить в безопасном режиме"),
                Tr(L"Lyra starts with every extension off and draws pages without the graphics card, for when an extension or the graphics driver breaks pages or Lyra itself. Holding Shift while Lyra starts does the same.",
                   L"Lyra запустится со всеми расширениями выключенными и будет рисовать страницы без видеокарты \x2014 на случай, если расширение или драйвер видеокарты ломает страницы или саму Lyra. То же самое, если держать Shift при запуске Lyra."),
                Tr(L"Restart", L"Перезапустить"), []() { SafeModeRestart(true); }));
        p.rows.push_back(RHeader(Tr(L"Add an extension", L"Добавить расширение")));
        p.rows.push_back(RButton(L"Chrome Web Store",
            Tr(L"Opens in a tab: on an extension\u2019s page, \u201cAdd to Lyra\u201d (in place of the store\u2019s own button) installs it.",
               L"Откроется во вкладке: на странице расширения кнопка \u00ABУстановить в Lyra\u00BB (на месте кнопки магазина) установит его."),
            Tr(L"Open", L"Открыть"),
            []() { CreateTab(L"https://chromewebstore.google.com/category/extensions"); if (g_hWnd) SetForegroundWindow(g_hWnd); }));
        p.rows.push_back(RButton(L"Firefox Add-ons",
            Tr(L"The same for Firefox extensions.", L"То же для расширений Firefox."),
            Tr(L"Open", L"Открыть"),
            []() { CreateTab(L"https://addons.mozilla.org/firefox/extensions/"); if (g_hWnd) SetForegroundWindow(g_hWnd); }));
        p.rows.push_back(RButton(Tr(L"Install from a file", L"Установить из файла"),
            Tr(L"A .crx (Chrome), .xpi (Firefox) or .zip file.", L"Файл .crx (Chrome), .xpi (Firefox) или .zip."),
            Tr(L"Choose\x2026", L"Выбрать\x2026"),
            []() { ExtensionInstallFromFile(); }));
        p.rows.push_back(RButton(Tr(L"Load an unpacked extension", L"Загрузить распакованное"),
            Tr(L"A folder with manifest.json, e.g. one you are writing.", L"Папка с manifest.json, например своё расширение в разработке."),
            Tr(L"Choose\x2026", L"Выбрать\x2026"),
            []() { ExtensionInstallFromFolder(); }));
        p.rows.push_back(RCustom(L"note",
            Tr(L"Not supported yet: cookies, the side panel and keyboard shortcuts of extensions. Extensions that need them work in part.",
               L"Пока не поддерживаются: доступ к cookie, боковая панель и сочетания клавиш расширений. Расширения, которым они нужны, работают частично.")));
        g_pages.push_back(std::move(p));
    }
    {   // Performance
        SPage p; p.name = Tr(L"Performance", L"Производительность"); p.icon = L"\uEC4A"; p.group = 6;
        p.rows.push_back(RHeader(Tr(L"Tabs", L"Вкладки")));
        p.rows.push_back(RSegmented(Tr(L"Ready tabs", L"Готовые вкладки"),
            Tr(L"The tabs used last stay drawn, so switching back to them is instant. More uses more memory.",
               L"Последние открытые вкладки остаются отрисованными — переключение на них мгновенное. Больше — больше памяти."),
            { Tr(L"Off", L"Выкл."), L"1", L"2", L"4" },
            []() { return g_prefs.warmTabs >= 4 ? 3 : g_prefs.warmTabs; },
            [save](int i) { g_prefs.warmTabs = i == 3 ? 4 : i; RefreshLayout(); save(); }));
        p.rows.push_back(RToggle(Tr(L"Prepare the new tab", L"Готовить новую вкладку заранее"),
            Tr(L"A start page waits in the background, so a new tab appears at once.",
               L"Стартовая страница ждёт в фоне, и новая вкладка появляется сразу."),
            &g_prefs.spareTab, [save]() { if (g_prefs.spareTab) ScheduleSpareTab(300); else DiscardSpareTab(); save(); }));
        p.rows.push_back(RHeader(Tr(L"Memory", L"Память")));
        p.rows.push_back(RToggle(Tr(L"Put unused tabs to sleep", L"Усыплять неиспользуемые вкладки"),
            Tr(L"Tabs not opened for a while leave the memory and load again when you open them.",
               L"Вкладки, которые давно не открывали, выгружаются из памяти и загружаются снова при переходе на них."),
            &g_prefs.sleepTabs, save));
        p.rows.push_back(RChoice(Tr(L"Sleep after", L"Усыплять через"),
            Tr(L"Sooner when Windows is short of memory. Never tabs that play sound or have typed text.",
               L"Раньше, если Windows не хватает памяти. Вкладки со звуком или введённым текстом не усыпляются."),
            { Tr(L"5 minutes", L"5 минут"), Tr(L"15 minutes", L"15 минут"), Tr(L"30 minutes", L"30 минут"),
              Tr(L"1 hour", L"1 час"), Tr(L"2 hours", L"2 часа") },
            []() { return g_prefs.sleepAfter; }, [save](int i) { g_prefs.sleepAfter = i; save(); }));
        p.rows.push_back(RToggle(Tr(L"Compress idle memory", L"Сжимать память в простое"),
            Tr(L"Background tabs and extensions that do nothing give their memory to Windows to compress.",
               L"Фоновые вкладки и расширения, которые ничего не делают, отдают память Windows на сжатие."),
            &g_prefs.memorySaver, save));
        p.rows.push_back(RHeader(Tr(L"Graphics", L"Графика")));
        p.rows.push_back(RSegmented(Tr(L"Frame rate", L"Частота кадров"),
            Tr(L"60 fps spares the graphics card and the battery. Auto uses it on battery power.",
               L"60 кадров берегут видеокарту и батарею. «Авто» включает их при работе от батареи."),
            { Tr(L"Display", L"Как монитор"), L"60", Tr(L"Auto", L"Авто") },
            []() { return g_prefs.frameRate; },
            [save](int i) { g_prefs.frameRate = i; ApplyFrameRate(); save(); }));
        p.rows.push_back(RToggle(Tr(L"Draw pages without the graphics card", L"Рисовать страницы без видеокарты"),
            Tr(L"For when pages stay black or their text looks broken. Takes effect after Lyra restarts.",
               L"Если страницы остаются чёрными или текст выглядит сломанным. Действует после перезапуска Lyra."),
            &g_prefs.softwareRendering, save));
        g_pages.push_back(std::move(p));
    }
    {   // Support Lyra
        SPage p; p.group = 7;
        p.name = Tr(L"Support Lyra", L"Поддержать Lyra");
        p.icon = L"\uEB51";
       
        auto open = [](const wchar_t* url) { CreateTab(url); if (g_hWnd) SetForegroundWindow(g_hWnd); };
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RCustom(L"note",
            Tr(L"Lyra is an independent browser with its own WebKit engine, made in spare time. If you like it, you can help it grow.",
               L"Lyra \x2014 независимый браузер на собственном движке WebKit, его делают в свободное время. Если он вам нравится, вы можете помочь ему развиваться.")));
        p.rows.push_back(RButton(Tr(L"Donate", L"Пожертвовать"),
            Tr(L"Ways to support the project with money.", L"Способы поддержать проект деньгами."),
            Tr(L"Open", L"Открыть"),
            [open]() { open(kSupportUrl); }));
        p.rows.push_back(RHeader(Tr(L"Other ways", L"Другие способы")));
        p.rows.push_back(RButton(Tr(L"Star Lyra on GitHub", L"Звезда на GitHub"),
            Tr(L"Helps other people find the project.", L"Так проект проще найти другим."),
            Tr(L"Open", L"Открыть"),
            [open]() { open(kRepoUrl); }));
        p.rows.push_back(RButton(Tr(L"Report a bug or suggest an idea", L"Сообщить об ошибке или предложить идею"),
            Tr(L"Issues on GitHub.", L"Раздел Issues на GitHub."),
            Tr(L"Open", L"Открыть"),
            [open]() { open(kIssuesUrl); }));
        g_pages.push_back(std::move(p));
    }
    {   // About
        SPage p; p.group = 7;
        p.name = Tr(L"About", L"О программе");
        p.icon = L"\uE946";
       
        p.rows.push_back(RHeader(kAppName));
        p.rows.push_back(RInfo(Tr(L"Engine", L"Движок"), L"WebKit"));
        p.rows.push_back(RInfo(Tr(L"Version", L"Версия"), LYRA_VERSION_WSTR));
        p.rows.push_back(RHeader(Tr(L"Updates", L"Обновления")));
        {   // Updates: the line under the label and the button follow the updater
            SRow r = RButton(Tr(L"Updates", L"Обновления"), L" ", L"", []() {
                if (UpdaterReady()) UpdaterRestartAndInstall();
                else if (UpdaterSupported() && !UpdaterBusy()) UpdaterCheckNow();
            });
            r.getStr = []() { return UpdaterStatus(); };
            r.fmt = [](int) { return UpdaterDownloading() ? std::wstring() : std::wstring(UpdaterReady() ? Tr(L"Restart", L"Перезапустить") : Tr(L"Check now", L"Проверить")); };
            p.rows.push_back(r);
        }
        p.rows.push_back(RToggle(Tr(L"Update automatically", L"Обновлять автоматически"),
            Tr(L"Downloads new versions in the background; they install when Lyra restarts.",
               L"Новые версии загружаются в фоне и ставятся при перезапуске Lyra."),
            &g_prefs.autoUpdate, save));
        p.rows.push_back(RHeader(Tr(L"Settings", L"Настройки")));
        p.rows.push_back(RInfo(Tr(L"Settings file", L"Файл настроек"), g_settingsFile));
        p.rows.push_back(RButton(Tr(L"Settings folder", L"Папка настроек"), L"", Tr(L"Open", L"Открыть"),
            []() { ShellExecuteW(nullptr, L"open", g_settingsDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }));
        p.rows.push_back(RHeader(Tr(L"Problems", L"Проблемы")));
        p.rows.push_back(RButton(Tr(L"Report a problem", L"Сообщить о проблеме"),
            Tr(L"Saves a file with Lyra's log and this computer's details and opens a new issue on GitHub. Nothing is sent by itself.",
               L"Сохраняет файл с журналом Lyra и сведениями о компьютере и открывает новое обращение на GitHub. Само ничего не отправляется."),
            Tr(L"Report\x2026", L"Сообщить\x2026"),
            []() { ReportProblem(g_setHwnd); }));
        g_pages.push_back(std::move(p));
    }
    // ---- detail pages (not in the sidebar) ----------------------------------
    s_extensionPages.clear();
    for (const ExtensionInfo& ex : ExtensionsList()) {   // an extension's page, from its gear
        SPage p; p.name = ex.name; p.icon = L"\uEA86";
        p.parent = extensionsPage;
        const std::wstring id = ex.id;
        p.rows.push_back(RHeader(Tr(L"About", L"О расширении")));
        p.rows.push_back(RInfo(Tr(L"Version", L"Версия"), ex.version.empty() ? L"\x2014" : ex.version));
        if (!ex.description.empty()) p.rows.push_back(RInfo(ex.description.c_str(), L""));
        p.rows.push_back(RInfo(Tr(L"Manifest", L"Манифест"), L"v" + std::to_wstring(ex.manifestVersion)));
        if (ex.hasAction) {
            static bool unusedPin = false;
            SRow r = RToggle(Tr(L"Show on the toolbar", L"Показывать на панели"),
                             Tr(L"Its button with the pop-up, left of the menu.", L"Кнопка расширения со всплывающим окном, слева от меню."), &unusedPin, nullptr);
            r.getInt = [id]() { for (auto& e : ExtensionsList()) if (e.id == id) return e.pinned ? 1 : 0; return 0; };
            r.setInt = [id](int on) { ExtensionSetPinned(id, on != 0); };
            p.rows.push_back(std::move(r));
        }
        p.rows.push_back(RInfo(Tr(L"Changes pages", L"Изменяет страницы"),
            ex.contentScripts ? std::wstring(Tr(L"Yes", L"Да")) : std::wstring(Tr(L"No", L"Нет"))));
        if (!ex.permissions.empty()) {
            p.rows.push_back(RHeader(Tr(L"Permissions", L"Разрешения")));
            for (const std::wstring& perm : ex.permissions) p.rows.push_back(RInfo(perm.c_str(), L""));
        }
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Files", L"Файлы"), Tr(L"The extension's folder.", L"Папка расширения."), Tr(L"Open", L"Открыть"),
            [dir = ex.dir]() { ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }));
        p.rows.push_back(RButton(Tr(L"Remove extension", L"Удалить расширение"),
            Tr(L"Its settings are deleted too.", L"Его настройки тоже удалятся."), Tr(L"Remove\x2026", L"Удалить\x2026"),
            [id, extensionsPage]() {
                if (MessageDialog(g_setHwnd, Tr(L"Remove this extension?", L"Удалить это расширение?"), Tr(L"Lyra Settings", L"Настройки Lyra"),
                                MB_YESNO | MB_ICONQUESTION) != IDYES) return;
                ExtensionRemove(id);
                SettingsOpenPage(extensionsPage);
            }));
        s_extensionPages.push_back((int)g_pages.size());
        g_pages.push_back(std::move(p));
    }
    s_themePages.clear();
    for (const CustomTheme& th : CustomThemes()) {     // a theme's page, from its gear in Settings > Themes
        SPage p; p.name = th.name; p.icon = L"\uE91B";
        p.parent = themesPage;
        const std::wstring id = th.id;
        static bool unused = false;
        auto option = [&p, id](const wchar_t* label, const wchar_t* desc, CustomThemeOption what) {
            SRow r = RToggle(label, desc, &unused, nullptr);
            r.getInt = [id, what]() {
                for (const CustomTheme& t : CustomThemes())
                    if (t.id == id) return (what == kThemeColors ? t.useColors : what == kThemeAccent ? t.useAccent : t.useWallpaper) ? 1 : 0;
                return 0;
            };
            r.setInt = [id, what](int on) { CustomThemeSetOption(id, what, on != 0); };
            p.rows.push_back(std::move(r));
        };
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RCustom((L"theme-card:" + id).c_str(), Tr(L"Preview", L"Предпросмотр")));
        {
            SRow r = RToggle(Tr(L"Use this theme", L"Использовать эту тему"), L"", &unused, nullptr);
            r.getInt = [id]() { return g_activeTheme == id ? 1 : 0; };
            r.setInt = [id](int on) { CustomThemeActivate(on ? id : L""); };
            p.rows.push_back(std::move(r));
        }
        p.rows.push_back(RText(Tr(L"Name", L"Название"), L"",
            [id]() { for (const CustomTheme& t : CustomThemes()) if (t.id == id) return t.name; return std::wstring(); },
            [id](const std::wstring& s) { CustomThemeRename(id, s); }));
        p.rows.push_back(RHeader(Tr(L"Colors", L"Цвета")));
        auto color = [&p, id](const wchar_t* label, const wchar_t* desc, CustomThemeColor which) {
            p.rows.push_back(RColor(label, desc, [id, which]() { return CustomThemeColorGet(id, which); },
                                    [id, which](const std::wstring& s) { CustomThemeColorSet(id, which, s); }));
        };
        color(Tr(L"Background", L"Фон"), Tr(L"Toolbar and tab strip.", L"Панель инструментов и полоса вкладок."), kThemeBack);
        color(Tr(L"Text", L"Текст"), Tr(L"Text and icons.", L"Надписи и значки."), kThemeFore);
        color(Tr(L"Highlight", L"Выделение"), Tr(L"Switches, the loading line, chosen items.", L"Переключатели, линия загрузки, выбранные пункты."), kThemeHighlight);
        color(Tr(L"Active tab", L"Активная вкладка"), L"", kThemeTab);
        color(Tr(L"Empty page", L"Пустая страница"), Tr(L"The page area before a page appears.", L"Область страницы до её появления."), kThemeWindow);
        {
            SRow r = RToggle(Tr(L"Active tab color on the panels", L"Цвет активной вкладки на панелях"),
                Tr(L"The toolbar and tab strip take it too.", L"Им красятся и панель инструментов, и полоса вкладок."), &unused, nullptr);
            r.getInt = [id]() { for (const CustomTheme& t : CustomThemes()) if (t.id == id) return t.accentOnWindow ? 1 : 0; return 0; };
            r.setInt = [id](int on) { CustomThemeSetAccentOnWindow(id, on != 0); };
            p.rows.push_back(std::move(r));
        }
        p.rows.push_back(RHeader(Tr(L"Background picture", L"Фоновая картинка")));
        p.rows.push_back(RButton(Tr(L"Picture", L"Картинка"), Tr(L"Wallpaper of the start page.", L"Обои стартовой страницы."),
            Tr(L"Choose\x2026", L"Выбрать\x2026"), [id]() { CustomThemePickPicture(id); }));
        if (!th.picture.empty())
            p.rows.push_back(RButton(Tr(L"Remove picture", L"Убрать картинку"), L"", Tr(L"Remove", L"Удалить"),
                [id]() { CustomThemeRemovePicture(id); }));
        p.rows.push_back(RHeader(Tr(L"Theme contents", L"Состав темы")));
        option(Tr(L"Colors", L"Цвета"),
               Tr(L"Tab strip, toolbar, address field and menus; light or dark follows the theme.",
                  L"Панель вкладок, панель инструментов, адресная строка и меню; светлая или тёмная — как у темы."),
               kThemeColors);
        option(Tr(L"Accent color", L"Акцентный цвет"),
               Tr(L"Highlights, the loading line, chosen items.", L"Подсветка, линия загрузки, выбранные пункты."),
               kThemeAccent);
        if (!th.picture.empty())
            option(Tr(L"Start page wallpaper", L"Обои стартовой страницы"),
                   Tr(L"Turning the theme on puts its picture on the start page. The picture stays among the wallpapers anyway.",
                      L"Когда тема включается, её картинка становится обоями. Среди обоев она есть в любом случае."),
                   kThemeWallpaper);
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Copy of the theme", L"Копия темы"),
            Tr(L"For trying changes without touching this one.", L"Чтобы пробовать изменения, не трогая эту."), Tr(L"Create", L"Создать"),
            [id]() { SettingsOpenTheme(CustomThemeCopy(id)); }));
        p.rows.push_back(RButton(Tr(L"Delete theme", L"Удалить тему"),
            Tr(L"Its picture also leaves the wallpapers.", L"Её картинка тоже пропадёт из обоев."),
            Tr(L"Delete\x2026", L"Удалить\x2026"),
            [id, themesPage]() {
                if (MessageDialog(g_setHwnd, Tr(L"Delete this theme?", L"Удалить эту тему?"), Tr(L"Lyra Settings", L"Настройки Lyra"),
                                MB_YESNO | MB_ICONQUESTION) != IDYES) return;
                CustomThemeDelete(id);
                SettingsOpenPage(themesPage);
            }));
        s_themePages.push_back((int)g_pages.size());
        g_pages.push_back(std::move(p));
    }
    {   // Animations, from the gear next to Appearance > Animations
        SPage p; p.name = Tr(L"Animations", L"Анимации"); p.icon = L"\uE945";
        p.parent = appearancePage;
        p.rows.push_back(RHeader(Tr(L"General", L"Общие")));
        p.rows.push_back(RToggle(Tr(L"Animations", L"Анимации"),
            Tr(L"Off makes every change instant.", L"Если выключить, всё меняется мгновенно."), &g_prefs.animations, repaint));
        p.rows.push_back(RSlider(Tr(L"Speed", L"Скорость"),
            Tr(L"100% is the default; higher is faster.", L"100% — по умолчанию; больше — быстрее."), 25, 300, 5,
            []() { return g_prefs.animSpeed; },
            [save](int v) { g_prefs.animSpeed = v; save(); },
            [](int v) { return std::to_wstring(v) + L"%"; }));
        p.rows.push_back(RHeader(Tr(L"Elements", L"Элементы")));
        p.rows.push_back(RToggle(Tr(L"Tabs", L"Вкладки"),
            Tr(L"Tabs slide and grow when opened, closed or switched.", L"Вкладки плавно сдвигаются и растут при открытии, закрытии и переключении."),
            &g_prefs.animTabs, repaint));
        p.rows.push_back(RToggle(Tr(L"Hover highlights", L"Подсветка при наведении"),
            Tr(L"Buttons and tabs fade their highlight in and out.", L"Подсветка кнопок и вкладок плавно появляется и гаснет."),
            &g_prefs.animHover, repaint));
        p.rows.push_back(RHeader(Tr(L"Closing tabs", L"Закрытие вкладок")));
        p.rows.push_back(RSlider(Tr(L"Resize delay", L"Задержка перед расширением"),
            Tr(L"How long tabs keep their width after the pointer leaves the tab bar.",
               L"Сколько вкладки ждут, когда курсор ушёл с полосы вкладок."),
            0, 2000, 50,
            []() { return g_prefs.tabResizeDelay; },
            [save](int v) { g_prefs.tabResizeDelay = v; save(); },
            [](int v) { return v == 0 ? std::wstring(Tr(L"Off", L"Выкл.")) : std::to_wstring(v) + Tr(L" ms", L" мс"); }));
        s_animationsPage = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
}
