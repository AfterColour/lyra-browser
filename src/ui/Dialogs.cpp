// Lyra — окна Windows для выбора файлов, секреты в буфере обмена.
#include "ui/Dialogs.h"
#include "core/Localization.h"
#include <shobjidl.h>

int g_modalDepth = 0;                          // >0 while a dialog runs inside a WebKit callback

// ----------------------------------------------------------------------------
//  Open / Save As
// ----------------------------------------------------------------------------
// Automated tests (developer): LYRA_TEST_PICKFILE=<path> answers the dialogs without showing them.
static bool TestPick(std::wstring& out) {
    wchar_t buf[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"LYRA_TEST_PICKFILE", buf, MAX_PATH)) return false;
    out = buf;
    return true;
}

static std::wstring RunFileDialog(IFileDialog* dlg, HWND owner, const wchar_t* title, const wchar_t* typeName, const wchar_t* spec) {
    std::wstring result;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM);
    if (title) dlg->SetTitle(title);
    COMDLG_FILTERSPEC types[] = { { typeName, spec }, { Tr(L"All files", L"Все файлы"), L"*.*" } };
    if (typeName) dlg->SetFileTypes(2, types);
    ModalScope modal;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) { result = p; CoTaskMemFree(p); }
            item->Release();
        }
    }
    return result;
}

std::wstring PickOpenFile(HWND owner, const wchar_t* title, const wchar_t* typeName, const wchar_t* spec) {
    if (std::wstring test; TestPick(test)) return test;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring result;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FILEMUSTEXIST);
        result = RunFileDialog(dlg, owner, title, typeName, spec);
        dlg->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return result;
}

std::wstring PickFolder(HWND owner, const wchar_t* title) {
    if (std::wstring test; TestPick(test)) return test;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring result;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        result = RunFileDialog(dlg, owner, title, nullptr, nullptr);
        dlg->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return result;
}

std::wstring PickSaveFile(HWND owner, const wchar_t* title, const std::wstring& fileName,
                          const wchar_t* typeName, const wchar_t* spec, const wchar_t* defaultExt) {
    if (std::wstring test; TestPick(test)) return test;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring result;
    IFileSaveDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_OVERWRITEPROMPT);
        dlg->SetFileName(fileName.c_str());
        if (defaultExt) dlg->SetDefaultExtension(defaultExt);
        result = RunFileDialog(dlg, owner, title, typeName, spec);
        dlg->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return result;
}

// On the clipboard, but not for the clipboard history (Win+V) or other devices.
void CopySecret(HWND owner, const std::wstring& s) {
    if (!OpenClipboard(owner)) return;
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
