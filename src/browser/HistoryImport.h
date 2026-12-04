// Lyra — импорт истории из Chrome, Edge, Яндекс Браузера, Brave, Opera, Vivaldi и Firefox.
#pragma once

#include "common/Platform.h"

#include <string>
#include <utility>
#include <vector>

// The browsers on this PC whose history can be read, as (key, name).
std::vector<std::pair<std::wstring, std::wstring>> HistoryImporters();
// Reads the browser's history (its newest 10 000 addresses of the last half year) into Lyra's.
// Returns how many addresses were new, -1 if it could not be read.
int HistoryImportFrom(const std::wstring& key);
void HistoryImportTestHook();               // LYRA_TEST_HISTORYIMPORT=<key> (tests)
