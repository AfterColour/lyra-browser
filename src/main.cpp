// ============================================================================
//  Lyra - Windows + WebKit (WebKit2 C API) with a Safari-style chrome.
//
//  Build notes
//   - Link: gdiplus, dwmapi, comdlg32, shlwapi, uuid (pragmas below), plus your WebKit libs.
//   - Needs Windows 10 1703+ (per-monitor DPI v2). Dark title bar / caption
//     colour matching needs Windows 11 (silently ignored on Windows 10).
//   - C++17 or newer (the project builds as C++20).
//
//  Data: settings, tabs.log and the browser profile (cookies, storage, cache) live
//  in %LOCALAPPDATA%\Lyra (moved there from %LOCALAPPDATA%\MyBrowser on first start).
//
//  Debug switches are environment variables named LYRA_* (LYRA_MEDIA_TRACE,
//  LYRA_DISABLE_GPU_RASTER, ...). WebKit reads them under their old MYBROWSER_* names;
//  ForwardLyraEnvironment() passes them on to the WebKit processes.
// ============================================================================
#include <WebKit/WKTextChecker.h>
#include "common/Platform.h"
#include "ui/TabTransition.h"
#include "ui/Windows.h"
#include <tlhelp32.h>
#include <shlwapi.h>
#include "browser/AdBlock.h"
#include "browser/DangerousSites.h"
#include "app/SafeMode.h"
#include "browser/VideoSpeed.h"
#include "browser/Location.h"
#include "browser/MediaControls.h"
#include "browser/Passwords.h"
#include "browser/PageCleanup.h"
#include "browser/DarkPages.h"
#include "browser/SiteLook.h"
#include "browser/WebAuthn.h"
#include "browser/WebApps.h"
#include "sync/Sync.h"
#include "ui/Sidebar.h"
#include "browser/PictureInPicture.h"
#include "browser/Reader.h"
#include "browser/Translate.h"
#include "browser/Permissions.h"
#include "browser/Bookmarks.h"
#include "browser/Session.h"
#include "browser/Downloads.h"
#include "browser/Favicons.h"
#include "browser/SystemProxy.h"
#include "browser/Vpn.h"
#include "browser/History.h"
#include "browser/StartPage.h"
#include "app/CrashDump.h"
#include "app/CrashHandler.h"
#include "app/StallWatch.h"
#include "browser/Extensions.h"
#include "app/Environment.h"
#include "app/GraphicsWatch.h"
#include "app/Log.h"
#include "app/LaunchCheck.h"
#include "browser/DevProbe.h"
#include <algorithm>
#include <map>
#include <string>
#include <vector>
#include "browser/TabManager.h"
#include "browser/TrackingProtection.h"
#include "browser/WebContext.h"
#include "core/Constants.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/Shortcuts.h"
#include "ui/MainWindow.h"
#include "browser/EdgeTabs.h"
#include "browser/TabSleep.h"
#include "ui/Theme.h"
#include "ui/WindowFrame.h"
#include "ui/LinkPreview.h"
#include "ui/MiniWindow.h"
#include "ui/WindowPlace.h"
#include "app/Updater.h"
#include "browser/HistoryImport.h"
#include "app/Profiles.h"

// ----------------------------------------------------------------------------
//  Entry point
// ----------------------------------------------------------------------------
// Waits until the processes Lyra started have exited, `timeoutMs` at most.
static void WaitForChildProcesses(DWORD timeoutMs) {
    const DWORD self = GetCurrentProcessId();
    std::vector<HANDLE> children;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = { sizeof(pe) };
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
            if (pe.th32ParentProcessID != self) continue;
            if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pe.th32ProcessID)) children.push_back(h);
        }
        CloseHandle(snap);
    }
    const DWORD start = GetTickCount();
    for (HANDLE h : children) {
        const DWORD spent = GetTickCount() - start;
        if (spent < timeoutMs) WaitForSingleObject(h, timeoutMs - spent);
        CloseHandle(h);
    }
    Log("exit: %d helper process(es), waited %lu ms", (int)children.size(), GetTickCount() - start);
}

// What the command line asks to open. "Lyra.exe a.com https://b.org file.pdf" (several links handed
// over by another app, a script, a shortcut) opens a tab for each; anything else stays one input,
// as before, so "Lyra.exe some words" still searches for the whole phrase. Each part counts as a
// link when it has a scheme, starts with www., names a file that exists, or is one word with a dot.
static std::vector<std::wstring> StartInputs(const std::wstring& cmdLine) {
    std::wstring whole = TrimWs(cmdLine);
    if (whole.size() >= 2 && whole.front() == L'"' && whole.back() == L'"' && whole.find(L'"', 1) == whole.size() - 1)
        whole = whole.substr(1, whole.size() - 2);
    if (whole.empty()) return {};
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cmdLine.c_str(), &argc);
    std::vector<std::wstring> parts;
    for (int i = 0; argv && i < argc; ++i) {
        std::wstring part = TrimWs(argv[i]);
        if (!part.empty()) parts.push_back(part);
    }
    if (argv) LocalFree(argv);
    auto isLink = [](const std::wstring& s) {
        if (s.find(L"://") != std::wstring::npos || s.rfind(L"www.", 0) == 0) return true;
        if (s.rfind(L"about:", 0) == 0 || s.rfind(L"file:", 0) == 0 || s.rfind(L"data:", 0) == 0) return true;
        if (GetFileAttributesW(s.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        const size_t dot = s.find(L'.');
        return s.find(L' ') == std::wstring::npos && dot != std::wstring::npos && dot > 0 && dot + 1 < s.size();
    };
    if (parts.size() < 2 || !std::all_of(parts.begin(), parts.end(), isLink)) return { whole };
    return parts;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {
    // Must happen before any window is created.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // The installer: build the GStreamer plugin cache and exit (app/Environment.cpp).
    if (lpCmdLine && TrimWs(lpCmdLine) == L"--gst-registry") return BuildGStreamerRegistry();

    // The helper that saves a crashed process' dump (app/CrashDump.cpp).
    if (CrashDumpRun(lpCmdLine)) return 0;
    if (int check = LaunchCheckRun(lpCmdLine); check >= 0) return check;   // installer: may Lyra start here?

    // DLLs loaded by name come from Lyra's folder and System32 only (not the current directory or
    // PATH), never from a network share or with a low integrity label, and a corrupted heap ends
    // the process instead of being used. The engine's processes get the same (ProcessLauncherWin).
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    PROCESS_MITIGATION_IMAGE_LOAD_POLICY imageLoad = {};
    wchar_t self[MAX_PATH] = {};
    DWORD selfLen = GetModuleFileNameW(nullptr, self, MAX_PATH);
    imageLoad.NoRemoteImages = selfLen && selfLen < MAX_PATH && !PathIsNetworkPathW(self);   // unless installed on a share
    imageLoad.NoLowMandatoryLabelImages = 1;
    SetProcessMitigationPolicy(ProcessImageLoadPolicy, &imageLoad, sizeof(imageLoad));
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);

    // The profile (app/Profiles.h): "--profile=<id>" picks one; without it the main profile starts.
    std::wstring cmdLine = lpCmdLine ? TrimWs(lpCmdLine) : std::wstring();
    const bool profileAsked = cmdLine.find(L"--profile=") != std::wstring::npos;
    std::wstring profileArg;
    const bool profileValid = ProfileTakeArg(cmdLine, profileArg);
    const std::wstring appArg = WebAppTakeArg(cmdLine);   // "--app=<id>": a site kept as an app (browser/WebApps.h)
    SafeModeTakeArgs(cmdLine);                         // --safe-mode, --after=<pid> (app/SafeMode.h)
    InitPaths();                                       // g_appDir, where the list of profiles is
    if (profileValid && ProfileExists(profileArg)) g_profileId = profileArg;
    else if (profileAsked) Log("profiles: no profile '%ls', the main one starts", profileArg.c_str());
    lpCmdLine = cmdLine.data();

    // One Lyra per profile: a second Lyra.exe (a link opened from another app, a shortcut, the
    // installer's "Launch") hands its URL to the running one, which opens it in a new tab and
    // comes to the front, and exits before touching the profile. Without --profile the URL goes to
    // the Lyra window used last, whichever profile it is.
    // LYRA_SEPARATE_INSTANCE=1 (tests): own window class, so a test copy neither hands its URL to
    // the user's Lyra nor receives links meant for it.
    // (Another value than 1 makes another class: two test copies beside each other.)
    static wchar_t testClass[40] = L"LyraWindowClassSeparate";
    wchar_t separate[8] = {};
    const bool isTest = GetEnvironmentVariableW(L"LYRA_SEPARATE_INSTANCE", nullptr, 0) != 0;
    if (isTest && GetEnvironmentVariableW(L"LYRA_SEPARATE_INSTANCE", separate, 8) < 8 && wcscmp(separate, L"1") != 0) wcscat_s(testClass, separate);
    const wchar_t* CLASS_NAME = isTest ? testClass : L"LyraWindowClass";
    g_lyraWindowClass = CLASS_NAME;
    if (HWND running = profileAsked ? ProfileFindWindow(g_profileId) : ProfileFindTopWindow()) {
        std::wstring arg;                              // one input per line (MainWindow's WM_COPYDATA)
        for (const std::wstring& input : StartInputs(cmdLine)) arg += (arg.empty() ? L"" : L"\n") + input;
        if (!appArg.empty()) arg = appArg;
        COPYDATASTRUCT cds = { appArg.empty() ? kOpenUrlCopyData : kOpenAppCopyData, (DWORD)((arg.size() + 1) * sizeof(wchar_t)), (void*)arg.c_str() };
        DWORD pid = 0;
        GetWindowThreadProcessId(running, &pid);
        AllowSetForegroundWindow(pid);                // so it may bring itself to the front
        DWORD_PTR handled = 0;
        if (SendMessageTimeoutW(running, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 5000, &handled) && handled)
            return 0;
    }
    // COM/OLE on the UI thread: needed by the file chooser, drag & drop and the
    // clipboard (MiniBrowser does the same).
    OleInitialize(nullptr);

    GdiplusStartupInput gsi;
    ULONG_PTR gdipToken = 0;
    GdiplusStartup(&gdipToken, &gsi, nullptr);

    ForwardLyraEnvironment();
    InitPaths();                                       // again: now with the profile's own folder
    LogOpen();
    if (!g_profileId.empty()) Log("profile %ls", g_profileId.c_str());
    SetUnhandledExceptionFilter(CrashFilter);
    CrashDumpInit();
    LoadSettings();
    SafeModeStart();                                   // a broken extension, crashes at every start (app/SafeMode.h)
    UiLoad();
    HistoryLoad();
    BookmarksLoad();
    DownloadsLoad();
    EnableDarkMenus();

    ConfigureGStreamerEnvironment();
    EnsureGStreamerRegistry();
    ConfigureNetworkEnvironment();
    ConfigureGraphicsEnvironment();

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = InWindow<MainWndProc>;
    wc.hInstance = hInstance;
    wc.lpszClassName = CLASS_NAME;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;                      // we paint everything ourselves
    wc.hIcon = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,       // Lyra.rc
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"Failed to register window class", L"Error", MB_ICONERROR);
        return -1;
    }

    UINT sysDpi = GetDpiForSystem();
    WindowAdd();
    HWND hwnd = CreateWindowExW(
        0, CLASS_NAME, kAppName,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        CW_USEDEFAULT, CW_USEDEFAULT,
        MulDiv(1180, (int)sysDpi, 96), MulDiv(780, (int)sysDpi, 96),
        nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) {
        MessageBoxW(nullptr, L"Failed to create window", L"Error", MB_ICONERROR);
        return -1;
    }
    // The icon at this screen's size (the class icons above are for 100 %); other windows
    // (picture-in-picture, print preview, notifications) take it from here with WM_GETICON.
    {
        auto icon = [&](int metric) {
            const int px = GetSystemMetricsForDpi(metric, sysDpi);
            return (LPARAM)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, px, px, 0);
        };
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, icon(SM_CXICON));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, icon(SM_CXSMICON));
    }
    // Apply the custom frame (WM_NCCALCSIZE drops the system title bar) before the window shows.
    FrameApply(hwnd);
    WindowPlaceRestore(hwnd);                          // where and as big as it was last time
    ProfileSetupWindow(hwnd);                          // whose window this is; its taskbar button

    // WebKit
    WKContextConfigurationRef contextConf = WKContextConfigurationCreate();
    // A page that moves to another site gets a new web process (process swap on cross-site
    // navigation); starting one takes a while on Windows. Keep one started in advance.
    WKContextConfigurationSetPrewarmsProcessesAutomatically(contextConf, true);
    g_context = WKContextCreateWithConfiguration(contextConf);
    WKRelease(contextConf);
    // Tuned for a browser with back/forward navigation (bigger page/memory caches)
    // instead of the conservative "document viewer" default.
    WKContextSetCacheModel(g_context, kWKCacheModelPrimaryWebBrowser);

    GraphicsWatchInit();                               // pages that stay black: another way of drawing (app/GraphicsWatch.cpp)

    g_dataStore = CreateWebsiteDataStore();
    TrackingProtectionInit();
    TrackingProtectionApply();
    SystemProxyInit();                                 // the Windows proxy (VPN clients' "system proxy" mode)

    VpnInit();                                         // the VPN for pages and for Lyra's own requests

    g_preferences = WKPreferencesCreate();
    ApplyWebPrefs();                                   // JS, images, storage, fonts... from settings
    WKPreferencesSetSuppressesIncrementalRendering(g_preferences, false);
    PermissionsInit();                                 // site permissions: notifications, location
    DangerousSitesInit();                              // the phishing list, kept up to date in the background
    LocationInit();                                    // another place for sites
    AdBlockInit();                                     // compiled filter lists; updates them in the background
    ExtensionsInit();                                  // installed extensions: their content scripts
    MediaControlsInit();                               // media keys, Windows' media flyout
    VideoSpeedInit();                                  // [ and ] change a video's speed
    PasswordsInit();
    PageCleanupInit();                                 // hidden page elements per site
    SiteLookInit();                                    // sites' own colours, font, size, CSS
    DarkPagesInit();                                   // dark theme for sites
    WebAuthnInit();                                   // passkeys and security keys (Windows WebAuthn)                                   // saved passwords: offer to save, fill in
    PipInit();                                         // picture-in-picture
    EdgeTabsInit();                                    // sites with protected video: the Edge engine
    TabSleepInit();                                    // sleeping tabs (typed-text check)
    WKTextCheckerSetContinuousSpellCheckingEnabled(g_prefs.spellCheck);   // spelling (Windows dictionaries)
    ReaderInit();                                      // reader view
    TranslateInit();                                   // page translation (the DeepL key)
    SidebarInit();                                     // the sidebar: panels, web panels, reading list, notes
    // (WKPreferencesSetAVFoundationEnabled was removed: AVFoundation is Apple-only and
    //  does nothing on the Windows port, which plays media through Media Foundation.)

    // Started for an app: only its window opens, the main one when it is needed.
    if (!appArg.empty()) MainWindowStartAway();
    const bool appOnly = !appArg.empty() && MiniWindowOpenApp(appArg);
    if (appArg.empty()) {
        WindowPlaceShow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    } else if (!appOnly) {
        MainWindowForward();                           // the app was removed
    }

    // First start: the welcome screen (language, theme, tab layout...) instead of the home page.
    std::wstring startUrl = g_prefs.onboarded ? g_homePage : StartPageUrl(true);
    const std::vector<std::wstring> startInputs = StartInputs(lpCmdLine ? lpCmdLine : L"");
    const bool fromCommandLine = !startInputs.empty();
    if (fromCommandLine) startUrl = startInputs.front();
    // The tabs of the last session (always after a crash; after a normal exit if Settings say so).
    const bool restored = !appArg.empty() || (g_prefs.onboarded && SessionRestore(fromCommandLine));
    if (!restored) {
        CreateTab(startUrl);
        for (size_t i = 1; i < startInputs.size(); ++i) CreateTab(startInputs[i]);
    }
    if (!appOnly) ScheduleSpareTab(3000);              // the next new tab, once the first page is up
    SyncInit();                          // bookmarks and tabs of the user's other devices (sync/Sync.cpp)
    UpdaterInit();                       // installed copies look for updates (app/Updater.cpp)
    LaunchWatchStart();                  // no page process after 20 s: say what Windows blocks (app/LaunchCheck.cpp)
    UpdaterRelaunchProfiles();           // after an update: the other profiles that were open
    ProfilesTestHook();                  // LYRA_TEST_PROFILES (tests)
    HistoryImportTestHook();             // LYRA_TEST_HISTORYIMPORT (tests)
    StallWatchStart();                   // notes in tabs.log where the window got stuck (app/StallWatch.cpp)
    DevProcessesStart();                 // LYRA_PROCS (developer)

    // LYRA_MSG_PROF=1 (developer): where the main thread's time goes, by window class and
    // message, every 2 s in tabs.log.
    static const bool msgProf = [] { wchar_t v[4] = {}; return GetEnvironmentVariableW(L"LYRA_MSG_PROF", v, 4) && v[0] == L'1'; }();
    struct MsgCost { double ms = 0, max = 0; int n = 0; };
    std::map<std::pair<std::wstring, UINT>, MsgCost> costs;
    LARGE_INTEGER qf, profStart = {};
    QueryPerformanceFrequency(&qf);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        WindowsIdle(msg);                                // (the message's window is the current one)
        TransitionInput(msg);
        if (LinkPreviewHandleKey(msg)) continue;
        if (MiniWindowHandleKey(msg)) continue;
        if (ShortcutsCapture(msg)) continue;             // Settings > Keyboard: new keys for a command
        if (HandleShortcut(msg)) continue;
        TranslateMessage(&msg);
        if (!msgProf) { DispatchMessageW(&msg); continue; }
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        DispatchMessageW(&msg);
        QueryPerformanceCounter(&b);
        wchar_t cls[64] = L"(thread)";
        if (msg.hwnd) GetClassNameW(msg.hwnd, cls, 64);
        MsgCost& c = costs[{ cls, msg.message == WM_TIMER ? 0x10000u + (UINT)(msg.wParam & 0xFFFF) : msg.message }];
        const double ms = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)qf.QuadPart;
        c.ms += ms; c.max = std::max(c.max, ms); ++c.n;
        if (!profStart.QuadPart) profStart = b;
        if (b.QuadPart - profStart.QuadPart > 2 * qf.QuadPart) {
            std::vector<std::pair<double, std::string>> top;
            for (auto& [k, v] : costs) {
                char line[200];
                snprintf(line, sizeof line, "%ls msg %s%04X: %d x, %.1f ms total, max %.1f", k.first.c_str(),
                         k.second >= 0x10000 ? "timer " : "", k.second & 0xFFFF, v.n, v.ms, v.max);
                top.push_back({ v.ms, line });
            }
            std::sort(top.rbegin(), top.rend());
            for (size_t i = 0; i < top.size() && i < 8; ++i) Log("msgprof %s", top[i].second.c_str());
            costs.clear();
            profStart = b;
        }
    }

    StallWatchStop();
    SettingsFlush();
    EdgeTabsShutdown(g_prefs.clearExitCookies, g_prefs.clearExitCache);
    ExtensionsShutdown();                // background pages before the WebKit context goes
    Log("message loop ended; releasing WebKit preferences/context");
    MediaControlsShutdown();
    WebAuthnShutdown();
    PasswordsShutdown();
    AdBlockShutdown();
    SafeModeStartedFine();
    DangerousSitesShutdown();
    PermissionsShutdown();
    if (g_preferences) { WKRelease(g_preferences); g_preferences = nullptr; }
    VpnShutdown();
    SystemProxyShutdown();
    if (g_dataStore)   { WKRelease(g_dataStore);   g_dataStore = nullptr; }
    if (g_context)     { WKRelease(g_context);     g_context = nullptr; }
    Log("WebKit context released");
    g_ctxs.clear();                      // only now can no WebKit callback refer to a TabCtx any more
    ReleaseResources();
    HistorySave();
    BookmarksFlush();
    DownloadsSave();
    FaviconsShutdown();
    GdiplusShutdown(gdipToken);
    OleUninitialize();
    // Everything is saved. End here instead of running the C++ static destructors: WebKit's
    // own threads can still be finishing, and a crash in the destructors at exit (one was seen
    // in a dump) would only lose the user a "Lyra stopped working" box.
    // WebKit's helper processes (network, web, GPU) end when their connection to this one closes; the
    // network process then writes the cookies and the site storage first (NetworkProcess::didClose).
    // So there is no use in waiting for them, only for the last messages to leave.
    WaitForChildProcesses(300);
    UpdaterOnExit();                     // a downloaded update installs now, quietly
    Log("exit");
    TerminateProcess(GetCurrentProcess(), (UINT)msg.wParam);
    return (int)msg.wParam;
}
