// Lyra - tabs shown by the engine of Microsoft Edge (see EdgeTabs.h).
#include "browser/EdgeTabs.h"
#include "app/Log.h"
#include "browser/AdBlock.h"
#include "browser/DangerousSites.h"
#include "browser/EdgeProxy.h"
#include "browser/History.h"
#include "browser/Location.h"
#include "browser/PageClients.h"
#include "browser/SiteWarnings.h"
#include "browser/SiteZoom.h"
#include "browser/SplitView.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/Vpn.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/FullScreen.h"
#include "ui/MainWindow.h"
#include "ui/PermissionPrompt.h"
#include "ui/Screenshot.h"
#include "ui/Theme.h"

#include <WebKit/WKScriptMessageRef.h>
#include <WebKit/WKUserContentControllerRef.h>

#include <commctrl.h>
#include <filesystem>
#include <fstream>
#include <set>

#include <wrl.h>
#include "WebView2.h"
#include "WebView2EnvironmentOptions.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

struct EdgeView {
    unsigned long long tabId = 0;
    HWND host = nullptr;                 // the tab's window, the engine's lies in it
    EdgeState state;
    bool canBack = false, canForward = false;            // in the engine's own list
    std::wstring opened;                 // the address of Lyra's page under it
    WKBackForwardListItemRef from = nullptr;             // gone back or forward to: that item of WebKit's list
    std::wstring wanted;                 // the address to open once the engine is there
    bool ownPage = true;                 // WebKit has not shown Lyra's page under it yet
    bool hasPage = false;                // the engine has shown a page of a site
    bool closed = false;
    double zoom = 1;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
};

namespace {

using View = std::shared_ptr<EdgeView>;

// Sites that are nothing without it, asked about before they open. The others: when they ask for DRM.
const wchar_t* const kSites[] = {
    L"netflix.com", L"primevideo.com", L"disneyplus.com", L"hulu.com", L"max.com", L"hbomax.com",
    L"paramountplus.com", L"peacocktv.com", L"crunchyroll.com", L"dazn.com", L"open.spotify.com",
    L"listen.tidal.com", L"hd.kinopoisk.ru",
};

// They ask for DRM on every page and play without it.
const wchar_t* const kPlainSites[] = { L"youtube.com", L"youtube-nocookie.com" };

const wchar_t kRuntimePage[] = L"https://developer.microsoft.com/microsoft-edge/webview2/";

ComPtr<ICoreWebView2Environment> s_env;
bool s_envAsked = false;
std::vector<std::function<void(HRESULT)>> s_envWaiting;
HANDLE s_process = nullptr;              // the engine's main process, to wait for at the end
bool s_throughVpn = false;               // the way to the network, chosen when it starts
bool s_processVpn = false;               // ... and the one the last process was started with
bool ThroughVpn() { return VpnNow() != VpnState::Off; }

std::map<std::wstring, bool> s_sites;    // the answers (saved): true: this engine
std::map<std::wstring, bool> s_session;  // ... for this session only
bool s_loaded = false;

struct Ask : EdgeAsk { unsigned long long tabId = 0; std::wstring host; };
std::vector<Ask> s_asks;
std::set<unsigned long long> s_wantedDrm;                 // tabs whose page asked for it
unsigned long long s_nextSeq = 0;

// ---- later, on the main loop: nothing of the engine's may be closed inside one of its own events ----

HWND s_later = nullptr;

LRESULT CALLBACK LaterProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_APP) {
        std::unique_ptr<std::function<void()>> f((std::function<void()>*)l);
        if (!g_closing) (*f)();
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

void Later(std::function<void()> f) {
    if (!s_later) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = LaterProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"LyraEdgeLater";
        RegisterClassW(&wc);
        s_later = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    }
    auto* p = new std::function<void()>(std::move(f));
    if (!s_later || !PostMessageW(s_later, WM_APP, 0, (LPARAM)p)) delete p;
}

// ---- which sites --------------------------------------------------------------------------------

std::wstring File() { return g_settingsDir + L"\\edge-sites.tsv"; }
std::wstring DataFolder() { return g_settingsDir + L"\\Edge"; }
std::wstring ClearMark() { return g_settingsDir + L"\\Edge.clear"; }

void Load() {
    if (s_loaded) return;
    s_loaded = true;
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || !tab) continue;
        s_sites[ToWide(line.substr(0, tab))] = line.compare(tab + 1, std::string::npos, "1") == 0;
    }
}

void Save() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (const auto& [site, edge] : s_sites) f << ToUtf8(site) << '\t' << (edge ? '1' : '0') << '\n';
        if (!f.flush()) return;
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

bool Within(const std::wstring& host, const std::wstring& site) {
    return host == site || (host.size() > site.size() && host[host.size() - site.size() - 1] == L'.' &&
                            host.compare(host.size() - site.size(), site.size(), site) == 0);
}

const wchar_t* KnownSite(const std::wstring& host) {
    for (const wchar_t* s : kSites) if (Within(host, s)) return s;
    return nullptr;
}

// What an answer is kept under: a known site as a whole, else the host without "www.".
std::wstring SiteKey(const std::wstring& host) {
    if (const wchar_t* s = KnownSite(host)) return s;
    return host.compare(0, 4, L"www.") == 0 ? host.substr(4) : host;
}

int AnswerFor(const std::wstring& host) {               // 1 this engine, 0 Lyra's, -1 not asked yet
    Load();
    for (const auto* map : { &s_session, &s_sites })
        for (const auto& [site, edge] : *map) if (Within(host, site)) return edge ? 1 : 0;
    return -1;
}

void SetAnswer(const std::wstring& host, bool edge, bool keep) {
    Load();
    const std::wstring key = SiteKey(host);
    // (an answer kept for a part or the whole of the site would speak against this one)
    for (auto* map : { &s_session, &s_sites })
        for (auto it = map->begin(); it != map->end();)
            if (Within(it->first, key) || Within(host, it->first)) it = map->erase(it); else ++it;
    (keep ? s_sites : s_session)[key] = edge;
    Save();
    Log("edge: %ls opens in %s%s", key.c_str(), edge ? "the Edge engine" : "Lyra's engine", keep ? "" : " (this session)");
}

bool IsWeb(const std::wstring& url) {
    return _wcsnicmp(url.c_str(), L"https:", 6) == 0 || _wcsnicmp(url.c_str(), L"http:", 5) == 0;
}

bool RuntimeThere() {
    static bool there = false;
    if (there) return true;
    LPWSTR version = nullptr;
    there = SUCCEEDED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) && version;
    if (there) Log("edge: WebView2 %ls", version);
    CoTaskMemFree(version);
    return there;
}

void LoadInTab(Tab& t, const std::wstring& url) {
    if (!t.page) return;
    WKURLRef u = WKURLCreateWithUTF8CString(ToUtf8(url).c_str());
    WKPageLoadURL(t.page, u);
    WKRelease(u);
}

// ---- the engine's window in the tab's -------------------------------------------------------------

View ViewOf(const Tab& t) { return t.edge; }

// The view and its tab while both are there, with the tab's window entered.
bool Find(const std::weak_ptr<EdgeView>& weak, View& v, unsigned long long& id) {
    v = weak.lock();
    if (!v || v->closed || g_closing) return false;
    id = v->tabId;
    return true;
}

// WebKit draws in a window of its own inside the tab's: the engine's goes over it.
void Raise(EdgeView& v) {
    HWND first = GetWindow(v.host, GW_CHILD);
    for (HWND h = first; h; h = GetWindow(h, GW_HWNDNEXT)) {
        wchar_t cls[64] = {};
        GetClassNameW(h, cls, 64);
        if (wcsncmp(cls, L"Chrome_", 7) != 0) continue;
        if (h != first) SetWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
}

void Fit(EdgeView& v) {
    if (!v.controller) return;
    Raise(v);
    RECT now = {}, r;
    GetClientRect(v.host, &r);
    v.controller->get_Bounds(&now);
    if (!EqualRect(&now, &r)) v.controller->put_Bounds(r);
}

void Show(EdgeView& v, bool visible) {
    if (v.controller) v.controller->put_IsVisible(visible);
}

LRESULT CALLBACK HostProc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    EdgeView* v = (EdgeView*)data;                      // (removed before the view goes)
    switch (msg) {
    case WM_WINDOWPOSCHANGED: {
        const LRESULT r = DefSubclassProc(h, msg, w, l);
        const UINT flags = ((WINDOWPOS*)l)->flags;
        if (!(flags & SWP_NOSIZE)) Fit(*v);
        if (flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)) Show(*v, (flags & SWP_SHOWWINDOW) != 0);
        return r;
    }
    case WM_SETFOCUS:
        if (!v->controller) break;
        v->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        HBRUSH b = CreateSolidBrush(g_dark ? RGB(24, 24, 27) : RGB(255, 255, 255));
        FillRect((HDC)w, &r, b);
        DeleteObject(b);
        return 1;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, HostProc, id);
        break;
    }
    return DefSubclassProc(h, msg, w, l);
}

constexpr UINT_PTR kSubclass = 0x45444745;

void Update(Tab& t) {                                   // its address, title or list has changed
    SyncTab(t);
    InvalidateChrome();
}

void Loading(Tab& t, bool on) {
    t.loading = on;
    if (on) { t.progress = 0.08f; t.fade = 1.f; }
    else t.progress = std::max(t.progress, 0.9f);
    Update(t);
}

// Lyra's own colour until there is a page, then the white that pages without a background count on.
COREWEBVIEW2_COLOR BackColor(const EdgeView& v) { return g_dark && !v.hasPage ? COREWEBVIEW2_COLOR{ 255, 24, 24, 27 } : COREWEBVIEW2_COLOR{ 255, 255, 255, 255 }; }

void Look(EdgeView& v) {
    ComPtr<ICoreWebView2Controller2> c2;
    if (v.controller && SUCCEEDED(v.controller.As(&c2))) c2->put_DefaultBackgroundColor(BackColor(v));
    ComPtr<ICoreWebView2_13> v13;
    ComPtr<ICoreWebView2Profile> profile;
    if (v.view && SUCCEEDED(v.view.As(&v13)) && SUCCEEDED(v13->get_Profile(&profile)))
        profile->put_PreferredColorScheme(g_dark ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK : COREWEBVIEW2_PREFERRED_COLOR_SCHEME_LIGHT);
}

// The engine stopped, or did not start.
void Failed(unsigned long long id, const std::wstring& details) {
    TabHere t = FindTab(id);
    if (!t || !t->edge) return;
    const std::wstring url = t->edge->state.url;
    Log("edge: tab#%llu failed: %ls", id, details.c_str());
    EdgeTabClose(*t);
    StopLoadingIndicator(*t);
    t->skipPolicyUrl = url;
    LoadInfoPage(*t, Tr(L"The Edge engine has stopped", L"Движок Edge остановился"),
                 Tr(L"The page was shown by Microsoft Edge WebView2, a part of Windows. It closed or did not start.",
                    L"Страницу показывал Microsoft Edge WebView2, компонент Windows. Он закрылся или не запустился."), details, url);
}

std::wstring Hex(HRESULT hr) {
    wchar_t b[24];
    swprintf_s(b, L"0x%08lX", (unsigned long)hr);
    return b;
}

std::wstring Taken(LPWSTR s) {
    std::wstring r = s ? s : L"";
    CoTaskMemFree(s);
    return r;
}

void Listen(const View& v) {
    const std::weak_ptr<EdgeView> weak = v;
    ICoreWebView2* w = v->view.Get();
    EventRegistrationToken token;

    w->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>([weak](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        TabHere t = FindTab(id);
        if (!t) return S_OK;
        LPWSTR raw = nullptr;
        a->get_Uri(&raw);
        const std::wstring url = Taken(raw);
        if (g_prefs.dangerousSites && IsWeb(url) && DangerousSiteIs(UrlHost(url))) {      // Lyra's warning about it
            a->put_Cancel(TRUE);
            Later([id, url] { if (TabHere t = FindTab(id)) LoadInTab(*t, url); });
            return S_OK;
        }
        Loading(*t, true);
        return S_OK;
    }).Get(), &token);

    // The password of Lyra's own proxy in front of the VPN. (Any other one the user is asked for.)
    ComPtr<ICoreWebView2_10> w10;
    if (s_throughVpn && SUCCEEDED(v->view.As(&w10)))
        w10->add_BasicAuthenticationRequested(Callback<ICoreWebView2BasicAuthenticationRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2BasicAuthenticationRequestedEventArgs* a) -> HRESULT {
            LPWSTR raw = nullptr;
            a->get_Uri(&raw);
            std::wstring uri = Taken(raw);
            if (!uri.empty() && uri.back() == L'/') uri.pop_back();
            const std::wstring own = L"127.0.0.1:" + std::to_wstring(EdgeProxyPort());
            if (uri != L"http://" + own && uri != own) return S_OK;
            ComPtr<ICoreWebView2BasicAuthenticationResponse> answer;
            if (FAILED(a->get_Response(&answer))) return S_OK;
            answer->put_UserName(L"lyra");
            answer->put_Password(ToWide(EdgeProxyPassword()).c_str());
            return S_OK;
        }).Get(), &token);

    w->add_SourceChanged(Callback<ICoreWebView2SourceChangedEventHandler>([weak](ICoreWebView2* w, ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        LPWSTR raw = nullptr;
        w->get_Source(&raw);
        const std::wstring url = Taken(raw);
        if (url.empty() || url == L"about:blank") return S_OK;
        v->state.url = url;
        if (TabHere t = FindTab(id)) { Update(*t); SiteZoomApply(*t); }
        return S_OK;
    }).Get(), &token);

    w->add_HistoryChanged(Callback<ICoreWebView2HistoryChangedEventHandler>([weak](ICoreWebView2* w, IUnknown*) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        BOOL b = FALSE, f = FALSE;
        w->get_CanGoBack(&b);
        w->get_CanGoForward(&f);
        v->canBack = b;
        v->canForward = f;
        if (TabHere t = FindTab(id)) Update(*t);
        return S_OK;
    }).Get(), &token);

    w->add_DocumentTitleChanged(Callback<ICoreWebView2DocumentTitleChangedEventHandler>([weak](ICoreWebView2* w, IUnknown*) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        LPWSTR raw = nullptr;
        w->get_DocumentTitle(&raw);
        v->state.title = Taken(raw);
        if (TabHere t = FindTab(id)) Update(*t);
        return S_OK;
    }).Get(), &token);

    w->add_ContentLoading(Callback<ICoreWebView2ContentLoadingEventHandler>([weak](ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs*) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id) || std::exchange(v->hasPage, true)) return S_OK;
        Look(*v);
        return S_OK;
    }).Get(), &token);

    w->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>([weak](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* a) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        BOOL ok = FALSE;
        COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
        a->get_IsSuccess(&ok);
        a->get_WebErrorStatus(&status);
        // (the password of Lyra's proxy comes next, and the page after it)
        if (s_throughVpn && status == COREWEBVIEW2_WEB_ERROR_STATUS_VALID_PROXY_AUTHENTICATION_REQUIRED) return S_OK;
        if (TabHere t = FindTab(id)) {
            Log("edge: tab#%llu %ls loaded, ok=%d status=%d", id, HostOf(v->state.url).c_str(), (int)ok, (int)status);
            Loading(*t, false);
        }
        return S_OK;
    }).Get(), &token);

    // A window of a size of its own (a sign-in, a payment) stays with the engine: the page that opened it
    // waits for its answer. Everything else becomes a tab of Lyra's.
    w->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>([weak](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        ComPtr<ICoreWebView2WindowFeatures> features;
        BOOL size = FALSE, place = FALSE;
        if (SUCCEEDED(a->get_WindowFeatures(&features)) && features) { features->get_HasSize(&size); features->get_HasPosition(&place); }
        LPWSTR raw = nullptr;
        a->get_Uri(&raw);
        const std::wstring url = Taken(raw);
        if (size || place || !IsWeb(url)) return S_OK;
        BOOL user = FALSE;
        a->get_IsUserInitiated(&user);
        a->put_Handled(TRUE);
        if (user) Later([id, url] { if (TabHere t = FindTab(id)) OpenInNewTab(url, false, false); });
        return S_OK;
    }).Get(), &token);

    w->add_WindowCloseRequested(Callback<ICoreWebView2WindowCloseRequestedEventHandler>([weak](ICoreWebView2*, IUnknown*) -> HRESULT {
        View v; unsigned long long id;
        if (Find(weak, v, id)) if (TabHere t = FindTab(id)) PostMessageW(g_hWnd, WM_APP_CLOSE_TAB, (WPARAM)id, 0);
        return S_OK;
    }).Get(), &token);

    w->add_ContainsFullScreenElementChanged(Callback<ICoreWebView2ContainsFullScreenElementChangedEventHandler>([weak](ICoreWebView2* w, IUnknown*) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        BOOL on = FALSE;
        w->get_ContainsFullScreenElement(&on);
        Later([id, on] { if (TabHere t = FindTab(id); t && t->edge) if (on || g_fullScreenView == t->hwnd) OnFullScreenMessage(on != FALSE, t->hwnd); });
        return S_OK;
    }).Get(), &token);

    w->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a) -> HRESULT {
        COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
        a->get_PermissionKind(&kind);
        // Sites are told another place: the real one stays unknown here too.
        if (kind == COREWEBVIEW2_PERMISSION_KIND_GEOLOCATION && LocationShown()) a->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
        return S_OK;
    }).Get(), &token);

    w->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>([weak](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* a) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_UNKNOWN_PROCESS_EXITED;
        a->get_ProcessFailedKind(&kind);
        Log("edge: tab#%llu a process ended, kind %d", id, (int)kind);
        if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED || kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED)
            Later([id, kind] { Failed(id, L"WebView2, " + std::to_wstring((int)kind)); });
        return S_OK;
    }).Get(), &token);

    ComPtr<ICoreWebView2_8> v8;
    if (SUCCEEDED(v->view.As(&v8)))
        v8->add_IsDocumentPlayingAudioChanged(Callback<ICoreWebView2IsDocumentPlayingAudioChangedEventHandler>([weak](ICoreWebView2* w, IUnknown*) -> HRESULT {
            View v; unsigned long long id;
            if (!Find(weak, v, id)) return S_OK;
            ComPtr<ICoreWebView2_8> v8;
            BOOL on = FALSE;
            if (SUCCEEDED(ComPtr<ICoreWebView2>(w).As(&v8))) v8->get_IsDocumentPlayingAudio(&on);
            if (TabHere t = FindTab(id)) { t->audible = on != FALSE; InvalidateChrome(); }
            return S_OK;
        }).Get(), &token);

    ICoreWebView2Controller* c = v->controller.Get();
    // Lyra's keys: the engine gets them first. They are carried out a moment later, with the keys held now.
    c->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>([weak](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* a) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        COREWEBVIEW2_KEY_EVENT_KIND kind;
        UINT key = 0;
        a->get_KeyEventKind(&kind);
        a->get_VirtualKey(&key);
        if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) return S_OK;
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, alt = GetKeyState(VK_MENU) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (alt && GetKeyState(VK_RMENU) < 0 && ctrl) return S_OK;                         // (AltGr types a character)
        TabHere t = FindTab(id);
        if (!t || t->window || !LyraKeyIs(ctrl, alt, shift, key)) return S_OK;
        a->put_Handled(TRUE);
        Later([id, ctrl, alt, shift, key] { if (TabHere t = FindTab(id)) RunLyraKey(ctrl, alt, shift, key); });
        return S_OK;
    }).Get(), &token);

    c->add_GotFocus(Callback<ICoreWebView2FocusChangedEventHandler>([weak](ICoreWebView2Controller*, IUnknown*) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        if (TabHere t = FindTab(id); t && !t->window && t != ActiveTab() && SplitVisible(*t)) PostMessageW(g_hWnd, WM_APP_SPLIT_FOCUS, (WPARAM)id, 0);
        return S_OK;
    }).Get(), &token);

    c->add_ZoomFactorChanged(Callback<ICoreWebView2ZoomFactorChangedEventHandler>([weak](ICoreWebView2Controller* c, IUnknown*) -> HRESULT {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return S_OK;
        double z = 1;
        c->get_ZoomFactor(&z);
        if (std::fabs(z - v->zoom) < 0.005) return S_OK;                                   // (Lyra's own doing)
        v->zoom = z;
        Later([id, z] { if (TabHere t = FindTab(id)) SiteZoomTo(*t, z); });                // Ctrl and the wheel
        return S_OK;
    }).Get(), &token);
}

void Setup(const View& v, ICoreWebView2Controller* controller) {
    v->controller = controller;
    controller->get_CoreWebView2(&v->view);
    if (!v->view) { const auto id = v->tabId; Later([id] { Failed(id, L"WebView2"); }); return; }
    ComPtr<ICoreWebView2Settings> s;
    if (SUCCEEDED(v->view->get_Settings(&s))) {
        s->put_AreHostObjectsAllowed(FALSE);
        s->put_IsWebMessageEnabled(FALSE);
        ComPtr<ICoreWebView2Settings4> s4;
        if (SUCCEEDED(s.As(&s4))) { s4->put_IsPasswordAutosaveEnabled(FALSE); s4->put_IsGeneralAutofillEnabled(FALSE); }
        // SmartScreen would tell Microsoft the addresses; Lyra has a list of its own (NavigationStarting).
        ComPtr<ICoreWebView2Settings8> s8;
        if (SUCCEEDED(s.As(&s8))) s8->put_IsReputationCheckingRequired(FALSE);
    }
    ComPtr<ICoreWebView2_13> v13;
    ComPtr<ICoreWebView2Profile> profile;
    if (!g_downloadDir.empty() && SUCCEEDED(v->view.As(&v13)) && SUCCEEDED(v13->get_Profile(&profile)))
        profile->put_DefaultDownloadFolderPath(g_downloadDir.c_str());
    UINT32 pid = 0;
    if (SUCCEEDED(v->view->get_BrowserProcessId(&pid)) && (!s_process || GetProcessId(s_process) != pid)) {
        if (s_process) CloseHandle(s_process);
        s_process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    }
    Look(*v);
    Listen(v);
    Fit(*v);
    TabHere t = FindTab(v->tabId);
    if (t) {
        EdgeTabMute(*t, t->muted);
        SiteZoomApply(*t);
        Show(*v, IsWindowVisible(v->host) != FALSE);
    }
    v->view->Navigate(v->wanted.c_str());
    if (t && t == ActiveTab() && GetFocus() == t->hwnd) controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void RemoveFolder() {
    std::error_code e;
    std::filesystem::remove_all(DataFolder(), e);
    if (!std::filesystem::exists(DataFolder(), e)) DeleteFileW(ClearMark().c_str());
}

void MakeEnvironment();

// The process with the other way to the network must have ended: two cannot share the folder.
void CALLBACK ProcessEnded(void*, BOOLEAN) { Later([] { MakeEnvironment(); }); }

void WithEnvironment(std::function<void(HRESULT)> f) {
    if (s_env) { f(S_OK); return; }
    s_envWaiting.push_back(std::move(f));
    if (s_envAsked) return;
    s_envAsked = true;
    s_throughVpn = ThroughVpn();
    HANDLE wait = nullptr;
    if (!s_process || WaitForSingleObject(s_process, 0) == WAIT_OBJECT_0 || s_processVpn == s_throughVpn || !RegisterWaitForSingleObject(&wait, s_process, ProcessEnded, nullptr, 10000, WT_EXECUTEONLYONCE))
        MakeEnvironment();
}

void MakeEnvironment() {
    if (GetFileAttributesW(ClearMark().c_str()) != INVALID_FILE_ATTRIBUTES) RemoveFolder();
    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    options->put_Language(UiLocaleName());
    options->put_IsCustomCrashReportingEnabled(TRUE);    // crash dumps stay on this computer
    const bool vpn = s_processVpn = s_throughVpn;
    if (vpn) {
        // Names are looked up at the other end, and calls do not go around the proxy.
        const int port = EdgeProxyPort();
        options->put_AdditionalBrowserArguments((L"--proxy-server=http://127.0.0.1:" + std::to_wstring(port ? port : 9) +
            L" --host-resolver-rules=\"MAP * ~NOTFOUND , EXCLUDE 127.0.0.1\" --force-webrtc-ip-handling-policy=disable_non_proxied_udp"
            L" --webrtc-ip-handling-policy=disable_non_proxied_udp").c_str());
    }
    const auto done = [vpn](HRESULT hr, ICoreWebView2Environment* e) {
        s_envAsked = false;
        if (vpn != s_throughVpn) {                       // the VPN was turned on or off meanwhile
            auto waiting = std::exchange(s_envWaiting, {});
            for (auto& f : waiting) WithEnvironment(std::move(f));
            return;
        }
        if (SUCCEEDED(hr)) s_env = e;
        if (!e && SUCCEEDED(hr)) hr = E_FAIL;
        for (auto& f : std::exchange(s_envWaiting, {})) f(hr);
    };
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, DataFolder().c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([done](HRESULT hr, ICoreWebView2Environment* e) -> HRESULT {
            if (!g_closing) done(hr, e);
            return S_OK;
        }).Get());
    if (FAILED(hr)) done(hr, nullptr);
}

void Start(const std::weak_ptr<EdgeView>& weak) {
    WithEnvironment([weak](HRESULT hr) {
        View v; unsigned long long id;
        if (!Find(weak, v, id)) return;
        if (SUCCEEDED(hr))
            hr = s_env->CreateCoreWebView2Controller(v->host, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [weak](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
                    View v; unsigned long long id;
                    if (!Find(weak, v, id)) { if (c) c->Close(); return S_OK; }            // the tab went elsewhere meanwhile
                    if (c) Setup(v, c);
                    else Later([id, hr] { Failed(id, L"WebView2 " + Hex(hr)); });
                    return S_OK;
                }).Get());
        if (FAILED(hr)) { s_env.Reset(); Later([id, hr] { Failed(id, L"WebView2 " + Hex(hr)); }); }
    });
}

// The item of WebKit's list where `t` really is: Lyra's page for the engine is a new one at the end even
// when the user has gone back to the site.
int Place0(const Tab& t, WKBackForwardListRef list) {
    if (!t.edge->from) return 0;
    const int back = (int)WKBackForwardListGetBackListCount(list), forward = (int)WKBackForwardListGetForwardListCount(list);
    for (int i = -back; i <= forward; ++i) if (WKBackForwardListGetItemAtIndex(list, i) == t.edge->from) return i;
    return 0;
}

std::wstring TakeUrl(WKURLRef u) {
    std::wstring url;
    if (!u) return url;
    if (WKStringRef s = WKURLCopyString(u)) { url = WKStr(s); WKRelease(s); }
    WKRelease(u);
    return url;
}

std::wstring ItemUrl(WKBackForwardListItemRef item) { return item ? TakeUrl(WKBackForwardListItemCopyURL(item)) : std::wstring(); }

// The page before or after the site in WebKit's list (the site itself may be in it more than once: the
// question about it, and the page under the engine).
WKBackForwardListItemRef Beyond(const Tab& t, bool back) {
    WKBackForwardListRef list = t.page ? WKPageGetBackForwardList(t.page) : nullptr;
    if (!list) return nullptr;
    const int first = -(int)WKBackForwardListGetBackListCount(list), last = (int)WKBackForwardListGetForwardListCount(list);
    const std::wstring site = SiteKey(UrlHost(t.edge->opened));
    for (int i = Place0(t, list) + (back ? -1 : 1); i >= first && i <= last; i += back ? -1 : 1) {
        WKBackForwardListItemRef item = WKBackForwardListGetItemAtIndex(list, i);
        if (item && SiteKey(UrlHost(ItemUrl(item))) != site) return item;
    }
    return nullptr;
}

void Open(Tab& t, const std::wstring& url, bool history) {
    if (t.edge) {                                        // it is there already
        t.edge->wanted = url;
        t.edge->state.url = url;
        if (t.edge->view) t.edge->view->Navigate(url.c_str());
        Update(t);
        return;
    }
    if (!t.page || !t.hwnd) return;
    Log("edge: tab#%llu opens %ls", t.id, HostOf(url).c_str());
    auto v = std::make_shared<EdgeView>();
    v->tabId = t.id;
    v->host = t.hwnd;
    v->wanted = url;
    v->state.url = url;
    v->opened = url;
    if (WKBackForwardListRef list = history ? WKPageGetBackForwardList(t.page) : nullptr) {     // the nearest of that address
        const int back = (int)WKBackForwardListGetBackListCount(list), forward = (int)WKBackForwardListGetForwardListCount(list);
        for (int d = 1; d <= std::max(back, forward) && !v->from; ++d)
            for (int i : { -d, d })
                if (!v->from && i >= -back && i <= forward)
                    if (WKBackForwardListItemRef item = WKBackForwardListGetItemAtIndex(list, i); item && ItemUrl(item) == url) v->from = (WKBackForwardListItemRef)WKRetain(item);
    }
    t.edge = v;
    SetWindowLongPtrW(v->host, GWL_STYLE, GetWindowLongPtrW(v->host, GWL_STYLE) | WS_CLIPCHILDREN);
    SetWindowSubclass(v->host, HostProc, kSubclass, (DWORD_PTR)v.get());
    // The page under it, with the site's address for the back/forward list.
    const std::string html = "<!doctype html><meta charset='utf-8'><meta name='color-scheme' content='light dark'><style>body{background:" +
        std::string(g_dark ? "#18181b" : "#fff") + "}</style>";
    t.skipPolicyUrl = url;
    WKStringRef body = WKStringCreateWithUTF8CString(html.c_str());
    WKURLRef address = WKURLCreateWithUTF8CString(ToUtf8(url).c_str());
    WKPageLoadAlternateHTMLString(t.page, body, nullptr, address);
    WKRelease(address);
    WKRelease(body);
    Loading(t, true);
    Later([weak = std::weak_ptr<EdgeView>(v)] { Start(weak); });
}

// ---- Lyra's pages in between ----------------------------------------------------------------------

void AskAboutSite(Tab& t, const std::wstring& url) {
    const std::wstring host = UrlHost(url);
    SiteNotice n;
    n.accent = L"#6b50c8";
    n.mark = L"\x25B6";                                  // a play sign
    n.heading = Fill(Tr(L"Open {site} in the Edge engine?", L"Открыть {site} в движке Edge?"), L"{site}", SiteKey(host));
    n.text = Tr(L"The video on this site is protected (DRM), and Lyra's engine cannot play it. The engine of Microsoft Edge, built into Windows, can.",
                L"Видео на этом сайте защищено (DRM), и движок Lyra его не проигрывает. Встроенный в Windows движок Microsoft Edge может.");
    n.note = Tr(L"You will have to sign in to the site separately. Lyra's ad blocker and tracking protection do not work on this page.",
                L"На сайт придётся войти отдельно. Блокировщик рекламы и защита от слежки Lyra на этой странице не работают.");
    n.primary = Tr(L"Open", L"Открыть");
    n.other = Tr(L"Stay in Lyra", L"Остаться в Lyra");
    n.check = Tr(L"Remember for this site", L"Запомнить для этого сайта");
    SiteNoticeShow(t, url, n, [url, host](Tab& t, bool primary, bool checked) {
        SetAnswer(host, primary, checked);
        LoadInTab(t, url);
    });
}

void SayNoRuntime(Tab& t, const std::wstring& url) {
    SiteNotice n;
    n.accent = L"#6b50c8";
    n.mark = L"!";
    n.heading = Tr(L"Microsoft WebView2 is missing", L"Нужен компонент Microsoft WebView2");
    n.text = Tr(L"The protected video of this site needs the engine of Microsoft Edge. It is usually a part of Windows, but this computer does not have it.",
                L"Для защищённого видео этого сайта нужен движок Microsoft Edge. Обычно он есть в Windows, но на этом компьютере его нет.");
    n.note = Tr(L"Microsoft offers it for free. Install it and open the site again.", L"Microsoft раздаёт его бесплатно. Установите его и откройте сайт снова.");
    n.primary = Tr(L"Open the download page", L"Открыть страницу загрузки");
    n.other = Tr(L"Stay in Lyra", L"Остаться в Lyra");
    SiteNoticeShow(t, url, n, [url](Tab& t, bool primary, bool) {
        if (primary) { LoadInTab(t, kRuntimePage); return; }
        SetAnswer(UrlHost(url), false, false);
        LoadInTab(t, url);
    });
}

// ---- pages that ask for DRM -----------------------------------------------------------------------

// Lyra's engine has no Encrypted Media Extensions. A page finds the function all the same and is told, as
// by any browser without the modules, that there are none; and Lyra is told that it asked, if it wants to
// play something and nothing plays a few seconds later. (Many pages only look what a browser can do.)
const char kScript[] = R"JS((function () {
  if (navigator.requestMediaKeySystemAccess || !window.isSecureContext) return;
  var h = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.lyraDrm;
  if (!h) return;
  var asked = false;
  function stuck() {
    var list = document.querySelectorAll('video, audio'), wants = !!(navigator.userActivation && navigator.userActivation.hasBeenActive);
    if (!list.length) return false;
    for (var i = 0; i < list.length; i++) {
      var m = list[i];
      if (!m.paused && m.currentTime > 0 && m.readyState > 2) return false;
      if (m.autoplay || !m.paused || m.error) wants = true;
    }
    return wants;
  }
  function look(left) {
    setTimeout(function () { if (stuck()) h.postMessage('stuck'); else if (left > 1) look(left - 1); }, 2500);
  }
  function requestMediaKeySystemAccess(keySystem, supportedConfigurations) {
    if (arguments.length < 2) return Promise.reject(new TypeError('Not enough arguments'));
    if (!asked && /widevine|playready|com\.apple\.fps/i.test(String(keySystem))) { asked = true; look(4); }
    return Promise.reject(new DOMException('None of the requested configurations were supported.', 'NotSupportedError'));
  }
  Object.defineProperty(Navigator.prototype, 'requestMediaKeySystemAccess',
    { value: requestMediaKeySystemAccess, writable: true, enumerable: true, configurable: true });
  // Vimeo's player does not ask at all: for a protected video it waits forever without a word.
  if (location.hostname == 'player.vimeo.com') addEventListener('load', function () {
    var c = window.playerConfig;
    if (!asked && c && c.request && c.request.drm) { asked = true; h.postMessage('stuck'); }
  });
})();)JS";

void OnMessage(WKScriptMessageRef message, WKCompletionListenerRef reply, const void*) {
    WKPageRef page = nullptr;
    if (WKFrameInfoRef frame = WKScriptMessageGetFrameInfo(message)) page = WKFrameInfoGetPage(frame);
    if (TabHere t = FindTabOfPage(page); t && !t->window && !t->privateTab && !t->edge && IsWeb(t->pageUrl)) {
        const std::wstring host = UrlHost(t->pageUrl);
        const bool plain = std::any_of(std::begin(kPlainSites), std::end(kPlainSites), [&](const wchar_t* s) { return Within(host, s); });
        if (!plain) {
            s_wantedDrm.insert(t->id);
            const bool open = std::any_of(s_asks.begin(), s_asks.end(), [&](const Ask& a) { return a.tabId == t->id; });
            if (AnswerFor(host) < 0 && !open) {
                Log("edge: tab#%llu %ls asked for DRM", t->id, host.c_str());
                Ask a;
                a.seq = ++s_nextSeq;
                a.site = SiteKey(host);
                a.tabId = t->id;
                a.host = host;
                s_asks.push_back(a);
                Later([] { PermissionPromptUpdate(); });
            }
        }
    }
    WKStringRef r = WKStringCreateWithUTF8CString("");
    WKCompletionListenerComplete(reply, r);
    WKRelease(r);
}

void EachEdgeTab(const std::function<void(Tab&)>& f) {
    std::vector<Tab*> all = AllTabs();
    for (Tab* t : FloatingTabs()) all.push_back(t);
    for (Tab* tab : all) if (tab->edge) { TabHere t = tab; f(*t); }
}

void Script(EdgeView& v, const wchar_t* js) { if (v.view) v.view->ExecuteScript(js, nullptr); }

View OpenView() {
    Tab* t = ActiveTab();
    return t ? ViewOf(*t) : nullptr;
}

} // namespace

const EdgeState* EdgeTabState(const Tab& t) { return t.edge ? &t.edge->state : nullptr; }

void EdgeTabsInit() {
    WKUserContentControllerRef controller = AdBlockUserContentController();
    if (!controller) return;
    WKStringRef name = WKStringCreateWithUTF8CString("lyraDrm");
    WKUserContentControllerAddScriptMessageHandler(controller, name, OnMessage, nullptr);
    WKRelease(name);
    AdBlockAddUserScript(kScript, false);
}

void EdgeTabsShutdown(bool cookies, bool cache) {
    s_env.Reset();
    std::error_code e;
    if (cookies && std::filesystem::exists(DataFolder(), e)) {
        std::ofstream(ClearMark()) << "1";               // (what is still held goes at the next start)
        if (s_process) WaitForSingleObject(s_process, 3000);
        RemoveFolder();
        Log("edge: data cleared%s", std::filesystem::exists(DataFolder(), e) ? ", the rest at the next start" : "");
    }
    else if (cache && std::filesystem::exists(DataFolder(), e)) {
        if (s_process) WaitForSingleObject(s_process, 3000);
        for (const wchar_t* part : { L"Cache", L"Code Cache", L"GPUCache" }) std::filesystem::remove_all(DataFolder() + L"\\EBWebView\\Default\\" + part, e);
    }
    if (s_process) { CloseHandle(s_process); s_process = nullptr; }
}

bool EdgeTabDecide(Tab& t, const std::wstring& url, const std::wstring& method, bool history) {
    if (t.privateTab || t.window || !t.home || !IsWeb(url) || (!method.empty() && _wcsicmp(method.c_str(), L"GET") != 0)) return false;
    const std::wstring host = UrlHost(url);
    if (host.empty()) return false;
    const int answer = AnswerFor(host);
    if (answer == 0 || (answer < 0 && !KnownSite(host))) return false;
    if (answer < 0) { AskAboutSite(t, url); return true; }
    if (!RuntimeThere()) { SayNoRuntime(t, url); return true; }
    Open(t, url, history);
    return true;
}

void EdgeTabCommitted(Tab& t) {
    s_wantedDrm.erase(t.id);
    // (a page of Lyra's own in place of an address: pageUrl is not that address yet)
    const std::wstring url = t.page ? TakeUrl(WKPageCopyActiveURL(t.page)) : std::wstring(), host = UrlHost(url);
    s_asks.erase(std::remove_if(s_asks.begin(), s_asks.end(), [&](const Ask& a) { return a.tabId == t.id && a.host != host; }), s_asks.end());
    if (!t.edge) return;
    if (std::exchange(t.edge->ownPage, false) && url == t.edge->opened) return;   // Lyra's page under it
    EdgeTabClose(t);
}

void EdgeTabClose(Tab& t) {
    if (!t.edge) return;
    const View v = std::move(t.edge);
    t.edge.reset();
    v->closed = true;
    if (v->host && IsWindow(v->host)) {
        if (v->host == g_fullScreenView) RestoreFromFullScreen();
        RemoveWindowSubclass(v->host, HostProc, kSubclass);
        SetWindowLongPtrW(v->host, GWL_STYLE, GetWindowLongPtrW(v->host, GWL_STYLE) & ~WS_CLIPCHILDREN);
    }
    if (v->controller) v->controller->Close();
    v->view.Reset();
    v->controller.Reset();
    if (v->from) { WKRelease(v->from); v->from = nullptr; }
    t.audible = false;
    Log("edge: tab#%llu left", t.id);
}

bool EdgeTabCanGo(const Tab& t, bool back) { return t.edge && ((back ? t.edge->canBack : t.edge->canForward) || Beyond(t, back)); }

bool EdgeTabGoBack(Tab& t) {
    if (!t.edge) return false;
    if (t.edge->view && t.edge->canBack) t.edge->view->GoBack();
    else if (WKBackForwardListItemRef item = Beyond(t, true)) WKPageGoToBackForwardListItem(t.page, item);
    return true;
}

bool EdgeTabGoForward(Tab& t) {
    if (!t.edge) return false;
    if (t.edge->view && t.edge->canForward) t.edge->view->GoForward();
    else if (WKBackForwardListItemRef item = Beyond(t, false)) WKPageGoToBackForwardListItem(t.page, item);
    return true;
}

bool EdgeTabReload(Tab& t, bool stop) {
    if (!t.edge) return false;
    if (t.edge->view) { if (stop) { t.edge->view->Stop(); Loading(t, false); } else t.edge->view->Reload(); }
    return true;
}

void EdgeTabMute(Tab& t, bool muted) {
    ComPtr<ICoreWebView2_8> v8;
    if (t.edge && t.edge->view && SUCCEEDED(t.edge->view.As(&v8))) v8->put_IsMuted(muted);
}

void EdgeTabVolume(Tab& t) {
    if (!t.edge) return;
    const std::wstring v = std::to_wstring(std::min(t.volume, 100));
    Script(*t.edge, (L"document.querySelectorAll('video, audio').forEach(function (m) { m.volume = " + v + L" / 100; })").c_str());
}

void EdgeTabZoom(Tab& t, double zoom) {
    if (!t.edge) return;
    t.edge->zoom = zoom;
    if (t.edge->controller) t.edge->controller->put_ZoomFactor(zoom);
}

void EdgeTabExitFullScreen(Tab& t) {
    if (t.edge) Script(*t.edge, L"document.fullscreenElement && document.exitFullscreen()");
}

double EdgeTabProgress(const Tab& t) { return t.edge ? 0.7 : t.page ? WKPageGetEstimatedProgress(t.page) : 0; }

bool EdgeTabFind() {
    const View v = OpenView();
    if (!v) return false;
    ComPtr<ICoreWebView2_28> v28;
    ComPtr<ICoreWebView2Find> find;
    ComPtr<ICoreWebView2Environment15> env;
    ComPtr<ICoreWebView2FindOptions> options;
    if (v->view && s_env && SUCCEEDED(v->view.As(&v28)) && SUCCEEDED(v28->get_Find(&find)) && SUCCEEDED(s_env.As(&env)) && SUCCEEDED(env->CreateFindOptions(&options))) {
        v->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        const HRESULT hr = find->Start(options.Get(), nullptr);
        if (FAILED(hr)) Log("edge: find did not start, 0x%08lx", (unsigned long)hr);
    }
    return true;
}

bool EdgeTabPrint() {
    const View v = OpenView();
    if (!v) return false;
    ComPtr<ICoreWebView2_16> v16;
    if (v->view && SUCCEEDED(v->view.As(&v16))) v16->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER);
    return true;
}

bool EdgeTabInspect() {
    const View v = OpenView();
    if (!v) return false;
    if (v->view) v->view->OpenDevToolsWindow();
    return true;
}

bool EdgeTabUnable() {
    if (!OpenView()) return false;
    ShowToast(Tr(L"This does not work here: the Edge engine shows the page", L"Здесь это не работает: страницу показывает движок Edge"));
    return true;
}

void EdgeTabsMoved() {
    EachEdgeTab([](Tab& t) { if (t.edge->controller) t.edge->controller->NotifyParentWindowPositionChanged(); });
}

void EdgeTabsMinimized(bool minimized) {
    for (auto& t : g_tabs) if (t->edge) Show(*t->edge, !minimized && IsWindowVisible(t->hwnd));
}

void EdgeTabsAppearance() { EachEdgeTab([](Tab& t) { Look(*t.edge); }); }

void EdgeTabsVpnChanged() {
    if (ThroughVpn() == s_throughVpn) return;            // (the same way with another server)
    s_throughVpn = ThroughVpn();
    std::vector<std::pair<unsigned long long, std::wstring>> open;
    EachEdgeTab([&](Tab& t) { open.emplace_back(t.id, t.edge->state.url); EdgeTabClose(t); });
    s_env.Reset();                                       // its process ends, the next one goes the other way
    for (const auto& [id, url] : open)
        Later([id = id, url = url] { if (TabHere t = FindTab(id); t && !t->edge && !t->lazyPending) LoadInTab(*t, url); });
}

void EdgeTabsClearData(bool cookies, bool cache, double since) {
    std::error_code e;
    if (g_closing || (!cookies && !cache) || !std::filesystem::exists(DataFolder(), e) || !RuntimeThere()) return;
    WithEnvironment([=](HRESULT hr) {
        if (FAILED(hr)) return;
        s_env->CreateCoreWebView2Controller(HWND_MESSAGE, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [=](HRESULT, ICoreWebView2Controller* c) -> HRESULT {
                ComPtr<ICoreWebView2> view;
                ComPtr<ICoreWebView2_13> v13;
                ComPtr<ICoreWebView2Profile> profile;
                ComPtr<ICoreWebView2Profile2> p2;
                if (!c || FAILED(c->get_CoreWebView2(&view)) || FAILED(view.As(&v13)) || FAILED(v13->get_Profile(&profile)) || FAILED(profile.As(&p2))) return S_OK;
                int kinds = 0;
                if (cookies) kinds |= COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_SITE;
                if (cache) kinds |= COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE;
                const double now = (double)NowUnixMs() / 1000;
                p2->ClearBrowsingDataInTimeRange((COREWEBVIEW2_BROWSING_DATA_KINDS)kinds, since, now + 60,
                    Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>([keep = ComPtr<ICoreWebView2Controller>(c)](HRESULT hr) -> HRESULT {
                        Log("edge: data cleared, %08lx", (unsigned long)hr);
                        keep->Close();
                        return S_OK;
                    }).Get());
                return S_OK;
            }).Get());
    });
}

bool EdgeTabOffers(const Tab& t) {
    if (t.edge) return true;
    if (t.privateTab || t.window || !IsWeb(t.pageUrl)) return false;
    const std::wstring host = UrlHost(t.pageUrl);
    return KnownSite(host) || AnswerFor(host) >= 0 || s_wantedDrm.count(t.id);
}

void EdgeTabSwitch(Tab& t, bool edge) {
    const std::wstring url = t.edge ? t.edge->state.url : t.pageUrl;
    SetAnswer(UrlHost(url), edge, true);
    LoadInTab(t, url);
}

void EdgeTabDeleteSiteData(Tab& t) {
    if (!t.edge || !t.edge->view) return;
    const std::wstring url = t.edge->state.url, host = UrlHost(url);
    Log("edge: deleting the data of %ls", host.c_str());
    std::wstring origin = url.substr(0, url.find_first_of(L"/?#", url.find(L"://") + 3));
    for (const wchar_t c : { L'"', L'\\' }) if (origin.find(c) != std::wstring::npos) return;
    const std::weak_ptr<EdgeView> weak = t.edge;
    t.edge->view->CallDevToolsProtocolMethod(L"Storage.clearDataForOrigin", (L"{\"origin\":\"" + origin + L"\",\"storageTypes\":\"all\"}").c_str(),
        Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>([weak, url](HRESULT, LPCWSTR) -> HRESULT {
            View v; unsigned long long id;
            ComPtr<ICoreWebView2_2> v2;
            ComPtr<ICoreWebView2CookieManager> cookies;
            if (!Find(weak, v, id) || FAILED(v->view.As(&v2)) || FAILED(v2->get_CookieManager(&cookies))) return S_OK;
            // (the cookies of the whole site, also those of its other hosts)
            cookies->GetCookies(nullptr, Callback<ICoreWebView2GetCookiesCompletedHandler>([weak, cookies, key = SiteKey(UrlHost(url))](HRESULT, ICoreWebView2CookieList* list) -> HRESULT {
                UINT n = 0, gone = 0;
                if (list) list->get_Count(&n);
                for (UINT i = 0; i < n; ++i) {
                    ComPtr<ICoreWebView2Cookie> c;
                    LPWSTR raw = nullptr;
                    if (FAILED(list->GetValueAtIndex(i, &c)) || FAILED(c->get_Domain(&raw))) continue;
                    std::wstring domain = Taken(raw);
                    if (!domain.empty() && domain[0] == L'.') domain.erase(0, 1);
                    if (Within(domain, key)) { cookies->DeleteCookie(c.Get()); ++gone; }
                }
                Log("edge: %u cookies deleted", gone);
                View v; unsigned long long id;
                if (Find(weak, v, id)) v->view->Reload();
                return S_OK;
            }).Get());
            return S_OK;
        }).Get());
}

const EdgeAsk* EdgeAskForTab(unsigned long long tabId) {
    for (const Ask& a : s_asks) if (a.tabId == tabId) return &a;
    return nullptr;
}

void EdgeAskAnswer(unsigned long long seq, int answer) {
    auto it = std::find_if(s_asks.begin(), s_asks.end(), [seq](const Ask& a) { return a.seq == seq; });
    if (it == s_asks.end()) return;
    const Ask a = *it;
    s_asks.erase(it);
    if (answer < 0) { s_session[SiteKey(a.host)] = false; return; }
    SetAnswer(a.host, answer == 1, true);
    if (answer == 1) if (TabHere t = FindTab(a.tabId)) LoadInTab(*t, t->pageUrl);
}
