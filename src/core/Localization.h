// Lyra — язык интерфейса: английский, русский и ещё десять языков из каталогов resources\lang.
#pragma once

#include "common/Platform.h"
#include <string>

// The interface languages, in the order of Settings > General > Language (after "As in Windows").
// The setting stores 0 for "as in Windows" and index + 1 for a language, so 1 = English and
// 2 = Russian stay what they were when Lyra had only those two.
struct UiLang { const char* code; const wchar_t* name; };
extern const UiLang kUiLangs[];
extern const int kUiLangCount;

int UiLanguage();               // index into kUiLangs: the setting, or Windows' language if Lyra has it
const char* UiLangCode();       // "en", "ru", "uk", "de", ...
bool UiRussian();               // for what depends on Russia rather than on words (search engines, sites)

// The string for the interface language. English and Russian are written at the call; the other
// languages come from resources\lang\<code>.js, looked up by the English text (or by English and
// Russian together where one English text has two meanings). A missing string stays English.
const wchar_t* Tr(const wchar_t* en, const wchar_t* ru);

// "3 pages": the number and the word in the form the language wants for it. The other languages
// look up "#" + enN in their catalog: an object of CLDR plural forms ("one", "few", "many", "other").
std::wstring TrPlural(int n, const wchar_t* en1, const wchar_t* enN, const wchar_t* ru1, const wchar_t* ru2, const wchar_t* ru5);

// `text` with every "{name}" replaced by `value`: Fill(Tr(L"{n} min left", L"осталось {n} мин"), L"{n}", ...).
std::wstring Fill(std::wstring text, const wchar_t* name, const std::wstring& value);

// What Lyra's pages need for their language: "ui=<code>&sysui=<Windows' code>&langdir=<file URL
// of resources/lang/>" (the pages load <langdir><code>.js for the languages after Russian).
std::wstring L10nParams();
std::wstring L10nDirUrl();
// The catalog of the interface language as JSON ("{}" for English and Russian), for a page that
// cannot load scripts from files (the reader's content security policy).
std::string L10nCatalogJson();

// The decimal separator of the interface language (',' in most of Europe).
wchar_t UiDecimalSeparator();

// The Windows locale name of the interface language ("de-DE"), for date formatting.
const wchar_t* UiLocaleName();
