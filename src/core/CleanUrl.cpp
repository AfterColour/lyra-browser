// Lyra — удаление меток слежки из адресов (utm_*, fbclid, gclid и т. п.).
#include "core/CleanUrl.h"

#include <string>

// Parameters that only tell ad networks and analytics where a click came from.
static const wchar_t* const kTrackers[] = {
    L"fbclid", L"gclid", L"gclsrc", L"dclid", L"gbraid", L"wbraid", L"msclkid", L"yclid", L"ysclid",
    L"twclid", L"ttclid", L"li_fat_id", L"igshid", L"igsh", L"mc_eid", L"mc_cid", L"_hsenc", L"_hsmi",
    L"__hssc", L"__hstc", L"__hsfp", L"hsctatracking", L"mkt_tok", L"oly_anon_id", L"oly_enc_id",
    L"vero_id", L"vero_conv", L"wickedid", L"rb_clickid", L"_openstat", L"s_kwcid", L"ef_id",
    L"epik", L"_gl", L"_ga", L"srsltid",
};
// Prefixes: utm_source, utm_medium, utm_campaign, utm_term, utm_content, utm_id, ...
static const wchar_t* const kTrackerPrefixes[] = { L"utm_", L"pk_", L"mtm_" };
// Share markers that only mean something on their own site (YouTube's and Spotify's "si").
struct SiteParam { const wchar_t* host; const wchar_t* name; };
static const SiteParam kSiteTrackers[] = {
    { L"youtube.com", L"si" }, { L"youtu.be", L"si" }, { L"spotify.com", L"si" },
    { L"youtube.com", L"pp" }, { L"instagram.com", L"utm_source" },
};

static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

static bool HostIs(const std::wstring& host, const wchar_t* domain) {
    const size_t n = wcslen(domain);
    if (host.size() < n || host.compare(host.size() - n, n, domain) != 0) return false;
    return host.size() == n || host[host.size() - n - 1] == L'.';
}

static bool IsTracker(const std::wstring& rawName, const std::wstring& host) {
    const std::wstring name = Lower(rawName);
    for (const wchar_t* t : kTrackers) if (name == t) return true;
    for (const wchar_t* p : kTrackerPrefixes) if (name.compare(0, wcslen(p), p) == 0) return true;
    for (const SiteParam& s : kSiteTrackers) if (name == s.name && HostIs(host, s.host)) return true;
    return false;
}

std::wstring StripTrackingParams(const std::wstring& url) {
    const size_t schemeEnd = url.find(L"://");
    if (schemeEnd == std::wstring::npos) return url;
    const std::wstring scheme = Lower(url.substr(0, schemeEnd));
    if (scheme != L"http" && scheme != L"https") return url;
    const size_t hash = url.find(L'#');
    const size_t q = url.find(L'?');
    if (q == std::wstring::npos || (hash != std::wstring::npos && hash < q)) return url;

    const size_t hostStart = schemeEnd + 3;
    size_t hostEnd = url.find_first_of(L"/?#", hostStart);
    std::wstring host = Lower(url.substr(hostStart, hostEnd - hostStart));
    if (const size_t at = host.rfind(L'@'); at != std::wstring::npos) host = host.substr(at + 1);
    if (const size_t colon = host.rfind(L':'); colon != std::wstring::npos && host.find(L']') == std::wstring::npos) host.resize(colon);

    const size_t queryEnd = hash == std::wstring::npos ? url.size() : hash;
    const std::wstring query = url.substr(q + 1, queryEnd - q - 1);
    std::wstring kept;
    bool removed = false;
    size_t i = 0;
    while (i <= query.size()) {
        size_t amp = query.find(L'&', i);
        if (amp == std::wstring::npos) amp = query.size();
        const std::wstring part = query.substr(i, amp - i);
        if (!part.empty()) {
            const std::wstring name = part.substr(0, part.find(L'='));
            if (IsTracker(name, host)) removed = true;
            else { if (!kept.empty()) kept += L'&'; kept += part; }
        }
        i = amp + 1;
    }
    if (!removed) return url;
    std::wstring out = url.substr(0, q);
    if (!kept.empty()) out += L'?' + kept;
    if (hash != std::wstring::npos) out += url.substr(hash);
    return out;
}
