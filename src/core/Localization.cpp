// Lyra — язык интерфейса: английский, русский и ещё десять языков из каталогов resources\lang.
#include "core/Localization.h"
#include "app/Log.h"
#include "core/Json.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>

const UiLang kUiLangs[] = {
    { "en", L"English" }, { "ru", L"\x0420\x0443\x0441\x0441\x043A\x0438\x0439" },
    { "uk", L"\x0423\x043A\x0440\x0430\x0457\x043D\x0441\x044C\x043A\x0430" }, { "de", L"Deutsch" },
    { "fr", L"Fran\x00E7" L"ais" }, { "es", L"Espa\x00F1ol" }, { "pt", L"Portugu\x00EAs" }, { "it", L"Italiano" },
    { "pl", L"Polski" }, { "tr", L"T\x00FCrk\x00E7" L"e" }, { "ja", L"\x65E5\x672C\x8A9E" }, { "zh", L"\x7B80\x4F53\x4E2D\x6587" },
};
const int kUiLangCount = (int)(sizeof(kUiLangs) / sizeof(kUiLangs[0]));

static int SystemLanguage() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_RUSSIAN: return 1;
    case LANG_UKRAINIAN: return 2;
    case LANG_GERMAN: return 3;
    case LANG_FRENCH: return 4;
    case LANG_SPANISH: return 5;
    case LANG_PORTUGUESE: return 6;
    case LANG_ITALIAN: return 7;
    case LANG_POLISH: return 8;
    case LANG_TURKISH: return 9;
    case LANG_JAPANESE: return 10;
    case LANG_CHINESE: return 11;
    default: return 0;
    }
}

int UiLanguage() {
    const int v = g_prefs.language;
    if (v >= 1 && v <= kUiLangCount) return v - 1;
    static const int system = SystemLanguage();
    return system;
}

const char* UiLangCode() { return kUiLangs[UiLanguage()].code; }
bool UiRussian() { return UiLanguage() == 1; }

namespace {
// One language's catalog: its strings by key, and the answers already given by the pointers of
// the call's English and Russian literals (the same pair is asked for on every paint).
struct Catalog {
    std::unordered_map<std::wstring, std::wstring> strings;
    std::map<std::string, std::map<std::string, std::wstring>> plurals;   // "#pages" -> form -> word
    std::unordered_map<const wchar_t*, std::unordered_map<const wchar_t*, const wchar_t*>> byPointer;
};

std::wstring CatalogPath(const char* code) {
    std::wstring path = StartPagePath();                 // <Lyra>\resources\start.html
    path.resize(path.find_last_of(L'\\') + 1);
    return path + L"lang\\" + ToWide(code) + L".js";
}

// resources\lang\<code>.js is `window.LYRA_L10N = { "English": "translation", ... };` so the
// pages can load it as a script; the object between the first "{" and the last "}" is JSON.
Catalog* LoadCatalog(int lang) {
    static std::unique_ptr<Catalog> loaded[16];
    if (loaded[lang]) return loaded[lang].get();
    loaded[lang] = std::make_unique<Catalog>();
    Catalog& c = *loaded[lang];
    std::ifstream f(CatalogPath(kUiLangs[lang].code), std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    const size_t a = text.find('{'), b = text.rfind('}');
    JsonValue root;
    std::string error;
    if (a == std::string::npos || b == std::string::npos || b < a || !JsonParse(text.substr(a, b - a + 1), root, &error) || !root.isObject()) {
        Log("language %s: no catalog (%s)", kUiLangs[lang].code, error.c_str());
        return &c;
    }
    for (const auto& [key, value] : root.members) {
        if (value.isString()) c.strings[ToWide(key)] = ToWide(value.s);
        else if (value.isObject() && !key.empty() && key[0] == '#')
            for (const auto& [form, word] : value.members) if (word.isString()) c.plurals[key][form] = ToWide(word.s);
    }
    return &c;
}

// CLDR's plural category of n for the languages Lyra has.
const char* PluralForm(const char* code, int n) {
    const std::string l = code;
    const int n10 = n % 10, n100 = n % 100;
    if (l == "ja" || l == "zh") return "other";
    if (l == "uk" || l == "ru") return n10 == 1 && n100 != 11 ? "one" : n10 >= 2 && n10 <= 4 && (n100 < 12 || n100 > 14) ? "few" : "many";
    if (l == "pl") return n == 1 ? "one" : n10 >= 2 && n10 <= 4 && (n100 < 12 || n100 > 14) ? "few" : "many";
    if (l == "fr" || l == "pt") return n == 0 || n == 1 ? "one" : "other";
    return n == 1 ? "one" : "other";
}
}

static std::mutex s_lock;   // a few strings are asked for from worker threads (downloads, updates)

const wchar_t* Tr(const wchar_t* en, const wchar_t* ru) {
    const int lang = UiLanguage();
    if (lang == 0) return en;
    if (lang == 1) return ru;
    std::lock_guard<std::mutex> hold(s_lock);
    Catalog* c = LoadCatalog(lang);
    auto& slot = c->byPointer[en][ru];
    if (!slot) {
        auto it = c->strings.find(std::wstring(en) + L'\x1F' + ru);   // an English text with two meanings
        if (it == c->strings.end()) it = c->strings.find(en);
        slot = it != c->strings.end() && !it->second.empty() ? it->second.c_str() : en;
    }
    return slot;
}

std::wstring TrPlural(int n, const wchar_t* en1, const wchar_t* enN, const wchar_t* ru1, const wchar_t* ru2, const wchar_t* ru5) {
    const int lang = UiLanguage();
    const std::wstring num = std::to_wstring(n) + L" ";
    if (lang == 0) return num + (n == 1 ? en1 : enN);
    const char* form = PluralForm(UiLangCode(), n);
    if (lang == 1) return num + (!strcmp(form, "one") ? ru1 : !strcmp(form, "few") ? ru2 : ru5);
    std::lock_guard<std::mutex> hold(s_lock);
    Catalog* c = LoadCatalog(lang);
    auto it = c->plurals.find("#" + ToUtf8(enN));
    if (it != c->plurals.end()) {
        auto w = it->second.find(form);
        if (w == it->second.end()) w = it->second.find("other");
        if (w != it->second.end()) return num + w->second;
    }
    return num + (n == 1 ? en1 : enN);
}

std::wstring L10nDirUrl() {
    static const std::wstring url = [] {
        std::wstring dir = CatalogPath("en");
        dir.resize(dir.find_last_of(L'\\') + 1);
        wchar_t buf[2084] = {};
        DWORD len = ARRAYSIZE(buf);
        return SUCCEEDED(UrlCreateFromPathW(dir.c_str(), buf, &len, 0)) ? std::wstring(buf) : std::wstring();
    }();
    return url;
}

std::string L10nCatalogJson() {
    const int lang = UiLanguage();
    if (lang <= 1) return "{}";
    std::ifstream f(CatalogPath(kUiLangs[lang].code), std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    const size_t a = text.find('{'), b = text.rfind('}');
    return a == std::string::npos || b == std::string::npos || b < a ? std::string("{}") : text.substr(a, b - a + 1);
}

std::wstring L10nParams() {
    static const int system = SystemLanguage();
    return L"ui=" + ToWide(UiLangCode()) + L"&sysui=" + ToWide(kUiLangs[system].code) +
           L"&langdir=" + ToWide(UrlEncode(ToUtf8(L10nDirUrl())));
}

std::wstring Fill(std::wstring text, const wchar_t* name, const std::wstring& value) {
    const size_t len = wcslen(name);
    for (size_t at = text.find(name); at != std::wstring::npos; at = text.find(name, at + value.size())) text.replace(at, len, value);
    return text;
}

wchar_t UiDecimalSeparator() {
    const std::string l = UiLangCode();
    return l == "en" || l == "ja" || l == "zh" ? L'.' : L',';
}

const wchar_t* UiLocaleName() {
    static const wchar_t* const kNames[] = { L"en-US", L"ru-RU", L"uk-UA", L"de-DE", L"fr-FR", L"es-ES",
                                             L"pt-BR", L"it-IT", L"pl-PL", L"tr-TR", L"ja-JP", L"zh-CN" };
    const std::string code = UiLangCode();
    for (int i = 0; i < kUiLangCount && i < (int)ARRAYSIZE(kNames); ++i)
        if (code == kUiLangs[i].code) return kNames[i];
    return kNames[0];
}
