// Lyra — шрифты интерфейса: для китайского, японского и корейского текста свой шрифт.
#include "ui/Fonts.h"
#include "common/Platform.h"

#include <mutex>
#include <tuple>

namespace {

enum class Script { None, Han, Kana, Hangul };

Script ScriptOf(const WCHAR* s, INT length) {
    Script found = Script::None;
    for (INT i = 0; length < 0 ? s[i] != 0 : i < length; ++i) {
        const unsigned c = s[i];
        if (c < 0x1100) continue;                                    // (nearly all text ends here)
        if ((c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F)) return Script::Hangul;
        if ((c >= 0x3041 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF66 && c <= 0xFF9D)) return Script::Kana;
        if ((c >= 0x2E80 && c <= 0x2FDF) || (c >= 0x3000 && c <= 0x303F) || (c >= 0x3100 && c <= 0x312F) || (c >= 0x3400 && c <= 0x9FFF)
            || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0xD840 && c <= 0xD88F)) found = Script::Han;
    }
    return found;
}

// The interface font of a language, null for the ones Segoe UI covers.
const wchar_t* FamilyOf(LANGID lang) {
    switch (PRIMARYLANGID(lang)) {
    case LANG_JAPANESE: return L"Yu Gothic UI";
    case LANG_KOREAN: return L"Malgun Gothic";
    case LANG_CHINESE: {
        const WORD sub = SUBLANGID(lang);
        const bool traditional = sub == SUBLANG_CHINESE_TRADITIONAL || sub == SUBLANG_CHINESE_HONGKONG || sub == SUBLANG_CHINESE_MACAU;
        return traditional ? L"Microsoft JhengHei UI" : L"Microsoft YaHei UI";
    }
    default: return nullptr;
    }
}

// What the user reads or types: Windows' language, its regional settings, the keyboards. Null: none of these languages.
const wchar_t* UserFamily() {
    static const wchar_t* family = [] {
        if (const wchar_t* f = FamilyOf(GetUserDefaultUILanguage())) return f;
        if (const wchar_t* f = FamilyOf(GetUserDefaultLangID())) return f;
        HKL list[32] = {};
        const int n = GetKeyboardLayoutList(32, list);
        for (int i = 0; i < n; ++i) if (const wchar_t* f = FamilyOf(LOWORD((DWORD_PTR)list[i]))) return f;
        return (const wchar_t*)nullptr;
    }();
    return family;
}

// Characters that Chinese and Japanese share are drawn as the user knows them.
const wchar_t* FamilyFor(Script script) {
    if (script == Script::Kana) return L"Yu Gothic UI";
    if (script == Script::Hangul) return L"Malgun Gothic";
    return UserFamily() ? UserFamily() : L"Microsoft YaHei UI";
}

// Whether a font family has these characters itself (a layout may name any font).
bool FamilyCovers(const WCHAR* family, Script script) {
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT f = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, family);
    HGDIOBJ old = SelectObject(dc, f);
    const wchar_t* sample = script == Script::Hangul ? L"\uAC00" : script == Script::Kana ? L"\u3042" : L"\u4E2D";
    WORD glyph = 0xFFFF;
    const bool covers = GetGlyphIndicesW(dc, sample, 1, &glyph, GGI_MARK_NONEXISTING_GLYPHS) == 1 && glyph != 0xFFFF;
    SelectObject(dc, old);
    DeleteObject(f);
    DeleteDC(dc);
    return covers;
}

}  // namespace

const Font* FontForText(const WCHAR* text, INT length, const Font* font) {
    if (!text || !font) return font;
    const Script script = ScriptOf(text, length);
    if (script == Script::None) return font;
    FontFamily own;
    WCHAR name[LF_FACESIZE] = {};
    if (font->GetFamily(&own) != Ok || own.GetFamilyName(name) != Ok) return font;

    // Kept for good (there are few sizes), and not freed at the end: GDI+ is gone by then.
    static std::mutex lock;
    static auto& covers = *new std::map<std::pair<std::wstring, Script>, bool>;
    static auto& fonts = *new std::map<std::tuple<const wchar_t*, REAL, INT, INT, DWORD>, std::unique_ptr<Font>>;
    std::lock_guard<std::mutex> hold(lock);
    const auto known = covers.find({ name, script });
    if (known != covers.end() ? known->second : (covers[{ name, script }] = FamilyCovers(name, script))) return font;
    const wchar_t* family = FamilyFor(script);
    // (per thread: GDI+ refuses an object that another thread is using)
    // Not in bold when small: the strokes of a character run together (the title of the open tab at 100 %).
    const INT style = font->GetUnit() == UnitPixel && font->GetSize() < 17 ? font->GetStyle() & ~FontStyleBold : font->GetStyle();
    auto& other = fonts[{ family, font->GetSize(), style, (INT)font->GetUnit(), GetCurrentThreadId() }];
    if (!other) other = std::make_unique<Font>(family, font->GetSize(), style, font->GetUnit());
    return other->IsAvailable() ? other.get() : font;
}

bool EditFontWantsCjk(const std::wstring& text) { return UserFamily() || ScriptOf(text.c_str(), (INT)text.size()) != Script::None; }

HFONT MakeEditFont(float px, const wchar_t* family, const std::wstring& text, bool* cjk) {
    const Script script = ScriptOf(text.c_str(), (INT)text.size());
    const bool other = EditFontWantsCjk(text) && !FamilyCovers(family, script == Script::None ? Script::Han : script);
    if (cjk) *cjk = other;
    return CreateFontW(-(int)std::round(px), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, other ? FamilyFor(script) : family);
}
