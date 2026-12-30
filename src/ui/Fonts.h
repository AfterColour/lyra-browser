// Lyra — шрифты интерфейса: для китайского, японского и корейского текста свой шрифт.
#pragma once
// (included by common/Platform.h, after GDI+)

// Segoe UI has no Chinese, Japanese or Korean characters. GDI+ then takes each character from the first
// font of a list that has it: some from a Japanese bitmap font, some from another, so that one word came
// out half dark and half pale. Such text is drawn whole with the interface font Windows has for the
// language instead (Microsoft YaHei UI and its like), as Windows itself does.
const Font* FontForText(const WCHAR* text, INT length, const Font* font);

// The font of an edit field, `px` high. GDI fills in the missing characters too, but larger than the rest:
// the fields of someone who types one of these languages use its font from the start. `text`: also when
// it is in this text already. cjk: which of the two it became.
HFONT MakeEditFont(float px, const wchar_t* family = L"Segoe UI", const std::wstring& text = {}, bool* cjk = nullptr);
bool EditFontWantsCjk(const std::wstring& text);

// Graphics whose text is drawn that way. Everything in Lyra that draws text uses it.
class UiGraphics : public Gdiplus::Graphics {
public:
    using Gdiplus::Graphics::Graphics;
    template <class... Rest> Status DrawString(const WCHAR* text, INT length, const Font* font, Rest&&... rest) {
        return Gdiplus::Graphics::DrawString(text, length, FontForText(text, length, font), std::forward<Rest>(rest)...);
    }
    template <class... Rest> Status MeasureString(const WCHAR* text, INT length, const Font* font, Rest&&... rest) const {
        return Gdiplus::Graphics::MeasureString(text, length, FontForText(text, length, font), std::forward<Rest>(rest)...);
    }
};
