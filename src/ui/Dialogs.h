// Lyra — модальные окна: сообщения, вопросы, ввод текста, выбор файлов.
#pragma once

#include "common/Platform.h"

extern int g_modalDepth;

struct ModalScope {
    ModalScope()  { ++g_modalDepth; }
    ~ModalScope() { --g_modalDepth; }
};

// A message or a question in Lyra's own window (ui/MessageDialog.cpp): the parameters and the answer of
// MessageBoxW, which stays for what can happen before Lyra has a window. The owner waits for the answer.
int MessageDialog(HWND owner, const wchar_t* text, const wchar_t* title, UINT flags);

// The same with a field to type into.
struct PromptState { std::wstring message, value; bool ok = false; };

bool PromptDialog(HWND owner, const std::wstring& title, PromptState& st);

// The Windows Open / Save As dialogs for one kind of file ("" when cancelled).
// spec: "*.html;*.htm"; defaultExt: "html" (Save As adds it).
std::wstring PickOpenFile(HWND owner, const wchar_t* title, const wchar_t* typeName, const wchar_t* spec);
std::wstring PickFolder(HWND owner, const wchar_t* title);
std::wstring PickSaveFile(HWND owner, const wchar_t* title, const std::wstring& fileName,
                          const wchar_t* typeName, const wchar_t* spec, const wchar_t* defaultExt);

// A password or a code on the clipboard: not for its history (Win+V), other devices or programs that watch it.
void CopySecret(HWND owner, const std::wstring& text);
