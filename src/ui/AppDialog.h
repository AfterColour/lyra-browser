// Lyra — «Сделать приложением»: имя, значок и ярлыки сайта, который станет приложением.
#pragma once

#include "common/Platform.h"

// The page of the tab as an app (browser/WebApps): a panel with the site's icon, the name to edit and
// where the shortcuts go. "Create" makes the app and opens its window. If the site is an app already,
// that one opens.
void AppDialogShow(unsigned long long tabId);
void AppDialogShowActive();              // the command palette
void AppDialogClose();
// Asks whether to remove the app and does so.
void WebAppAskRemove(HWND owner, const std::wstring& appId);
