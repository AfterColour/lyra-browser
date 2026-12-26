// Lyra — ключи поиска в адресной строке: «yt котики» ищет на YouTube, «w Москва» в Википедии.
#include "core/SearchKeywords.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"

#include <fstream>

namespace {

std::vector<SearchKeyword> s_list;
bool s_loaded = false;

std::wstring File() { return g_settingsDir + L"\\keywords.tsv"; }

std::vector<SearchKeyword> Defaults() {
    const std::wstring code = ToWide(UiLangCode());
    return {
        { L"yt", L"YouTube", L"https://www.youtube.com/results?search_query=" },
        { L"w", Tr(L"Wikipedia", L"Википедия"), L"https://" + code + L".wikipedia.org/w/index.php?search=" },
        { L"gh", L"GitHub", L"https://github.com/search?q=" },
        { L"maps", Tr(L"Maps", L"Карты"), L"https://www.google.com/maps/search/" },
        { L"tr", Tr(L"Translate", L"Переводчик"),
          L"https://translate.google.com/?sl=auto&tl=" + (code == L"zh" ? std::wstring(L"zh-CN") : code) + L"&text=" },
        { L"rd", L"Reddit", L"https://www.reddit.com/search/?q=" },
        { L"img", Tr(L"Images", L"Картинки"), L"https://www.bing.com/images/search?q=" },
    };
}

void Load() {
    if (s_loaded) return;
    s_loaded = true;
    std::ifstream f(File(), std::ios::binary);
    if (!f) { s_list = Defaults(); return; }
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t a = line.find('\t');
        const size_t b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (a == std::string::npos || b == std::string::npos || a == 0) continue;
        SearchKeyword k { ToWide(line.substr(0, a)), ToWide(line.substr(a + 1, b - a - 1)), ToWide(line.substr(b + 1)) };
        if (!k.url.empty()) s_list.push_back(std::move(k));
    }
}

void Save() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (const SearchKeyword& k : s_list)
            f << ToUtf8(k.key) << '\t' << ToUtf8(k.name) << '\t' << ToUtf8(k.url) << '\n';
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::wstring Clean(const std::wstring& s) {      // no tabs or line breaks in the file's fields
    std::wstring out;
    for (wchar_t c : s) out += (c == L'\t' || c == L'\r' || c == L'\n') ? L' ' : c;
    return TrimWs(out);
}

} // namespace

const std::vector<SearchKeyword>& SearchKeywords() {
    Load();
    return s_list;
}

void SearchKeywordsSet(const std::vector<SearchKeyword>& list) {
    Load();
    s_list.clear();
    for (const SearchKeyword& k : list) {
        SearchKeyword c { Clean(k.key), Clean(k.name), Clean(k.url) };
        if (c.key.find(L' ') != std::wstring::npos) c.key.resize(c.key.find(L' '));   // one word
        if (c.key.empty() || c.url.empty()) continue;
        if (c.url.find(L"://") == std::wstring::npos) c.url = L"https://" + c.url;
        if (c.name.empty()) c.name = c.key;
        s_list.push_back(std::move(c));
    }
    Save();
}

std::vector<SearchKeyword> SearchKeywordsUsual() { return Defaults(); }

void SearchKeywordsReset() {
    s_loaded = true;
    s_list = Defaults();
    DeleteFileW(File().c_str());
}

const SearchKeyword* SearchKeywordMatch(const std::wstring& text, std::wstring* query) {
    const std::wstring s = TrimWs(text);
    const size_t space = s.find(L' ');
    if (space == std::wstring::npos) return nullptr;
    const std::wstring key = s.substr(0, space);
    const std::wstring rest = TrimWs(s.substr(space + 1));
    if (rest.empty()) return nullptr;
    for (const SearchKeyword& k : SearchKeywords()) {
        if (_wcsicmp(k.key.c_str(), key.c_str()) == 0) {
            if (query) *query = rest;
            return &k;
        }
    }
    return nullptr;
}

std::string SearchKeywordUrl(const SearchKeyword& k, const std::wstring& query) {
    const std::string url = ToUtf8(k.url), q = UrlEncode(ToUtf8(query));
    const size_t p = url.find("%s");
    if (p == std::string::npos) return url + q;
    return url.substr(0, p) + q + url.substr(p + 2);
}
