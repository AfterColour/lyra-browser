// Lyra - the settings page of the synchronization (sync/Sync.h): its rows change with every step of turning it on.
#pragma once

#include "ui/settings/SettingsModel.h"

void SyncPageRows(SPage& p);
std::wstring SyncPageJson();                          // what settings.html draws itself: the code, the QR code, the number
void SyncPageCommand(const std::wstring& what);       // its buttons: copy, save, yes, no
