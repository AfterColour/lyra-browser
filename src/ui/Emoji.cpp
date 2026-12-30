// Lyra — эмодзи в тексте интерфейса: GDI+ их не умеет, их рисует DirectWrite в цвете.
#include "common/Platform.h"
#include "ui/Emoji.h"

#include <d2d1.h>
#include <dwrite.h>
#include <mutex>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kSpace[] = L"\x2003\x2009\x200B";      // 1.2 em wide; the last one keeps it from counting as trailing blanks
constexpr INT kSpaceWide = 2;
constexpr float kEmojiEm = 1.16f;                        // the widest an emoji may be, in em

bool Regional(unsigned c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }
bool SkinTone(unsigned c) { return c >= 0x1F3FB && c <= 0x1F3FF; }

// Characters that are emoji by themselves. Others (a heart, a sun) are one only before U+FE0F.
bool EmojiAlone(unsigned c) {
    if (c >= 0x1F000) return c <= 0x1FAFF;
    static constexpr struct { unsigned short from, to; } ranges[] = {
        { 0x231A, 0x231B }, { 0x23E9, 0x23EC }, { 0x23F0, 0x23F0 }, { 0x23F3, 0x23F3 }, { 0x25FD, 0x25FE }, { 0x2614, 0x2615 },
        { 0x2648, 0x2653 }, { 0x267F, 0x267F }, { 0x2693, 0x2693 }, { 0x26A1, 0x26A1 }, { 0x26AA, 0x26AB }, { 0x26BD, 0x26BE },
        { 0x26C4, 0x26C5 }, { 0x26CE, 0x26CE }, { 0x26D4, 0x26D4 }, { 0x26EA, 0x26EA }, { 0x26F2, 0x26F3 }, { 0x26F5, 0x26F5 },
        { 0x26FA, 0x26FA }, { 0x26FD, 0x26FD }, { 0x2705, 0x2705 }, { 0x270A, 0x270B }, { 0x2728, 0x2728 }, { 0x274C, 0x274C },
        { 0x274E, 0x274E }, { 0x2753, 0x2755 }, { 0x2757, 0x2757 }, { 0x2795, 0x2797 }, { 0x27B0, 0x27B0 }, { 0x27BF, 0x27BF },
        { 0x2B1B, 0x2B1C }, { 0x2B50, 0x2B50 }, { 0x2B55, 0x2B55 },
    };
    for (const auto& r : ranges) if (c >= r.from && c <= r.to) return true;
    return false;
}

unsigned CodeAt(const std::wstring& s, size_t i, size_t& next) {
    next = i + 1;
    if (IS_HIGH_SURROGATE(s[i]) && next < s.size() && IS_LOW_SURROGATE(s[next])) {
        ++next;
        return 0x10000 + ((s[i] - 0xD800u) << 10) + (s[i + 1] - 0xDC00u);
    }
    return s[i];
}

// The end of the emoji that begins at `i`, or `i` when there is none: with its skin tone, the parts joined
// to it (a family), the second letter of a flag.
size_t EmojiEnd(const std::wstring& s, size_t i) {
    size_t next;
    const unsigned c = CodeAt(s, i, next);
    if ((c >= L'0' && c <= L'9') || c == L'#' || c == L'*') {                   // a keycap
        const size_t cap = next < s.size() && s[next] == 0xFE0F ? next + 1 : next;
        return cap < s.size() && s[cap] == 0x20E3 ? cap + 1 : i;
    }
    if (Regional(c)) {
        size_t after;
        return next < s.size() && Regional(CodeAt(s, next, after)) ? after : next;
    }
    const bool shown = next < s.size() && s[next] == 0xFE0F;
    if (c < 0xA9 || !(shown || (EmojiAlone(c) && !(next < s.size() && s[next] == 0xFE0E)))) return i;
    size_t end = next;
    while (end < s.size()) {
        size_t after;
        const unsigned d = CodeAt(s, end, after);
        if (d == 0xFE0F || SkinTone(d) || d == 0x20E3 || (d >= 0xE0020 && d <= 0xE007F)) end = after;
        else if (d == 0x200D && after < s.size() && CodeAt(s, after, after) >= 0x2190) end = after;
        else break;
    }
    return end;
}

struct Drawing {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1DCRenderTarget> target;
    bool ok = false;
    Drawing() {                          // (loaded only when the first emoji appears)
        const HMODULE a = LoadLibraryExW(L"d2d1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE b = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto makeD2d = a ? (HRESULT(WINAPI*)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**))(void*)GetProcAddress(a, "D2D1CreateFactory") : nullptr;
        const auto makeDwrite = b ? (HRESULT(WINAPI*)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**))(void*)GetProcAddress(b, "DWriteCreateFactory") : nullptr;
        if (!makeD2d || !makeDwrite) return;
        if (FAILED(makeD2d(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)d2d.GetAddressOf()))) return;
        if (FAILED(makeDwrite(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dwrite.GetAddressOf()))) return;
        const D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        ok = SUCCEEDED(d2d->CreateDCRenderTarget(&p, &target));
    }
};

// The emoji at a font size, cut to what is drawn of it. Null: it could not be drawn.
std::unique_ptr<Bitmap> Render(Drawing& d, const std::wstring& emoji, float px) {
    const int side = std::max(8, (int)std::ceil(px * 3));
    BITMAPINFO bi = {};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), side, -side, 1, 32, BI_RGB };
    void* bits = nullptr;
    const HDC dc = CreateCompatibleDC(nullptr);
    const HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) { if (dib) DeleteObject(dib); DeleteDC(dc); return nullptr; }
    const HGDIOBJ old = SelectObject(dc, dib);
    const RECT all = { 0, 0, side, side };
    ComPtr<IDWriteTextFormat> format;
    ComPtr<ID2D1SolidColorBrush> gray;
    HRESULT hr = d.dwrite->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, px, L"", &format);
    if (SUCCEEDED(hr)) hr = d.target->BindDC(dc, &all);
    if (SUCCEEDED(hr)) hr = d.target->CreateSolidColorBrush(D2D1::ColorF(0.55f, 0.55f, 0.58f), &gray);   // (what has no colours: readable on light and dark)
    if (SUCCEEDED(hr)) {
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        d.target->BeginDraw();
        d.target->Clear(D2D1::ColorF(0, 0, 0, 0));
        d.target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        d.target->DrawText(emoji.c_str(), (UINT32)emoji.size(), format.Get(), D2D1::RectF(0, 0, (float)side, (float)side), gray.Get(),
                           (D2D1_DRAW_TEXT_OPTIONS)4 /* ENABLE_COLOR_FONT */);
        hr = d.target->EndDraw();
    }
    GdiFlush();
    std::unique_ptr<Bitmap> made;
    if (SUCCEEDED(hr)) {
        const auto* p = (const DWORD*)bits;
        int l = side, t = side, r = -1, b = -1;
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x)
                if ((p[y * side + x] >> 24) > 8) { l = std::min(l, x); r = std::max(r, x); t = std::min(t, y); b = std::max(b, y); }
        if (r >= l && b >= t) {
            made = std::make_unique<Bitmap>(r - l + 1, b - t + 1, PixelFormat32bppPARGB);
            BitmapData data;
            const Rect whole(0, 0, r - l + 1, b - t + 1);
            if (made->LockBits(&whole, ImageLockModeWrite, PixelFormat32bppPARGB, &data) == Ok) {
                for (int y = 0; y < whole.Height; ++y) memcpy((BYTE*)data.Scan0 + y * data.Stride, p + (t + y) * side + l, whole.Width * 4);
                made->UnlockBits(&data);
            } else made.reset();
        }
    }
    SelectObject(dc, old);
    DeleteObject(dib);
    DeleteDC(dc);
    return made;
}

}  // namespace

bool EmojiIn(const WCHAR* s, INT length) {
    if (!s) return false;
    for (INT i = 0; length < 0 ? s[i] != 0 : i < length; ++i) {
        const unsigned c = s[i];
        if (c < 0x200D) continue;                                    // (nearly all text)
        if ((c >= 0xD83C && c <= 0xD83E) || c == 0xFE0F || c == 0xFE0E || c == 0x20E3 || (c >= 0x231A && c <= 0x2B55 && EmojiAlone(c))) return true;
    }
    return false;
}

EmojiText EmojiSplit(const WCHAR* s, INT length) {
    const std::wstring all = length < 0 ? std::wstring(s) : std::wstring(s, wcsnlen(s, (size_t)length));
    EmojiText t;
    for (size_t i = 0; i < all.size();) {
        const size_t end = EmojiEnd(all, i);
        if (end > i) {
            t.pieces.push_back({ (INT)t.text.size(), all.substr(i, end - i) });
            t.text += kSpace;
            i = end;
        } else {
            if (all[i] != 0xFE0F && all[i] != 0xFE0E) t.text += all[i];      // (these two only choose a look)
            ++i;
        }
    }
    return t;
}

void EmojiDraw(Graphics& g, const EmojiText& t, const Font* font, const RectF& box, const StringFormat* format, const Brush* brush) {
    if (t.pieces.empty() || !font) return;
    const float em = font->GetUnit() == UnitPixel || font->GetUnit() == UnitWorld ? font->GetSize() : font->GetSize() * g.GetDpiY() / 72;
    if (em < 4 || em > 200) return;
    static std::mutex lock;
    std::lock_guard<std::mutex> hold(lock);
    static auto& drawing = *new Drawing;                                    // (kept for good, like the pictures: GDI+ is gone at the end)
    static auto& pictures = *new std::map<std::pair<std::wstring, int>, std::unique_ptr<Bitmap>>;
    if (!drawing.ok) return;
    if (pictures.size() > 400) pictures.clear();

    // From the top of a line to the middle of its capital letters.
    FontFamily family;
    float middle = em * 0.72f;
    if (font->GetFamily(&family) == Ok && family.GetEmHeight(font->GetStyle()) > 0)
        middle = em * ((float)family.GetCellAscent(font->GetStyle()) / family.GetEmHeight(font->GetStyle()) - 0.355f);

    ImageAttributes faded;
    bool fade = false;
    if (brush && brush->GetType() == BrushTypeSolidColor) {                 // as pale as the text beside it
        Color c;
        if (((const SolidBrush*)brush)->GetColor(&c) == Ok && c.GetAlpha() < 255) {
            ColorMatrix m = { { { 1, 0, 0, 0, 0 }, { 0, 1, 0, 0, 0 }, { 0, 0, 1, 0, 0 }, { 0, 0, 0, c.GetAlpha() / 255.f, 0 }, { 0, 0, 0, 0, 1 } } };
            fade = faded.SetColorMatrix(&m) == Ok;
        }
    }
    const std::unique_ptr<StringFormat> f(format ? format->Clone() : StringFormat::GenericDefault()->Clone());
    for (size_t first = 0; first < t.pieces.size(); first += 32) {          // (GDI+ takes 32 ranges at once)
        const INT n = (INT)std::min<size_t>(32, t.pieces.size() - first);
        CharacterRange ranges[32];
        Region where[32];
        for (INT i = 0; i < n; ++i) ranges[i] = CharacterRange(t.pieces[first + i].at, kSpaceWide);
        if (f->SetMeasurableCharacterRanges(n, ranges) != Ok
            || g.MeasureCharacterRanges(t.text.c_str(), (INT)t.text.size(), font, box, f.get(), n, where) != Ok) return;
        for (INT i = 0; i < n; ++i) {
            RectF r;
            if (where[i].GetBounds(&r, &g) != Ok || r.Width < em * 0.8f || r.Width > em * 2) continue;     // cut off by the ellipsis
            auto& picture = pictures[{ t.pieces[first + i].emoji, (int)std::lround(em * 4) }];
            if (!picture) {
                picture = Render(drawing, t.pieces[first + i].emoji, em);
                if (picture && picture->GetWidth() > em * kEmojiEm) picture = Render(drawing, t.pieces[first + i].emoji, em * em * kEmojiEm / picture->GetWidth());
                if (!picture) continue;
            }
            const float w = (float)picture->GetWidth(), h = (float)picture->GetHeight();
            const RectF to(std::round(r.X + (r.Width - w) / 2), std::round(r.Y + middle - h / 2), w, h);
            if (fade) g.DrawImage(picture.get(), to, 0, 0, w, h, UnitPixel, &faded);
            else g.DrawImage(picture.get(), to, 0, 0, w, h, UnitPixel);
        }
    }
}
