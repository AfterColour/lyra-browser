// Lyra — ключи поиска в адресной строке: «yt котики» ищет на YouTube, «w Москва» в Википедии.
#pragma once

#include "common/Platform.h"

// A keyword, a space and a query searches that site instead of the default search engine.
// The list is in keywords.tsv (UTF-8, "<key>\t<name>\t<address>" per line), edited in
// Settings > Search; until the user changes it, a built-in list is used. "%s" in the address
// marks where the query goes; without it the query is added to the end.
struct SearchKeyword { std::wstring key, name, url; };

const std::vector<SearchKeyword>& SearchKeywords();
void SearchKeywordsSet(const std::vector<SearchKeyword>& list);   // saves
std::vector<SearchKeyword> SearchKeywordsUsual();               // the built-in list
void SearchKeywordsReset();                                         // back to the built-in list
// "yt cats" -> the YouTube keyword and "cats"; nullptr when the text does not start with a
// keyword and a space, or nothing follows it.
const SearchKeyword* SearchKeywordMatch(const std::wstring& text, std::wstring* query);
std::string SearchKeywordUrl(const SearchKeyword& k, const std::wstring& query);
