// Lyra — команды браузера, горячие клавиши и меню «Ещё».
#pragma once

#include "common/Platform.h"

void SetZoom(double z);
void GoBack();
void GoForward();
void ReloadActive(bool stopIfLoading);
void RunCommand(int cmd);
void ShowMoreMenu();
bool HandleShortcut(const MSG& m);
// The same keys pressed in a page of another engine (browser/EdgeTabs).
bool LyraKeyIs(bool ctrl, bool alt, bool shift, WPARAM key);
bool RunLyraKey(bool ctrl, bool alt, bool shift, WPARAM key);
void CopyToClipboard(const std::wstring& s);
