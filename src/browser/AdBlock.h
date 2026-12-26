// Lyra — блокировка рекламы и трекеров: списки EasyList, перевод в правила WebKit (Content Blockers).
#pragma once

#include <set>
#include <string>

#include "common/Platform.h"

struct Tab;

// WebKit's content blockers do the blocking (compiled rule lists, matched in the web process
// without running any script). Lyra downloads the filter lists sites like uBlock and AdBlock use
// (EasyList, EasyPrivacy, RU AdList), turns them into WebKit's JSON rules and compiles them;
// compiled lists are kept on disk and loaded at once on the next start.

void AdBlockInit();                          // after g_context: loads compiled lists, updates in the background
void AdBlockShutdown();
WKUserContentControllerRef AdBlockUserContentController();   // for new page configurations
// Every script Lyra injects into pages goes through here (document start). The list is rebuilt
// when blocking is switched or a site allowed, since YouTube's ads are handled by a script too.
void AdBlockAddUserScript(const char* source, bool mainFrameOnly);
// A user script that can be replaced: the same key replaces it, an empty source removes it.
void AdBlockSetUserScript(const char* key, const std::string& source, bool mainFrameOnly);
// Extensions add their content scripts (in worlds of their own) each time the list is rebuilt.
void AdBlockSetExtraUserScripts(void (*add)(WKUserContentControllerRef));
void AdBlockRefreshUserScripts();
// Extensions' network rules (declarativeNetRequest, as WebKit JSON from browser/ExtensionDnr.cpp):
// compiled into the same store, kept until the rules change, and on whatever Settings > Ad
// blocking says. Empty json: the extension's list goes. `fallback` is compiled if `json` fails.
void AdBlockSetExtensionRules(const std::wstring& extId, std::string json, std::string fallback, unsigned long long hash = 0);
// An address pattern of a filter list or a urlFilter ("||ads.example^") as a WebKit url-filter.
bool AdBlockUrlFilter(const std::string& pattern, std::string& regex);
void AdBlockSetEnabled(bool enabled);        // Settings > Privacy
void AdBlockUpdateNow();                     // download and compile the lists again
void AdBlockListsReady(LPARAM);              // WM_APP_ADBLOCK (main thread)

// Sites where nothing is blocked (by host, subdomains included).
bool AdBlockAllowedOn(const std::wstring& url);   // true = blocking on for this page
void AdBlockSetAllowedOn(const std::wstring& url, bool blocking);
const std::set<std::wstring>& AdBlockAllowedSites();
void AdBlockSetAllowedSites(const std::set<std::wstring>& sites);
// The page (or a frame of it) had requests stopped by rule lists: counted for the tab and, unless it
// is private, in the total of this profile. Only the filter lists count, not the extensions' rules.
void AdBlockCountBlocked(Tab& t, WKArrayRef lists, WKArrayRef notes);
long long AdBlockTotalBlocked();
std::wstring AdBlockStatusText();            // for Settings: when the lists were updated, rule counts
