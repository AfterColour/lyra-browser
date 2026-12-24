// Lyra - synchronization: a folder of this computer (see FolderDrive.h).
#include "sync/FolderDrive.h"
#include "app/Log.h"
#include "common/Platform.h"
#include "core/StringUtils.h"
#include "sync/Http.h"

static std::wstring At(const std::string& path, const std::string& name) { return ToWide(path + "\\" + name); }

static SyncResult Why(DWORD error) {
    Log("sync: the folder answers %lu", error);
    switch (error) {
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: case ERROR_DISK_QUOTA_EXCEEDED: return SyncResult::Full;
    // The program of the cloud is busy with the file, does not run, or the disk is not there: later.
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_PATH_NOT_FOUND: case ERROR_FILE_NOT_FOUND: case ERROR_NOT_READY:
    case ERROR_BAD_NETPATH: case ERROR_BAD_NET_NAME: case ERROR_NETNAME_DELETED: case ERROR_CLOUD_FILE_PROVIDER_NOT_RUNNING:
    case ERROR_CLOUD_FILE_NETWORK_UNAVAILABLE: case ERROR_CLOUD_FILE_UNSUCCESSFUL: return SyncResult::Offline;
    default: return SyncResult::Failed;
    }
}

bool FolderDrive::Open(const std::string& chosen) {
    FolderDrive next;
    next.path = chosen;
    while (!next.path.empty() && next.path.back() == '\\') next.path.pop_back();
    std::vector<SyncFile> files;
    const std::string leaf = next.path.substr(next.path.rfind('\\') + 1);
    if (_stricmp(leaf.c_str(), "Lyra") != 0 && (next.List(files) != SyncResult::Ok || files.empty())) next.path += "\\Lyra";
    if (!CreateDirectoryW(ToWide(next.path).c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    // Can something be written there?
    const std::wstring probe = At(next.path, "lyra.tmp");
    HANDLE f = CreateFileW(probe.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    CloseHandle(f);
    *this = next;
    return true;
}

SyncResult FolderDrive::List(std::vector<SyncFile>& files) {
    files.clear();
    WIN32_FIND_DATAW d;
    HANDLE f = FindFirstFileW(At(path, "*").c_str(), &d);
    if (f == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        // Removed by somebody: made anew. Not when what it was in is gone too, as with a disk that is not there.
        return error == ERROR_PATH_NOT_FOUND && CreateDirectoryW(ToWide(path).c_str(), nullptr) ? SyncResult::Ok : Why(error);
    }
    do {
        const std::string name = ToUtf8(d.cFileName);
        if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !SyncIsFileName(name)) continue;
        const unsigned long long time = (unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime;
        files.push_back({ name, name, std::to_string(time) + "/" + std::to_string(d.nFileSizeLow), (long long)(time - 116444736000000000ULL) / 10000 });
    } while (FindNextFileW(f, &d));
    const DWORD error = GetLastError();
    FindClose(f);
    return error == ERROR_NO_MORE_FILES ? SyncResult::Ok : Why(error);
}

SyncResult FolderDrive::Read(const SyncFile& file, std::string& data) {
    data.clear();
    HANDLE f = CreateFileW(At(path, file.name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return Why(GetLastError());
    bool ok = true;
    DWORD error = 0;
    for (std::string buf(1 << 16, '\0'); ok;) {
        DWORD got = 0;
        ok = ReadFile(f, buf.data(), (DWORD)buf.size(), &got, nullptr) && data.size() < (64u << 20);
        if (!ok) error = GetLastError();
        if (!ok || !got) break;
        data.append(buf, 0, got);
    }
    CloseHandle(f);
    return ok ? SyncResult::Ok : Why(error);
}

SyncResult FolderDrive::Write(const std::string&, const std::string& name, const std::string& data, SyncFile& written) {
    // Beside it first: nobody is to carry away half a file.
    const std::wstring to = At(path, name), tmp = to + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return Why(GetLastError());
    DWORD n = 0;
    bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &n, nullptr) && FlushFileBuffers(f);
    DWORD error = GetLastError();
    CloseHandle(f);
    for (int turn = 0; ok && !MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING); ++turn) {
        error = GetLastError();
        // The program of the cloud reads the old one just now.
        ok = turn < 5 && (error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED);
        if (ok) Sleep(300);
    }
    if (!ok) { DeleteFileW(tmp.c_str()); return Why(error); }
    written = { name, name, std::string(), SyncNowMs() };
    return SyncResult::Ok;
}

SyncResult FolderDrive::Delete(const std::string& id) {
    if (DeleteFileW(At(path, id).c_str())) return SyncResult::Ok;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? SyncResult::Ok : Why(error);
}
