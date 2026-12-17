// Lyra - certificates their issuer has withdrawn (a stolen key, a certificate given to the wrong
// person). The engine checks the signature, the dates and the name, but not this.
//
// After a page committed over https, its certificates are looked up in the issuers' revocation lists
// (CRLs) on a background thread; the page does not wait for it. The whole list is fetched, through
// Windows, which keeps it until it expires: the issuer is never asked about one site, as OCSP would.
// A listed certificate replaces the page with a warning (browser/SiteWarnings.cpp). A list that
// cannot be had proves nothing, and the page stays.
#pragma once

#include "common/Platform.h"
#include <string>
#include <vector>

struct Tab;

// The page's certificates as DER, the site's own first (empty: none, or not an https page).
std::vector<std::vector<BYTE>> PageCertificates(WKPageRef page, int* error = nullptr, std::wstring* description = nullptr);

void RevocationPageCommitted(Tab& t);
void RevocationResult(LPARAM lParam);      // WM_APP_REVOCATION
