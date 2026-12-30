// Lyra — эмодзи в тексте интерфейса: GDI+ их не умеет, их рисует DirectWrite в цвете.
#pragma once
// (included by ui/Fonts.h)

#include <string>
#include <vector>

// GDI+ draws an empty box for nearly every emoji. The text keeps an invisible space of the same width in
// its place, so that alignment, wrapping and the ellipsis stay GDI+'s work, and the picture goes on top.
struct EmojiText {
    struct Piece { INT at; std::wstring emoji; };       // where its space begins in `text`
    std::wstring text;
    std::vector<Piece> pieces;
};

bool EmojiIn(const WCHAR* text, INT length);
EmojiText EmojiSplit(const WCHAR* text, INT length);
// The pictures of a text that is already drawn (with the same font, box and format).
void EmojiDraw(Gdiplus::Graphics& g, const EmojiText& t, const Gdiplus::Font* font, const Gdiplus::RectF& box,
               const Gdiplus::StringFormat* format, const Gdiplus::Brush* brush);
