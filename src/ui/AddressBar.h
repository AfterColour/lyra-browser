// Lyra — поле ввода адреса.
#pragma once

#include "common/Platform.h"

extern HWND g_urlEdit;
extern WNDPROC g_oldEditProc;
extern HFONT g_editFont;
extern bool g_editCjk;               // g_editFont is the one for Chinese, Japanese or Korean text
extern HBRUSH g_editBrush;
extern int g_editTextH;

bool IsEditing();
void PositionEdit();
// Everything is selected, or with `click` (client coordinates) the caret stands there.
void ShowUrlEdit(const POINT* click = nullptr);
std::wstring CopiedUrl(const std::wstring& url);     // an address as Lyra puts it on the clipboard (Settings > Address Bar)
std::wstring WithoutScript(std::wstring pasted);    // pasted text without "javascript:" before it (a setting)
LRESULT CALLBACK UrlEditProc(HWND h, UINT msg, WPARAM w, LPARAM l);
void PasteAndGo();   // the clipboard's text into the field, and go (a search when it is not an address)
