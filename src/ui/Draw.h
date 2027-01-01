// Lyra — общие функции рисования GDI+ (скругления, значки).
#pragma once

#include "common/Platform.h"

void AddRound(GraphicsPath& p, const RectF& r, float rad);
void FillRound(UiGraphics& g, const Color& c, const RectF& r, float rad);
void DrawGlyph(UiGraphics& g, const wchar_t* glyph, const RectF& r, const Color& c, Font* f);

// A site's name that fits into `width`: a longer one loses its beginning, not its end, which says whose
// site it is ("accounts.google.com.<long>.evil.example").
std::wstring FitSite(UiGraphics& g, const std::wstring& site, const Font* f, float width);

// The icon font: Segoe Fluent Icons (Windows 11) or Segoe MDL2 Assets (Windows 10); if Windows has
// neither (or a broken copy), Lyra's own resources\icons\LyraIcons.ttf with the same code points.
std::unique_ptr<Font> MakeIconFont(float px);

// Paints `rc` (client coordinates) of a window through a 32-bit off-screen buffer.
//  - opaque: GDI+ draws on the buffer's DC (ClearType text); every pixel is made opaque.
//  - !opaque: the buffer starts fully transparent and is drawn as premultiplied ARGB (greyscale
//    anti-aliased text), so a DWM backdrop (Mica / Acrylic) shows through where nothing is drawn.
//  - fastBlend (with !opaque): blending without gamma correction, about 20 times faster on a large
//    window; text comes out a hair thinner. For frames of an animation; the still picture after it
//    is painted without it.
// The middle of a character's ink, from the top of a line `height` high that it is centred in.
float MiddleOf(const wchar_t* character, const Font* font, float height);
void PaintBuffered(HDC hdc, const RECT& rc, bool opaque, const std::function<void(UiGraphics&)>& draw, bool fastBlend = false);
