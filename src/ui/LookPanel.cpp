// Lyra — панель «Вид сайта»: цвета, шрифт, размер текста и свой CSS открытого сайта.
//
// A small window owned by the main window, built like the site panel: it takes the focus and closes
// when it loses it. While the eye is held down the page shows as the site made it.
#include "ui/LookPanel.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/SiteLook.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>

namespace {

enum Item {
    kNone, kEye, kColor0, kColorOwn = kColor0 + 4, kPick0, kPickLast = kPick0 + 2, kSquare, kHue,
    kFont0, kFontLast = kFont0 + 3, kSlider, kCss, kReset,
};
struct Cell { int id; RectF r; };

constexpr float kW = 288, kPad = 16;
constexpr UINT_PTR kCssTimer = 1;

HWND s_popup = nullptr, s_edit = nullptr;
WNDPROC s_editProc = nullptr;
HFONT s_editFont = nullptr;
HBRUSH s_editBrush = nullptr;
bool s_closing = false, s_tracking = false, s_cssOpen = false;
DWORD s_closedAt = 0;
int s_hover = kNone, s_down = kNone, s_picked = 0;
std::vector<Cell> s_cells;
RectF s_cssBox;
float s_height = 0, s_ySize = 0, s_yFont = 0, s_yColor = 0;
std::unique_ptr<Font> s_fTitle, s_fText, s_fBold, s_fSmall, s_fGlyph, s_fGlyphSm;
unsigned long long s_tabId = 0;
std::wstring s_host;
SiteLook s_look;
double s_h = 0, s_s = 0, s_v = 0;        // the colour being picked: hue 0..360, saturation, value 0..1

Tab* PanelTab() {
    int index = -1;
    return s_tabId ? FindTab(s_tabId, &index).get() : nullptr;
}

Color PopupBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }
Color BoxBg() { return g_dark ? Color(26, 27, 31) : Color(243, 243, 245); }
Color ChipBg() { return g_dark ? Color(54, 56, 63) : Color(238, 238, 241); }

void MakeFonts() {
    auto make = [](float px, int style) {
        auto f = std::make_unique<Font>(L"Segoe UI Variable Text", px, style, UnitPixel);
        if (!f->IsAvailable()) f = std::make_unique<Font>(L"Segoe UI", px, style, UnitPixel);
        return f;
    };
    s_fTitle = make(S(15), FontStyleBold);
    s_fText = make(S(13), FontStyleRegular);
    s_fBold = make(S(13), FontStyleBold);
    s_fSmall = make(S(12), FontStyleRegular);
    s_fGlyph = MakeIconFont(S(15));
    s_fGlyphSm = MakeIconFont(S(10));
}

// ---- colours ------------------------------------------------------------------------------

COLORREF FromHsv(double h, double s, double v) {
    auto f = [&](double n) {
        const double k = std::fmod(n + h / 60, 6);
        return (int)std::lround(255 * (v - v * s * std::max(0.0, std::min({ k, 4 - k, 1.0 }))));
    };
    return RGB(f(5), f(3), f(1));
}

void TakeHsv(COLORREF c) {
    const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0, b = GetBValue(c) / 255.0;
    const double hi = std::max({ r, g, b }), d = hi - std::min({ r, g, b });
    s_v = hi;
    s_s = hi > 0 ? d / hi : 0;
    if (d <= 0) return;                  // (a grey keeps the hue the strip stands on)
    double h = hi == r ? std::fmod((g - b) / d, 6) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
    s_h = h < 0 ? h * 60 + 360 : h * 60;
}

Color Gp(COLORREF c) { return Color(GetRValue(c), GetGValue(c), GetBValue(c)); }

// ---- layout -------------------------------------------------------------------------------

const RectF* CellOf(int id) {
    for (const Cell& c : s_cells) if (c.id == id) return &c.r;
    return nullptr;
}

const wchar_t* FontLabel(int i) {
    switch (i) {
    case 0: return Tr(L"As on the site", L"Как у сайта");
    case 1: return Tr(L"Sans serif", L"Без засечек");
    case 2: return Tr(L"Serif", L"С засечками");
    default: return Tr(L"Mono", L"Моно");
    }
}

const wchar_t* PickLabel(int i) {
    return i == 0 ? Tr(L"Background", L"Фон") : i == 1 ? Tr(L"Text", L"Текст") : Tr(L"Links", L"Ссылки");
}

void Build() {
    s_cells.clear();
    const float x = S(kPad), w = S(kW - kPad * 2), gap = S(6);
    s_cells.push_back({ kEye, RectF(S(kW - kPad - 32), S(12), S(32), S(30)) });
    float y = S(56);
    s_yColor = y;
    y += S(22);
    const float sw = S(40), sh = S(34);
    for (int i = 0; i < 4; ++i) s_cells.push_back({ kColor0 + i, RectF(x + (sw + gap) * i, y, sw, sh) });
    s_cells.push_back({ kColorOwn, RectF(x + (sw + gap) * 4, y, w - (sw + gap) * 4, sh) });
    y += sh + S(8);
    if (s_look.colors == 4) {
        // As wide as their names need ("Hintergrund"), what is left over shared out.
        HDC dc = GetDC(nullptr);
        {
            UiGraphics g(dc);
            float cw[3], left = w - gap * 2, cx = x;
            for (int i = 0; i < 3; ++i) {
                RectF b;
                g.MeasureString(PickLabel(i), -1, s_fSmall.get(), PointF(0, 0), StringFormat::GenericTypographic(), &b);
                left -= cw[i] = b.Width + S(36);
            }
            for (int i = 0; i < 3; ++i) {
                cw[i] += left / 3;
                s_cells.push_back({ kPick0 + i, RectF(cx, y, cw[i], S(30)) });
                cx += cw[i] + gap;
            }
        }
        ReleaseDC(nullptr, dc);
        y += S(38);
        s_cells.push_back({ kSquare, RectF(x, y, w, S(104)) });
        y += S(114);
        s_cells.push_back({ kHue, RectF(x, y, w, S(14)) });
        y += S(22);
    }
    y += S(6);
    s_yFont = y;
    y += S(22);
    const float fw = (w - gap) / 2;
    for (int i = 0; i < 4; ++i) s_cells.push_back({ kFont0 + i, RectF(x + (fw + gap) * (i % 2), y + (S(32) + gap) * (i / 2), fw, S(32)) });
    y += S(32) * 2 + gap + S(14);
    s_ySize = y;
    y += S(22);
    s_cells.push_back({ kSlider, RectF(x, y, w, S(22)) });
    y += S(32);
    s_cells.push_back({ kCss, RectF(x, y, w, S(34)) });
    y += S(34);
    if (s_cssOpen) {
        y += S(6);
        s_cssBox = RectF(x, y, w, S(112));
        y += S(112);
    }
    if (!s_look.Plain()) {
        y += S(8);
        s_cells.push_back({ kReset, RectF(x, y, w, S(34)) });
        y += S(34);
    }
    s_height = y + S(16);
}

int HitAt(int px, int py) {
    for (const Cell& c : s_cells) {
        RectF r = c.r;
        if (c.id == kHue) r.Inflate(0, S(4));
        if (r.Contains((float)px, (float)py)) return c.id;
    }
    return kNone;
}

void PlaceEdit() {
    if (!s_edit) return;
    if (!s_cssOpen) { ShowWindow(s_edit, SW_HIDE); return; }
    const int p = (int)S(8);
    SetWindowPos(s_edit, nullptr, (int)s_cssBox.X + p, (int)s_cssBox.Y + p, (int)s_cssBox.Width - p * 2,
                 (int)s_cssBox.Height - p * 2, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ---- painting -----------------------------------------------------------------------------

// Saturation to the right, value upwards, of one hue; kept until the hue or the size changes.
Bitmap* SquareBitmap(int w, int h) {
    static std::unique_ptr<Bitmap> bmp;
    static double hue = -1;
    static int bw = 0, bh = 0;
    if (bmp && hue == s_h && bw == w && bh == h) return bmp.get();
    if (!bmp || bw != w || bh != h) bmp = std::make_unique<Bitmap>(w, h, PixelFormat32bppRGB);
    hue = s_h; bw = w; bh = h;
    BitmapData d;
    Rect all(0, 0, w, h);
    if (bmp->LockBits(&all, ImageLockModeWrite, PixelFormat32bppRGB, &d) != Ok) return bmp.get();
    const COLORREF pure = FromHsv(s_h, 1, 1);
    const int top[3] = { GetBValue(pure), GetGValue(pure), GetRValue(pure) };
    for (int y = 0; y < h; ++y) {
        BYTE* p = (BYTE*)d.Scan0 + y * d.Stride;
        const int v = 255 - 255 * y / std::max(1, h - 1);
        for (int x = 0; x < w; ++x, p += 4) {
            const int s = 255 * x / std::max(1, w - 1);
            for (int k = 0; k < 3; ++k) p[k] = (BYTE)((255 - (255 - top[k]) * s / 255) * v / 255);
            p[3] = 255;
        }
    }
    bmp->UnlockBits(&d);
    return bmp.get();
}

void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_popup, &rc);
    PaintBuffered(hdc, rc, true, [&](UiGraphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(PopupBg()), text(T.text), text2(T.text2);
        g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        sf.SetLineAlignment(StringAlignmentCenter);
        std::unique_ptr<StringFormat> cfp(sf.Clone()), rfp(sf.Clone());
        cfp->SetAlignment(StringAlignmentCenter);
        rfp->SetAlignment(StringAlignmentFar);

        const float x = S(kPad), w = S(kW - kPad * 2), rad = S(7);
        auto ring = [&](RectF r) {           // the chosen one
            r.Inflate(S(2.5f), S(2.5f));
            GraphicsPath p;
            AddRound(p, r, rad + S(2.5f));
            Pen pen(T.accent, S(2));
            g.DrawPath(&pen, &p);
        };
        auto outline = [&](const RectF& r, float round) {
            GraphicsPath p;
            AddRound(p, r, round);
            Pen pen(Color(g_dark ? 50 : 36, g_dark ? 255 : 0, g_dark ? 255 : 0, g_dark ? 255 : 0), 1.f);
            g.DrawPath(&pen, &p);
        };
        auto chip = [&](int id, const RectF& r) {
            FillRound(g, ChipBg(), r, rad);
            if (s_hover == id || s_down == id) FillRound(g, s_down == id ? T.pressed : T.hover, r, rad);
        };

        g.DrawString(Tr(L"Look of the site", L"Вид сайта"), -1, s_fTitle.get(), RectF(x, S(10), w - S(40), S(20)), &sf, &text);
        g.DrawString(s_host.c_str(), -1, s_fSmall.get(), RectF(x, S(30), w - S(40), S(16)), &sf, &text2);
        if (const RectF* r = CellOf(kEye)) {
            chip(kEye, *r);
            DrawGlyph(g, L"\uE7B3", *r, s_down == kEye ? T.accent : T.icon, s_fGlyph.get());
        }

        g.DrawString(Tr(L"Colors", L"Цвета"), -1, s_fSmall.get(), RectF(x, s_yColor, w, S(16)), &sf, &text2);
        for (int i = 0; i < 4; ++i) {
            const RectF& r = *CellOf(kColor0 + i);
            SiteLook k;
            k.colors = i;
            const COLORREF* c = SiteLookPalette(k);
            FillRound(g, c ? Gp(c[0]) : Color(255, 255, 255), r, rad);
            outline(r, rad);
            SolidBrush tb(c ? Gp(c[1]) : Color(34, 34, 34));
            g.DrawString(Tr(L"Aa", L"Аа"), -1, s_fBold.get(), r, cfp.get(), &tb);
            if (i == 0) {                    // the site's own: a small "no change" stroke
                Pen pen(Color(200, 196, 43, 28), S(1.4f));
                g.DrawLine(&pen, r.X + S(8), r.GetBottom() - S(7), r.GetRight() - S(8), r.Y + S(7));
            }
            if (s_look.colors == i) ring(r);
        }
        if (const RectF* r = CellOf(kColorOwn)) {
            chip(kColorOwn, *r);
            g.DrawString(Tr(L"Own", L"Свои"), -1, s_fText.get(), *r, cfp.get(), &text);
            if (s_look.colors == 4) ring(*r);
        }
        if (s_look.colors == 4) {
            for (int i = 0; i < 3; ++i) {
                const RectF& r = *CellOf(kPick0 + i);
                chip(kPick0 + i, r);
                const float d = S(14);
                const RectF dot(r.X + S(7), r.Y + (r.Height - d) / 2, d, d);
                FillRound(g, Gp(s_look.own[i]), dot, d / 2);
                outline(dot, d / 2);
                g.DrawString(PickLabel(i), -1, s_fSmall.get(), RectF(dot.GetRight() + S(5), r.Y, r.GetRight() - dot.GetRight() - S(6), r.Height), &sf, &text);
                if (s_picked == i) {
                    GraphicsPath p;
                    AddRound(p, r, rad);
                    Pen pen(T.accent, S(1.5f));
                    g.DrawPath(&pen, &p);
                }
            }
            const RectF& q = *CellOf(kSquare);
            {
                TextureBrush tb(SquareBitmap((int)q.Width, (int)q.Height));
                tb.TranslateTransform(std::floor(q.X), std::floor(q.Y));
                GraphicsPath p;
                AddRound(p, q, rad);
                g.FillPath(&tb, &p);
            }
            auto knob = [&](float cx, float cy, const Color& c) {
                const float k = S(7);
                SolidBrush fill(c);
                g.FillEllipse(&fill, cx - k, cy - k, k * 2, k * 2);
                Pen white(Color(255, 255, 255), S(2)), dark(Color(90, 0, 0, 0), 1.f);
                g.DrawEllipse(&white, cx - k, cy - k, k * 2, k * 2);
                g.DrawEllipse(&dark, cx - k - S(1.2f), cy - k - S(1.2f), k * 2 + S(2.4f), k * 2 + S(2.4f));
            };
            knob(q.X + (float)s_s * q.Width, q.Y + (float)(1 - s_v) * q.Height, Gp(s_look.own[s_picked]));
            const RectF& u = *CellOf(kHue);
            {
                LinearGradientBrush lg(PointF(u.X - 1, 0), PointF(u.GetRight() + 1, 0), Color(255, 0, 0), Color(255, 0, 0));
                Color cs[7];
                REAL at[7];
                for (int i = 0; i < 7; ++i) { cs[i] = Gp(FromHsv(i * 60 % 360, 1, 1)); at[i] = i / 6.f; }
                lg.SetInterpolationColors(cs, at, 7);
                GraphicsPath p;
                AddRound(p, u, u.Height / 2);
                g.FillPath(&lg, &p);
            }
            knob(u.X + (float)(s_h / 360) * u.Width, u.Y + u.Height / 2, Gp(FromHsv(s_h, 1, 1)));
        }

        g.DrawString(Tr(L"Font", L"Шрифт"), -1, s_fSmall.get(), RectF(x, s_yFont, w, S(16)), &sf, &text2);
        for (int i = 0; i < 4; ++i) {
            const RectF& r = *CellOf(kFont0 + i);
            chip(kFont0 + i, r);
            Font sample(SiteLookFontName(i), S(13), FontStyleRegular, UnitPixel);
            g.DrawString(FontLabel(i), -1, &sample, RectF(r.X + S(4), r.Y, r.Width - S(8), r.Height), cfp.get(), &text);
            if (s_look.font == i) ring(r);
        }

        g.DrawString(Tr(L"Text size", L"Размер текста"), -1, s_fSmall.get(), RectF(x, s_ySize, w, S(16)), &sf, &text2);
        g.DrawString((std::to_wstring(s_look.size) + L"%").c_str(), -1, s_fSmall.get(), RectF(x, s_ySize, w, S(16)), rfp.get(), &text);
        if (const RectF* r = CellOf(kSlider)) {
            const float k = S(8), cy = r->Y + r->Height / 2, x0 = r->X + k, x1 = r->GetRight() - k;
            const float at = x0 + (x1 - x0) * (s_look.size - kLookSizeMin) / (kLookSizeMax - kLookSizeMin);
            const float mid = x0 + (x1 - x0) * (100 - kLookSizeMin) / (kLookSizeMax - kLookSizeMin);
            FillRound(g, g_dark ? Color(70, 72, 80) : Color(214, 214, 220), RectF(x0, cy - S(2), x1 - x0, S(4)), S(2));
            if (std::fabs(at - mid) > 1) FillRound(g, T.accent, RectF(std::min(at, mid), cy - S(2), std::fabs(at - mid), S(4)), S(2));
            SolidBrush kb(s_hover == kSlider || s_down == kSlider ? T.accent : g_dark ? Color(230, 230, 234) : Color(255, 255, 255));
            g.FillEllipse(&kb, at - k, cy - k, k * 2, k * 2);
            outline(RectF(at - k, cy - k, k * 2, k * 2), k);
        }

        if (const RectF* r = CellOf(kCss)) {
            chip(kCss, *r);
            g.DrawString(Tr(L"Own CSS", L"Свой CSS"), -1, s_fText.get(), RectF(r->X + S(12), r->Y, r->Width - S(40), r->Height), &sf, &text);
            DrawGlyph(g, s_cssOpen ? L"\uE70E" : L"\uE70D", RectF(r->GetRight() - S(28), r->Y, S(18), r->Height), T.text2, s_fGlyphSm.get());
        }
        if (s_cssOpen) {
            FillRound(g, BoxBg(), s_cssBox, rad);
            outline(s_cssBox, rad);
        }
        if (const RectF* r = CellOf(kReset)) {
            chip(kReset, *r);
            g.DrawString(Tr(L"Restore the site's look", L"Вернуть вид сайта"), -1, s_fText.get(), *r, cfp.get(), &text);
        }
    });
}

// ---- actions ------------------------------------------------------------------------------

void Relayout() {
    if (!s_popup) return;
    const float before = s_height;
    Build();
    if (std::abs(before - s_height) > 0.5f) {
        RECT wr;
        GetWindowRect(s_popup, &wr);
        const bool up = g_L.footH > 0;       // (it stands on the field: its bottom stays)
        PopupRevealStop(s_popup);
        SetWindowPos(s_popup, nullptr, wr.left, up ? wr.bottom - (int)s_height : wr.top, wr.right - wr.left, (int)s_height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    PlaceEdit();
    InvalidateRect(s_popup, nullptr, FALSE);
}

void Apply() {
    if (Tab* t = PanelTab()) SiteLookSet(*t, s_look);
    Relayout();
}

void TakeCss() {
    KillTimer(s_popup, kCssTimer);
    std::wstring css((size_t)GetWindowTextLengthW(s_edit) + 1, L'\0');
    css.resize(GetWindowTextW(s_edit, &css[0], (int)css.size()));
    css.erase(std::remove(css.begin(), css.end(), L'\r'), css.end());
    if (css.find_first_not_of(L" \t\n") == std::wstring::npos) css.clear();
    if (css == s_look.css) return;
    s_look.css = css;
    Apply();
}

void ShowCss(const std::wstring& css) {
    std::wstring lines;
    for (wchar_t c : css) { if (c == L'\n') lines += L'\r'; lines += c; }
    SetWindowTextW(s_edit, lines.c_str());
    KillTimer(s_popup, kCssTimer);
}

void Hold(bool original) {
    if (Tab* t = PanelTab()) SiteLookHold(*t, original);
}

// The slider, the square and the hue strip follow the mouse while it is down.
void Drag(int px, int py) {
    if (s_down == kSlider) {
        const RectF& r = *CellOf(kSlider);
        const float f = std::clamp((px - r.X - S(8)) / (r.Width - S(16)), 0.f, 1.f);
        const int size = kLookSizeMin + (int)std::lround(f * (kLookSizeMax - kLookSizeMin) / kLookSizeStep) * kLookSizeStep;
        if (size == s_look.size) return;
        s_look.size = size;
    } else {
        const RectF* r = CellOf(s_down);
        if (!r) return;
        const double fx = std::clamp((px - r->X) / r->Width, 0.f, 1.f), fy = std::clamp((py - r->Y) / r->Height, 0.f, 1.f);
        if (s_down == kHue) s_h = fx * 359.9;
        else { s_s = fx; s_v = 1 - fy; }
        const COLORREF c = FromHsv(s_h, s_s, s_v);
        if (c == s_look.own[s_picked]) { InvalidateRect(s_popup, nullptr, FALSE); return; }
        s_look.own[s_picked] = c;
    }
    Apply();
}

void Act(int id) {
    if (!PanelTab()) { LookPanelClose(); return; }
    if (id >= kColor0 && id < kColorOwn) s_look.colors = id - kColor0;
    else if (id == kColorOwn) {
        // The picker starts from the colours shown now.
        if (s_look.colors >= 1 && s_look.colors <= 3) std::copy_n(SiteLookPalette(s_look), 3, s_look.own);
        s_look.colors = 4;
        s_picked = 0;
        TakeHsv(s_look.own[0]);
    } else if (id >= kPick0 && id <= kPickLast) {
        s_picked = id - kPick0;
        TakeHsv(s_look.own[s_picked]);
        InvalidateRect(s_popup, nullptr, FALSE);
        return;
    } else if (id >= kFont0 && id <= kFontLast) s_look.font = id - kFont0;
    else if (id == kCss) {
        s_cssOpen = !s_cssOpen;
        Relayout();
        SetFocus(s_cssOpen ? s_edit : s_popup);
        return;
    } else if (id == kReset) {
        s_look = SiteLook();
        ShowCss(L"");
    } else return;
    Apply();
}

LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) { PostMessageW(s_popup, WM_CLOSE, 0, 0); return 0; }
    if (msg == WM_CHAR && wParam == VK_TAB) { SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)L"  "); return 0; }
    if (msg == WM_MOUSEWHEEL) {              // (no scroll bar: the wheel moves the lines)
        SendMessageW(h, EM_LINESCROLL, 0, GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -3 : 3);
        return 0;
    }
    return CallWindowProcW(s_editProc, h, msg, wParam, lParam);
}

LRESULT CALLBACK PopupProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        if (h == s_popup) Paint(hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wParam;
        SetTextColor(dc, ToColorRef(g_th.text));
        SetBkColor(dc, ToColorRef(BoxBg()));
        return (LRESULT)s_editBrush;
    }
    case WM_COMMAND:
        if ((HWND)lParam == s_edit && HIWORD(wParam) == EN_CHANGE && h == s_popup) SetTimer(h, kCssTimer, 350, nullptr);
        return 0;
    case WM_TIMER:
        if (wParam == kCssTimer) TakeCss();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (h == s_popup) LookPanelClose();
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) LookPanelClose();
        return 0;
    case WM_MOUSEMOVE: {
        const int px = GET_X_LPARAM(lParam), py = GET_Y_LPARAM(lParam);
        if (s_down == kSlider || s_down == kSquare || s_down == kHue) { Drag(px, py); return 0; }
        const int hit = HitAt(px, py);
        if (hit != s_hover) { s_hover = hit; InvalidateRect(h, nullptr, FALSE); }
        if (!s_tracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
            s_tracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_tracking = false;
        if (s_hover) { s_hover = kNone; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONDOWN: {
        const int px = GET_X_LPARAM(lParam), py = GET_Y_LPARAM(lParam);
        SetCapture(h);
        s_down = HitAt(px, py);
        if (s_down == kEye) Hold(true);
        if (s_down == kSlider || s_down == kSquare || s_down == kHue) Drag(px, py);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED: {
        const int down = s_down;
        if (down == kNone && msg == WM_CAPTURECHANGED) return 0;
        s_down = kNone;
        if (msg == WM_LBUTTONUP) ReleaseCapture();
        if (down == kEye) Hold(false);
        InvalidateRect(h, nullptr, FALSE);
        if (msg == WM_LBUTTONUP && down != kNone && down == HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) Act(down);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(h, &pt);
        if (HitAt(pt.x, pt.y) != kSlider) return 0;
        const int size = std::clamp(s_look.size + (GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? kLookSizeStep : -kLookSizeStep), kLookSizeMin, kLookSizeMax);
        if (size != s_look.size) { s_look.size = size; Apply(); }
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == h) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            const int hit = HitAt(pt.x, pt.y);
            SetCursor(LoadCursor(nullptr, hit == kSquare ? IDC_CROSS : hit ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

}  // namespace

bool LookPanelAvailable() {
    const Tab* t = ActiveTab();
    return t && t->page && !t->lazyPending && SiteLookCan(*t);
}

bool LookPanelVisible() { return s_popup != nullptr; }

void LookPanelClose() {
    if (!s_popup || s_closing) return;
    s_closing = true;
    if (s_down == kEye) { s_down = kNone; Hold(false); }
    if (s_edit) TakeCss();                               // what was typed last
    HWND h = s_popup;
    s_popup = nullptr;
    s_edit = nullptr;
    s_tabId = 0;
    s_hover = s_down = kNone;
    s_tracking = false;
    PopupFadeOut(h);
    PopupRevealStop(h);
    DestroyWindow(h);
    if (s_editFont) { DeleteObject(s_editFont); s_editFont = nullptr; }
    if (s_editBrush) { DeleteObject(s_editBrush); s_editBrush = nullptr; }
    SiteLookFlush();
    s_closing = false;
    s_closedAt = GetTickCount();
    InvalidateChrome();
}

void LookPanelToggle() {
    if (s_popup) { LookPanelClose(); return; }           // a second click on the badge closes it
    if (GetTickCount() - s_closedAt < 300) return;       // ...or already did, when the click took the focus
    if (!LookPanelAvailable() || !g_hWnd) return;
    Tab* t = ActiveTab();
    s_tabId = t->id;
    s_host = HostOf(t->url);
    if (s_host.compare(0, 4, L"www.") == 0 && s_host.size() > 4) s_host = s_host.substr(4);
    s_look = SiteLookGet(*t);
    s_cssOpen = !s_look.css.empty();
    s_picked = 0;
    TakeHsv(s_look.own[0]);

    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<PopupProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraLookPanel";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }
    MakeFonts();
    Build();

    // Under the address field, at the right of the window: the page's text stays in sight.
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const float w = S(kW);
    POINT tl = { (LONG)std::max(S(8), cr.right - S(14) - w), (LONG)ChromePopupY(g_L.pill, s_height, S(6)) };
    ClientToScreen(g_hWnd, &tl);
    s_popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"LyraLookPanel", L"", WS_POPUP | WS_CLIPCHILDREN,
                              tl.x, tl.y, (int)w, (int)s_height, g_hWnd, nullptr, hi, nullptr);
    if (!s_popup) return;
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s_popup, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(s_popup, kDwmDarkMode, &dark, sizeof(dark));
    s_editBrush = CreateSolidBrush(ToColorRef(BoxBg()));
    s_editFont = CreateFontW(-(int)S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    s_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_LEFT,
                             0, 0, 10, 10, s_popup, nullptr, hi, nullptr);
    if (s_edit) {
        SetWindowTheme(s_edit, g_dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        SendMessageW(s_edit, WM_SETFONT, (WPARAM)s_editFont, FALSE);
        SendMessageW(s_edit, EM_SETLIMITTEXT, 60000, 0);
        s_editProc = (WNDPROC)SetWindowLongPtrW(s_edit, GWLP_WNDPROC, (LONG_PTR)InWindow<EditProc>);
        ShowCss(s_look.css);
        PlaceEdit();
    }
    PopupShow(s_popup, true);
    SetForegroundWindow(s_popup);
    SetFocus(s_popup);
    InvalidateChrome();
    Log("look panel: %ls", s_host.c_str());
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_popup, s_edit, s_editProc, s_editFont, s_editBrush, s_closing, s_tracking, s_cssOpen,
                  s_closedAt, s_hover, s_down, s_picked, s_cells, s_cssBox, s_height, s_ySize, s_yFont,
                  s_yColor, s_fTitle, s_fText, s_fBold, s_fSmall, s_fGlyph, s_fGlyphSm, s_tabId, s_host,
                  s_look, s_h, s_s, s_v);
