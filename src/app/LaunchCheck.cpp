// Lyra — проверка, даёт ли Windows запускать программы Lyra и загружать её DLL (см. LaunchCheck.h).
#include "app/LaunchCheck.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "common/LaunchCheck.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/StringUtils.h"
#include "ui/MainWindow.h"
#include "ui/Dialogs.h"

#include <tlhelp32.h>
#include <fstream>
#include <vector>

namespace {

const wchar_t* const kEnginePrograms[] = { L"WebKitWebProcess.exe", L"WebKitNetworkProcess.exe", L"WebKitGPUProcess.exe" };

struct Refusal { std::wstring file; DWORD code; };

std::wstring ExeDir() {
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe, n < MAX_PATH ? n : 0);
    const size_t slash = dir.find_last_of(L"\\/");
    return slash == std::wstring::npos ? dir : dir.substr(0, slash);
}

// Created suspended and ended at once: the policies (AppLocker, SRP, WDAC, Defender's rules) decide
// when the process is created, so nothing of it has to run.
void CheckPrograms(const std::wstring& dir, std::vector<Refusal>& out) {
    for (const wchar_t* name : kEnginePrograms) {
        const std::wstring exe = dir + L"\\" + name;
        std::wstring cmd = L"\"" + exe + L"\"";
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                           nullptr, dir.c_str(), &si, &pi)) {
            TerminateProcess(pi.hProcess, 0);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else {
            out.push_back({ name, GetLastError() });
        }
    }
}

// Mapped as code (the DLL's own imports and DllMain left out): DLL rules and code integrity are
// checked as for a real load.
void CheckDlls(const std::wstring& dir, const std::wstring& prefix, std::vector<Refusal>& out) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*.dll").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring path = dir + L"\\" + fd.cFileName;
        if (HMODULE m = LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES)) FreeLibrary(m);
        else out.push_back({ prefix + fd.cFileName, GetLastError() });
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

// What to do about the first refusal's kind.
std::wstring Advice(DWORD code, const std::wstring& dir, bool ru) {
    switch (code) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_BAD_EXE_FORMAT:
        return ru ? L"Переустановите Lyra. Если ошибка повторится, файлы, вероятно, удаляет антивирус."
                  : L"Reinstall Lyra. If it happens again, an antivirus is probably removing the files.";
    }
    return ru ? L"Это решает администратор компьютера: попросите его разрешить Lyra (папка " + dir + L")."
              : L"Only the PC's administrator can change this: ask them to allow Lyra (folder " + dir + L").";
}

std::wstring Describe(const std::vector<Refusal>& refused, const std::wstring& dir, bool ru) {
    std::wstring text = ru ? L"Lyra не может запустить часть своих файлов:\n\n"
                           : L"Lyra cannot start some of its files:\n\n";
    const size_t shown = refused.size() < 6 ? refused.size() : 5;
    for (size_t i = 0; i < shown; ++i)
        text += L"- " + refused[i].file + L": " + LaunchErrorText(refused[i].code, ru) +
                (ru ? L" (ошибка " : L" (error ") + LaunchErrorCode(refused[i].code) + L")\n";
    if (refused.size() > shown)
        text += (ru ? L"- и ещё " : L"- and ") + std::to_wstring(refused.size() - shown) + (ru ? L"\n" : L" more\n");
    return text + L"\n" + Advice(refused[0].code, dir, ru);
}

bool EngineChildRunning(const wchar_t* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return true;          // (cannot tell: no alarm)
    PROCESSENTRY32W pe = { sizeof(pe) };
    bool found = false;
    const DWORD self = GetCurrentProcessId();
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        found = pe.th32ParentProcessID == self && _wcsicmp(pe.szExeFile, name) == 0;
    CloseHandle(snap);
    return found;
}

}  // namespace

int LaunchCheckRun(const wchar_t* commandLine) {
    std::wstring cmd = commandLine ? TrimWs(commandLine) : L"";
    const std::wstring flag = L"--launch-check";
    if (cmd.compare(0, flag.size(), flag) != 0) return -1;
    cmd = TrimWs(cmd.substr(flag.size()));
    bool ru = false;
    if (cmd.size() >= 3 && cmd.compare(cmd.size() - 3, 3, L" ru") == 0) { ru = true; cmd = TrimWs(cmd.substr(0, cmd.size() - 3)); }
    if (cmd.size() >= 2 && cmd.front() == L'"' && cmd.back() == L'"') cmd = cmd.substr(1, cmd.size() - 2);

    const std::wstring dir = ExeDir();
    std::vector<Refusal> refused;
    CheckPrograms(dir, refused);
    CheckDlls(dir, L"", refused);
    CheckDlls(dir + L"\\gstreamer-1.0", L"gstreamer-1.0\\", refused);
    if (!cmd.empty()) {
        const std::string text = refused.empty() ? std::string() : ToUtf8(Describe(refused, dir, ru));
        std::ofstream f(cmd, std::ios::binary | std::ios::trunc);
        f.write(text.data(), (std::streamsize)text.size());
    }
    return refused.empty() ? 0 : 2;
}

void LaunchWatchStart() {
    if (g_appWnd) SetTimer(g_appWnd, TIMER_LAUNCH_WATCH, 20 * 1000, nullptr);
}

namespace {
bool s_crashLoop = false;    // page processes died at once, again and again: checked now
bool s_explained = false;    // the message was shown (once a session)
DWORD s_loopUntil = 0;
}

bool LaunchWatchCrashLoop(unsigned long long tabId) {
    static unsigned long long lastTab = 0;
    static DWORD first = 0;
    static int count = 0;
    const DWORD now = GetTickCount();
    if (s_loopUntil && (int)(s_loopUntil - now) > 0) return true;
    s_loopUntil = 0;
    // The same tab crashing again and again, each time right after its crash page was loaded. (Several
    // tabs that shared one process crash together once: that is not it.)
    if (tabId != lastTab || now - first > 3000) { lastTab = tabId; first = now; count = 0; }
    if (++count < 4) return false;
    // Reloading the crash page only starts the next process, thousands a minute, and the window
    // never gets to anything else.
    count = 0;
    s_loopUntil = now + 60 * 1000;
    s_crashLoop = true;
    if (g_appWnd) SetTimer(g_appWnd, TIMER_LAUNCH_WATCH, 200, nullptr);
    return true;
}

void LaunchWatchTimer() {
    KillTimer(g_appWnd, TIMER_LAUNCH_WATCH);
    const bool loop = s_crashLoop;
    s_crashLoop = false;
    if (s_explained) return;
    const bool web = EngineChildRunning(L"WebKitWebProcess.exe"), net = EngineChildRunning(L"WebKitNetworkProcess.exe");
    if (web && net && !loop) return;
    const std::wstring dir = ExeDir();
    std::vector<Refusal> refused;
    CheckPrograms(dir, refused);
    if (loop) {
        CheckDlls(dir, L"", refused);
        CheckDlls(dir + L"\\gstreamer-1.0", L"gstreamer-1.0\\", refused);
    }
    Log("launch watch: %s; web process %s, network process %s; %zu file(s) refused%s", loop ? "page crash loop" : "20 s check",
        web ? "running" : "MISSING", net ? "running" : "MISSING", refused.size(),
        refused.empty() ? "" : (" (first: error " + std::to_string(refused[0].code) + ")").c_str());
    const bool ru = UiRussian();
    std::wstring text;
    if (!refused.empty()) text = Describe(refused, dir, ru);
    else if (loop)
        text = ru ? L"Процесс, который показывает страницы, останавливается сразу после запуска. Обычно так бывает, когда его "
                    L"блокирует антивирус или политика организации.\n\nПопросите администратора компьютера разрешить Lyra (папка " + dir + L")."
                  : L"The process that shows pages stops right after it starts. This usually means an antivirus or a policy of "
                    L"your organization blocks it.\n\nAsk the PC's administrator to allow Lyra (folder " + dir + L").";
    if (text.empty()) return;
    s_explained = true;
    MessageDialog(g_hWnd, text.c_str(), Tr(L"Lyra cannot open pages", L"Lyra не может открывать страницы"), MB_OK | MB_ICONWARNING);
}
