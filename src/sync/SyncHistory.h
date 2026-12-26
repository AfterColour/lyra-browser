// Lyra - synchronization: how the visited pages of several devices become one history.
//
// Every device publishes the pages whose last visit was its own; what came from another is marked with
// its id and not told again, unless that device is gone. The later visit counts. A removed page leaves
// a mark, a digest of its address and the time, and the others remove theirs up to that time.
// No Windows and no WebKit in here. Lyra for Android has the same in SyncHistory.kt; a change of the
// format or of a rule has to be made in both.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

struct JsonValue;

struct SyncVisit {
    std::string title;
    long long last = 0;                  // Unix ms
    int visits = 0;
    std::string from;                    // the device of the last visit; empty: this one
};

struct SyncHistory {
    std::map<std::string, SyncVisit> pages;          // by address, UTF-8
    // "u<digest>": the page was removed; "r<ms>": all since then were. Up to the time that is the value.
    std::map<std::string, long long> gone;
    long long base = 0;                  // when all pages of this device were published last; 0: they have to be again
};

std::string SyncGoneKey(const std::string& url);
bool SyncIsGone(const SyncHistory& h, const std::string& url, long long last);
// Each true when `h` is another now.
bool SyncHistoryRemove(SyncHistory& h, const std::map<std::string, long long>& gone, long long nowMs);
bool SyncHistoryAdd(SyncHistory& h, const std::string& url, const SyncVisit& visit, long long nowMs);
// The pages of devices that have no part in it any more become those of this one.
bool SyncHistoryAdopt(SyncHistory& h, const std::set<std::string>& devices);

// The visits of this device after `since`.
std::string SyncVisitsToJson(const SyncHistory& h, long long since, size_t* count = nullptr);
std::vector<std::pair<std::string, SyncVisit>> SyncVisitsFromJson(const JsonValue& v, const std::string& from);
std::string SyncGoneToJson(const std::map<std::string, long long>& gone);
std::map<std::string, long long> SyncGoneFromJson(const JsonValue& v);
