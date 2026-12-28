// Lyra - safe mode and the guard against crashes at every start (see SafeMode.h).
#include "app/SafeMode.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "app/Profiles.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "ui/MainWindow.h"

#include <fstream>

bool g_safeMode = false;

namespace {

constexpr DWORD kStartedFineMs = 30000;     // a start that lasted this long did not crash at start
constexpr ULONGLONG kSuspectMs = 60000;     // an extension changed this recently is the suspect

// Written by the crash handler: no allocation there, so the path and text are ready beforehand.
wchar_t s_suspectFile[MAX_PATH * 2] = {};
char s_suspect[1024] = {};                  // "<id>\n<name>" in UTF-8
volatile ULONGLONG s_suspectTick = 0;
HANDLE s_fineTimer = nullptr;

std::wstring CounterFile() { return g_settingsDir + L"\\startup-crashes.txt"; }

std::string ReadSmall(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    std::string s;
    if (f) s.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return s.substr(0, 4096);
}

void WriteSmall(const std::wstring& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
}

bool Ask(const std::wstring& text) {
    return MessageBoxW(nullptr, text.c_str(), Tr(L"Lyra \x2014 safe mode", L"Lyra \x2014 безопасный режим"),
                       MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) == IDYES;
}

void CALLBACK StartedFine(PVOID, BOOLEAN) { SafeModeStartedFine(); }

// LYRA_TEST_CRASH=<seconds>: Lyra crashes on purpose that long after it starts (tests of this file).
void CALLBACK TestCrash(PVOID, BOOLEAN) {
    Log("safe mode: LYRA_TEST_CRASH");
    *(volatile int*)nullptr = 1;
}

}  // namespace

void SafeModeTakeArgs(std::wstring& cmdLine) {
    auto take = [&](const std::wstring& token, std::wstring* value) {
        size_t at = cmdLine.find(token);
        if (at == std::wstring::npos || (at > 0 && cmdLine[at - 1] != L' ')) return false;
        size_t end = cmdLine.find(L' ', at);
        if (end == std::wstring::npos) end = cmdLine.size();
        if (value) *value = cmdLine.substr(at + token.size(), end - at - token.size());
        cmdLine.erase(at, end - at);
        cmdLine = TrimWs(cmdLine);
        return true;
    };
    if (take(L"--safe-mode", nullptr)) g_safeMode = true;
    std::wstring pid;
    if (take(L"--after=", &pid)) {
        // Restarting: the old Lyra is closing; this one goes on once it is gone (or after 20 s).
        if (HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(pid.c_str()))) {
            WaitForSingleObject(old, 20000);
            CloseHandle(old);
        }
    }
}

void SafeModeStart() {
    const std::wstring suspectPath = g_settingsDir + L"\\crashed-extension.txt";
    wcsncpy_s(s_suspectFile, suspectPath.c_str(), _TRUNCATE);
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);

    // The extension that was new when Lyra crashed last time: off from now on.
    bool turnedOff = false;
    const std::string suspect = ReadSmall(suspectPath);
    if (!suspect.empty()) {
        DeleteFileW(suspectPath.c_str());
        const size_t nl = suspect.find('\n');
        const std::wstring id = ToWide(suspect.substr(0, nl));
        const std::wstring name = nl == std::string::npos ? id : ToWide(suspect.substr(nl + 1));
        const std::wstring dir = g_settingsDir + L"\\Extensions\\" + id;
        if (!id.empty() && id.find_first_of(L"\\/.:") == std::wstring::npos &&
            GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) {
            WritePrivateProfileStringW(L"Lyra", L"Enabled", L"0", (dir + L"\\lyra.ini").c_str());
            Log("safe mode: %ls was new when Lyra crashed, turned off", id.c_str());
            turnedOff = true;
            const std::wstring msg = Fill(Tr(
                L"Lyra closed unexpectedly right after \x201C{name}\x201D was added or turned on. The extension is off now so that "
                L"Lyra can work.\n\nYou can turn it on again in Settings \x2192 Extensions.",
                L"Lyra неожиданно закрылась сразу после того, как было добавлено или включено \x00AB{name}\x00BB. Чтобы Lyra могла "
                L"работать, это расширение выключено.\n\nВключить его снова можно в Настройках \x2192 Расширения."),
                L"{name}", name);
            MessageBoxW(nullptr, msg.c_str(), kAppName, MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        }
    }

    // Starts that ended in a crash within 30 s, in a row.
    const int crashes = atoi(ReadSmall(CounterFile()).c_str());
    WriteSmall(CounterFile(), std::to_string(crashes + 1));
    if (!g_safeMode && (GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
        g_safeMode = Ask(Tr(L"Start Lyra in safe mode?\n\nUntil Lyra is restarted, extensions stay off and pages are drawn without the graphics card. "
                              L"Extension settings are kept.",
                            L"Запустить Lyra в безопасном режиме?\n\nДо перезапуска Lyra расширения будут выключены, а страницы будут "
                              L"рисоваться без видеокарты. Настройки расширений сохранятся."));
    } else if (!g_safeMode && !turnedOff && crashes >= 2) {
        g_safeMode = Ask(Fill(Tr(
            L"Lyra closed unexpectedly soon after starting, {n} times in a row.\n\nStart in safe mode? Extensions stay off until Lyra "
            L"is restarted; in Settings \x2192 Extensions you can turn off or remove the one that causes this.",
            L"Lyra неожиданно закрывалась вскоре после запуска, подряд: {n}.\n\nЗапустить её в безопасном режиме? Расширения будут "
            L"выключены до перезапуска Lyra, а в Настройках \x2192 Расширения можно выключить или удалить то, из-за которого это происходит."),
            L"{n}", std::to_wstring(crashes)));
    }
    if (g_safeMode) Log("safe mode: extensions are off and pages are drawn without the graphics card for this session");
    CreateTimerQueueTimer(&s_fineTimer, nullptr, StartedFine, nullptr, kStartedFineMs, 0, WT_EXECUTEONLYONCE);
    wchar_t crash[16] = {};
    if (GetEnvironmentVariableW(L"LYRA_TEST_CRASH", crash, 16)) {
        HANDLE t = nullptr;
        CreateTimerQueueTimer(&t, nullptr, TestCrash, nullptr, (DWORD)_wtoi(crash) * 1000, 0, WT_EXECUTEONLYONCE);
    }
}

void SafeModeStartedFine() {
    if (!g_settingsDir.empty()) DeleteFileW(CounterFile().c_str());
}

void SafeModeExtensionChanged(const std::wstring& id, const std::wstring& name) {
    const std::string text = ToUtf8(id) + "\n" + ToUtf8(name);
    s_suspectTick = 0;
    strncpy_s(s_suspect, text.c_str(), _TRUNCATE);
    s_suspectTick = GetTickCount64();
}

void SafeModeOnCrash() {
    const ULONGLONG tick = s_suspectTick;
    if (!tick || GetTickCount64() - tick > kSuspectMs || !s_suspectFile[0]) return;
    HANDLE f = CreateFileW(s_suspectFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(f, s_suspect, (DWORD)strlen(s_suspect), &written, nullptr);
    CloseHandle(f);
}

void SafeModeRestart(bool safe) {
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
    if (!g_profileId.empty()) cmd += L" --profile=" + g_profileId;
    cmd += L" --after=" + std::to_wstring(GetCurrentProcessId());
    if (safe) cmd += L" --safe-mode";
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi) &&
        !CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        Log("safe mode: cannot restart (%lu)", GetLastError());
        return;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Log("safe mode: restarting%s", safe ? " in safe mode" : "");
    if (g_appWnd) PostMessageW(g_appWnd, WM_CLOSE, 0, 0);
}
