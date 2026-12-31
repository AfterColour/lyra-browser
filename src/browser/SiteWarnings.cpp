// Lyra - HTTPS-only mode and deceptive site warnings (see SiteWarnings.h).
#include "browser/SiteWarnings.h"
#include "browser/TabManager.h"
#include "app/Log.h"
#include "browser/DangerousSites.h"
#include "browser/StartPage.h"
#include "browser/Tab.h"
#include "browser/Vpn.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/MiniWindow.h"

#include <bcrypt.h>
#include <fstream>
#include <set>

namespace {

enum Kind { kNone, kHttps, kDanger, kRevoked, kVpn, kAsk };

std::set<std::wstring> s_allowed;          // hosts allowed over HTTP (saved)
std::set<std::wstring> s_allowedPrivate;   // ... from private tabs (this session only)
std::set<std::wstring> s_dangerOpened;     // deceptive sites opened anyway (this session only)
std::set<std::wstring> s_revoked;          // hosts with a revoked certificate (this session only)
std::map<unsigned long long, std::function<void(Tab&, bool, bool)>> s_then;   // kAsk: what the buttons do
bool s_loaded = false;

std::wstring File() { return g_settingsDir + L"\\https-exceptions.txt"; }

void Load() {
    if (s_loaded) return;
    s_loaded = true;
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) s_allowed.insert(ToWide(line));
    }
}

void Save() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (auto& s : s_allowed) f << ToUtf8(s) << '\n';
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// Addresses on this computer or the local network, which seldom have certificates:
// localhost, IP addresses, names without a dot and the private network domains.
bool IsLocalHost(const std::wstring& host) {
    if (host.empty() || host.find(L'.') == std::wstring::npos || host[0] == L'[') return true;
    if (host.find_first_not_of(L"0123456789.") == std::wstring::npos) return true;   // IPv4
    static const wchar_t* kSuffixes[] = { L".localhost", L".local", L".lan", L".home", L".internal",
                                          L".intranet", L".corp", L".home.arpa", L".test", L".example", L".invalid" };
    for (const wchar_t* s : kSuffixes) {
        const size_t n = wcslen(s);
        if (host.size() > n && host.compare(host.size() - n, n, s) == 0) return true;
    }
    return false;
}

bool HttpsAllowedOver(const Tab& t, const std::wstring& host) {
    Load();
    return s_allowed.count(host) || (t.privateTab && s_allowedPrivate.count(host));
}

std::wstring NewToken() {
    unsigned char b[16] = {};
    BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    static const wchar_t* hex = L"0123456789abcdef";
    std::wstring s;
    for (unsigned char c : b) { s += hex[c >> 4]; s += hex[c & 15]; }
    return s;
}

void LoadInPage(Tab& t, const std::wstring& url) {
    if (!t.page) return;
    WKURLRef u = WKURLCreateWithUTF8CString(ToUtf8(url).c_str());
    WKPageLoadURL(t.page, u);
    WKRelease(u);
}

// Back to the last page that is not of this host: the site itself may be in the history already.
void GoBackPast(Tab& t, const std::wstring& host) {
    WKBackForwardListRef list = t.page ? WKPageGetBackForwardList(t.page) : nullptr;
    const int n = list ? (int)WKBackForwardListGetBackListCount(list) : 0;
    for (int i = 1; i <= n; ++i) {
        WKBackForwardListItemRef item = WKBackForwardListGetItemAtIndex(list, -i);
        WKURLRef u = item ? WKBackForwardListItemCopyURL(item) : nullptr;
        if (!u) continue;
        std::wstring url;
        if (WKStringRef s = WKURLCopyString(u)) { url = WKStr(s); WKRelease(s); }
        WKRelease(u);
        if (UrlHost(url) == host) continue;
        WKPageGoToBackForwardListItem(t.page, item);
        return;
    }
    if (t.window) MiniWindowCloseTab(t.id);
    else LoadInPage(t, StartPageUrl());
}

// A page of Lyra's own in place of `url` (the address field keeps showing it).
void ShowNotice(Tab& t, int kind, const std::wstring& url, const std::wstring& continueUrl, const SiteNotice& n) {
    if (!t.page) return;
    t.warnKind = kind;
    t.warnCommitPending = true;
    t.warnUrl = continueUrl;
    t.warnToken = NewToken();
    const std::wstring cmd = L"lyra://warning-";
    std::wstring html =
        L"<!doctype html><html lang='" + ToWide(UiLangCode()) + L"'><head><meta charset='utf-8'>"
        L"<meta name='color-scheme' content='light dark'><title>" + HtmlEscape(n.heading) + L"</title>"
        L"<style>"
        L"body{font:15px/1.5 'Segoe UI',system-ui,sans-serif;margin:0;display:flex;min-height:100vh;"
        L"align-items:center;justify-content:center;background:Canvas;color:CanvasText}"
        L"main{max-width:580px;padding:32px}"
        L".mark{width:44px;height:44px;border-radius:50%;background:" + n.accent + L";color:#fff;display:flex;"
        L"align-items:center;justify-content:center;font:600 26px 'Segoe UI';margin-bottom:18px}"
        L"h1{font-size:22px;font-weight:600;margin:0 0 8px}"
        L"p{margin:0 0 12px;opacity:.85}.note{font-size:13px;opacity:.6}"
        L"code{font:12px Consolas,monospace;opacity:.6;word-break:break-all}"
        L".row{display:flex;gap:10px;align-items:center;margin-top:20px;flex-wrap:wrap}"
        L"button{font:inherit;padding:7px 20px;border-radius:7px;cursor:pointer}"
        L".main{border:0;background:#0a64d8;color:#fff}"
        L".other{border:1px solid #8886;background:transparent;color:inherit}"
        L"label{display:flex;gap:8px;align-items:center;font-size:13px}input{margin:0;width:16px;height:16px;accent-color:#0a64d8}"
        L"</style></head><body><main><div class='mark'>" + n.mark + L"</div>"
        L"<h1>" + HtmlEscape(n.heading) + L"</h1>"
        L"<p>" + HtmlEscape(n.text) + L"</p>"
        L"<p class='note'>" + HtmlEscape(n.note) + L"</p>";
    if (!n.check.empty()) html += L"<label><input type='checkbox' id='c' checked>" + HtmlEscape(n.check) + L"</label>";
    if (!n.details.empty()) html += L"<p><code>" + HtmlEscape(n.details) + L"</code></p>";
    const std::wstring box = n.check.empty() ? L"" : L"+(document.getElementById(\"c\").checked?\"&c=1\":\"\")";
    html += L"<div class='row'>"
            L"<button class='main' onclick='location.href=" + HtmlEscape(JsString(cmd + L"back?t=" + t.warnToken) + box) + L"'>" +
            HtmlEscape(n.primary) + L"</button>"
            L"<button class='other' onclick='location.href=" + HtmlEscape(JsString(cmd + L"continue?t=" + t.warnToken) + box) + L"'>" +
            HtmlEscape(n.other) + L"</button></div></main></body></html>";

    t.skipPolicyUrl = url;
    WKStringRef body = WKStringCreateWithUTF8CString(ToUtf8(html).c_str());
    WKURLRef unreachable = WKURLCreateWithUTF8CString(ToUtf8(url).c_str());
    WKPageLoadAlternateHTMLString(t.page, body, nullptr, unreachable);
    WKRelease(unreachable);
    WKRelease(body);
}

void ShowWarning(Tab& t, int kind, const std::wstring& url, const std::wstring& continueUrl, const std::wstring& details) {
    const std::wstring host = UrlHost(continueUrl);
    const bool danger = kind == kDanger, revoked = kind == kRevoked;
    const std::wstring heading = danger ? Tr(L"Deceptive site", L"Мошеннический сайт")
                               : revoked ? Tr(L"This site's certificate is revoked", L"Сертификат этого сайта отозван")
                                         : Tr(L"This site has no secure connection", L"У этого сайта нет защищённого соединения");
    const std::wstring text = danger
        ? Fill(Tr(L"{host} is on the Phishing.Database list of phishing sites. Such sites pose as banks, mail services and shops to get passwords and card numbers.",
                  L"{host} есть в списке фишинговых сайтов Phishing.Database. Такие сайты выдают себя за банки, почту и магазины, чтобы выманить пароли и номера карт."),
               L"{host}", host)
        : revoked
        ? Fill(Tr(L"The issuer of the certificate of {host} has withdrawn it, for example because its key was stolen. Someone else may be posing as this site, so Lyra does not open it.",
                  L"Организация, выдавшая сертификат сайту {host}, отозвала его, например из-за кражи ключа. За этот сайт может выдавать себя кто-то другой, поэтому Lyra его не открывает."),
               L"{host}", host)
        : Fill(Tr(L"{host} could not be opened over HTTPS. Over plain HTTP, anyone on the same network can read and change the page and what you send, passwords included.",
                  L"{host} не удалось открыть по HTTPS. По обычному HTTP всё, что вы видите и отправляете, включая пароли, могут прочитать и подменить другие в той же сети."),
               L"{host}", host);
    const std::wstring note = danger
        ? Tr(L"The address was checked on this computer and sent nowhere.", L"Адрес проверен на этом компьютере и никуда не отправлялся.")
        : revoked ? Tr(L"The site's owner has to install a new certificate.", L"Владелец сайта должен установить новый сертификат.")
        : Tr(L"If you continue, Lyra remembers the choice for this site.", L"Если продолжить, Lyra запомнит выбор для этого сайта.");
    const std::wstring proceed = danger ? Tr(L"Open anyway", L"Всё равно открыть")
                               : revoked ? Tr(L"Try again", L"Повторить") : Tr(L"Continue over HTTP", L"Продолжить по HTTP");
    ShowNotice(t, kind, url, continueUrl, { danger || revoked ? L"#d1343b" : L"#c77700", L"!", heading, text, note, details,
                                            Tr(L"Go back", L"Назад"), proceed });
    Log("tab#%llu warning %s for %ls", t.id, danger ? "deceptive site" : revoked ? "revoked certificate" : "https", host.c_str());
}

// The VPN has no connection: the page waits instead of going around it.
void ShowVpnWait(Tab& t, const std::wstring& url) {
    const bool lost = VpnNow() == VpnState::Lost;
    ShowNotice(t, kVpn, url, url, { L"#c77700", L"!",
        lost ? Tr(L"The page is stopped", L"Страница остановлена") : Tr(L"Waiting for the VPN", L"Жду подключения VPN"),
        lost ? Tr(L"The VPN has disconnected, so Lyra sends nothing from your real address.", L"VPN отключился, поэтому Lyra ничего не отправляет с вашего настоящего адреса.")
             : Tr(L"The server does not answer yet. Lyra will not open the page without the VPN.", L"Сервер пока не отвечает. Lyra не откроет страницу без VPN."),
        Tr(L"Lyra keeps trying and opens the page as soon as the connection is there.", L"Lyra пробует подключиться сама и откроет страницу, как только появится связь."), L"",
        Tr(L"Connect again", L"Подключиться снова"), Tr(L"Continue without the VPN", L"Продолжить без VPN") });
    Log("tab#%llu waits for the VPN", t.id);
}

} // namespace

bool SiteWarningsDecide(Tab& t, const std::wstring& url, const std::wstring& method) {
    if (!t.skipPolicyUrl.empty() && t.skipPolicyUrl == url) {   // Lyra's own warning page
        t.skipPolicyUrl.clear();
        return false;
    }
    std::wstring port;
    const std::wstring host = UrlHost(url, &port);
    if (host.empty()) return false;

    if (VpnHolds(url)) {
        ShowVpnWait(t, url);
        return true;
    }

    if (g_prefs.dangerousSites && !s_dangerOpened.count(host) && DangerousSiteIs(host)) {
        ShowWarning(t, kDanger, url, url, L"");
        return true;
    }

    if (g_prefs.revokedCertificates && s_revoked.count(host)) {
        ShowWarning(t, kRevoked, url, url, L"");
        return true;
    }

    if (!g_prefs.httpsOnly || _wcsnicmp(url.c_str(), L"http:", 5) != 0) return false;
    if (IsLocalHost(host) || HttpsAllowedOver(t, host)) return false;
    if (!port.empty() && port != L"80") return false;        // a server on its own port: no TLS there
    if (!method.empty() && _wcsicmp(method.c_str(), L"GET") != 0) return false;   // a form post keeps its body

    const ULONGLONG now = GetTickCount64();
    t.httpsCount = (t.httpsHost == host && now - t.httpsTick < 10000) ? t.httpsCount + 1 : 1;
    t.httpsHost = host;
    t.httpsTick = now;
    t.httpsFrom = url;
    if (t.httpsCount >= 3) {                                  // https keeps leading back to http
        ShowWarning(t, kHttps, url, url, Tr(L"The site sends the secure address back to HTTP.",
                                            L"Сайт перенаправляет защищённый адрес обратно на HTTP."));
        return true;
    }
    std::wstring upgraded = L"https:" + url.substr(5);
    if (port == L"80") {                                      // http://host:80/ -> https://host/
        const size_t at = upgraded.find(L":80", 8);
        if (at != std::wstring::npos) upgraded.erase(at, 3);
    }
    Log("tab#%llu https-only: %ls -> https", t.id, host.c_str());
    LoadInstead(t, url, upgraded);
    return true;
}

void SiteWarningsCommand(Tab& t, const std::wstring& url, bool userGesture) {
    const size_t q = url.find(L"?t=");
    const size_t amp = url.find(L"&c=1");
    const std::wstring token = q == std::wstring::npos ? std::wstring() : url.substr(q + 3, amp == std::wstring::npos ? amp : amp - q - 3);
    if (!userGesture || t.warnToken.empty() || token != t.warnToken) {
        Log("tab#%llu warning command refused (%s)", t.id, userGesture ? "token" : "no click");
        return;
    }
    t.warnToken.clear();
    if (t.warnKind == kAsk) {
        const auto it = s_then.find(t.id);
        if (it == s_then.end()) return;
        const auto then = std::move(it->second);
        s_then.erase(it);
        t.warnKind = kNone;
        then(t, url.compare(0, 20, L"lyra://warning-back?") == 0, amp != std::wstring::npos);
        return;
    }
    if (url.compare(0, 20, L"lyra://warning-back?") == 0) {
        if (t.warnKind == kVpn) {                         // "Connect again"; the page follows by itself
            VpnReconnect();
            ShowVpnWait(t, t.warnUrl);
            return;
        }
        if (t.warnKind == kRevoked) GoBackPast(t, UrlHost(t.warnUrl));
        else if (t.page && WKPageCanGoBack(t.page)) WKPageGoBack(t.page);
        else if (t.window) MiniWindowCloseTab(t.id);
        else LoadInPage(t, StartPageUrl());
        return;
    }
    if (url.compare(0, 24, L"lyra://warning-continue?") != 0) return;
    const std::wstring host = UrlHost(t.warnUrl);
    if (t.warnKind == kDanger) {
        s_dangerOpened.insert(host);
        Log("tab#%llu deceptive site opened anyway: %ls", t.id, host.c_str());
    } else if (t.warnKind == kRevoked) {
        s_revoked.erase(host);            // a new certificate? (the old one is known: the warning comes back)
    } else if (t.warnKind == kHttps) {
        Load();
        if (t.privateTab) s_allowedPrivate.insert(host);
        else { s_allowed.insert(host); Save(); }
        Log("tab#%llu allowed over http: %ls", t.id, host.c_str());
    }
    if (t.warnKind == kVpn && VpnNow() != VpnState::Off) { VpnTurn(false); return; }   // loads every page that waits
    t.warnKind = kNone;
    LoadInPage(t, t.warnUrl);
}

void SiteWarningsCommitted(Tab& t, const std::wstring& url) {
    t.skipPolicyUrl.clear();              // for the page of Lyra's own only: the next load of that address is checked
    if (t.warnCommitPending) t.warnCommitPending = false;    // the warning page itself
    else { t.warnKind = kNone; s_then.erase(t.id); }          // another page: the warning is gone
    if (_wcsnicmp(url.c_str(), L"https:", 6) == 0 && UrlHost(url) == t.httpsHost) t.httpsCount = 0;
}

bool SiteWarningsFailed(Tab& t, const std::wstring& url, const std::wstring& details) {
    if (VpnNow() != VpnState::Off && VpnNow() != VpnState::On && _wcsnicmp(url.c_str(), L"http", 4) == 0) {
        ShowVpnWait(t, url);
        return true;
    }
    if (!g_prefs.httpsOnly || t.httpsHost.empty() || t.httpsFrom.empty()) return false;
    if (_wcsnicmp(url.c_str(), L"https:", 6) != 0 || UrlHost(url) != t.httpsHost) return false;
    if (GetTickCount64() - t.httpsTick > 120000) return false;
    t.httpsCount = 0;
    ShowWarning(t, kHttps, url, t.httpsFrom, details);
    return true;
}

void SiteWarningsRevoked(const std::wstring& host) {
    s_revoked.insert(host);
    for (Tab* tab : AllTabs())
        if (TabHere t = tab; t->state == TabState::Live && t->page && t->warnKind == kNone && UrlHost(t->pageUrl) == host)
            ShowWarning(*t, kRevoked, t->pageUrl, t->pageUrl, L"");
}

// What was being opened when the connection went: those loads would never end.
void SiteWarningsVpnHold() {
    for (Tab* tab : AllTabs())
        if (TabHere t = tab; t->state == TabState::Live && t->page && t->loading && t->warnKind == kNone) {
            const std::wstring url = t->askedUrl.empty() ? t->pageUrl : t->askedUrl;
            if (VpnHolds(url)) { WKPageStopLoading(t->page); ShowVpnWait(*t, url); }
        } else if (t->state == TabState::Live && t->page && t->warnKind == kVpn) ShowVpnWait(*t, t->warnUrl);
}

void SiteWarningsVpnBack() {
    for (Tab* tab : AllTabs())
        if (TabHere t = tab; t->state == TabState::Live && t->page && t->warnKind == kVpn) {
            t->warnKind = kNone;
            LoadInPage(*t, t->warnUrl);
        }
}

void SiteNoticeShow(Tab& t, const std::wstring& url, const SiteNotice& notice, std::function<void(Tab&, bool, bool)> then) {
    ShowNotice(t, kAsk, url, url, notice);
    s_then[t.id] = std::move(then);
}

void SiteNoticeGoBack(Tab& t) { GoBackPast(t, UrlHost(t.warnUrl)); }

bool SiteWarned(const Tab& t) { return t.warnKind != kNone && t.warnKind != kAsk; }

size_t HttpsExceptionCount() { Load(); return s_allowed.size(); }

void HttpsExceptionsClear() {
    Load();
    s_allowed.clear();
    s_allowedPrivate.clear();
    Save();
}
