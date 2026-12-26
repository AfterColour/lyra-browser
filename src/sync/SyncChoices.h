// Lyra - synchronization: the settings that are the same on all devices, as the text that travels.
//
// "search", the address of the search engine; "ads", "strip", "https", "trackers", "dangerous": "1" or "0";
// "translate", the language to translate into, or "" for Lyra's own; "ads:<site>": "0" where nothing is
// blocked; "word:<keyword>": the name and the address with %s, a line each. SyncChoices.kt has the same.
#pragma once

#include "sync/SyncMerge.h"

SyncValues SyncChoicesNow();
SyncValues SyncChoicesUsual();
void SyncChoicesApply(const SyncValues& set);      // what makes no sense here is left out
