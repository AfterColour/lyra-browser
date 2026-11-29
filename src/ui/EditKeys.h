// Lyra — привычные сочетания Windows в однострочных полях ввода (Ctrl+Backspace и др.).
#pragma once

#include "common/Platform.h"

// The plain EDIT control of Windows types a box character (0x7F) on Ctrl+Backspace and knows
// nothing of Ctrl+Delete. A message hook on the UI thread (every message loop, dialogs too)
// handles the keys before TranslateMessage: in any EDIT of Lyra (the address field, find,
// Ctrl+K, bookmark and tab group names, dialogs)
//   Ctrl+Backspace  deletes the word before the caret (or the selection),
//   Ctrl+Delete     deletes the word after the caret (or the selection),
//   Ctrl+A          selects everything.
// A "word" is a run of letters and digits or a run of other signs, so in an address
// "example.com/path" goes away in parts: "path", "/", "com", ".". Undo (Ctrl+Z) brings it back.
void EditKeysInit();               // on the UI thread, once
