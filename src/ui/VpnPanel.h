// Lyra — панель VPN под кнопкой: включить, выбрать сервер, добавить новый.
#pragma once

#include "common/Platform.h"

void VpnPanelToggle();                   // the toolbar button
void VpnPanelShow();                     // in the current window, also when a server's file was downloaded
void VpnToggle();                        // the command: on or off; without servers it opens the panel
void VpnPanelClose();
bool VpnPanelVisible();
Color VpnRed();                          // a lost connection
Color VpnGreen();                        // a working one
void VpnPanelChanged();                  // the state of the VPN or the list changed: every open panel
