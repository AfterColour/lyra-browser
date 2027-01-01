// Lyra — шрифты интерфейса: для китайского, японского и корейского текста свой шрифт.
#pragma once
// (included by common/Platform.h, after GDI+)
#include "ui/Emoji.h"

// Segoe UI has no Chinese, Japanese or Korean characters. GDI+ then takes each character from the first
// font of a list that has it: some from a Japanese bitmap font, some from another, so that one word came
// out half dark and half pale. Such text is drawn whole with the interface font Windows has for the
// language instead (Microsoft YaHei UI and its like), as Windows itself does.
const Font* FontForText(const WCHAR* text, INT length, const Font* font);
// Whether text that was to be drawn in `asked` and is in `own` now gets the full weight of its strokes. GDI+ makes
// them paler than DirectWrite, and other browsers, do; the thin ones of Chinese characters looked blurred.
bool FullStrokes(const Font* own, const Font* asked);
// Characters of these languages are not drawn in bold when small. For someone who reads them no title is
// then, whatever its language: the open tab changed its weight with each page.
bool SmallBoldIsPlain(float px);

// For text that a click turns into an edit field (the address): the font MakeEditFont gives the field for this
// user, so that the text does not change its look with the click.
const Font* FontAsInFields(const Font* font);

// The font of an edit field, `px` high. GDI fills in the missing characters too, but larger than the rest:
// the fields of someone who types one of these languages use its font from the start. `text`: also when
// it is in this text already. cjk: which of the two it became.
HFONT MakeEditFont(float px, const wchar_t* family = L"Segoe UI", const std::wstring& text = {}, bool* cjk = nullptr);
bool EditFontWantsCjk(const std::wstring& text);

// Graphics whose text is drawn that way, with its emoji in colour (ui/Emoji). Everything in Lyra that draws
// text uses it.
class UiGraphics : public Gdiplus::Graphics {
public:
    using Gdiplus::Graphics::Graphics;
    template <class... Rest> Status DrawString(const WCHAR* text, INT length, const Font* font, Rest&&... rest) {
        const WholePixels whole(*this);
        if (EmojiIn(text, length)) return DrawWithEmoji(EmojiSplit(text, length), font, std::forward<Rest>(rest)...);
        const Font* own = FontForText(text, length, font);
        const Strokes strokes(*this, FullStrokes(own, font), std::get<sizeof...(rest) - 1>(std::tie(rest...)));
        return Gdiplus::Graphics::DrawString(text, length, own, std::forward<Rest>(rest)...);
    }
    template <class... Rest> Status MeasureString(const WCHAR* text, INT length, const Font* font, Rest&&... rest) const {
        if (EmojiIn(text, length)) {
            const EmojiText t = EmojiSplit(text, length);
            return Gdiplus::Graphics::MeasureString(t.text.c_str(), (INT)t.text.size(), FontForText(t.text.c_str(), (INT)t.text.size(), font),
                                                    std::forward<Rest>(rest)...);
        }
        return Gdiplus::Graphics::MeasureString(text, length, FontForText(text, length, font), std::forward<Rest>(rest)...);
    }

private:
    // Shapes are drawn with PixelOffsetModeHalf, which puts their edges between pixels. Letters fitted to the
    // pixels came out half a pixel off with it: every line of theirs smeared over two (AntiAliasGridFit).
    class WholePixels {
    public:
        explicit WholePixels(Gdiplus::Graphics& g) : m_g(g), m_was(g.GetPixelOffsetMode()) { m_g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeNone); }
        ~WholePixels() { m_g.SetPixelOffsetMode(m_was); }
        WholePixels(const WholePixels&) = delete;
    private:
        Gdiplus::Graphics& m_g;
        const Gdiplus::PixelOffsetMode m_was;
    };
    class Strokes {
    public:
        Strokes(Gdiplus::Graphics& g, bool full, const Gdiplus::Brush* brush) : m_g(g), m_was(g.GetTextContrast()) {
            if (!full) return;
            // ClearType: only light text comes out pale, and there a higher number is what makes it stronger.
            if (g.GetTextRenderingHint() != Gdiplus::TextRenderingHintClearTypeGridFit) m_g.SetTextContrast(0);
            else if (Light(brush)) m_g.SetTextContrast(8);
        }
        ~Strokes() { m_g.SetTextContrast(m_was); }
        Strokes(const Strokes&) = delete;
    private:
        static bool Light(const Gdiplus::Brush* brush) {
            Gdiplus::Color c;
            if (!brush || brush->GetType() != Gdiplus::BrushTypeSolidColor || static_cast<const Gdiplus::SolidBrush*>(brush)->GetColor(&c) != Gdiplus::Ok) return false;
            return c.GetR() * 2 + c.GetG() * 5 + c.GetB() > 8 * 128;
        }
        Gdiplus::Graphics& m_g;
        const UINT m_was;
    };
    Status DrawWithEmoji(const EmojiText& t, const Font* font, const Gdiplus::RectF& box, const Gdiplus::StringFormat* format, const Gdiplus::Brush* brush) {
        const Font* own = FontForText(t.text.c_str(), (INT)t.text.size(), font);
        const Strokes strokes(*this, FullStrokes(own, font), brush);
        const Status s = Gdiplus::Graphics::DrawString(t.text.c_str(), (INT)t.text.size(), own, box, format, brush);
        EmojiDraw(*this, t, own, box, format, brush);
        return s;
    }
    Status DrawWithEmoji(const EmojiText& t, const Font* font, const Gdiplus::PointF& at, const Gdiplus::StringFormat* format, const Gdiplus::Brush* brush) {
        return DrawWithEmoji(t, font, Gdiplus::RectF(at.X, at.Y, 0, 0), format, brush);      // (a box without a size: no limits)
    }
    Status DrawWithEmoji(const EmojiText& t, const Font* font, const Gdiplus::PointF& at, const Gdiplus::Brush* brush) {
        return DrawWithEmoji(t, font, at, nullptr, brush);
    }
};
