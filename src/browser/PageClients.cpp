// Lyra — колбэки WebKit для страницы: навигация, сбои, alert/confirm/prompt, выбор файла.
#include "browser/ContextMenu.h"
#include "browser/PageClients.h"
#include "sync/Sync.h"
#include "ui/LinkStatus.h"
#include "browser/SiteLook.h"
#include "browser/SiteZoom.h"
#include "browser/SiteMute.h"
#include <WebKit/WKHitTestResultRef.h>
#include "browser/CustomThemes.h"
#include "browser/ExtensionStore.h"
#include "browser/Extensions.h"
#include "browser/DevProbe.h"
#include "browser/Translate.h"
#include "browser/Reader.h"
#include "browser/AdBlock.h"
#include "browser/MediaControls.h"
#include "browser/Permissions.h"
#include "browser/DarkPages.h"
#include <WebKit/WKPagePrivate.h>
#include <WebKit/WKNumber.h>
#include "ui/Screenshot.h"
#include "ui/FindBar.h"
#include "browser/History.h"
#include "core/CleanUrl.h"
#include "core/Settings.h"
#include <WebKit/WKWebsitePolicies.h>
#include "core/Url.h"
#include "core/Localization.h"
#include "app/Log.h"
#include "browser/Downloads.h"
#include "browser/Tab.h"
#include "browser/TabGroups.h"
#include "browser/TabManager.h"
#include "browser/TrackingProtection.h"
#include "core/Constants.h"
#include "core/StringUtils.h"
#include "ui/TabTransition.h"
#include "ui/Chrome.h"
#include "ui/Dialogs.h"
#include "ui/FullWindows.h"
#include "ui/Glass.h"
#include "ui/MainWindow.h"
#include "ui/LinkPreview.h"
#include "browser/PageCleanup.h"
#include "browser/Revocation.h"
#include "app/GraphicsWatch.h"
#include "app/SandboxCheck.h"
#include "browser/SiteWarnings.h"
#include "browser/StartPage.h"
#include "browser/WebApps.h"
#include "browser/WebAuthn.h"

static void OnDidStart(WKPageRef, WKNavigationRef, WKTypeRef, const void* ci);
static void OnDidCommit(WKPageRef, WKNavigationRef, WKTypeRef, const void* ci);
static void OnDidFinish(WKPageRef, WKNavigationRef, WKTypeRef, const void* ci);
static void OnDidFail(WKPageRef, WKNavigationRef, WKErrorRef, WKTypeRef, const void* ci);
static void OnDidFailProvisional(WKPageRef, WKNavigationRef, WKErrorRef error, WKTypeRef, const void* ci);
static void OnWebProcessDidTerminate(WKPageRef, WKProcessTerminationReason reason, const void* ci);
static void OnDecidePolicyForResponse(WKPageRef, WKNavigationResponseRef nr, WKFramePolicyListenerRef listener, WKTypeRef, const void*);
static void OnDecidePolicyForAction(WKPageRef, WKNavigationActionRef action, WKFramePolicyListenerRef listener, WKTypeRef, const void* ci);
static void OnStateChanged(const void* ci);
static WKPageRef OnCreateNewPage(WKPageRef, WKPageConfigurationRef conf, WKNavigationActionRef, WKWindowFeaturesRef, const void* ci);
static void OnPageClose(WKPageRef, const void* ci);
static std::wstring OriginTitle(WKSecurityOriginRef origin, const Tab& t);
static void OnJsAlert(WKPageRef, WKStringRef text, WKFrameRef, WKSecurityOriginRef origin, WKPageRunJavaScriptAlertResultListenerRef listener, const void* ci);
static void OnJsConfirm(WKPageRef, WKStringRef text, WKFrameRef, WKSecurityOriginRef origin, WKPageRunJavaScriptConfirmResultListenerRef listener, const void* ci);
static void OnJsPrompt(WKPageRef, WKStringRef text, WKStringRef defaultValue, WKFrameRef, WKSecurityOriginRef origin, WKPageRunJavaScriptPromptResultListenerRef listener, const void* ci);
static void OnRunOpenPanel(WKPageRef, WKFrameRef, WKOpenPanelParametersRef params, WKOpenPanelResultListenerRef listener, const void* ci);

// Shows a small built-in page (load error, crashed tab) in place of `failedUrl`.
// The address bar keeps showing `failedUrl` and "Try again" reloads it.
void LoadInfoPage(Tab& t, const std::wstring& heading, const std::wstring& text,
                         const std::wstring& details, const std::wstring& failedUrl) {
    if (!t.page) return;
    std::wstring html =
        L"<!doctype html><html lang='" + ToWide(UiLangCode()) + L"'><head><meta charset='utf-8'>"
        L"<meta name='color-scheme' content='light dark'><title>" + HtmlEscape(heading) + L"</title>"
        L"<style>"
        L"body{font:15px/1.5 'Segoe UI',system-ui,sans-serif;margin:0;display:flex;min-height:100vh;"
        L"align-items:center;justify-content:center;background:Canvas;color:CanvasText}"
        L"main{max-width:560px;padding:32px}"
        L"h1{font-size:22px;font-weight:600;margin:0 0 8px}"
        L"p{margin:0 0 12px;opacity:.85}"
        L"code{font:12px Consolas,monospace;opacity:.6;word-break:break-all}"
        L"button{margin-top:12px;font:inherit;padding:6px 18px;border-radius:6px;border:1px solid #8886;"
        L"background:#0a64d8;color:#fff;cursor:pointer}"
        L"</style></head><body><main>"
        L"<h1>" + HtmlEscape(heading) + L"</h1>"
        L"<p>" + HtmlEscape(text) + L"</p>";
    if (!details.empty()) html += L"<p><code>" + HtmlEscape(details) + L"</code></p>";
    if (!failedUrl.empty())
        html += L"<button onclick='location.replace(" + HtmlEscape(JsString(failedUrl)) + L")'>" + std::wstring(Tr(L"Try again", L"Повторить")) + L"</button>";
    html += L"</main></body></html>";

    WKStringRef body = WKStringCreateWithUTF8CString(ToUtf8(html).c_str());
    WKURLRef unreachable = failedUrl.empty() ? nullptr : WKURLCreateWithUTF8CString(ToUtf8(failedUrl).c_str());
    t.errorPageComing = true;
    WKPageLoadAlternateHTMLString(t.page, body, nullptr, unreachable);
    if (unreachable) WKRelease(unreachable);
    WKRelease(body);
}

#include "browser/EdgeTabs.h"
#include "browser/Touchpad.h"
#include "ui/SwipeNav.h"
#include "ui/Windows.h"

// --- navigation client --------------------------------------------------------
static void OnDidStart(WKPageRef, WKNavigationRef, WKTypeRef, const void* ci) {
    TabHere t = ResolveTab(ci, "didStart");
    if (!t) return;
    t->navStart = GetTickCount();
    Log("tab#%llu didStart", t->id);
    SwipeNavLeavingPage(*t);             // the page being left: its picture, for swiping back
    t->loading = true;
    t->progress = 0.08f;
    t->fade = 1.f;
    if (!t->askedUrl.empty()) {          // the page went elsewhere before the user's address loaded?
        std::wstring to;
        if (WKURLRef u = WKPageCopyProvisionalURL(t->page)) {
            if (WKStringRef s = WKURLCopyString(u)) { to = WKStr(s); WKRelease(s); }
            WKRelease(u);
        }
        if (to != t->askedUrl) t->askedUrl.clear();
    }
    SyncTab(*t);
    ExtensionsOnTabUpdated(t);
    InvalidateChrome();
}

static void OnDidCommit(WKPageRef, WKNavigationRef, WKTypeRef, const void* ci) {
    TabHere t = ResolveTab(ci, "didCommit");
    if (!t) return;
    t->readerable = false;               // the new page is checked when it finishes
    t->blockedAds = 0;
    t->errorPage = std::exchange(t->errorPageComing, false);
    TranslatePageCommitted(*t);
    ExtensionsOnTabCommitted(t);
    if (WKURLRef u = WKPageCopyCommittedURL(t->page)) {   // (SyncTab leaves pageUrl alone if another load waits)
        if (WKStringRef s = WKURLCopyString(u)) { t->pageUrl = WKStr(s); WKRelease(s); }
        WKRelease(u);
    }
    EdgeTabCommitted(*t);                // another page than the Edge engine's: that engine goes
    SyncTab(*t);
    SiteZoomApply(*t);                   // the new page's site keeps its own zoom
    SiteMuteApply(*t);                   // a muted site stays silent
    PageCleanupCommitted(*t);            // picking ends; private tabs' hidden elements
    SiteWarningsCommitted(*t, t->pageUrl);   // HTTPS-only: the upgraded site works
    RevocationPageCommitted(*t);         // a certificate its issuer has withdrawn?
    SandboxCheckPage(*t);                // the processes that show it
    SiteLookCommitted(*t);               // the site's text size, private tabs' looks
    DarkPagesCommitted(*t);              // private tabs' dark theme choices
    SwipeNavCommitted(t->id);            // swiped here: the picture waits for the page to draw
    DevProbePageCommitted(*t);
    ExtensionsOnTabUpdated(t);
    Log("tab#%llu didCommit +%lums %ls", t->id, t->navStart ? GetTickCount() - t->navStart : 0UL, HostOf(t->url).c_str());
    InvalidateChrome();
}

static void OnDidFinish(WKPageRef, WKNavigationRef, WKTypeRef, const void* ci) {
    TabHere t = ResolveTab(ci, "didFinish");
    if (!t) return;
    Log("tab#%llu didFinish +%lums", t->id, t->navStart ? GetTickCount() - t->navStart : 0UL);
    if (EdgeTabState(*t)) { TransitionLoaded(t->id); return; }   // (Lyra's empty page under the Edge engine)
    FindBarPageLoaded(t->id);
    t->loading = false;
    t->progress = std::max(t->progress, 0.9f);
    SyncTab(*t);
    ExtensionsOnTabUpdated(t);
    // The finished page's title names its history entry (the title seen when the address
    // changed may still have been the previous page's).
    if (WKStringRef ts = WKPageCopyTitle(t->page)) { HistorySetTitle(t->url, WKStr(ts)); WKRelease(ts); }
    GraphicsWatchPageLoaded(*t);         // does it reach the screen?
    TransitionLoaded(t->id);             // a new tab with a Lyra page: its cover can go
    ReaderPageLoaded(*t);                // an article? (the book in the address field)
    TranslatePageLoaded(*t);             // another language? (or keep translating)
    GlassInsetsSync(t);                  // a start page: where it lies in the window (ui/Glass)
    DevProbePageLoaded(*t);              // LYRA_PROBE measurements (developer)
    InvalidateChrome();
}

void StopLoadingIndicator(Tab& t) {
    t.loading = false;
    t.progress = 0.f;
    t.fade = 0.f;
    SyncTab(t);
    InvalidateChrome();
}

// Failure after the page was committed: keep whatever was rendered.
static void OnDidFail(WKPageRef, WKNavigationRef, WKErrorRef, WKTypeRef, const void* ci) {
    TabHere t = ResolveTab(ci, "didFail");
    if (!t) return;
    Log("tab#%llu didFail", t->id);
    TransitionLoaded(t->id);
    StopLoadingIndicator(*t);
}

// Failure before anything was committed (DNS error, refused connection, TLS error...):
// show an error page instead of leaving the previous page / a blank view.
// WebKit explicitly allows loading alternate HTML from inside this callback.
static void OnDidFailProvisional(WKPageRef, WKNavigationRef, WKErrorRef error, WKTypeRef, const void* ci) {
    TabHere t = ResolveTab(ci, "didFailProvisional");
    if (!t) return;
    int code = error ? WKErrorGetErrorCode(error) : 0;
    std::wstring domain, text, url;
    if (error) {
        if (WKStringRef s = WKErrorCopyDomain(error)) { domain = WKStr(s); WKRelease(s); }
        if (WKStringRef s = WKErrorCopyLocalizedDescription(error)) { text = WKStr(s); WKRelease(s); }
        if (WKURLRef u = WKErrorCopyFailingURL(error)) {
            if (WKStringRef s = WKURLCopyString(u)) { url = WKStr(s); WKRelease(s); }
            WKRelease(u);
        }
    }
    Log("tab#%llu didFailProvisional code=%d domain=%ls", t->id, code, domain.c_str());
    StopLoadingIndicator(*t);

    // Not real failures: the load was cancelled (user started another navigation,
    // pressed Stop) or turned into a download.
    const bool webKitDomain = domain == L"WebKitNetworkError" || domain == L"WebKitErrorDomain";
    if (webKitDomain && (code == 302 /* Cancelled */ || code == 400 /* CancelledByUser */ ||
                         code == 102 /* FrameLoadInterruptedByPolicyChange */))
        return;
    if (domain == L"WebKitInternal" || url.empty() || url == L"about:blank") return;
    // An http address Lyra opened as https and that failed there: asks before plain HTTP.
    if (SiteWarningsFailed(*t, url, text.empty() ? domain + L" " + std::to_wstring(code)
                                                  : text + L" (" + domain + L" " + std::to_wstring(code) + L")"))
        return;

    // All that a proxy tells is that it could not connect: a mistyped name too.
    if (code == 97 && domain == L"CurlErrorDomain") text.clear();
    LoadInfoPage(*t, Tr(L"This page can\x2019t be opened", L"Не удаётся открыть страницу"),
                 text.empty() ? std::wstring(Tr(L"The server could not be reached.", L"Сервер недоступен.")) : text,
                 domain + L" " + std::to_wstring(code) + L" \x2014 " + url, url);
}

static void OnWebProcessDidTerminate(WKPageRef, WKProcessTerminationReason reason, const void* ci) {
    TabHere t = ResolveTab(ci, "webProcessDidTerminate");
    if (!t) return;
    Log("tab#%llu web process terminated, reason=%d", t->id, (int)reason);
    if (reason == kWKProcessTerminationReasonRequestedByClient) return;
    if (reason == kWKProcessTerminationReasonSubframeCrash) return;   // isolated frames: the page itself goes on
    if (!t->url.empty()) t->crashedUrl = t->url;
    // Do not restart the process from inside the termination notification.
    PostMessageW(g_hWnd, WM_APP_TAB_CRASHED, (WPARAM)t->id, (LPARAM)reason);
}

// lyra://... addresses are commands from Lyra's own pages (start page, welcome screen): they are
// never loaded, the main window carries them out (browser/StartPage.cpp). Only a tab showing one of
// those pages may give them: a web site could otherwise change settings or delete bookmarks.
// (Typed into the address field they are carried out by NavigateActive.)
static void OnDecidePolicyForAction(WKPageRef page, WKNavigationActionRef action, WKFramePolicyListenerRef listener,
                                    WKTypeRef, const void* ci) {
    const TabHere here(ci ? ((TabCtx*)ci)->tab : nullptr);
    std::wstring url, method;
    if (WKURLRequestRef req = WKNavigationActionCopyRequest(action)) {
        if (WKURLRef u = WKURLRequestCopyURL(req)) {
            if (WKStringRef s = WKURLCopyString(u)) { url = WKStr(s); WKRelease(s); }
            WKRelease(u);
        }
        if (WKStringRef m = WKURLRequestCopyHTTPMethod(req)) { method = WKStr(m); WKRelease(m); }
        WKRelease(req);
    }
    // The end of the sign-in for the synchronization: the code is for Lyra, no page opens.
    if (_wcsnicmp(url.c_str(), L"http://127.0.0.1:", 17) == 0 && SyncTakesNavigation(url)) {
        WKFramePolicyListenerIgnore(listener);
        return;
    }
    // The buttons of Lyra's warning pages (browser/SiteWarnings.cpp): they carry their own token.
    if (_wcsnicmp(url.c_str(), L"lyra://warning-", 15) == 0) {
        WKFramePolicyListenerIgnore(listener);
        TabCtx* c = (TabCtx*)ci;
        if (c && c->tab) SiteWarningsCommand(*c->tab, url, WKNavigationActionHasUnconsumedUserGesture(action));
        return;
    }
    if (_wcsnicmp(url.c_str(), L"lyra:", 5) == 0) {
        WKFramePolicyListenerIgnore(listener);
        TabCtx* c = (TabCtx*)ci;
        const Tab* t = c ? c->tab : nullptr;
        if (!t || !LyraCommandAllowed(t->pageUrl, url, WKNavigationActionHasUnconsumedUserGesture(action))) {
            Log("lyra url ignored: this page may not give it (tab#%llu)", c ? c->id : 0ULL);
            return;
        }
        if (g_hWnd && !g_closing)
            PostMessageW(g_hWnd, WM_APP_LYRA_URL, (WPARAM)c->id, (LPARAM)new std::wstring(url));
        return;
    }
    // Lyra's own pages: only with an address Lyra made, and never inside another page.
    if (IsInternalPageUrl(url)) {
        TabCtx* c = (TabCtx*)ci;
        bool subframe = false;
        if (WKFrameInfoRef fi = WKNavigationActionCopyTargetFrameInfo(action)) {
            subframe = !WKFrameInfoGetIsMainFrame(fi);
            WKRelease(fi);
        }
        if (subframe) { WKFramePolicyListenerIgnore(listener); return; }
        const std::wstring instead = c && c->tab ? InternalPageInstead(*c->tab, url) : std::wstring();
        if (!instead.empty()) {
            Log("tab#%llu a Lyra page with a foreign address: the real one opens", c->id);
            WKFramePolicyListenerIgnore(listener);
            LoadInstead(*c->tab, url, instead);
            return;
        }
    }
    // An extension's page inside a web page: only the files the extension lets sites have.
    if (_wcsnicmp(url.c_str(), L"lyra-extension:", 15) == 0) {
        TabCtx* c = (TabCtx*)ci;
        bool subframe = false;
        if (WKFrameInfoRef fi = WKNavigationActionCopyTargetFrameInfo(action)) {
            subframe = !WKFrameInfoGetIsMainFrame(fi);
            WKRelease(fi);
        }
        if (!ExtensionsMayOpenPage(url, subframe, c && c->tab ? c->tab->pageUrl : std::wstring())) {
            Log("extensions: a web page may not embed this file");
            WKFramePolicyListenerIgnore(listener);
            return;
        }
    }
    // "Download theme" on themes.vivaldi.net: Lyra installs the theme instead of saving the .zip.
    // (Only there: another site could change the look of the browser without asking.)
    if (TabCtx* c = (TabCtx*)ci; CustomThemeIsInstallUrl(url) && c && c->tab && _wcsnicmp(c->tab->pageUrl.c_str(), L"https://themes.vivaldi.net/", 27) == 0) {
        WKFramePolicyListenerIgnore(listener);
        CustomThemeDownload(url);
        return;
    }
    // A .crx / .xpi file opened in Lyra: offered for installing, not shown.
    if (_wcsnicmp(url.c_str(), L"file:", 5) == 0 && ExtensionIsPackage(url)) {
        WKFramePolicyListenerIgnore(listener);
        wchar_t path[MAX_PATH] = {};
        DWORD len = MAX_PATH;
        if (SUCCEEDED(PathCreateFromUrlW(url.c_str(), path, &len, 0))) ExtensionInstallFromPath(path);
        return;
    }
    // Deceptive sites and HTTPS-only mode, for the page of the tab.
    bool ownPage = false;
    if (TabCtx* c = (TabCtx*)ci; c && c->tab) {
        bool mainFrame = false;
        if (WKFrameInfoRef fi = WKNavigationActionCopyTargetFrameInfo(action)) {
            mainFrame = WKFrameInfoGetIsMainFrame(fi);
            WKRelease(fi);
        }
        // A link in an app window that leads to another site opens in Lyra (what the site itself does,
        // such as a sign-in through another site, stays in the window).
        if (mainFrame && !c->tab->appUrl.empty() && WebAppPossible(url) && WKNavigationActionGetNavigationType(action) == kWKFrameNavigationTypeLinkClicked &&
            WKNavigationActionHasUnconsumedUserGesture(action) && !SameSite(ToUtf8(HostOf(c->tab->appUrl)), ToUtf8(HostOf(url)))) {
            WKFramePolicyListenerIgnore(listener);
            PostMessageW(g_hWnd, WM_APP_OPEN_URL, 4, (LPARAM)new std::wstring(url));
            return;
        }
        ownPage = !c->tab->skipPolicyUrl.empty() && c->tab->skipPolicyUrl == url;
        if (mainFrame && SiteWarningsDecide(*c->tab, url, method)) {
            WKFramePolicyListenerIgnore(listener);
            return;
        }
    }
    // Tracking parameters (utm_*, fbclid, ...) in a page opened in the tab: that navigation is
    // dropped and the clean address loads instead. Not for back/forward and reload (the history
    // entry stays as it was), not for form posts.
    if (g_prefs.stripTracking && (method.empty() || _wcsicmp(method.c_str(), L"GET") == 0)) {
        const WKFrameNavigationType type = WKNavigationActionGetNavigationType(action);
        if (type == kWKFrameNavigationTypeLinkClicked || type == kWKFrameNavigationTypeOther) {
            bool mainFrame = false;
            if (WKFrameInfoRef fi = WKNavigationActionCopyTargetFrameInfo(action)) {
                mainFrame = WKFrameInfoGetIsMainFrame(fi);
                WKRelease(fi);
            }
            const std::wstring clean = mainFrame ? StripTrackingParams(url) : url;
            TabCtx* c = (TabCtx*)ci;
            if (clean != url && c && c->tab) {
                Log("tracking removed: %s -> %s", ToUtf8(url).c_str(), ToUtf8(clean).c_str());
                LoadInstead(*c->tab, url, clean);
                WKFramePolicyListenerIgnore(listener);
                return;
            }
        }
    }
    // Sites with protected video: the Edge engine shows them, or Lyra asks (browser/EdgeTabs.cpp).
    if (TabCtx* c = (TabCtx*)ci; c && c->tab && !ownPage) {
        bool mainFrame = false;
        if (WKFrameInfoRef fi = WKNavigationActionCopyTargetFrameInfo(action)) {
            mainFrame = WKFrameInfoGetIsMainFrame(fi);
            WKRelease(fi);
        }
        if (mainFrame && EdgeTabDecide(*c->tab, url, method, WKNavigationActionGetNavigationType(action) == kWKFrameNavigationTypeBackForward)) {
            WKFramePolicyListenerIgnore(listener);
            return;
        }
    }
    // Sites the user turned ad blocking off for: the page loads without the content blockers.
    // The others, unless the user turned that off, are loaded with the protection from tracking.
    const bool blockersOff = g_prefs.adBlock && !AdBlockAllowedOn(url);
    const bool own = _wcsnicmp(url.c_str(), L"file:", 5) == 0 || _wcsnicmp(url.c_str(), L"lyra-extension:", 15) == 0;
    const bool protect = !own && TrackingProtectionOn(url);
    if (blockersOff || protect) {
        bool mainFrame = false;
        if (WKFrameInfoRef fi = WKNavigationActionCopyTargetFrameInfo(action)) {
            mainFrame = WKFrameInfoGetIsMainFrame(fi);
            WKRelease(fi);
        }
        if (mainFrame) {
            WKWebsitePoliciesRef policies = WKWebsitePoliciesCreate();
            if (blockersOff) WKWebsitePoliciesSetContentBlockersEnabled(policies, false);
            if (protect) TrackingProtectionAddTo(policies, url);
            WKFramePolicyListenerUseWithPolicies(listener, policies);
            WKRelease(policies);
            return;
        }
    }
    WKFramePolicyListenerUse(listener);
}

// Only the main frame decides whether a response is shown or saved.
static void OnDecidePolicyForResponse(WKPageRef page, WKNavigationResponseRef nr, WKFramePolicyListenerRef listener,
                                      WKTypeRef, const void*) {
    bool mainFrame = true;
    if (WKFrameInfoRef fi = WKNavigationResponseCopyFrameInfo(nr)) {
        mainFrame = WKFrameInfoGetIsMainFrame(fi);
        if (!mainFrame) ExtensionsFrameSeen(page, fi);   // extensions may run scripts in it
        WKRelease(fi);
    }
    bool attachment = false;
    std::wstring mime, responseUrl;
    if (WKURLResponseRef resp = WKNavigationResponseCopyResponse(nr)) {
        if (WKURLRef u = WKURLResponseCopyURL(resp)) {
            if (WKStringRef s = WKURLCopyString(u)) { responseUrl = WKStr(s); WKRelease(s); }
            WKRelease(u);
        }
        attachment = WKURLResponseIsAttachment(resp);
        if (WKStringRef m = WKURLResponseCopyMIMEType(resp)) { mime = WKStr(m); WKRelease(m); }
        WKRelease(resp);
    }
    // An extension package from a site: installed (after asking) rather than saved.
    if (mainFrame && _wcsnicmp(responseUrl.c_str(), L"https:", 6) == 0 && ExtensionIsPackage(responseUrl, mime)) {
        WKFramePolicyListenerIgnore(listener);
        ExtensionInstallFromUrl(responseUrl);
        return;
    }
    if (mainFrame && (attachment || !WKNavigationResponseCanShowMIMEType(nr))) {
        Log("response -> download: mime='%ls' attachment=%d canShow=%d", mime.c_str(), (int)attachment,
            (int)WKNavigationResponseCanShowMIMEType(nr));
        WKFramePolicyListenerDownload(listener);
        return;
    }
    WKFramePolicyListenerUse(listener);
}

// --- state client: title / URL / history buttons change -> repaint immediately ---
// --- UI client ----------------------------------------------------------------
static void OnStateChanged(const void* ci) {
    TabHere t = ResolveTab(ci, "stateChanged");
    if (!t) return;
    if (SyncTab(*t)) InvalidateChrome();
    ExtensionsOnTabUpdated(t);
}

// window.open() / target=_blank: WebKit hands us a configuration that already links
// the new page to its opener; we must create the view from it and return the page +1.
static WKPageRef OnCreateNewPage(WKPageRef, WKPageConfigurationRef conf, WKNavigationActionRef,
                                 WKWindowFeaturesRef, const void* ci) {
    TabHere opener = ResolveTab(ci, "createNewPage");
    if (!opener) return LinkPreviewNewPage(ci, conf);   // target=_blank in a previewed page: a normal tab
    const bool priv = opener->privateTab;     // the configuration carries the opener's data store
    // (a mini window belongs to whichever window was in front)
    WindowScope scope(opener->window && PrivateWindow() != priv ? FullWindowFor(priv) : nullptr);
    Tab* t = CreateTabWithConfiguration(conf, true);
    if (!t) return nullptr;
    t->privateTab = priv;
    if (opener->window) {                     // from a mini window: the main one shows the new tab
        int index = -1;
        if (t->group && FindTabHere(t->id, &index)) TabGroupRemoveTab(index);   // (not the open tab's doing)
        MainWindowForward();
    }
    return (WKPageRef)WKRetain(t->page);
}

static void OnPageClose(WKPageRef, const void* ci) {   // window.close()
    TabHere t = ResolveTab(ci, "close");
    if (t) PostMessageW(g_hWnd, WM_APP_CLOSE_TAB, (WPARAM)t->id, 0);
}

// Whose dialog it is. Lyra's name only for its own pages: any site can open a page without an origin.
static std::wstring OriginTitle(WKSecurityOriginRef origin, const Tab& t) {
    if (IsInternalPageUrl(t.url)) return kAppName;
    std::wstring s;
    if (origin) if (WKStringRef o = WKSecurityOriginCopyToString(origin)) { s = WKStr(o); WKRelease(o); }
    if (s.compare(0, 8, L"https://") == 0) s = s.substr(8);
    if (s.size() > 60) s = L"\x2026" + s.substr(s.size() - 59);      // the end says whose site it is
    if (s.empty() || s == L"null" || s.compare(0, 7, L"file://") == 0) return Tr(L"This page says", L"Сообщение страницы");
    std::wstring says = Tr(L"{site} says", L"Сообщение с {site}");
    if (const size_t at = says.find(L"{site}"); at != std::wstring::npos) says.replace(at, 6, s);
    return says;
}

// The window a page's dialogs belong to.
static HWND OwnerOf(const Tab* t) { return t && t->window ? t->window : g_hWnd; }

static void OnJsAlert(WKPageRef, WKStringRef text, WKFrameRef, WKSecurityOriginRef origin,
                      WKPageRunJavaScriptAlertResultListenerRef listener, const void* ci) {
    if (TabHere t = ResolveTab(ci, "alert")) {
        ModalScope modal;
        MessageDialog(OwnerOf(t), WKStr(text).c_str(), OriginTitle(origin, *t).c_str(), MB_OK);
    }
    WKPageRunJavaScriptAlertResultListenerCall(listener);
}

static void OnJsConfirm(WKPageRef, WKStringRef text, WKFrameRef, WKSecurityOriginRef origin,
                        WKPageRunJavaScriptConfirmResultListenerRef listener, const void* ci) {
    bool ok = false;
    if (TabHere t = ResolveTab(ci, "confirm")) {
        ModalScope modal;
        ok = MessageDialog(OwnerOf(t), WKStr(text).c_str(), OriginTitle(origin, *t).c_str(), MB_OKCANCEL) == IDOK;
    }
    WKPageRunJavaScriptConfirmResultListenerCall(listener, ok);
}

static void OnJsPrompt(WKPageRef, WKStringRef text, WKStringRef defaultValue, WKFrameRef, WKSecurityOriginRef origin,
                       WKPageRunJavaScriptPromptResultListenerRef listener, const void* ci) {
    PromptState st;
    st.message = WKStr(text);
    st.value = WKStr(defaultValue);
    bool ok = false;
    if (TabHere t = ResolveTab(ci, "prompt")) {
        ModalScope modal;
        ok = PromptDialog(OwnerOf(t), OriginTitle(origin, *t), st);
    }
    if (ok) {
        WKStringRef r = WKStringCreateWithUTF8CString(ToUtf8(st.value).c_str());
        WKPageRunJavaScriptPromptResultListenerCall(listener, r);
        WKRelease(r);
    } else {
        WKPageRunJavaScriptPromptResultListenerCall(listener, nullptr);   // prompt() returns null
    }
}

// <input type=file>
static void OnRunOpenPanel(WKPageRef, WKFrameRef, WKOpenPanelParametersRef params,
                           WKOpenPanelResultListenerRef listener, const void* ci) {
    TabHere t = ResolveTab(ci, "openPanel");
    if (!t) { WKOpenPanelResultListenerCancel(listener); return; }
    const bool multiple = WKOpenPanelParametersGetAllowsMultipleFiles(params);

    std::vector<wchar_t> buf(multiple ? 64 * 1024 : MAX_PATH * 2, L'\0');
    // Test hook: LYRA_TEST_PICK=<path> chooses that file or folder without showing the dialog.
    const bool testPick = GetEnvironmentVariableW(L"LYRA_TEST_PICK", buf.data(), MAX_PATH) > 0;
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = OwnerOf(t);
    ofn.lpstrFilter = L"All files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                (multiple ? OFN_ALLOWMULTISELECT : 0);
    BOOL picked;
    if (testPick) picked = TRUE;
    else if (WKOpenPanelParametersGetAllowsDirectories(params)) {
        ModalScope modal;
        const std::wstring folder = PickFolder(OwnerOf(t), nullptr);
        picked = !folder.empty();
        buf.assign(folder.begin(), folder.end());
        buf.insert(buf.end(), 2, L'\0');
    } else { ModalScope modal; picked = GetOpenFileNameW(&ofn); }
    if (!picked) { WKOpenPanelResultListenerCancel(listener); return; }

    // Single file: "C:\dir\a.txt\0". Multiple: "C:\dir\0a.txt\0b.txt\0\0".
    std::vector<std::wstring> paths;
    std::wstring first = buf.data();
    const wchar_t* p = buf.data() + first.size() + 1;
    if (!multiple || !*p) {
        paths.push_back(first);
    } else {
        for (; *p; p += wcslen(p) + 1) paths.push_back(first + L"\\" + p);
    }

    WKMutableArrayRef urls = WKMutableArrayCreate();
    for (const auto& path : paths) {
        wchar_t url[2084] = {};          // INTERNET_MAX_URL_LENGTH (wininet.h)
        DWORD len = ARRAYSIZE(url);
        if (FAILED(UrlCreateFromPathW(path.c_str(), url, &len, 0))) continue;
        if (WKURLRef u = WKURLCreateWithUTF8CString(ToUtf8(url).c_str())) {
            WKArrayAppendItem(urls, u);
            WKRelease(u);
        }
    }
    WKMutableArrayRef anyType = WKMutableArrayCreate();   // the MIME types allowed: all; the engine does not take null
    WKOpenPanelResultListenerChooseFiles(listener, (WKArrayRef)urls, (WKArrayRef)anyType);
    WKRelease(anyType);
    WKRelease(urls);
}

// --- find on page / window.print() ------------------------------------------------
static void OnDidFindString(WKPageRef, WKStringRef, unsigned matchCount, const void* ci) {
    if (TabHere t = ResolveTab(ci, "didFindString")) FindBarDidFind(t->id, matchCount);
}

static void OnDidFailToFindString(WKPageRef, WKStringRef, const void* ci) {
    if (TabHere t = ResolveTab(ci, "didFailToFindString")) FindBarDidFail(t->id);
}

// The page asked to be printed: the print dialog opens once WebKit's call has returned.
static void OnPrintFrame(WKPageRef, WKFrameRef, const void* ci) {
    TabHere t = ResolveTab(ci, "printFrame");
    if (t && !t->window && g_hWnd && !g_closing) PostMessageW(g_hWnd, WM_APP_PRINT, (WPARAM)t->id, 0);
}

void SetPageClients(WKPageRef page, TabCtx* ctx) {
    WKPageNavigationClientV3 nc = {};
    nc.base.version = 3;
    nc.base.clientInfo = ctx;           // stable heap object, outlives every WebKit callback (see TabCtx)
    nc.decidePolicyForNavigationAction   = OnDecidePolicyForAction;
    nc.decidePolicyForNavigationResponse = OnDecidePolicyForResponse;
    nc.didStartProvisionalNavigation     = OnDidStart;
    nc.didFailProvisionalNavigation      = OnDidFailProvisional;
    nc.didCommitNavigation               = OnDidCommit;
    nc.didFinishNavigation               = OnDidFinish;
    nc.didFailNavigation                 = OnDidFail;
    nc.webProcessDidTerminate            = OnWebProcessDidTerminate;
    nc.navigationActionDidBecomeDownload   = OnActionBecameDownload;
    nc.navigationResponseDidBecomeDownload = OnResponseBecameDownload;
    nc.contextMenuDidCreateDownload        = OnContextMenuDownload;
    nc.contentRuleListNotification = [](WKPageRef, WKURLRef, WKArrayRef lists, WKArrayRef notes, const void* ci) {
        if (TabHere t = ResolveTab(ci, "ruleList")) AdBlockCountBlocked(*t, lists, notes);
    };
    WKPageSetPageNavigationClient(page, &nc.base);

    WKPageUIClientV13 ui = {};
    ui.base.version = 13;
    ui.base.clientInfo = ctx;
    ui.createNewPage        = OnCreateNewPage;
    ui.close                = OnPageClose;
    ui.runJavaScriptAlert   = OnJsAlert;
    ui.runJavaScriptConfirm = OnJsConfirm;
    ui.runJavaScriptPrompt  = OnJsPrompt;
    ui.runOpenPanel         = OnRunOpenPanel;
    ui.printFrame           = OnPrintFrame;
    ui.didNotHandleWheelEvent = [](WKPageRef page, WKNativeEventPtr, const void*) { TouchpadWheelNotHandled(page); };
    ui.isPlayingAudioDidChange = [](WKPageRef page, const void* ci) {
        TabHere t = ResolveTab(ci, "audio");
        if (!t) return;
        t->audible = !t->edge && WKPageIsPlayingAudio(page);
        Log("tab#%llu audio %s", t->id, t->audible ? "on" : "off");
        // (also called when camera, microphone or screen capture starts or stops)
        const unsigned capture = MediaCaptureOf(page);
        if (capture != t->capture) {
            Log("tab#%llu capture %u -> %u", t->id, t->capture, capture);
            t->capture = capture;
        }
        InvalidateChrome();
        MediaControlsAudioChanged();
    };
    // Pointer Lock: allowed for the tab on screen in the foreground window. WebKit already requires
    // a click in the page and releases the lock on focus loss; the view releases it on Esc.
    ui.requestPointerLock = [](WKPageRef, WKCompletionListenerRef listener, const void* ci) {
        TabHere t = ResolveTab(ci, "pointerLock");
        bool allow = t && t == ActiveTab() && g_hWnd && GetForegroundWindow() == g_hWnd;
        WKBooleanRef result = WKBooleanCreate(allow);
        WKCompletionListenerComplete(listener, result);
        WKRelease(result);
        if (!allow) return;
        t->pointerLocked = true;
        ShowToast(Tr(L"Press Esc to show your cursor", L"Нажмите Esc, чтобы вернуть курсор"));
    };
    ui.didLosePointerLock = [](WKPageRef, const void* ci) {
        if (TabHere t = ResolveTab(ci, "pointerUnlock")) t->pointerLocked = false;
    };
    ui.mouseDidMoveOverElement =[](WKPageRef, WKHitTestResultRef hit, WKEventModifiers, WKTypeRef, const void* ci) {
        TabHere t = ResolveTab(ci, "hover");
        if (!t) return;
        std::wstring url;
        if (hit) if (WKURLRef link = WKHitTestResultCopyAbsoluteLinkURL(hit)) {
            if (WKStringRef s = WKURLCopyString(link)) { url = WKStr(s); WKRelease(s); }
            WKRelease(link);
        }
        t->hoverLink = url;
        if (!t->window) LinkStatusUpdate(*t, url);                       // the link's address in the page's corner
    };
    ui.decidePolicyForNotificationPermissionRequest = [](WKPageRef page, WKSecurityOriginRef origin,
            WKNotificationPermissionRequestRef request, const void*) { PermissionsDecideNotifications(page, origin, request); };
    ui.decidePolicyForGeolocationPermissionRequest = [](WKPageRef page, WKFrameRef, WKSecurityOriginRef origin,
            WKGeolocationPermissionRequestRef request, const void*) { PermissionsDecideGeolocation(page, origin, request); };
    ui.decidePolicyForUserMediaPermissionRequest = [](WKPageRef page, WKFrameRef, WKSecurityOriginRef origin, WKSecurityOriginRef,
            WKUserMediaPermissionRequestRef request, const void*) { PermissionsDecideUserMedia(page, origin, request); };
    ui.requestStorageAccessConfirm = [](WKPageRef page, WKFrameRef, WKStringRef requesting, WKStringRef,
            WKPageRequestStorageAccessConfirmResultListenerRef listener, const void*) { PermissionsDecideStorageAccess(page, requesting, listener); };
    WKPageSetPageUIClient(page, &ui.base);

    WKPageFindClientV0 fc = {};
    fc.base.version = 0;
    fc.base.clientInfo = ctx;
    fc.didFindString = OnDidFindString;
    fc.didFailToFindString = OnDidFailToFindString;
    WKPageSetPageFindClient(page, &fc.base);

    WKPageStateClientV0 sc = {};
    sc.base.version = 0;
    sc.base.clientInfo = ctx;
    sc.didChangeTitle        = OnStateChanged;
    sc.didChangeActiveURL    = OnStateChanged;
    sc.didChangeCanGoBack    = OnStateChanged;
    sc.didChangeCanGoForward = OnStateChanged;
    WKPageSetPageStateClient(page, &sc.base);

    ContextMenuSetClient(page, ctx);
}

void ClearPageClients(WKPageRef page) {
    WKPageNavigationClientV0 nc = {};
    nc.base.version = 0;
    WKPageSetPageNavigationClient(page, &nc.base);
    WKPageUIClientV0 ui = {};
    ui.base.version = 0;
    WKPageSetPageUIClient(page, &ui.base);
    WKPageStateClientV0 sc = {};
    sc.base.version = 0;
    WKPageSetPageStateClient(page, &sc.base);
    WKPageFindClientV0 fc = {};
    fc.base.version = 0;
    WKPageSetPageFindClient(page, &fc.base);
    ContextMenuClearClient(page);
}
