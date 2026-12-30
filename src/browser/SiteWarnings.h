// Lyra - warnings before a page opens: HTTPS-only mode and deceptive (phishing) sites.
//
// HTTPS-only: an http:// page in a tab opens as https:// instead. When that fails (no HTTPS, a
// certificate error, the site sends https back to http), a warning page asks before the http
// version opens. Local addresses (localhost, IP addresses, names without a dot, .local ...) and
// sites the user allowed are left alone.
// Deceptive sites: an address on the phishing list (browser/DangerousSites.cpp) shows a warning
// page instead; "Open anyway" lets it through for this session.
// Revoked certificates (browser/Revocation.cpp): a warning page without a way through.
// The buttons of a warning page give lyra://warning-... addresses with a one-time token, carried
// out only after a real click, so a page cannot press them itself.
#pragma once

#include "common/Platform.h"
#include <string>

struct Tab;

// decidePolicyForNavigationAction, main frame: true when Lyra took the navigation over (upgraded
// it, or shows a warning) and the listener must ignore it.
bool SiteWarningsDecide(Tab& t, const std::wstring& url, const std::wstring& method);
// lyra://warning-... from a page in this tab.
void SiteWarningsCommand(Tab& t, const std::wstring& url, bool userGesture);
void SiteWarningsCommitted(Tab& t, const std::wstring& url);
// didFailProvisionalNavigation: true when the failure was an upgraded address and the HTTPS
// warning is shown instead of the error page.
bool SiteWarningsFailed(Tab& t, const std::wstring& url, const std::wstring& details);

// The host's certificate is revoked (browser/Revocation.cpp): its open pages give way to a warning,
// and so does every later visit until "Try again".
void SiteWarningsRevoked(const std::wstring& host);

// The VPN (browser/Vpn) has no connection: pages being opened show that they wait; with the
// connection back, or the VPN off, they load.
void SiteWarningsVpnHold();
void SiteWarningsVpnBack();

// A page of the same kind for another part of Lyra (browser/EdgeTabs): `then` is called once, after a
// click on one of the buttons; `checked` is the box under the text, if there is one.
struct SiteNotice {
    std::wstring accent, mark, heading, text, note, details, primary, other, check;
};
void SiteNoticeShow(Tab& t, const std::wstring& url, const SiteNotice& notice, std::function<void(Tab& t, bool primary, bool checked)> then);
void SiteNoticeGoBack(Tab& t);                  // to the page before, past this site
bool SiteWarned(const Tab& t);                  // a warning is on screen (not a mere question)

// Sites allowed over HTTP (Settings > Security).
size_t HttpsExceptionCount();
void HttpsExceptionsClear();
