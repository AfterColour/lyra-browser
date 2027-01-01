// Lyra — минидампы (см. CrashDump.h).
#include "app/CrashDump.h"
#include "app/Log.h"
#include "core/Settings.h"
#include "app/Profiles.h"
#include "core/StringUtils.h"
#include "LyraVersion.h"

#include <dbghelp.h>
#include <fstream>
#include <iterator>

namespace {

constexpr size_t kKeepFiles = 20;                          // ten crashes
constexpr ULONGLONG kKeepFor = 30ull * 24 * 3600 * 10000000;   // 30 days
constexpr DWORD kMaxFrames = 64;

std::wstring CrashDir() { return g_appDir + L"\\Crashes"; }

std::wstring SelfPath() {
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(exe, n) : std::wstring();
}

struct CrashFile { std::wstring name; ULONGLONG time; };

std::vector<CrashFile> CrashFiles(const wchar_t* pattern) {   // newest first
    std::vector<CrashFile> files;
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((CrashDir() + L"\\" + pattern).c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return files;
    do {
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            files.push_back({ f.cFileName, ((ULONGLONG)f.ftLastWriteTime.dwHighDateTime << 32) | f.ftLastWriteTime.dwLowDateTime });
    } while (FindNextFileW(h, &f));
    FindClose(h);
    std::sort(files.begin(), files.end(), [](const CrashFile& a, const CrashFile& b) { return a.time > b.time; });
    return files;
}

// dbghelp from System32, loaded only when there is something to write.
struct DbgHelp {
    decltype(&MiniDumpWriteDump) writeDump = nullptr;
    decltype(&StackWalk64) stackWalk = nullptr;
    decltype(&SymInitializeW) initialize = nullptr;
    decltype(&SymSetOptions) setOptions = nullptr;
    decltype(&SymFunctionTableAccess64) functionTable = nullptr;
    decltype(&SymGetModuleBase64) moduleBase = nullptr;
    decltype(&SymGetModuleInfoW64) moduleInfo = nullptr;

    DbgHelp() {
        HMODULE m = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return;
        writeDump = (decltype(writeDump))GetProcAddress(m, "MiniDumpWriteDump");
        stackWalk = (decltype(stackWalk))GetProcAddress(m, "StackWalk64");
        initialize = (decltype(initialize))GetProcAddress(m, "SymInitializeW");
        setOptions = (decltype(setOptions))GetProcAddress(m, "SymSetOptions");
        functionTable = (decltype(functionTable))GetProcAddress(m, "SymFunctionTableAccess64");
        moduleBase = (decltype(moduleBase))GetProcAddress(m, "SymGetModuleBase64");
        moduleInfo = (decltype(moduleInfo))GetProcAddress(m, "SymGetModuleInfoW64");
    }
    bool canWalk() const { return stackWalk && initialize && setOptions && functionTable && moduleBase && moduleInfo; }
};

template <typename T> bool ReadRemote(HANDLE process, const void* from, T& to) {
    SIZE_T got = 0;
    return ReadProcessMemory(process, from, &to, sizeof(T), &got) && got == sizeof(T);
}

void Write(HANDLE file, const std::string& s) {
    DWORD written;
    WriteFile(file, s.data(), (DWORD)s.size(), &written, nullptr);
}

// module+offset: tools\symbolize-crash.py turns it into function names.
std::string AddressName(const DbgHelp& dbg, HANDLE process, DWORD64 address) {
    char s[160];
    IMAGEHLP_MODULEW64 m = { sizeof(m) };
    if (dbg.moduleInfo && dbg.moduleInfo(process, address, &m)) {
        const wchar_t* path = m.ImageName;
        const wchar_t* slash = wcsrchr(path, L'\\');
        _snprintf_s(s, sizeof(s), _TRUNCATE, "%ls+0x%llx", slash ? slash + 1 : path, address - m.BaseOfImage);
    } else
        _snprintf_s(s, sizeof(s), _TRUNCATE, "0x%llx", address);
    return s;
}

void WriteText(const DbgHelp& dbg, HANDLE process, DWORD threadId, EXCEPTION_POINTERS* remote, HANDLE file, const std::wstring& name) {
    char s[400];
    SYSTEMTIME t;
    GetLocalTime(&t);
    _snprintf_s(s, sizeof(s), _TRUNCATE, "Lyra %ls, %ls, %04u-%02u-%02u %02u:%02u:%02u\r\n", LYRA_VERSION_WSTR, name.c_str(),
                t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    Write(file, s);

    EXCEPTION_POINTERS ptrs = {};
    EXCEPTION_RECORD record = {};
    alignas(16) CONTEXT context = {};
    if (!ReadRemote(process, remote, ptrs) || !ReadRemote(process, ptrs.ExceptionRecord, record) || !ReadRemote(process, ptrs.ContextRecord, context)) {
        Write(file, "the exception could not be read\r\n");
        return;
    }
    // A process that got no memory ends the same way as one with a mistake in it.
    MEMORYSTATUSEX memory = { sizeof(memory) };
    if (GlobalMemoryStatusEx(&memory)) {
        _snprintf_s(s, sizeof(s), _TRUNCATE, "memory free: %llu MB of %llu, with the page file %llu MB of %llu\r\n", memory.ullAvailPhys >> 20,
                    memory.ullTotalPhys >> 20, memory.ullAvailPageFile >> 20, memory.ullTotalPageFile >> 20);
        Write(file, s);
    }
    const bool walk = dbg.canWalk();
    if (walk) {
        // Unwinding needs only the modules; symbols are looked up later, by the developer.
        dbg.setOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
        dbg.initialize(process, L"", TRUE);
    }
    _snprintf_s(s, sizeof(s), _TRUNCATE, "exception 0x%08lX at ", record.ExceptionCode);
    Write(file, s + AddressName(dbg, process, (DWORD64)record.ExceptionAddress) + "\r\n");
    if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
        _snprintf_s(s, sizeof(s), _TRUNCATE, "access violation: %s address 0x%llx\r\n",
                    record.ExceptionInformation[0] == 0 ? "reading" : record.ExceptionInformation[0] == 1 ? "writing" : "executing",
                    (unsigned long long)record.ExceptionInformation[1]);
        Write(file, s);
    }
    if (!walk) return;

    DWORD first = 0;
    DWORD64 caller = 0;
    if (!dbg.moduleBase(process, context.Rip)) {
        // A call through a bad pointer (often null): the walk cannot unwind from outside a module and
        // stopped right there. The caller's return address is still on top of the stack.
        if (ReadRemote(process, (const void*)context.Rsp, caller) && dbg.moduleBase(process, caller)) {
            Write(file, "#0 " + AddressName(dbg, process, context.Rip) + "\r\n");
            Write(file, "#1 " + AddressName(dbg, process, caller) + "\r\n");
            context.Rip = caller;
            context.Rsp += 8;
            first = 2;
        } else
            caller = 0;
    }
    STACKFRAME64 frame = {};
    frame.AddrPC = { context.Rip, 0, AddrModeFlat };
    frame.AddrFrame = { context.Rbp, 0, AddrModeFlat };
    frame.AddrStack = { context.Rsp, 0, AddrModeFlat };
    HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, threadId);
    DWORD64 lastStack = 0;
    for (DWORD i = 0; i < kMaxFrames; ++i) {
        if (!dbg.stackWalk(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr, dbg.functionTable, dbg.moduleBase, nullptr)) break;
        if (!frame.AddrPC.Offset || (i && frame.AddrStack.Offset <= lastStack)) break;   // (a broken stack must not loop)
        lastStack = frame.AddrStack.Offset;
        if (i == 0 && caller && frame.AddrPC.Offset == caller) { --first; continue; }   // (written above)
        _snprintf_s(s, sizeof(s), _TRUNCATE, "#%lu ", i + first);
        if ((i || frame.AddrPC.Offset >= 0x10000) && !dbg.moduleBase(process, frame.AddrPC.Offset)) {
            // Compiled JavaScript: no data to unwind it with, but each frame keeps the one before it in rbp.
            Write(file, s + std::string("JavaScript\r\n"));
            DWORD64 link[2] = {}, at = context.Rbp;
            int frames = 0;
            while (++frames < 2000 && at >= lastStack && ReadRemote(process, (const void*)at, link) && link[1] && !dbg.moduleBase(process, link[1])) {
                lastStack = at;
                at = link[0];
            }
            if (!link[1] || !dbg.moduleBase(process, link[1])) break;
            context.Rip = link[1];
            context.Rsp = at + sizeof(link);
            context.Rbp = link[0];
            lastStack = at;
            frame = {};
            frame.AddrPC = { context.Rip, 0, AddrModeFlat };
            frame.AddrFrame = { context.Rbp, 0, AddrModeFlat };
            frame.AddrStack = { context.Rsp, 0, AddrModeFlat };
            continue;
        }
        Write(file, s + AddressName(dbg, process, frame.AddrPC.Offset) + "\r\n");
    }
    if (thread) CloseHandle(thread);
}

// The dump is put together in memory, so that it can be cleaned before any of it is on the disk.
BOOL CALLBACK DumpToMemory(void* param, PMINIDUMP_CALLBACK_INPUT in, PMINIDUMP_CALLBACK_OUTPUT out) {
    auto& dump = *static_cast<std::vector<BYTE>*>(param);
    switch (in->CallbackType) {
    case IoStartCallback: out->Status = S_FALSE; break;       // (the I/O goes through here)
    case IoWriteAllCallback: {
        const ULONG64 end = in->Io.Offset + in->Io.BufferBytes;
        if (end > 64u << 20) { out->Status = E_FAIL; break; }
        if (dump.size() < end) dump.resize((size_t)end);
        memcpy(dump.data() + in->Io.Offset, in->Io.Buffer, in->Io.BufferBytes);
        out->Status = S_OK;
        break;
    }
    case IoFinishCallback: out->Status = S_OK; break;
    case IncludeModuleCallback: case IncludeThreadCallback: case ModuleCallback: case ThreadCallback: case ThreadExCallback: return TRUE;
    case CancelCallback: case MemoryCallback: return FALSE;
    default: break;
    }
    return TRUE;
}

// MiniDumpFilterMemory cleans the stacks, but the vector registers of every thread stay, and string
// copies go through them: pieces of paths and addresses were in there. Unwinding does not need them.
void CleanContext(std::vector<BYTE>& dump, MINIDUMP_LOCATION_DESCRIPTOR at) {
    if (at.DataSize < sizeof(CONTEXT) || at.Rva > dump.size() || at.DataSize > dump.size() - at.Rva) return;
    BYTE* context = dump.data() + at.Rva;
    DWORD flags;
    memcpy(&flags, context + offsetof(CONTEXT, ContextFlags), sizeof(flags));
    flags &= ~((CONTEXT_FLOATING_POINT | CONTEXT_XSTATE) & ~CONTEXT_AMD64);
    memcpy(context + offsetof(CONTEXT, ContextFlags), &flags, sizeof(flags));
    memset(context + offsetof(CONTEXT, FltSave), 0, offsetof(CONTEXT, DebugControl) - offsetof(CONTEXT, FltSave));
    memset(context + sizeof(CONTEXT), 0, at.DataSize - sizeof(CONTEXT));
}

template <typename T> bool At(const std::vector<BYTE>& dump, size_t offset, T& value) {
    if (offset > dump.size() || sizeof(T) > dump.size() - offset) return false;
    memcpy(&value, dump.data() + offset, sizeof(T));
    return true;
}

bool CleanDump(std::vector<BYTE>& dump) {
    MINIDUMP_HEADER header;
    if (!At(dump, 0, header) || header.Signature != MINIDUMP_SIGNATURE) return false;
    for (ULONG i = 0; i < header.NumberOfStreams; ++i) {
        MINIDUMP_DIRECTORY entry;
        if (!At(dump, header.StreamDirectoryRva + i * sizeof(entry), entry)) return false;
        const size_t rva = entry.Location.Rva;
        if (entry.StreamType == ThreadListStream) {
            ULONG32 count;
            if (!At(dump, rva, count)) return false;
            for (ULONG32 t = 0; t < count; ++t) {
                MINIDUMP_THREAD thread;
                if (!At(dump, rva + sizeof(count) + t * sizeof(thread), thread)) return false;
                CleanContext(dump, thread.ThreadContext);
            }
        } else if (entry.StreamType == ExceptionStream) {
            MINIDUMP_EXCEPTION_STREAM exception;
            if (!At(dump, rva, exception)) return false;
            CleanContext(dump, exception.ThreadContext);
        }
    }
    return true;
}

}  // namespace

void CrashDumpInit() {
    const std::wstring dir = CrashDir(), exe = SelfPath();
    if (exe.empty()) return;
    CreateDirectoryW(dir.c_str(), nullptr);

    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    const ULONGLONG now = ((ULONGLONG)nowFt.dwHighDateTime << 32) | nowFt.dwLowDateTime;
    for (const wchar_t* pattern : { L"*.dmp", L"*.txt" }) {
        const auto files = CrashFiles(pattern);
        for (size_t i = 0; i < files.size(); ++i)
            if (i >= kKeepFiles / 2 || files[i].time + kKeepFor < now) DeleteFileW((dir + L"\\" + files[i].name).c_str());
    }
    SetEnvironmentVariableW(L"WEBKIT_CRASH_HANDLER", exe.c_str());
    SetEnvironmentVariableW(L"WEBKIT_CRASH_DIRECTORY", dir.c_str());
}

bool CrashDumpRun(const wchar_t* commandLine) {
    const wchar_t* prefix = L"--crash-dump ";
    if (!commandLine || wcsncmp(commandLine, prefix, wcslen(prefix)) != 0) return false;
    unsigned long long process = 0, exception = 0, dump = 0, text = 0;
    unsigned long threadId = 0;
    wchar_t name[32] = {};
    if (swscanf_s(commandLine + wcslen(prefix), L"%llu %lu %llu %llu %llu %31s", &process, &threadId, &exception, &dump, &text, name, (unsigned)_countof(name)) != 6)
        return true;
    const HANDLE h = (HANDLE)(ULONG_PTR)process;
    const DbgHelp dbg;
    // The text first: it is small and needs less of the crashed process than the dump.
    WriteText(dbg, h, threadId, (EXCEPTION_POINTERS*)(ULONG_PTR)exception, (HANDLE)(ULONG_PTR)text, name);
    wchar_t full[4] = {};
    if (dbg.writeDump && GetEnvironmentVariableW(L"LYRA_FULL_CRASH_DUMP", full, ARRAYSIZE(full)) && full[0] == L'1') {
        // Debugging only (set by hand, never by Lyra): the whole memory of the process, uncleaned,
        // straight into the file, for crashes that the stack alone does not explain.
        MINIDUMP_EXCEPTION_INFORMATION info = { threadId, (EXCEPTION_POINTERS*)(ULONG_PTR)exception, TRUE };
        const auto type = (MINIDUMP_TYPE)(MiniDumpWithFullMemory | MiniDumpWithHandleData | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithFullMemoryInfo);
        if (!dbg.writeDump(h, GetProcessId(h), (HANDLE)(ULONG_PTR)dump, type, &info, nullptr, nullptr))
            Write((HANDLE)(ULONG_PTR)text, "no full dump\r\n");
    } else if (dbg.writeDump) {
        MINIDUMP_EXCEPTION_INFORMATION info = { threadId, (EXCEPTION_POINTERS*)(ULONG_PTR)exception, TRUE };
        // Stacks without the data on them, module names without the paths (they name the user).
        const auto type = (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpFilterMemory | MiniDumpFilterModulePaths | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
        std::vector<BYTE> bytes;
        MINIDUMP_CALLBACK_INFORMATION callback = { DumpToMemory, &bytes };
        DWORD written;
        if (!dbg.writeDump(h, GetProcessId(h), nullptr, type, &info, nullptr, &callback)) {
            char s[80];
            _snprintf_s(s, sizeof(s), _TRUNCATE, "no minidump: error 0x%08lX\r\n", GetLastError());
            Write((HANDLE)(ULONG_PTR)text, s);
        } else if (!CleanDump(bytes) || !WriteFile((HANDLE)(ULONG_PTR)dump, bytes.data(), (DWORD)bytes.size(), &written, nullptr))
            Write((HANDLE)(ULONG_PTR)text, "no minidump: it could not be cleaned or written\r\n");
    }
    return true;
}

void CrashDumpSelf(EXCEPTION_POINTERS* ep) {
    static LONG once = 0;
    if (!ep || InterlockedExchange(&once, 1)) return;
    const std::wstring exe = SelfPath();
    if (exe.empty() || g_appDir.empty()) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t stem[64];
    swprintf_s(stem, L"\\%04u%02u%02u-%02u%02u%02u-lyra-%lu", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
    SECURITY_ATTRIBUTES inherit = { sizeof(inherit), nullptr, TRUE };
    HANDLE dump = CreateFileW((CrashDir() + stem + L".dmp").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE text = CreateFileW((CrashDir() + stem + L".txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE process = nullptr;
    if (dump == INVALID_HANDLE_VALUE || text == INVALID_HANDLE_VALUE ||
        !DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &process,
                         PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE | SYNCHRONIZE, TRUE, 0)) return;
    wchar_t command[MAX_PATH + 200];
    swprintf_s(command, L"\"%ls\" --crash-dump %llu %lu %llu %llu %llu lyra", exe.c_str(), (unsigned long long)(ULONG_PTR)process,
               GetCurrentThreadId(), (unsigned long long)(ULONG_PTR)ep, (unsigned long long)(ULONG_PTR)dump, (unsigned long long)(ULONG_PTR)text);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(exe.c_str(), command, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        const DWORD waited = WaitForSingleObject(pi.hProcess, 15000);
        Log("!!! crash dump: %ls (%s)", stem + 1, waited == WAIT_OBJECT_0 ? "saved" : "timed out");
    } else
        Log("!!! crash dump: the helper did not start, error %lu", GetLastError());
}

std::wstring CrashDumpSummary() {
    std::wstring out;
    size_t n = 0;
    for (const auto& f : CrashFiles(L"*.txt")) {
        if (++n > 5) break;
        std::ifstream in(CrashDir() + L"\\" + f.name, std::ios::binary);
        const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        out += f.name + L"\r\n" + ToWide(raw.substr(0, 16 * 1024)) + L"\r\n";
    }
    return out;
}
