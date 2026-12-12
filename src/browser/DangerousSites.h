// Lyra - the list of deceptive (phishing) sites, for the warning in browser/SiteWarnings.cpp.
//
// The active phishing domains of Phishing.Database (github.com/Phishing-Database, MIT license) are
// downloaded to this computer twice a day; addresses are checked against it here and never sent
// anywhere. Only 64-bit hashes of the names are kept in memory (about 4 MB for 500,000 sites).
// LYRA_DANGER_LIST=<file> uses that file instead and downloads nothing (tests).
#pragma once

#include "common/Platform.h"
#include <string>

void DangerousSitesInit();                 // loads the saved list and keeps it up to date in the background
void DangerousSitesShutdown();
bool DangerousSiteIs(const std::wstring& host);   // the host or a parent domain of it is on the list
void DangerousSitesSetEnabled(bool enabled);      // Settings > Privacy and Security
void DangerousSitesUpdateNow();
std::wstring DangerousSitesStatus();       // for Settings: how many sites, from when
