// Lyra — история посещений: запись, поиск, часто посещаемые сайты, сохранение на диск.
#pragma once

#include "common/Platform.h"

// One address the user has been to. Lyra keeps the last visit and a visit count per address
// in %LOCALAPPDATA%\Lyra\history.tsv.
struct HistoryEntry {
    std::wstring url, title;
    long long lastVisit = 0;    // Unix time, milliseconds
    int visits = 0;
    std::string from;           // the device of the last visit, when the synchronization brought it (sync/SyncHistory.h)
};

void HistoryLoad();
void HistorySave();                         // writes only when something changed
void HistorySaveSoon();                     // main window timer: saves every ~30 s while changed

// A page was opened (`title` may still be empty) / got its title.
void HistoryVisit(const std::wstring& url, const std::wstring& title);
void HistorySetTitle(const std::wstring& url, const std::wstring& title);
bool HistoryRecordable(const std::wstring& url);

// Visits from another browser (browser/HistoryImport): merged by address, older than half a year
// left out. Returns how many addresses were new.
int HistoryAddImported(const std::vector<HistoryEntry>& list);

void HistoryRemove(const std::wstring& url);
// Removes visits newer than `sinceMs` (Unix ms); 0 clears everything.
void HistoryClearSince(long long sinceMs);
long long NowUnixMs();

// For the synchronization. While removals are tracked, each leaves a mark for the other devices; off forgets them.
struct SyncHistory;
void HistoryTrackRemovals(bool on);
unsigned HistoryVersion();                  // changes with the history
unsigned HistoryRemovals();                 // changes when the user removes something, while tracked
SyncHistory HistoryForSync();
void HistoryFromSync(const SyncHistory& h);
void HistorySetPublished(long long base);

// Newest first.
std::vector<HistoryEntry> HistoryNewest(size_t max);
// Address bar suggestions for `text`, best first.
std::vector<HistoryEntry> HistoryMatch(const std::wstring& text, size_t max);
// Most visited sites (one per site, the site's address), for the start page.
std::vector<HistoryEntry> HistoryTopSites(size_t max);
