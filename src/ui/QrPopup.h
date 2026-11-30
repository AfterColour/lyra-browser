// Lyra - the open page's address as a QR code, to open it on a phone.
#pragma once

#include "common/Platform.h"

// A small window under the "More" button with the code, the address and Copy / Save buttons.
// It closes when it loses the focus or on Esc. A second call closes it.
void QrPopupShow();
bool QrPopupCanShow();               // the active tab has an address worth sharing
