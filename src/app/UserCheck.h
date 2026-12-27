// Lyra - "is it you?": Windows Hello (face, fingerprint, PIN) before passwords are shown or copied.
#pragma once

#include "common/Platform.h"

// Asks over `owner` and then runs `then` on the main thread; when it is refused nothing happens. Where
// Windows Hello is not set up there is nothing to ask with, and `then` runs at once. After a good answer
// it does not ask again for a minute.
void ConfirmUser(HWND owner, const std::wstring& why, std::function<void()> then);
void UserCheckDone(LPARAM lp);        // WM_APP_USER_CHECK
