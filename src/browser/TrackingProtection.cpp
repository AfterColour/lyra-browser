// Lyra — защита от слежки: чужие куки, цифровой отпечаток, просьба не продавать данные (GPC).
#include "browser/TrackingProtection.h"
#include "app/Log.h"
#include "browser/TabManager.h"
#include "browser/WebContext.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"

#include <WebKit/WKWebsiteDataStoreRef.h>
#include <fstream>
#include <set>

namespace {

std::set<std::string> s_off;                     // hosts without the fingerprint's part, one per line in the file

std::wstring File() { return g_settingsDir + L"\\tracking-off.txt"; }

std::string SiteOf(const std::wstring& url) {
    std::wstring host = HostOf(url);
    if (!host.empty()) CharLowerBuffW(&host[0], (DWORD)host.size());
    if (host.compare(0, 4, L"www.") == 0) host.erase(0, 4);
    return ToUtf8(host);
}

} // namespace

void TrackingProtectionInit() {
    s_off.clear();
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) s_off.insert(line);
    }
}

void TrackingProtectionApplyTo(WKWebsiteDataStoreRef store) {
    if (store && WKWebsiteDataStoreGetResourceLoadStatisticsEnabled(store) != g_prefs.hideFromTrackers)
        WKWebsiteDataStoreSetResourceLoadStatisticsEnabled(store, g_prefs.hideFromTrackers);
}

void TrackingProtectionApply() {
    TrackingProtectionApplyTo(g_dataStore);
    TrackingProtectionApplyTo(PrivateDataStore());
    Log("tracking protection: %s", g_prefs.hideFromTrackers ? "on" : "off");
}

bool TrackingProtectionOn(const std::wstring& url) {
    return g_prefs.hideFromTrackers && !s_off.count(SiteOf(url));
}

void TrackingProtectionSet(const std::wstring& url, bool on) {
    const std::string site = SiteOf(url);
    if (site.empty()) return;
    if (on) s_off.erase(site);
    else s_off.insert(site);
    std::string text;
    for (auto& s : s_off) text += s + "\n";
    std::ofstream f(File(), std::ios::binary | std::ios::trunc);
    f << text;
}

void TrackingProtectionAddTo(WKWebsitePoliciesRef policies, const std::wstring& url) {
    const bool on = TrackingProtectionOn(url);
    WKWebsitePoliciesSetFingerprintingProtectionsEnabled(policies, on);
    WKWebsitePoliciesSetGlobalPrivacyControlEnabled(policies, on);
}
