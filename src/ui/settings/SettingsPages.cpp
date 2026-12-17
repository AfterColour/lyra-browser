// Lyra — содержимое разделов настроек и сброс к значениям по умолчанию.
#include "app/Profiles.h"
#include "ui/ProfilesUi.h"
#include "ui/settings/SettingsPages.h"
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
#include "core/Url.h"
#include "browser/StartPage.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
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
#include "browser/Extensions.h"
#include "browser/ExtensionStore.h"
#include "ui/settings/SettingsModel.h"
#include "ui/settings/SettingsWindow.h"
#include "LyraVersion.h"
#include "app/Updater.h"
#include "app/BugReport.h"

// Icon background colours in the sidebar
static const Color kTintPink(214, 69, 126);
static const Color kTintGray(122, 128, 138), kTintPurple(107, 91, 214), kTintBlue(31, 122, 224),
                   kTintOrange(217, 120, 11), kTintGreen(46, 143, 71), kTintTeal(29, 147, 168),
                   kTintGraphite(94, 99, 107);

static void ResetAllSettings() {
    const int oldLanguage = g_prefs.language;
    const bool onboarded = g_prefs.onboarded;
    g_prefs = Prefs();
    g_prefs.onboarded = onboarded;
    g_homePage = kStartAlias;
    g_downloadDir.clear();
    g_searchEngine = L"https://duckduckgo.com/?q=";
    ApplyWebPrefs();
    SetZoom(1.0);                         // also saves
    ApplyTheme(ResolveDark());
    ApplyChromeSettings();
    SaveSettings();
    if (oldLanguage != g_prefs.language) SettingsLanguageChanged();
    SettingsRefresh();
}

static int s_passwordsPageIndex = -1;
static int s_clearDataPageIndex = -1;

// Clear browsing data: the choice stays for the session; the row under the button says how it went.
static ClearDataChoice s_clearChoice;
static std::wstring s_clearStatus;
static bool s_clearing = false;

static void ClearChosenData() {
    const ClearDataChoice& c = s_clearChoice;
    if (s_clearing) return;
    if (!c.history && !c.cookies && !c.cache && !c.downloads && !c.permissions && !c.passwords) {
        MessageBoxW(g_setHwnd, Tr(L"Choose what to clear first.", L"Сначала выберите, что удалить."),
                    Tr(L"Lyra Settings", L"Настройки Lyra"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    const std::wstring range = ClearDataRanges()[c.range];
    std::wstring q = Tr(L"Clear the chosen data (", L"Удалить выбранные данные (") + range + L")?";
    if (c.cookies) q += Tr(L"\n\nYou will be signed out of most sites.", L"\n\nВы выйдете из большинства сайтов.");
    if (c.passwords) q += Tr(L"\n\nSaved passwords cannot be restored.", L"\n\nСохранённые пароли не вернуть.");
    if (MessageBoxW(g_setHwnd, q.c_str(), Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) != IDYES)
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

// Saved passwords page: copy the name or the password, or delete the sign-in.
static void PasswordActions(const std::string& origin, const std::wstring& username) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, Tr(L"Copy username", L"Копировать имя пользователя"));
    AppendMenuW(m, MF_STRING, 2, Tr(L"Copy password", L"Копировать пароль"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 3, Tr(L"Delete", L"Удалить"));
    POINT pt;
    GetCursorPos(&pt);
    MenuSetIcon(m, 1, L"\uE8C8");
    MenuSetIcon(m, 2, L"\uE8D7");
    MenuSetIcon(m, 3, L"\uE74D");
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, g_setHwnd);
    DestroyMenu(m);
    if (cmd == 1) CopyText(username);
    else if (cmd == 2) {
        for (const SavedPassword& e : PasswordsList())
            if (e.origin == origin && e.username == username) { CopyText(e.password); break; }
    } else if (cmd == 3) {
        std::wstring q = Tr(L"Delete the saved password for ", L"Удалить сохранённый пароль для ") + PasswordsSiteName(origin) + L"?";
        if (MessageBoxW(g_setHwnd, q.c_str(), Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) == IDYES) {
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
        MessageBoxW(g_setHwnd, Tr(L"No other browser with a history was found on this PC: Chrome, Edge, Yandex Browser, Brave, Opera, Vivaldi, Firefox.",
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
    MessageBoxW(g_setHwnd, msg.c_str(), title, MB_OK | (n < 0 ? MB_ICONWARNING : MB_ICONINFORMATION));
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
    MessageBoxW(g_setHwnd, msg.c_str(), Tr(L"Import passwords", L"Импорт паролей"), MB_OK | icon);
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
    const std::function<void()> repaint = []() { InvalidateChrome(); SaveSettings(); };
    static int s_animationsPage = -1;
    static int s_passwordsPage = -1;
    {   // General
        SPage p; p.name = Tr(L"General", L"Основные"); p.icon = L"\uE713"; p.tint = kTintGray; p.group = 0;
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
                if (g_hWnd) InvalidateRect(g_hWnd, nullptr, FALSE);
                SettingsLanguageChanged();
                RefreshStartPages();
            }));
        g_pages.push_back(std::move(p));
    }
    {   // Profiles: each with its own data and window (app/Profiles.h)
        SPage p; p.name = Tr(L"Profiles", L"Профили"); p.icon = L"\uE77B"; p.tint = kTintBlue; p.group = 0;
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
            { L"Red", L"Красный" }, { L"Orange", L"Оранжевый" }, { L"Yellow", L"Жёлтый" }, { L"Green", L"Зелёный" }, { L"Graphite", L"Графит" } };
        for (int i = 1; i < kAccentCount; ++i) {
            colors.push_back(Color(kAccents[i].r, kAccents[i].g, kAccents[i].b));
            colorNames.push_back(i - 1 < (int)(sizeof(kNames) / sizeof(kNames[0])) ? Tr(kNames[i - 1][0], kNames[i - 1][1]) : kAccents[i].name);
        }
        p.rows.push_back(RSwatches(Tr(L"Color", L"Цвет"), colors, colorNames,
            []() { return ProfileCurrent().color - 1; },
            [](int i) { ProfileSetColor(g_profileId, i + 1); ProfilesChangedHere(); ProfilesTellOthers(); }));
        p.rows.back().noSystem = true;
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
    {   // Appearance
        SPage p; p.name = Tr(L"Appearance", L"Внешний вид"); p.icon = L"\uE790"; p.tint = kTintPurple; p.group = 1;
        p.rows.push_back(RHeader(Tr(L"Theme", L"Тема")));
        p.rows.push_back(RCards(Tr(L"Theme", L"Тема"), 0,
            { Tr(L"As in Windows", L"Как в Windows"), Tr(L"Light", L"Светлая"), Tr(L"Dark", L"Тёмная") },
            []() { return g_prefs.themeMode; },
            [theme](int i) { g_prefs.themeMode = i; if (CustomThemeColorsOn()) CustomThemeActivate(L""); theme(); }));
        p.rows.push_back(RSegmented(Tr(L"Dark theme for sites", L"Тёмная тема для сайтов"),
            Tr(L"Light sites without a dark theme of their own are turned dark; photos and video stay as they are. Each site can differ: the lock in the address field.",
               L"Светлые сайты без своей тёмной темы затемняются, а фото и видео остаются как есть. Для отдельного сайта можно иначе: замок в адресной строке."),
            { Tr(L"Off", L"Выкл."), Tr(L"With dark Lyra", L"С тёмной Lyra"), Tr(L"Always", L"Всегда") },
            []() { return g_prefs.darkPages; },
            [](int i) { g_prefs.darkPages = i; SaveSettings(); DarkPagesRefresh(); }));
        p.rows.push_back(RHeader(Tr(L"Accent color", L"Акцентный цвет")));
        std::vector<Color> colors;
        colors.push_back(WindowsAccentColor());
        for (int i = 1; i < kAccentCount; ++i) colors.push_back(Color(kAccents[i].r, kAccents[i].g, kAccents[i].b));
        p.rows.push_back(RSwatches(Tr(L"Color", L"Цвет"), colors,
            { Tr(L"As in Windows", L"Как в Windows"), Tr(L"Blue", L"Синий"), Tr(L"Purple", L"Фиолетовый"),
              Tr(L"Pink", L"Розовый"), Tr(L"Red", L"Красный"), Tr(L"Orange", L"Оранжевый"),
              Tr(L"Yellow", L"Жёлтый"), Tr(L"Green", L"Зелёный"), Tr(L"Graphite", L"Графит") },
            []() { return g_prefs.accent; },
            [theme](int i) { g_prefs.accent = i; if (CustomThemeAccentOn()) CustomThemeSetOption(g_activeTheme, kThemeAccent, false); theme(); }));
        p.rows.push_back(RHeader(Tr(L"Toolbar", L"Панели")));
        p.rows.push_back(RSegmented(Tr(L"Toolbar size", L"Размер панелей"),
            Tr(L"Compact leaves the most room for pages.", L"Компактный оставляет больше места страницам."),
            { Tr(L"Compact", L"Компактный"), Tr(L"Normal", L"Обычный"), Tr(L"Large", L"Крупный") },
            []() { return g_prefs.density; },
            [layout](int i) { g_prefs.density = i; layout(); }));
        if (MicaSupported())
            p.rows.push_back(RToggle(Tr(L"Mica", L"Эффект Mica"),
                Tr(L"The desktop shows through the tab strip and toolbar, softly blurred.",
                   L"Фон рабочего стола мягко просвечивает сквозь панели вкладок и инструментов."),
                &g_prefs.mica, theme));
        else
            p.rows.push_back(RInfo(Tr(L"Mica", L"Эффект Mica"), Tr(L"Needs Windows 11 22H2", L"Нужна Windows 11 22H2")));
        p.rows.push_back(RToggleGear(Tr(L"Animations", L"Анимации"),
            Tr(L"Tabs glide, highlights fade. The gear opens the details.",
               L"Вкладки плавно двигаются, подсветка плавно гаснет. Шестерёнка — подробные настройки."),
            &g_prefs.animations, repaint,
            []() { SettingsOpenPage(s_animationsPage); }));
        g_pages.push_back(std::move(p));
    }
    const int themesPage = (int)g_pages.size();
    {   // Themes
        SPage p; p.name = Tr(L"Themes", L"Темы"); p.icon = L"\uE91B"; p.tint = Color(88, 86, 214); p.group = 1;
        p.rows.push_back(RHeader(Tr(L"Installed", L"Установленные")));
        // Drawn by settings.html from the model's "themes": a preview card per theme (SettingsWindow.cpp).
        p.rows.push_back(RCustom(L"themes", Tr(L"Installed themes", L"Установленные темы")));
        p.rows.push_back(RHeader(Tr(L"Add a theme", L"Добавить тему")));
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
    {   // Tabs
        SPage p; p.name = Tr(L"Tabs", L"Вкладки"); p.icon = L"\uE7C4"; p.tint = kTintBlue; p.group = 1;
        p.rows.push_back(RHeader(Tr(L"Tab layout", L"Расположение вкладок")));
        p.rows.push_back(RCards(Tr(L"Tab layout", L"Расположение вкладок"), 1,
            { Tr(L"Compact", L"Компактно"), Tr(L"Separate tab bar", L"Отдельной строкой"), Tr(L"Vertical", L"Вертикально") },
            []() { return UiActiveIsBuiltin() ? g_prefs.tabLayout : -1; },
            [](int i) { CrossfadeBegin(); UiSelectBuiltin(i); SettingsRefresh(); }));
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
                    CrossfadeBegin();
                    if (i <= 0 || i >= (int)ids.size()) UiSelectBuiltin(g_prefs.tabLayout);
                    else UiSelectCustom(ids[i]);
                    SettingsRefresh();
                }));
        }
        p.rows.push_back(RButton(Tr(L"Customize toolbar", L"Настроить интерфейс"),
            Tr(L"Move, hide and resize buttons, change colours, corners and the font. Built-in layouts stay as they are: changes go to a layout of your own.",
               L"Перемещайте, скрывайте и меняйте размер кнопок, цвета, скругления и шрифт. Встроенные раскладки не меняются: изменения сохраняются в вашу раскладку."),
            Tr(L"Customize\x2026", L"Настроить\x2026"),
            []() { if (!CustomizeActive()) CustomizeBegin(); if (g_hWnd) SetForegroundWindow(g_hWnd); }));
        p.rows.push_back(RHeader(Tr(L"Tabs", L"Вкладки")));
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
        p.rows.push_back(RToggle(Tr(L"Close button on every tab", L"Кнопка закрытия на всех вкладках"),
            Tr(L"Otherwise it appears on the tab under the pointer.", L"Иначе она появляется на вкладке под курсором."),
            &g_prefs.closeAlways, repaint));
        p.rows.push_back(RToggle(Tr(L"Show bookmarks bar", L"Показывать панель закладок"),
            Tr(L"The Favorites folder under the address field. Ctrl+Shift+B", L"Папка «Избранное» под адресной строкой. Ctrl+Shift+B"),
            &g_prefs.bookmarksBar, []() { SaveSettings(); RefreshLayout(); }));
        p.rows.push_back(RHeader(Tr(L"Sidebar", L"Боковая панель")));
        p.rows.push_back(RToggle(Tr(L"Show sidebar", L"Показывать боковую панель"),
            Tr(L"Bookmarks, history, reading list, downloads, notes and your web panels beside the page. Ctrl+Shift+E",
               L"Закладки, история, список для чтения, загрузки, заметки и ваши веб-панели рядом со страницей. Ctrl+Shift+E"),
            &g_prefs.sidebar, []() { SaveSettings(); SidebarSettingsChanged(); }));
        p.rows.push_back(RChoice(Tr(L"Sidebar position", L"Положение боковой панели"), L"",
            { Tr(L"Right", L"Справа"), Tr(L"Left", L"Слева") },
            []() { return g_prefs.sidebarRight ? 0 : 1; },
            [](int i) { g_prefs.sidebarRight = i == 0; SaveSettings(); SidebarSettingsChanged(); }));
        p.rows.push_back(RChoice(Tr(L"Sidebar behaviour", L"Поведение боковой панели"),
            Tr(L"Beside: the page gets narrower. Over: the panel opens over the page, a click elsewhere closes it. "
               L"Auto-hide: point at the window's edge and the sidebar slides out. On hover: point at an icon to open its panel, click it to keep it open.",
               L"Рядом: страница становится уже. Поверх: панель открывается поверх страницы, клик в другом месте закрывает её. "
               L"Автоскрытие: наведите на край окна, и панель выедет. По наведению: наведите на иконку, чтобы открыть панель, клик оставляет её открытой."),
            { Tr(L"Beside the page", L"Рядом со страницей"), Tr(L"Over the page", L"Поверх страницы"),
              Tr(L"Auto-hide", L"Автоскрытие"), Tr(L"On hover", L"По наведению") },
            []() { return g_prefs.sidebarMode; },
            [](int i) { g_prefs.sidebarMode = i; SaveSettings(); SidebarSettingsChanged(); }));
        p.rows.push_back(RHeader(Tr(L"Mouse", L"Мышь")));
        p.rows.push_back(RToggle(Tr(L"Preview links with Alt+click", L"Предпросмотр ссылок по Alt+клику"),
            Tr(L"The link opens in a card over the page. Esc closes it, the button at the top makes it a tab.",
               L"Ссылка открывается в карточке поверх страницы. Esc закрывает её, кнопка сверху превращает её во вкладку."),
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
        g_pages.push_back(std::move(p));
    }
    {   // Start Page
        SPage p; p.name = Tr(L"Start Page", L"Стартовая страница"); p.icon = L"\uE80F"; p.tint = kTintPink; p.group = 1;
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
    {   // Address Bar
        SPage p; p.name = Tr(L"Address Bar", L"Адресная строка"); p.icon = L"\uE71B"; p.tint = kTintTeal; p.group = 2;
        p.rows.push_back(RHeader(Tr(L"Address field", L"Адресное поле")));
        p.rows.push_back(RToggle(Tr(L"Show full address", L"Показывать полный адрес"),
            Tr(L"Otherwise the address field shows only the site name.", L"Иначе в адресной строке видно только имя сайта."),
            &g_prefs.showFullUrl, repaint));
        p.rows.push_back(RSegmented(Tr(L"Page loading", L"Загрузка страницы"),
            Tr(L"How the address field shows that a page is loading.", L"Как адресная строка показывает загрузку страницы."),
            { Tr(L"Glowing line", L"Светящаяся линия"), Tr(L"Fill", L"Заливка") },
            []() { return g_prefs.loadIndicator; },
            [repaint](int i) { g_prefs.loadIndicator = i; repaint(); }));
        g_pages.push_back(std::move(p));
    }
    {   // Search
        SPage p; p.name = Tr(L"Search", L"Поиск"); p.icon = L"\uE721"; p.tint = kTintBlue; p.group = 2;
        p.rows.push_back(RHeader(Tr(L"Search", L"Поиск")));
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
    {   // Webpages
        SPage p; p.name = Tr(L"Webpages", L"Веб-страницы"); p.icon = L"\uE774"; p.tint = kTintOrange; p.group = 2;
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
            Tr(L"Has no effect yet: Web Audio is off in this WebKit build.", L"Пока ни на что не влияет: в этой сборке WebKit Web Audio выключен."),
            &g_prefs.webAudio, web));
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
                ? Tr(L"Misspelled words in text fields are underlined; right-click one for corrections. Uses the Windows dictionaries (English, Russian and your Windows languages).",
                     L"Слова с ошибками в полях ввода подчёркиваются, правый клик по слову — варианты исправления. Словари Windows: английский, русский и языки Windows.")
                : Tr(L"Windows has no spelling dictionaries here (Settings > Time & language > Language).",
                     L"В Windows не установлены словари (Параметры > Время и язык > Язык)."),
            &g_prefs.spellCheck, []() { SaveSettings(); WKTextCheckerSetContinuousSpellCheckingEnabled(g_prefs.spellCheck); }));
        p.rows.push_back(RHeader(Tr(L"Translation", L"Перевод")));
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
        p.rows.push_back(RHeader(Tr(L"Developer", L"Для разработчиков")));
        p.rows.push_back(RToggle(Tr(L"Developer tools", L"Инструменты разработчика"),
            Tr(L"F12 and Inspect Element in the page menu.", L"F12 и «Просмотреть код» в меню страницы."),
            &g_prefs.devExtras, web));
        g_pages.push_back(std::move(p));
    }
    {   // Downloads
        SPage p; p.group = 2;
        p.name = Tr(L"Downloads", L"Загрузки");
        p.icon = L"\uE896";
        p.tint = kTintBlue;
        p.rows.push_back(RHeader(Tr(L"Save files to", L"Куда сохранять")));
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
        p.rows.push_back(RButton(Tr(L"All downloads", L"Все загрузки"), L"Ctrl+J", Tr(L"Open", L"Открыть"),
            []() { OpenDownloads(); }));
        g_pages.push_back(std::move(p));
    }
    const int privacyPage = (int)g_pages.size();
    {   // Privacy and Security
        SPage p; p.name = Tr(L"Privacy and Security", L"Конфиденциальность и безопасность"); p.icon = L"\uE72E"; p.tint = kTintGreen; p.group = 3;
        p.rows.push_back(RHeader(Tr(L"Security", L"Безопасность")));
        p.rows.push_back(RToggle(Tr(L"HTTPS-only mode", L"Режим «только HTTPS»"),
            Tr(L"Sites open over a secure connection. When a site has none, Lyra asks before opening it over plain HTTP. Local network addresses are left alone.",
               L"Сайты открываются по защищённому соединению. Если у сайта его нет, Lyra спросит, прежде чем открыть его по обычному HTTP. Адреса локальной сети не затрагиваются."),
            &g_prefs.httpsOnly, save));
        {
            static std::wstring allowed;                 // the row label must outlive the page build
            const size_t n = HttpsExceptionCount();
            allowed = n ? Fill(Tr(L"Sites: {count}", L"Сайтов: {count}"), L"{count}", std::to_wstring(n))
                        : std::wstring(Tr(L"None", L"Нет"));
            p.rows.push_back(RButton(Tr(L"Sites allowed over HTTP", L"Сайты, разрешённые по HTTP"), allowed.c_str(),
                Tr(L"Clear", L"Очистить"), []() { HttpsExceptionsClear(); SettingsLanguageChanged(); }));
        }
        p.rows.push_back(RToggle(Tr(L"Warn about deceptive sites", L"Предупреждать о мошеннических сайтах"),
            Tr(L"Phishing sites from the open Phishing.Database list, downloaded to this computer twice a day. Addresses are checked here and never sent anywhere.",
               L"Фишинговые сайты из открытого списка Phishing.Database, который загружается на этот компьютер дважды в день. Адреса проверяются здесь и никуда не отправляются."),
            &g_prefs.dangerousSites, [save]() { DangerousSitesSetEnabled(g_prefs.dangerousSites); save(); }));
        {
            static std::wstring status;                  // the row label must outlive the page build
            status = DangerousSitesStatus();
            p.rows.push_back(RButton(Tr(L"Phishing list", L"Список фишинговых сайтов"), status.c_str(),
                Tr(L"Update", L"Обновить"), []() { DangerousSitesUpdateNow(); }));
        }
        p.rows.push_back(RToggle(Tr(L"Check for revoked certificates", L"Проверять отозванные сертификаты"),
            Tr(L"Lyra downloads the lists of withdrawn certificates from their issuers and does not open a site whose certificate is on one. The issuers are not told which site you opened.",
               L"Lyra загружает у организаций, выдающих сертификаты, списки отозванных и не открывает сайт, чей сертификат в таком списке. Какой сайт вы открыли, им не сообщается."),
            &g_prefs.revokedCertificates, save));
        p.rows.push_back(RHeader(Tr(L"Website data", L"Данные сайтов")));
        p.rows.push_back(RToggle(Tr(L"Local storage", L"Локальное хранилище"),
            Tr(L"Lets sites remember settings and sign-ins.", L"Сайты могут запоминать настройки и входы."),
            &g_prefs.localStorage, web));
        p.rows.push_back(RToggle(Tr(L"Web databases", L"Веб-базы данных"),
            Tr(L"Used by some web apps that work offline.", L"Нужны некоторым веб-приложениям для работы офлайн."),
            &g_prefs.databases, web));
        p.rows.push_back(RHeader(Tr(L"Ads and trackers", L"Реклама и трекеры")));
        p.rows.push_back(RToggle(Tr(L"Block ads and trackers", L"Блокировать рекламу и трекеры"),
            Tr(L"EasyList, EasyPrivacy and RU AdList, updated every few days. Turn it off for one site in the “More” menu.",
               L"EasyList, EasyPrivacy и RU AdList, обновляются раз в несколько дней. Для отдельного сайта — в меню «Ещё»."),
            &g_prefs.adBlock, [save]() { AdBlockSetEnabled(g_prefs.adBlock); save(); }));
        p.rows.push_back(RToggle(Tr(L"Remove tracking from links", L"Убирать метки слежки из ссылок"),
            Tr(L"utm_source, fbclid, gclid and similar are dropped from the address when a page opens and when a link is copied.",
               L"utm_source, fbclid, gclid и подобные убираются из адреса при открытии страницы и при копировании ссылки."),
            &g_prefs.stripTracking, save));
        {
            static std::wstring status;                  // the row label must outlive the page build
            status = AdBlockStatusText();
            p.rows.push_back(RButton(Tr(L"Filter lists", L"Списки фильтров"), status.c_str(),
                Tr(L"Update", L"Обновить"), []() { AdBlockUpdateNow(); }));
        }
        p.rows.push_back(RHeader(Tr(L"Passwords", L"Пароли")));
        p.rows.push_back(RChoice(Tr(L"Password manager", L"Менеджер паролей"),
            Tr(L"Lyra keeps sign-ins on this computer, encrypted for your Windows account. Bitwarden and Proton Pass sync across devices: Lyra adds the extension from Chrome Web Store.",
               L"Lyra хранит пароли на этом компьютере, зашифрованными для вашей учётной записи Windows. Bitwarden и Proton Pass синхронизируют их между устройствами: Lyra установит расширение из Chrome Web Store."),
            { Tr(L"Lyra", L"Lyra"), L"Bitwarden", L"Proton Pass", Tr(L"Don't save passwords", L"Не сохранять пароли") },
            []() { return ExtensionPasswordManagerChoice(); },
            [](int i) { ExtensionSetPasswordManager(i); }));
        {
            static std::wstring saved;                   // the row label must outlive the page build
            saved = Tr(L"Saved: ", L"Сохранено: ") + std::to_wstring(PasswordsList().size());
            p.rows.push_back(RButton(Tr(L"Saved passwords", L"Сохранённые пароли"), saved.c_str(),
                Tr(L"Open", L"Открыть"), []() { SettingsOpenPage(s_passwordsPage); }));
        }
        p.rows.push_back(RHeader(Tr(L"Site permissions", L"Разрешения сайтов")));
        {
            const size_t sites = PermissionsList().size();
            static std::wstring count;
            count = sites ? std::to_wstring(sites) + Tr(L" sites: camera, microphone, notifications, location",
                                                        L" сайт(ов): камера, микрофон, уведомления, местоположение")
                          : std::wstring(Tr(L"Camera, microphone, notifications, location: no site has asked yet.",
                                            L"Камера, микрофон, уведомления, местоположение: сайты ещё не спрашивали."));
            p.rows.push_back(RButton(Tr(L"Site permissions", L"Разрешения сайтов"), count.c_str(),
                Tr(L"Open", L"Открыть"), []() { SettingsOpenPage(s_permissionsPage); }));
        }
        p.rows.push_back(RHeader(Tr(L"History", L"История")));
        p.rows.push_back(RToggle(Tr(L"Remember history", L"Сохранять историю"),
            Tr(L"Visited pages, for the history page, suggestions and frequently visited sites.",
               L"Посещённые страницы — для истории, подсказок и часто посещаемых сайтов."),
            &g_prefs.recordHistory, save));
        p.rows.push_back(RButton(Tr(L"History", L"История"), Tr(L"Ctrl+H", L"Ctrl+H"), Tr(L"Open", L"Открыть"),
            []() { OpenHistory(); }));
        p.rows.push_back(RButton(Tr(L"Import history", L"Импорт истории"),
            Tr(L"From Chrome, Edge, Yandex Browser, Brave, Opera, Vivaldi or Firefox on this PC.",
               L"Из Chrome, Edge, Яндекс Браузера, Brave, Opera, Vivaldi или Firefox на этом компьютере."),
            Tr(L"Choose\x2026", L"Выбрать\x2026"), []() { ImportHistoryMenu(); }));
        p.rows.push_back(RHeader(Tr(L"Clear browsing data", L"Очистка данных")));
        p.rows.push_back(RButton(Tr(L"Clear browsing data", L"Очистить данные браузера"),
            Tr(L"History, cookies and site data, cache\x2026 for a chosen period. Ctrl+Shift+Del",
               L"История, cookie и данные сайтов, кэш\x2026 за выбранный период. Ctrl+Shift+Del"),
            Tr(L"Choose\x2026", L"Выбрать\x2026"), []() { SettingsOpenPage(s_clearDataPageIndex); }));
        p.rows.push_back(RHeader(Tr(L"When Lyra closes, clear", L"При закрытии Lyra удалять")));
        p.rows.push_back(RToggle(Tr(L"Browsing history", L"Историю"),
            Tr(L"Visited pages, address bar suggestions, recently closed tabs. The open tabs still come back.",
               L"Посещённые страницы, подсказки адресной строки, недавно закрытые вкладки. Открытые вкладки всё равно вернутся."),
            &g_prefs.clearExitHistory, save));
        p.rows.push_back(RToggle(Tr(L"Cookies and site data", L"Cookie и данные сайтов"),
            Tr(L"Signs you out of most sites.", L"Выходит из аккаунтов на большинстве сайтов."),
            &g_prefs.clearExitCookies, save));
        p.rows.push_back(RToggle(Tr(L"Cached images and files", L"Кэш картинок и файлов"),
            Tr(L"Pages load a little slower the first time after that.", L"Страницы в первый раз после этого грузятся чуть дольше."),
            &g_prefs.clearExitCache, save));
        p.rows.push_back(RToggle(Tr(L"Downloads list", L"Список загрузок"),
            Tr(L"The downloaded files stay.", L"Сами скачанные файлы остаются."),
            &g_prefs.clearExitDownloads, save));
        p.rows.push_back(RHeader(Tr(L"Note", L"Примечание")));
        p.rows.push_back(RInfo(Tr(L"Changes apply to", L"Изменения действуют для"),
                               Tr(L"pages loaded afterwards", L"страниц, открытых после них")));
        g_pages.push_back(std::move(p));
    }
    {   // Performance
        SPage p; p.name = Tr(L"Performance", L"Производительность"); p.icon = L"\uEC4A"; p.tint = kTintOrange; p.group = 3;
        p.rows.push_back(RHeader(Tr(L"Speed", L"Скорость")));
        p.rows.push_back(RSegmented(Tr(L"Ready tabs", L"Готовые вкладки"),
            Tr(L"The tabs used last stay drawn, so switching back to them is instant. More uses more memory.",
               L"Последние открытые вкладки остаются отрисованными — переключение на них мгновенное. Больше — больше памяти."),
            { Tr(L"Off", L"Выкл."), L"1", L"2", L"4" },
            []() { return g_prefs.warmTabs >= 4 ? 3 : g_prefs.warmTabs; },
            [save](int i) { g_prefs.warmTabs = i == 3 ? 4 : i; RefreshLayout(); save(); }));
        p.rows.push_back(RSegmented(Tr(L"Frame rate", L"Частота кадров"),
            Tr(L"How often pages draw animations and scrolling. 60 fps spares the graphics card and the battery; "
               L"Auto uses it while the laptop runs on battery.",
               L"Как часто страницы рисуют анимации и прокрутку. 60 кадров бережёт видеокарту и батарею; "
               L"«Авто» включает их, когда ноутбук работает от батареи."),
            { Tr(L"Display", L"Как монитор"), L"60", Tr(L"Auto", L"Авто") },
            []() { return g_prefs.frameRate; },
            [save](int i) { g_prefs.frameRate = i; ApplyFrameRate(); save(); }));
        p.rows.push_back(RToggle(Tr(L"Put unused tabs to sleep", L"Усыплять неиспользуемые вкладки"),
            Tr(L"Tabs not opened for a while are unloaded from memory and load again when you open them.",
               L"Вкладки, которые давно не открывали, выгружаются из памяти и загружаются снова, когда вы на них переходите."),
            &g_prefs.sleepTabs, save));
        p.rows.push_back(RChoice(Tr(L"Sleep after", L"Усыплять через"),
            Tr(L"Sooner when Windows is short of memory. Never tabs that play sound or have typed text.",
               L"Раньше, если Windows не хватает памяти. Вкладки со звуком или введённым текстом не усыпляются."),
            { Tr(L"5 minutes", L"5 минут"), Tr(L"15 minutes", L"15 минут"), Tr(L"30 minutes", L"30 минут"),
              Tr(L"1 hour", L"1 час"), Tr(L"2 hours", L"2 часа") },
            []() { return g_prefs.sleepAfter; }, [save](int i) { g_prefs.sleepAfter = i; save(); }));
        p.rows.push_back(RToggle(Tr(L"Prepare the new tab", L"Готовить новую вкладку заранее"),
            Tr(L"A start page waits in the background, so a new tab appears at once.",
               L"Стартовая страница ждёт в фоне, и новая вкладка появляется сразу."),
            &g_prefs.spareTab, [save]() { if (g_prefs.spareTab) ScheduleSpareTab(300); else DiscardSpareTab(); save(); }));
        p.rows.push_back(RToggle(Tr(L"Compress idle memory", L"Сжимать память в простое"),
            Tr(L"Background tabs, extensions and other hidden parts that do nothing for half a minute give their memory to Windows to compress; it comes back in a moment.",
               L"Фоновые вкладки, расширения и другие скрытые части, которые полминуты ничего не делают, отдают память Windows на сжатие; она возвращается за мгновение."),
            &g_prefs.memorySaver, save));
        p.rows.push_back(RToggle(Tr(L"Draw pages without the graphics card", L"Рисовать страницы без видеокарты"),
            Tr(L"For when pages stay black or their text looks broken. Pages draw more slowly and use more of the processor. Takes effect after Lyra restarts.",
               L"На случай, если страницы остаются чёрными или текст на них выглядит сломанным. Страницы рисуются медленнее и сильнее нагружают процессор. Действует после перезапуска Lyra."),
            &g_prefs.softwareRendering, save));
        p.rows.push_back(RInfo(Tr(L"Most tabs at once", L"Наибольшее число вкладок"), std::to_wstring(metrics::kMaxTabs)));
        p.rows.push_back(RInfo(Tr(L"Closing the last tab", L"Закрытие последней вкладки"),
                               Tr(L"Closes the window", L"Закрывает окно")));
        g_pages.push_back(std::move(p));
    }
    const int extensionsPage = (int)g_pages.size();
    {   // Extensions
        SPage p; p.name = Tr(L"Extensions", L"Расширения"); p.icon = L"\uE943"; p.tint = Color(48, 140, 120); p.group = 3;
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
            Tr(L"Extensions support is new. Working: changing pages, the background part, messages and ports, tabs, storage, "
               L"the toolbar button with its pop-up, network rules (declarativeNetRequest, as in uBlock Origin Lite). "
               L"Not yet: webRequest (blockers built on it, such as the full uBlock Origin), context menu items, bookmarks, "
               L"history and cookies, so some extensions work only in part.",
               L"Поддержка расширений только появилась. Работают: изменение страниц, фоновая часть, сообщения и порты, вкладки, хранилище, "
               L"кнопка на панели со всплывающим окном, сетевые правила (declarativeNetRequest, как в uBlock Origin Lite). "
               L"Пока нет: webRequest (на нём построены блокировщики вроде полного uBlock Origin), пунктов в контекстном меню, "
               L"закладок, истории и cookie, поэтому некоторые расширения работают не полностью.")));
        g_pages.push_back(std::move(p));
    }
    {   // Keyboard
        SPage p; p.group = 4;
        p.name = Tr(L"Keyboard", L"Клавиатура");
        p.icon = L"\uE765";
        p.tint = kTintTeal;
        p.rows.push_back(RHeader(Tr(L"Tabs", L"Вкладки")));
        p.rows.push_back(RInfo(Tr(L"New tab", L"Новая вкладка"), L"Ctrl+T", true));
        p.rows.push_back(RInfo(Tr(L"Close tab", L"Закрыть вкладку"), L"Ctrl+W", true));
        p.rows.push_back(RInfo(Tr(L"Next tab", L"Следующая вкладка"), L"Ctrl+Tab", true));
        p.rows.push_back(RInfo(Tr(L"Previous tab", L"Предыдущая вкладка"), L"Ctrl+Shift+Tab", true));
        p.rows.push_back(RInfo(Tr(L"Go to tab 1-8", L"Перейти к вкладке 1–8"), L"Ctrl+1 … 8", true));
        p.rows.push_back(RInfo(Tr(L"Go to last tab", L"Последняя вкладка"), L"Ctrl+9", true));
        p.rows.push_back(RInfo(Tr(L"Reopen closed tab", L"Вернуть закрытую вкладку"), L"Ctrl+Shift+T", true));
        p.rows.push_back(RInfo(Tr(L"Command palette", L"Палитра команд"), L"Ctrl+K", true));
        p.rows.push_back(RInfo(Tr(L"History", L"История"), L"Ctrl+H", true));
        p.rows.push_back(RInfo(Tr(L"Bookmarks", L"Закладки"), L"Ctrl+Shift+O", true));
        p.rows.push_back(RInfo(Tr(L"Bookmark this page", L"Добавить в закладки"), L"Ctrl+D", true));
        p.rows.push_back(RInfo(Tr(L"Downloads", L"Загрузки"), L"Ctrl+J", true));
        p.rows.push_back(RInfo(Tr(L"Clear browsing data", L"Очистить данные браузера"), L"Ctrl+Shift+Del", true));
        p.rows.push_back(RHeader(Tr(L"Navigation", L"Навигация")));
        p.rows.push_back(RInfo(Tr(L"Address bar", L"Адресная строка"), L"Ctrl+L", true));
        p.rows.push_back(RInfo(Tr(L"Reload", L"Обновить"), L"Ctrl+R  /  F5", true));
        p.rows.push_back(RInfo(Tr(L"Back", L"Назад"), L"Alt+←", true));
        p.rows.push_back(RInfo(Tr(L"Forward", L"Вперёд"), L"Alt+→", true));
        p.rows.push_back(RHeader(Tr(L"View", L"Вид")));
        p.rows.push_back(RInfo(Tr(L"Zoom in", L"Увеличить"), L"Ctrl++", true));
        p.rows.push_back(RInfo(Tr(L"Zoom out", L"Уменьшить"), L"Ctrl+-", true));
        p.rows.push_back(RInfo(Tr(L"Actual size", L"Исходный размер"), L"Ctrl+0", true));
        p.rows.push_back(RInfo(Tr(L"Leave full screen", L"Выйти из полноэкранного режима"), L"Esc", true));
        p.rows.push_back(RHeader(Tr(L"Browser", L"Браузер")));
        p.rows.push_back(RInfo(Tr(L"Settings", L"Настройки"), L"Ctrl+,", true));
        p.rows.push_back(RInfo(Tr(L"Developer tools", L"Инструменты разработчика"), L"F12  /  Ctrl+Shift+I", true));
        g_pages.push_back(std::move(p));
    }
    {   // Support Lyra
        SPage p; p.group = 5;
        p.name = Tr(L"Support Lyra", L"Поддержать Lyra");
        p.icon = L"\uEB51";
        p.tint = kTintPink;
        auto open = [](const wchar_t* url) { CreateTab(url); if (g_hWnd) SetForegroundWindow(g_hWnd); };
        p.rows.push_back(RHeader(Tr(L"Support Lyra", L"Поддержать Lyra")));
        p.rows.push_back(RCustom(L"note",
            Tr(L"Lyra is an independent browser with its own WebKit engine, made in spare time. If you like it, you can help it grow.",
               L"Lyra \x2014 независимый браузер на собственном движке WebKit, его делают в свободное время. Если он вам нравится, вы можете помочь ему развиваться.")));
        p.rows.push_back(RButton(Tr(L"Donate", L"Пожертвовать"),
            Tr(L"Ways to support the project with money.", L"Способы поддержать проект деньгами."),
            Tr(L"Open", L"Открыть"),
            [open]() { open(kSupportUrl); }));
        p.rows.push_back(RHeader(Tr(L"Free ways to help", L"Бесплатно")));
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
        SPage p; p.group = 5;
        p.name = Tr(L"About", L"О программе");
        p.icon = L"\uE946";
        p.tint = kTintGraphite;
        p.rows.push_back(RHeader(kAppName));
        p.rows.push_back(RInfo(Tr(L"Engine", L"Движок"), L"WebKit"));
        p.rows.push_back(RInfo(Tr(L"Version", L"Версия"), LYRA_VERSION_WSTR));
        {   // Updates: the line under the label and the button follow the updater
            SRow r = RButton(Tr(L"Updates", L"Обновления"), L" ", L"", []() {
                if (UpdaterReady()) UpdaterRestartAndInstall();
                else if (UpdaterSupported() && !UpdaterBusy()) UpdaterCheckNow();
            });
            r.getStr = []() { return UpdaterStatus(); };
            r.fmt = [](int) { return std::wstring(UpdaterReady() ? Tr(L"Restart", L"Перезапустить") : Tr(L"Check now", L"Проверить")); };
            p.rows.push_back(r);
        }
        p.rows.push_back(RToggle(Tr(L"Update automatically", L"Обновлять автоматически"),
            Tr(L"Downloads new versions in the background; they install when Lyra restarts.",
               L"Новые версии загружаются в фоне и ставятся при перезапуске Lyra."),
            &g_prefs.autoUpdate, save));
        p.rows.push_back(RInfo(Tr(L"Settings file", L"Файл настроек"), g_settingsFile));
        p.rows.push_back(RButton(Tr(L"Settings folder", L"Папка настроек"), L"", Tr(L"Open", L"Открыть"),
            []() { ShellExecuteW(nullptr, L"open", g_settingsDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }));
        p.rows.push_back(RHeader(Tr(L"Problems", L"Проблемы")));
        p.rows.push_back(RButton(Tr(L"Report a problem", L"Сообщить о проблеме"),
            Tr(L"Saves a file with Lyra's log and this computer's details and opens a new issue on GitHub. Nothing is sent by itself.",
               L"Сохраняет файл с журналом Lyra и сведениями о компьютере и открывает новое обращение на GitHub. Само ничего не отправляется."),
            Tr(L"Report\x2026", L"Сообщить\x2026"),
            []() { ReportProblem(g_setHwnd); }));
        p.rows.push_back(RHeader(Tr(L"Reset", L"Сброс")));
        p.rows.push_back(RButton(Tr(L"Reset all settings", L"Сбросить все настройки"),
            Tr(L"Every option goes back to its default.", L"Все параметры вернутся к значениям по умолчанию."),
            Tr(L"Reset…", L"Сбросить…"),
            []() {
                if (MessageBoxW(g_setHwnd, Tr(L"Reset all settings to their defaults?", L"Сбросить все настройки?"),
                                Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) == IDYES)
                    ResetAllSettings();
            }));
        g_pages.push_back(std::move(p));
    }
    // ---- detail pages (not in the sidebar) ----------------------------------
    s_extensionPages.clear();
    for (const ExtensionInfo& ex : ExtensionsList()) {   // an extension's page, from its gear
        SPage p; p.name = ex.name; p.icon = L"\uE943"; p.tint = Color(48, 140, 120);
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
            p.rows.push_back(RHeader(Tr(L"Asks for", L"Запрашивает")));
            for (const std::wstring& perm : ex.permissions) p.rows.push_back(RInfo(perm.c_str(), L""));
        }
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Files", L"Файлы"), Tr(L"The extension's folder.", L"Папка расширения."), Tr(L"Open", L"Открыть"),
            [dir = ex.dir]() { ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }));
        p.rows.push_back(RButton(Tr(L"Remove extension", L"Удалить расширение"),
            Tr(L"Its settings are deleted too.", L"Его настройки тоже удалятся."), Tr(L"Remove\x2026", L"Удалить\x2026"),
            [id, extensionsPage]() {
                if (MessageBoxW(g_setHwnd, Tr(L"Remove this extension?", L"Удалить это расширение?"), Tr(L"Lyra Settings", L"Настройки Lyra"),
                                MB_YESNO | MB_ICONQUESTION) != IDYES) return;
                ExtensionRemove(id);
                SettingsOpenPage(extensionsPage);
            }));
        s_extensionPages.push_back((int)g_pages.size());
        g_pages.push_back(std::move(p));
    }
    s_themePages.clear();
    for (const CustomTheme& th : CustomThemes()) {     // a theme's page, from its gear in Settings > Themes
        SPage p; p.name = th.name; p.icon = L"\uE91B"; p.tint = Color(88, 86, 214);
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
        p.rows.push_back(RHeader(Tr(L"What the theme changes", L"Что меняет тема")));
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
        else
            p.rows.push_back(RInfo(Tr(L"Start page wallpaper", L"Обои стартовой страницы"), Tr(L"Not in this theme", L"В этой теме нет")));
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Delete theme", L"Удалить тему"),
            Tr(L"Its picture also leaves the wallpapers.", L"Её картинка тоже пропадёт из обоев."),
            Tr(L"Delete\x2026", L"Удалить\x2026"),
            [id, themesPage]() {
                if (MessageBoxW(g_setHwnd, Tr(L"Delete this theme?", L"Удалить эту тему?"), Tr(L"Lyra Settings", L"Настройки Lyra"),
                                MB_YESNO | MB_ICONQUESTION) != IDYES) return;
                CustomThemeDelete(id);
                SettingsOpenPage(themesPage);
            }));
        s_themePages.push_back((int)g_pages.size());
        g_pages.push_back(std::move(p));
    }
    {   // Animations, from the gear next to Appearance > Animations
        SPage p; p.name = Tr(L"Animations", L"Анимации"); p.icon = L"\uE945"; p.tint = kTintPurple;
        p.parent = appearancePage;
        p.rows.push_back(RHeader(Tr(L"General", L"Общие")));
        p.rows.push_back(RToggle(Tr(L"Animations", L"Анимации"),
            Tr(L"Off makes every change instant.", L"Если выключить, всё меняется мгновенно."), &g_prefs.animations, repaint));
        p.rows.push_back(RSlider(Tr(L"Speed", L"Скорость"),
            Tr(L"100% is the default; higher is faster.", L"100% — по умолчанию; больше — быстрее."), 25, 300, 5,
            []() { return g_prefs.animSpeed; },
            [save](int v) { g_prefs.animSpeed = v; save(); },
            [](int v) { return std::to_wstring(v) + L"%"; }));
        p.rows.push_back(RHeader(Tr(L"What moves", L"Что анимируется")));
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
    {   // Saved passwords, from Privacy > Passwords
        SPage p; p.name = Tr(L"Saved passwords", L"Сохранённые пароли"); p.icon = L"\uE8D7"; p.tint = kTintGreen;
        p.parent = privacyPage;
        const std::vector<SavedPassword> list = PasswordsList();
        p.rows.push_back(RButton(Tr(L"Import passwords", L"Импорт паролей"),
                                 Tr(L"From a CSV file: Chrome, Edge, Opera, Firefox, Bitwarden",
                                    L"Из CSV-файла: Chrome, Edge, Opera, Firefox, Bitwarden"),
                                 Tr(L"Choose a file\x2026", L"Выбрать файл\x2026"), []() { ImportPasswordsCsv(); }));
        p.rows.push_back(RHeader(Tr(L"Sites", L"Сайты")));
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
            p.rows.push_back(RHeader(Tr(L"Never saved for", L"Не сохранять для")));
            for (const std::string& o : never) {
                const std::wstring site = PasswordsSiteName(o);
                const std::string origin = o;
                p.rows.push_back(RButton(site.c_str(), L"", Tr(L"Remove", L"Убрать"),
                    [origin]() { PasswordsRemoveNever(origin); SettingsLanguageChanged(); }));
            }
        }
        s_passwordsPage = (int)g_pages.size();
        s_passwordsPageIndex = s_passwordsPage;
        g_pages.push_back(std::move(p));
    }
    {   // Site permissions, from Privacy: every site's remembered answers, each can be reset
        SPage p; p.name = Tr(L"Site permissions", L"Разрешения сайтов"); p.icon = L"\uE72E"; p.tint = kTintGreen;
        p.parent = privacyPage;
        auto kindName = [](const std::string& k) -> const wchar_t* {
            if (k == "camera") return Tr(L"Camera", L"Камера");
            if (k == "microphone") return Tr(L"Microphone", L"Микрофон");
            if (k == "notifications") return Tr(L"Notifications", L"Уведомления");
            if (k == "geolocation") return Tr(L"Location", L"Местоположение");
            return L"?";
        };
        const std::vector<SitePermissions> sites = PermissionsList();
        if (sites.empty()) {
            p.rows.push_back(RCustom(L"note", Tr(L"No site has asked for the camera, the microphone, notifications or the location yet. "
                                                 L"When one does, your answer is remembered and shows here.",
                                                 L"Сайты ещё не запрашивали камеру, микрофон, уведомления или местоположение. "
                                                 L"Когда спросят, ваш ответ запомнится и появится здесь.")));
        } else {
            p.rows.push_back(RHeader(Tr(L"Sites", L"Сайты")));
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
            p.rows.push_back(RHeader(L""));
            p.rows.push_back(RButton(Tr(L"Reset all", L"Сбросить все"),
                Tr(L"Every site will ask again.", L"Все сайты спросят снова."), Tr(L"Reset", L"Сбросить"), []() {
                    if (MessageBoxW(g_setHwnd, Tr(L"Forget every site's answer? Sites will ask again.",
                                                  L"Забыть ответы для всех сайтов? Сайты спросят снова."),
                                    Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_ICONQUESTION) == IDYES) {
                        PermissionsReset();
                        SettingsLanguageChanged();
                    }
                }));
        }
        s_permissionsPage = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
    {   // Clear browsing data, from Privacy
        SPage p; p.name = Tr(L"Clear browsing data", L"Очистка данных"); p.icon = L"\uE74D"; p.tint = kTintGreen;
        p.parent = privacyPage;
        const std::function<void()> none = []() {};
        p.rows.push_back(RHeader(Tr(L"Period", L"Период")));
        p.rows.push_back(RChoice(Tr(L"Time range", L"Временной диапазон"),
            Tr(L"Data stored or changed in this period.", L"Данные, сохранённые или изменённые за это время."),
            ClearDataRanges(), []() { return s_clearChoice.range; }, [](int v) { s_clearChoice.range = v; }));
        p.rows.push_back(RHeader(Tr(L"What to clear", L"Что удалить")));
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
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Clear the chosen data", L"Удалить выбранные данные"), s_clearStatus.c_str(),
            Tr(L"Clear", L"Удалить"), []() { ClearChosenData(); }));
        s_clearDataPageIndex = (int)g_pages.size();
        g_pages.push_back(std::move(p));
    }
}
