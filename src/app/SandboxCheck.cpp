// Lyra - the sandbox of the engine's processes (see SandboxCheck.h).
#include "app/SandboxCheck.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/Tab.h"
#include "browser/WebContext.h"
#include "common/Platform.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "ui/Dialogs.h"
#include "ui/MainWindow.h"

#include <WebKit/WKPagePrivate.h>
#include <WebKit/WKWebsiteDataStoreRef.h>
#include <commctrl.h>
#include <set>
#include <vector>

namespace {

std::set<DWORD> s_seen;
bool s_warned = false;

// "AppContainer", "restricted", "low" or "NONE"; nullptr when Windows does not tell.
const char* Level(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return nullptr;
    HANDLE token = nullptr;
    const BOOL opened = OpenProcessToken(process, TOKEN_QUERY, &token);
    CloseHandle(process);
    if (!opened) return nullptr;
    const char* level = nullptr;
    DWORD container = 0, n = 0;
    GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &n);
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &n);
    std::vector<BYTE> buf(n);
    if (n && GetTokenInformation(token, TokenIntegrityLevel, buf.data(), n, &n)) {
        PSID sid = ((TOKEN_MANDATORY_LABEL*)buf.data())->Label.Sid;
        const DWORD rid = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
        level = container ? "AppContainer" : rid >= SECURITY_MANDATORY_MEDIUM_RID ? "NONE"
              : IsTokenRestricted(token) ? "restricted" : "low";
    }
    CloseHandle(token);
    return level;
}

bool Env(const wchar_t* name) {
    wchar_t v[8] = {};
    return GetEnvironmentVariableW(name, v, ARRAYSIZE(v)) && v[0] != L'0';
}

void Check(const char* what, DWORD pid, const wchar_t* offSwitch) {
    if (!pid || !s_seen.insert(pid).second) return;
    const char* level = Level(pid);
    Log("sandbox: %s process %lu: %s", what, pid, level ? level : "cannot tell");
    if (!level || strcmp(level, "NONE") != 0 || s_warned || g_prefs.sandboxWarningOff) return;
    if (Env(offSwitch) && !Env(L"LYRA_TEST_SANDBOX")) return;       // switched off on purpose
    s_warned = true;
    PostMessageW(g_appWnd, WM_APP_SANDBOX, 0, 0);                     // (not from inside the engine's callback)
}

} // namespace

void SandboxCheckPage(const Tab& t) {
    if (!t.page) return;
    Check("web", (DWORD)WKPageGetProcessIdentifier(t.page), L"WEBKIT_DISABLE_WEB_PROCESS_SANDBOX");
    Check("GPU", (DWORD)WKPageGetGPUProcessIdentifier(t.page), L"WEBKIT_DISABLE_GPU_PROCESS_SANDBOX");
    if (g_dataStore) Check("network", (DWORD)WKWebsiteDataStoreGetNetworkProcessIdentifier(g_dataStore), L"WEBKIT_DISABLE_NETWORK_PROCESS_SANDBOX");
}

void SandboxWarn() {
    ModalScope modal;
    TASKDIALOGCONFIG c = { sizeof(c) };
    c.hwndParent = g_hWnd;
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    c.dwCommonButtons = TDCBF_OK_BUTTON;
    c.pszWindowTitle = kAppName;
    c.pszMainIcon = TD_WARNING_ICON;
    c.pszMainInstruction = Tr(L"Pages are open without the sandbox", L"Страницы открыты без песочницы");
    c.pszContent = Tr(
        L"Windows did not let Lyra start part of its processes in the sandbox, which keeps a harmful page away from your files. "
        L"Lyra works, but with less protection.\n\nUsually an antivirus or a policy of your organization is the cause. "
        L"Restart Lyra; if this message comes back, open only sites you trust.",
        L"Windows не позволила Lyra запустить часть процессов в песочнице, которая не пускает вредоносную страницу к вашим файлам. "
        L"Lyra работает, но защищена слабее.\n\nОбычно причина в антивирусе или политике организации. "
        L"Перезапустите Lyra; если сообщение появится снова, открывайте только сайты, которым доверяете.");
    c.pszVerificationText = Tr(L"Don't show again", L"Больше не показывать");
    BOOL never = FALSE;
    if (SUCCEEDED(TaskDialogIndirect(&c, nullptr, nullptr, &never)) && never) {
        g_prefs.sandboxWarningOff = true;
        SaveSettings();
    }
}
