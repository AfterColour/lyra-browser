// Lyra - muting a whole site (see SiteMute.h).
#include "browser/SiteMute.h"
#include "app/Log.h"
#include "browser/EdgeTabs.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Chrome.h"
#include "ui/MainWindow.h"

#include <WebKit/WKPagePrivate.h>

#include <fstream>
#include <set>

namespace {

std::set<std::wstring> s_sites;          // saved
std::set<std::wstring> s_private;        // muted from private tabs (this session only)
std::set<std::wstring> s_privateUnmuted; // saved sites unmuted from private tabs (this session only)
bool s_loaded = false;

std::wstring File() { return g_settingsDir + L"\\site-mute.txt"; }

void Load() {
    if (s_loaded) return;
    s_loaded = true;
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) s_sites.insert(ToWide(line));
    }
}

void Save() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (auto& s : s_sites) f << ToUtf8(s) << '\n';
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// The host without "www."; pages without a host (start page, files) have no site to mute.
std::wstring SiteOf(const Tab& t) {
    std::wstring host = HostOf(t.lazyPending ? t.lazyUrl : t.url);
    if (host.compare(0, 4, L"www.") == 0) host = host.substr(4);
    return host;
}

bool Muted(const std::wstring& site, bool privateTab) {
    Load();
    if (site.empty()) return false;
    if (privateTab) {
        if (s_private.count(site)) return true;
        if (s_privateUnmuted.count(site)) return false;
    }
    return s_sites.count(site) != 0;
}

void SetMuted(Tab& t, bool muted) {
    t.muted = muted;
    if (t.page) WKPageSetMuted(t.page, muted ? kWKMediaAudioMuted : kWKMediaNoneMuted);
    EdgeTabMute(t, muted);
}

} // namespace

bool SiteMuteIs(const Tab& t) {
    return Muted(SiteOf(t), t.privateTab);
}

void SiteMuteToggle(int index) {
    if (index < 0 || index >= (int)g_tabs.size()) return;
    const Tab& from = *g_tabs[index];
    const std::wstring site = SiteOf(from);
    if (site.empty()) return;
    const bool privateTab = from.privateTab;
    const bool mute = !Muted(site, privateTab);
    if (privateTab) {
        if (mute) { s_private.insert(site); s_privateUnmuted.erase(site); }
        else { s_private.erase(site); s_privateUnmuted.insert(site); }
    } else {
        if (mute) s_sites.insert(site); else s_sites.erase(site);
        Save();
    }
    Log("site mute: %ls %s%s", site.c_str(), mute ? "muted" : "unmuted", privateTab ? " (private)" : "");
    // Every tab of the site follows (private tabs follow private changes, and normal ones normal).
    for (Tab* t : AllTabs()) {
        if (t->privateTab != privateTab && !(t->privateTab && !privateTab)) continue;
        if (SiteOf(*t) != site) continue;
        if (Muted(site, t->privateTab) != mute) continue;   // (a private override keeps its own state)
        t->siteMuted = mute;
        SetMuted(*t, mute);
    }
    InvalidateChromeAll();
}

void SiteMuteApply(Tab& t) {
    const bool muted = SiteMuteIs(t);
    if (muted) {
        if (!t.muted) { t.siteMuted = true; SetMuted(t, true); }   // (muted with the speaker: stays so)
    } else if (t.siteMuted) {
        // Left a muted site: the tab plays again (a tab muted with its speaker stays muted).
        t.siteMuted = false;
        SetMuted(t, false);
    }
}
