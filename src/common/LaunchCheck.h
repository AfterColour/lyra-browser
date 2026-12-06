// Lyra — why Windows refused to start a program or load a DLL, in words for the user.
// Header only: Lyra (app/LaunchCheck.cpp, "Lyra.exe --launch-check") and the installer both use it.
//
// On some PCs (offices, colleges) Lyra did not start for people without administrator rights,
// with no clear message. The usual causes are rules that allow only some programs: AppLocker or
// Software Restriction Policies, Windows Defender Application Control / Smart App Control (signed
// programs only), or an antivirus rule. Each shows up as its own error code.
#pragma once
#include <windows.h>
#include <string>

// A Win32 error (CreateProcess, LoadLibrary) or an NTSTATUS exit code of a process that could not
// start. `ru`: in Russian.
inline std::wstring LaunchErrorText(DWORD code, bool ru) {
    switch (code) {
    case ERROR_ACCESS_DISABLED_BY_POLICY:                                   // 1260
    case 0xC0000361: case 0xC0000362: case 0xC0000363: case 0xC0000372:     // STATUS_ACCESS_DISABLED_BY_POLICY_*
        return ru ? L"заблокировано политикой вашей организации (AppLocker или политики ограниченного использования программ)"
                  : L"blocked by a policy of your organization (AppLocker or Software Restriction Policies)";
    case 4551:                                   // ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION
    case ERROR_INVALID_IMAGE_HASH:               // 577
    case 0xC0000428:                             // STATUS_INVALID_IMAGE_HASH
    case 0xC0E90002:                             // STATUS_SYSTEM_INTEGRITY_POLICY_VIOLATION
        return ru ? L"на этом компьютере разрешены только программы с цифровой подписью (Smart App Control или Windows Defender "
                    L"Application Control), а у Lyra подписи пока нет"
                  : L"this PC only runs programs with a digital signature (Smart App Control or Windows Defender Application "
                    L"Control), and Lyra is not signed yet";
    case ERROR_VIRUS_INFECTED: case ERROR_VIRUS_DELETED:                    // 225, 226
    case 0xC0000906:                                                        // STATUS_VIRUS_INFECTED
        return ru ? L"файл заблокировал антивирус" : L"an antivirus blocked the file";
    case ERROR_ACCESS_DENIED:                    // 5
    case 0xC0000022:                             // STATUS_ACCESS_DENIED
        return ru ? L"доступ запрещён: правило антивируса (например, правила сокращения направлений атак Microsoft Defender) "
                    L"или права на папку"
                  : L"access denied: an antivirus rule (such as Microsoft Defender's attack surface reduction rules) or the "
                    L"folder's permissions";
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND:                   // 2, 3
        return ru ? L"файл не найден: его мог удалить антивирус, переустановите Lyra"
                  : L"the file is missing: an antivirus may have removed it; reinstall Lyra";
    case 0xC0000135:                             // STATUS_DLL_NOT_FOUND
        return ru ? L"не удалось загрузить нужную ему DLL" : L"a DLL it needs could not be loaded";
    case 0xC0000142:                             // STATUS_DLL_INIT_FAILED
        return ru ? L"не запустилась одна из его DLL" : L"one of its DLLs failed to start";
    case ERROR_BAD_EXE_FORMAT: case 0xC000007B:  // 193, STATUS_INVALID_IMAGE_FORMAT
        return ru ? L"файл повреждён, переустановите Lyra" : L"the file is damaged; reinstall Lyra";
    }
    wchar_t* msg = nullptr;
    std::wstring text;
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code,
                       0, (LPWSTR)&msg, 0, nullptr) && msg) {
        text = msg;
        LocalFree(msg);
        while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ' || text.back() == L'.')) text.pop_back();
    }
    return text.empty() ? (ru ? L"неизвестная ошибка" : L"unknown error") : text;
}

// "error 1260 (0x4EC)": the code, for a report.
inline std::wstring LaunchErrorCode(DWORD code) {
    wchar_t buf[48];
    swprintf_s(buf, L"%lu (0x%lX)", code, code);
    return buf;
}
