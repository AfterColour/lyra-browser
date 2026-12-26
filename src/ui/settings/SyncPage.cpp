// Lyra - the settings page of the synchronization (see SyncPage.h).
#include "ui/settings/SyncPage.h"
#include "core/Localization.h"
#include "core/QrCode.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "sync/Sync.h"
#include "ui/Dialogs.h"
#include "ui/Screenshot.h"
#include "ui/settings/SettingsWindow.h"

static bool s_codeKept = false, s_codeShown = false;
static std::wstring s_address, s_user, s_password;       // typed for the server

static void Wipe(std::wstring& s) { if (!s.empty()) SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t)); s.clear(); }

static bool Ask(const wchar_t* text, UINT icon = MB_ICONQUESTION) {
    return MessageBoxW(g_setHwnd, text, Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNO | MB_DEFBUTTON2 | icon) == IDYES;
}

static void TurnOff() {
    if (!Ask(Tr(L"Turn off sync on this computer?\n\nBookmarks and tabs stay here; they just stop changing with the other devices.",
                L"Выключить синхронизацию на этом компьютере?\n\nЗакладки и вкладки останутся, но перестанут обновляться вместе с другими устройствами."))) return;
    const bool alone = SyncNow().devices.empty();
    const int all = MessageBoxW(g_setHwnd,
        alone ? Tr(L"Also delete the encrypted data in the storage?\n\nIf you keep it, the recovery code brings it back later.",
                   L"Удалить и зашифрованные данные в хранилище?\n\nЕсли оставить, их можно будет вернуть по коду восстановления.")
              : Tr(L"Also delete the encrypted data in the storage?\n\nThe other devices will put theirs there again while sync is on on them.",
                   L"Удалить и зашифрованные данные в хранилище?\n\nДругие устройства снова запишут туда свои, пока синхронизация на них включена."),
        Tr(L"Lyra Settings", L"Настройки Lyra"), MB_YESNOCANCEL | MB_DEFBUTTON2 | MB_ICONQUESTION);
    if (all != IDCANCEL) SyncTurnOff(all == IDYES);
}

void SyncPageRows(SPage& p) {
    const SyncStatus& now = SyncNow();
    auto note = [&](const std::wstring& t) { if (!t.empty()) p.rows.push_back(RCustom(L"note", t.c_str())); };
    auto cancel = [&] { p.rows.push_back(RButton(Tr(L"Back to the previous step", L"Вернуться"), L"", Tr(L"Cancel", L"Отмена"), [] { SyncCancel(); })); };
    const std::wstring wait = Tr(L"One moment\x2026", L"Секунду\x2026");
    if (now.phase != SyncStatus::NewCode) s_codeKept = false;
    if (now.phase != SyncStatus::On) s_codeShown = false;
    if (now.phase != SyncStatus::Server) { Wipe(s_password); s_address.clear(); s_user.clear(); }
    p.rows.push_back(RHeader(L""));
    if (!now.trouble.empty()) { p.rows.push_back(RCustom(L"sync-trouble", L"")); p.rows.push_back(RHeader(L"")); }
    if (now.busy && now.phase != SyncStatus::On && now.phase != SyncStatus::NewCode) {
        p.rows.push_back(RInfo(wait.c_str(), L""));
        return;
    }
    switch (now.phase) {
    case SyncStatus::Off:
        p.rows.push_back(RButton(Tr(L"Turn on sync", L"Включить синхронизацию"),
            Tr(L"Your bookmarks, tabs, history and settings on every device with Lyra.", L"Ваши закладки, вкладки, история и настройки на всех устройствах с Lyra."),
            Tr(L"Turn on", L"Включить"), [] { SyncTurnOn(false); }));
        p.rows.push_back(RButton(Tr(L"Connect this computer", L"Подключить этот компьютер"),
            Tr(L"Sync is already on on another device.", L"Синхронизация уже включена на другом устройстве."),
            Tr(L"Connect", L"Подключить"), [] { SyncTurnOn(true); }));
        note(Tr(L"Everything is encrypted before it leaves the device, with a key that only your devices have. You choose the storage for the files, and it cannot read them; Lyra has no server of its own. Private tabs are never sent.",
                L"Всё шифруется ещё на устройстве ключом, который есть только у ваших устройств. Где хранить файлы, решаете вы, и прочитать их там нельзя; своего сервера у Lyra нет. Приватные вкладки не отправляются никогда."));
        break;
    case SyncStatus::Places:
        p.rows.back().label = Tr(L"Where to keep the encrypted data", L"Где хранить зашифрованные данные");
        if (SyncGoogleOffered())
            p.rows.push_back(RButton(Tr(L"Google Drive", L"Google Диск"), Tr(L"One sign-in. Lyra sees only a hidden folder of its own.", L"Вход в одно нажатие. Lyra видит только свою скрытую папку."),
                Tr(L"Sign in", L"Войти"), [] { SyncUseGoogle(); }));
        p.rows.push_back(RButton(Tr(L"Your own server (WebDAV)", L"Свой сервер (WebDAV)"),
            Tr(L"Nextcloud and others. You need the address, the login and an app password.", L"Nextcloud и другие. Нужны адрес, логин и пароль приложения."),
            Tr(L"Set up", L"Настроить"), [] { SyncUseServer(); }));
        p.rows.push_back(RButton(Tr(L"A folder on this computer", L"Папка на компьютере"),
            Tr(L"The program of a cloud keeps it in sync, Proton Drive for example. For computers only.", L"Её синхронизирует программа облака, например Proton Drive. Только для компьютеров."),
            Tr(L"Choose\x2026", L"Выбрать\x2026"), [] {
                const std::wstring folder = PickFolder(g_setHwnd, Tr(L"A folder that the program of your cloud keeps in sync", L"Папка, которую синхронизирует программа облака"));
                if (!folder.empty()) SyncUseFolder(folder);
            }));
        cancel();
        note(Tr(L"All devices need the same storage. To change it later, turn sync off and on again: bookmarks stay on the devices.",
                L"Хранилище у всех устройств одно. Чтобы сменить его, выключите синхронизацию и включите снова: закладки останутся на устройствах."));
        break;
    case SyncStatus::Server: {
        p.rows.back().label = SyncOn() ? now.account : Tr(L"Your own server (WebDAV)", L"Свой сервер (WebDAV)");
        if (!SyncOn()) {
            p.rows.push_back(RText(Tr(L"Address", L"Адрес"), Tr(L"Only https", L"Только https"), [] { return s_address; }, [](const std::wstring& s) { s_address = s; }));
            p.rows.back().right = L"https://cloud.example.com";
            p.rows.push_back(RText(Tr(L"Login", L"Логин"), Tr(L"As on the server", L"Как на сервере"), [] { return s_user; }, [](const std::wstring& s) { s_user = s; }));
        }
        p.rows.push_back(RText(Tr(L"App password", L"Пароль приложения"), Tr(L"Make one for Lyra in the settings of the cloud", L"Создайте отдельный в настройках облака"),
            [] { return s_password; }, [](const std::wstring& s) { s_password = s; }));
        p.rows.back().secret = true;
        const wchar_t* kept = Tr(L"The password is kept encrypted on this computer.", L"Пароль хранится зашифрованным на этом компьютере.");
        p.rows.push_back(RButton(SyncOn() ? kept : Tr(L"Lyra makes a folder \x201CLyra\x201D on the server", L"Lyra создаст на сервере папку Lyra"), SyncOn() ? L"" : kept,
            Tr(L"Check and connect", L"Проверить и подключить"), [] {
                const bool on = SyncOn();
                SyncConnectServer(on ? SyncNow().address : s_address, on ? SyncNow().user : s_user, s_password);
            }));
        cancel();
        break;
    }
    case SyncStatus::SigningIn:
        p.rows.push_back(RButton(Tr(L"Sign in to Google in the tab that has opened", L"Войдите в Google во вкладке, которая открылась"),
            Tr(L"Lyra asks for a hidden folder of its own only. It cannot see your other files.", L"Lyra просит доступ только к собственной скрытой папке. Других ваших файлов она не видит."),
            Tr(L"Cancel", L"Отмена"), [] { SyncCancel(); }));
        break;
    case SyncStatus::Choose:
        p.rows.back().label = Tr(L"This storage already has Lyra sync", L"В этом хранилище уже есть синхронизация Lyra");
        if (now.place != SyncStatus::Folder) p.rows.push_back(RButton(Tr(L"From another device", L"С другого устройства"),
            Tr(L"Scan a QR code with the phone that is already connected.", L"Отсканируйте QR-код телефоном, который уже подключён."),
            Tr(L"Show the code", L"Показать код"), [] { SyncShowQr(); }));
        p.rows.push_back(RText(Tr(L"Recovery code", L"Код восстановления"),
            Tr(L"28 letters and digits, then Enter. A connected computer shows it in Settings > Sync.", L"28 букв и цифр, затем Enter. На подключённом компьютере он виден в «Настройки → Синхронизация»."),
            [] { return std::wstring(); }, [](const std::wstring& s) { if (!s.empty()) SyncJoinByCode(s); }));
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Start anew", L"Начать заново"),
            Tr(L"If the code is lost. Deletes what the other devices have put in the storage.", L"Если код потерян. Удалит из хранилища то, что записали другие устройства."),
            Tr(L"Start anew\x2026", L"Начать заново\x2026"), [] {
                if (Ask(Tr(L"Delete the Lyra data in the storage and start anew?\n\nThis cannot be undone. Bookmarks on your devices stay where they are.",
                           L"Удалить данные Lyra из хранилища и начать заново?\n\nОтменить это нельзя. Закладки на самих устройствах останутся."), MB_ICONWARNING)) SyncStartAnew();
            }));
        cancel();
        break;
    case SyncStatus::ShowQr:
        p.rows.push_back(RCustom(L"sync-qr", L""));
        cancel();
        break;
    case SyncStatus::Confirm:
        p.rows.push_back(RCustom(L"sync-number", L""));
        break;
    case SyncStatus::Approve:
        p.rows.push_back(RCustom(L"sync-number", L""));
        cancel();
        break;
    case SyncStatus::NewCode:
        p.rows.back().label = Tr(L"Keep the recovery code", L"Сохраните код восстановления");
        p.rows.push_back(RCustom(L"sync-code", L""));
        p.rows.push_back(RToggle(Tr(L"The code is in a safe place", L"Код сохранён в надёжном месте"), L"", &s_codeKept, [] { SettingsRefresh(); }));
        if (s_codeKept) p.rows.push_back(RButton(Tr(L"Sync is on", L"Синхронизация включена"), L"", Tr(L"Done", L"Готово"), [] { SyncCodeSaved(); }));
        note(Tr(L"With this code you get your data back if all your devices are lost. Nobody can restore it for you: neither the storage nor Lyra knows it.",
                L"По этому коду вы вернёте данные, если потеряете все устройства. Восстановить его за вас нельзя: его не знают ни хранилище, ни Lyra."));
        break;
    case SyncStatus::On: {
        const std::wstring drive = now.place == SyncStatus::WebDav ? now.account
            : std::wstring(now.place == SyncStatus::Folder ? Tr(L"Folder", L"Папка") : Tr(L"Google Drive", L"Google Диск")) + (now.account.empty() ? L"" : L": " + now.account);
        if (now.needsSignIn) p.rows.push_back(RButton(drive.c_str(), Tr(L"Paused", L"Приостановлена"), Tr(L"Sign in", L"Войти"), [] { SyncSignInAgain(); }));
        else p.rows.push_back(RButton(drive.c_str(), (now.busy || now.text.empty() ? wait : now.text).c_str(), Tr(L"Refresh", L"Обновить"), [] { SyncRefresh(); }));
        p.rows.push_back(RHeader(Tr(L"What to sync", L"Что синхронизировать")));
        auto changed = [] { SaveSettings(); SyncSwitched(); };
        p.rows.push_back(RToggle(Tr(L"Bookmarks", L"Закладки"), L"", &g_prefs.syncBookmarks, changed));
        p.rows.push_back(RToggle(Tr(L"Open tabs", L"Открытые вкладки"),
            Tr(L"The other devices show them in a list. Private tabs are never sent.", L"Другие устройства показывают их списком. Приватные вкладки не отправляются никогда."), &g_prefs.syncTabs, changed));
        if (g_prefs.recordHistory && !g_prefs.clearExitHistory)
            p.rows.push_back(RToggle(Tr(L"History", L"История"),
                Tr(L"Pages visited on one device are found on the others. What you delete from the history is deleted on all of them.",
                   L"Страницы, открытые на одном устройстве, найдутся и на других. Удалённое из истории удалится на всех."), &g_prefs.syncHistory, changed));
        else p.rows.push_back(RInfo(Tr(L"History", L"История"), Tr(L"Not synced: this computer keeps no history", L"Не синхронизируется: этот компьютер не хранит историю")));
        p.rows.push_back(RToggle(Tr(L"Settings", L"Настройки"),
            Tr(L"Search engine and keywords, protection, the language of translations, sites where ads are allowed. The look stays as it is on each device.",
               L"Поисковая система и ключи поиска, защита, язык перевода, сайты, где разрешена реклама. Внешний вид у каждого устройства свой."), &g_prefs.syncSettings, changed));
        p.rows.push_back(RHeader(Tr(L"Devices", L"Устройства")));
        p.rows.push_back(RText(Tr(L"This computer", L"Этот компьютер"), Tr(L"The name the other devices show.", L"Имя, которое видят другие устройства."),
            [] { return SyncNow().deviceName; }, [](const std::wstring& s) { SyncRename(s); }));
        for (const SyncDevice& d : now.devices)
            p.rows.push_back(RButton(d.name.c_str(), d.about.c_str(), Tr(L"Disconnect", L"Отключить"), [d] {
                if (Ask(Fill(Tr(L"Disconnect \x201C{device}\x201D?\n\nWhat it already has stays on it, but it gets nothing new. The recovery code changes: you will see the new one.",
                                L"Отключить «{device}»?\n\nТо, что на нём уже есть, останется, но нового оно не получит. Код восстановления сменится: Lyra покажет новый."), L"{device}", d.name).c_str())) SyncRemoveDevice(d.id);
            }));
        if (now.place == SyncStatus::Folder)
            p.rows.push_back(RInfo(Tr(L"Connect a computer", L"Подключить компьютер"), L""));
        else p.rows.push_back(RButton(Tr(L"Connect a device", L"Подключить устройство"), Tr(L"Shows a QR code for the phone.", L"Покажет QR-код для телефона."),
            Tr(L"Add", L"Добавить"), [] { SyncShowQr(); }));
        if (now.place == SyncStatus::Folder)
            p.rows.back().desc = Tr(L"Choose the same folder there and enter the recovery code. Phones cannot use a folder.", L"Выберите там ту же папку и введите код восстановления. Телефон к папке не подключить.");
        p.rows.push_back(RHeader(Tr(L"Recovery", L"Восстановление")));
        if (s_codeShown) p.rows.push_back(RCustom(L"sync-code", L""));
        p.rows.push_back(RButton(Tr(L"Recovery code", L"Код восстановления"),
            Tr(L"For another computer, or if all devices are lost.", L"Для другого компьютера или если потеряны все устройства."),
            s_codeShown ? Tr(L"Hide", L"Скрыть") : Tr(L"Show", L"Показать"), [] { s_codeShown = !s_codeShown; SettingsRefresh(); }));
        p.rows.push_back(RHeader(L""));
        p.rows.push_back(RButton(Tr(L"Turn off sync", L"Выключить синхронизацию"), Tr(L"Bookmarks stay on this computer.", L"Закладки на этом компьютере останутся."),
            Tr(L"Turn off\x2026", L"Выключить\x2026"), [] { TurnOff(); }));
        break;
    }
    }
}

std::wstring SyncPageJson() {
    const SyncStatus& now = SyncNow();
    std::wstring j = L"{";
    auto str = [&](const wchar_t* k, const std::wstring& v) { j += (j.back() == L'{' ? L"\"" : L",\"") + std::wstring(k) + L"\":" + JsString(v); };
    if (!now.trouble.empty()) str(L"trouble", now.trouble);
    if (now.phase == SyncStatus::NewCode || (now.phase == SyncStatus::On && s_codeShown)) str(L"code", now.code);
    if (now.phase == SyncStatus::ShowQr) {
        const QrCode qr = QrEncode(now.qr);
        std::wstring bits;
        for (unsigned char d : qr.dark) bits += d ? L'1' : L'0';
        str(L"qr", bits);
        j += L",\"qrSize\":" + std::to_wstring(qr.size);
    }
    if (now.phase == SyncStatus::Confirm || now.phase == SyncStatus::Approve) {
        j += (j.back() == L'{' ? L"" : L",") + std::wstring(L"\"number\":") + std::to_wstring(now.number);
        if (now.phase == SyncStatus::Confirm) j += L",\"confirm\":true";
    }
    j += (j.back() == L'{' ? L"" : L",") + std::wstring(L"\"str\":{");
    str(L"copy", Tr(L"Copy", L"Копировать"));
    str(L"save", Tr(L"Save to a file\x2026", L"Сохранить в файл\x2026"));
    str(L"scan", Tr(L"On the phone, open Lyra > Settings > Sync and tap \x201CScan a code\x201D. The code works for five minutes.",
                    L"На телефоне откройте Lyra → «Настройки» → «Синхронизация» и нажмите «Сканировать код». Код действует пять минут."));
    str(L"isIt", Fill(Tr(L"\x201C{device}\x201D wants to connect. Does it show the same number?", L"Подключается «{device}». На нём то же число?"), L"{device}", now.otherName));
    str(L"sameThere", Fill(Tr(L"Confirm on \x201C{device}\x201D if it shows the same number.", L"Подтвердите на устройстве «{device}», если число там такое же."), L"{device}", now.otherName));
    str(L"yes", Tr(L"Yes, connect", L"Да, подключить"));
    str(L"no", Tr(L"Refuse", L"Отклонить"));
    return j + L"}}";
}

// The code on the clipboard: not for the clipboard history (Win+V) or other devices.
static void CopySecret(const std::wstring& s) {
    if (!OpenClipboard(g_setHwnd)) return;
    EmptyClipboard();
    auto put = [](UINT format, const void* data, size_t bytes) {
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!h) return;
        memcpy(GlobalLock(h), data, bytes);
        GlobalUnlock(h);
        if (!SetClipboardData(format, h)) GlobalFree(h);
    };
    put(CF_UNICODETEXT, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    const DWORD no = 0;
    for (const wchar_t* f : { L"ExcludeClipboardContentFromMonitorProcessing", L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard" })
        put(RegisterClipboardFormatW(f), &no, sizeof no);
    CloseClipboard();
}

void SyncPageCommand(const std::wstring& what) {
    const std::wstring code = SyncNow().code;
    if (what == L"yes") SyncAnswer(true);
    else if (what == L"no") SyncAnswer(false);
    else if (what == L"copy" && !code.empty()) CopySecret(code);
    else if (what == L"save" && !code.empty()) {
        const std::wstring path = PickSaveFile(g_setHwnd, Tr(L"Recovery code", L"Код восстановления"), Tr(L"Lyra recovery code.txt", L"Код восстановления Lyra.txt"),
                                               Tr(L"Text", L"Текст"), L"*.txt", L"txt");
        if (path.empty()) return;
        const std::string text = "\xEF\xBB\xBF" + ToUtf8(std::wstring(Tr(L"Lyra sync, recovery code", L"Синхронизация Lyra, код восстановления")) + L":\r\n\r\n" + code + L"\r\n");
        HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD n = 0;
        const bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, text.data(), (DWORD)text.size(), &n, nullptr);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if (!ok) MessageBoxW(g_setHwnd, Tr(L"The file could not be saved.", L"Не удалось сохранить файл."), Tr(L"Lyra Settings", L"Настройки Lyra"), MB_OK | MB_ICONWARNING);
    }
}
