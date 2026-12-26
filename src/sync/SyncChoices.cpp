// Lyra - synchronization: the settings that are the same on all devices (see SyncChoices.h).
#include "sync/SyncChoices.h"
#include "browser/AdBlock.h"
#include "browser/DangerousSites.h"
#include "browser/TrackingProtection.h"
#include "browser/Translate.h"
#include "core/SearchKeywords.h"
#include "core/Settings.h"
#include "core/StringUtils.h"

namespace {

struct Switch { const char* key; bool Prefs::* pref; void (*changed)(); };
const Switch kSwitches[] = {
    { "ads", &Prefs::adBlock, [] { AdBlockSetEnabled(g_prefs.adBlock); } },
    { "strip", &Prefs::stripTracking, nullptr },
    { "https", &Prefs::httpsOnly, nullptr },
    { "trackers", &Prefs::hideFromTrackers, [] { TrackingProtectionApply(); } },
    { "dangerous", &Prefs::dangerousSites, [] { DangerousSitesSetEnabled(g_prefs.dangerousSites); } },
};

// (and one line: it goes into the settings file)
bool IsWeb(const std::string& url) {
    return (url.compare(0, 7, "http://") == 0 || url.compare(0, 8, "https://") == 0) &&
        std::none_of(url.begin(), url.end(), [](unsigned char c) { return c < 32; });
}

void AddWords(SyncValues& to, const std::vector<SearchKeyword>& words) {
    for (const SearchKeyword& k : words) {
        std::string url = ToUtf8(k.url);
        if (url.find("%s") == std::string::npos) url += "%s";
        to["word:" + ToUtf8(k.key)] = ToUtf8(k.name) + "\n" + url;
    }
}

} // namespace

SyncValues SyncChoicesNow() {
    SyncValues v;
    v["search"] = ToUtf8(g_searchEngine);
    for (const Switch& s : kSwitches) v[s.key] = g_prefs.*s.pref ? "1" : "0";
    const auto& languages = TranslateLanguages();
    v["translate"] = g_prefs.translateTarget > 0 && g_prefs.translateTarget < (int)languages.size() ? languages[g_prefs.translateTarget].google : "";
    for (const std::wstring& site : AdBlockAllowedSites()) v["ads:" + ToUtf8(site)] = "0";
    AddWords(v, SearchKeywords());
    return v;
}

SyncValues SyncChoicesUsual() {
    SyncValues v;
    v["search"] = "https://duckduckgo.com/?q=";
    for (const Switch& s : kSwitches) v[s.key] = Prefs().*s.pref ? "1" : "0";
    v["translate"] = "";
    AddWords(v, SearchKeywordsUsual());
    return v;
}

void SyncChoicesApply(const SyncValues& set) {
    std::set<std::wstring> sites = AdBlockAllowedSites();
    std::vector<SearchKeyword> words = SearchKeywords();
    bool save = false, wordsChanged = false;
    for (const auto& [key, value] : set) {
        if (key == "search") {
            if (IsWeb(value)) { g_searchEngine = ToWide(value); save = true; }
        } else if (key == "translate") {
            const auto& languages = TranslateLanguages();
            for (int i = 0; i < (int)languages.size(); ++i)
                if (value == (i ? languages[i].google : "")) { g_prefs.translateTarget = i; save = true; }
        } else if (key.compare(0, 4, "ads:") == 0) {
            const std::wstring site = ToWide(key.substr(4));
            if (site.empty() || site.find_first_of(L" /\\\"'\n\r\t") != std::wstring::npos) continue;
            if (value == "0") sites.insert(site); else sites.erase(site);
        } else if (key.compare(0, 5, "word:") == 0) {
            const std::wstring word = ToWide(key.substr(5));
            auto at = std::find_if(words.begin(), words.end(), [&](auto& k) { return k.key == word; });
            const size_t line = value.find('\n');
            if (value.empty()) {
                if (at != words.end()) { words.erase(at); wordsChanged = true; }
            } else if (line != std::string::npos && IsWeb(value.substr(line + 1))) {
                SearchKeyword k { word, ToWide(value.substr(0, line)), ToWide(value.substr(line + 1)) };
                if (at != words.end()) *at = k; else words.push_back(k);
                wordsChanged = true;
            }
        } else {
            for (const Switch& s : kSwitches) {
                if (key != s.key || (value != "0" && value != "1") || g_prefs.*s.pref == (value == "1")) continue;
                g_prefs.*s.pref = value == "1";
                if (s.changed) s.changed();
                save = true;
            }
        }
    }
    AdBlockSetAllowedSites(sites);
    if (wordsChanged) SearchKeywordsSet(words);
    if (save) SaveSettings();
}
