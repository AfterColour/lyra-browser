// Lyra — свои всплывающие меню (вместо меню Windows): в цветах темы, с иконками и плавной подсветкой.
//
// MenuTrack reads an ordinary HMENU and shows it in Lyra's own windows (one per open submenu).
// Like TrackPopupMenu it runs a message loop of its own until an item is chosen or the menu is
// dismissed. The windows never take the focus: the mouse is captured by the first one and the
// keyboard is read in the loop, so the main window stays active (its title bar does not flicker).
#include "ui/Menu.h"
#include "app/Log.h"
#include "core/Settings.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/MainWindow.h"
#include "ui/Draw.h"
#include "ui/Theme.h"

namespace {

// Sizes (before DPI scaling)
constexpr float kPad = 5;          // inside the window, around the items
constexpr float kItemH = 32, kSepH = 9;
constexpr float kIconX = 13, kIconW = 20, kTextGap = 10;
constexpr float kRightPad = 14, kArrowW = 18, kKeysGap = 32;
constexpr float kMinW = 210, kMaxW = 460;
constexpr UINT kTimerPill = 1, kTimerSub = 2, kTimerScroll = 3;
constexpr float kMinItemH = 28;                // rows no lower than this: a longer menu scrolls
constexpr float kStripH = 24;                  // the arrows at the ends of a menu that scrolls
constexpr UINT kSubDelayMs = 230;
constexpr float kSliderH = 50;                 // an item with a slider: text, then the track
constexpr int kSliderStep = 5;

struct Slider { HMENU menu; UINT id; int value, max; std::function<void(int)> changed; };
std::vector<std::unique_ptr<Slider>> s_sliders;
POINT s_movePt = { LONG_MIN, LONG_MIN };       // where the pointer was last seen
int s_dragLevel = -1, s_dragItem = -1;         // the slider under the pressed button
struct Side { HMENU menu; UINT id, sideId; const wchar_t* glyph; };
std::vector<Side> s_sides;
bool s_overSide = false;                       // the pointer (or →) is on the hovered item's button
constexpr float kSideW = 30;

struct Item {
    std::wstring text, keys;
    const wchar_t* icon = nullptr;
    UINT id = 0;
    HMENU sub = nullptr;
    Slider* slider = nullptr;
    UINT side = 0;                // the id of the button at its right end
    const wchar_t* sideGlyph = nullptr;
    bool sep = false, enabled = true, checked = false;
    wchar_t mnemonic = 0;
    int pos = 0;
    float y = 0, h = 0;           // client coordinates (scaled)
    bool Selectable() const { return !sep && enabled; }
};

struct Level {
    HMENU menu = nullptr;
    HWND wnd = nullptr;
    std::vector<Item> items;
    int hover = -1;
    bool iconCol = false, arrows = false, sides = false;
    int w = 0, h = 0;
    float full = 0, scroll = 0;              // all the items, and how far they are scrolled (a menu taller than the screen)
    bool Scrolls() const { return full > (float)h + 0.5f; }
    float MaxScroll() const { return std::max(0.f, full - (float)h); }
    float pillY = 0, pillH = 0, pillA = 0;   // the highlight, as drawn
    bool pillMoving = false;                 // it glides or fades (PillTick)
    double lastStep = 0;
};

std::vector<Level> s_levels;
bool s_active = false, s_done = false, s_downInside = false;
int s_result = 0, s_resultPos = -1;
HMENU s_resultMenu = nullptr;
HWND s_owner = nullptr;
DWORD s_openedAt = 0;
POINT s_openPt = {};
int s_subLevel = -1, s_subItem = -1;       // a submenu waiting to open (kTimerSub)
std::unique_ptr<Font> s_fText, s_fKeys, s_fIcon, s_fIconSm;

Color MenuBg() { return g_th.popup; }
Color WithAlpha(const Color& c, float a) {
    return Color((BYTE)std::lround(c.GetA() * std::clamp(a, 0.f, 1.f)), c.GetR(), c.GetG(), c.GetB());
}

std::unique_ptr<Font> UiFont(float px, int style = FontStyleRegular) {
    auto f = std::make_unique<Font>(L"Segoe UI Variable Text", px, style, UnitPixel);
    if (!f->IsAvailable()) f = std::make_unique<Font>(L"Segoe UI", px, style, UnitPixel);
    return f;
}

// "&Open\tCtrl+O" -> text "Open", keys "Ctrl+O", mnemonic 'o'
void SplitText(const std::wstring& raw, Item& it) {
    std::wstring left = raw;
    const size_t tab = raw.find(L'\t');
    if (tab != std::wstring::npos) { left = raw.substr(0, tab); it.keys = raw.substr(tab + 1); }
    for (size_t i = 0; i < left.size(); ++i) {
        if (left[i] == L'&') {
            if (i + 1 < left.size() && left[i + 1] == L'&') { it.text += L'&'; ++i; continue; }
            if (i + 1 < left.size() && !it.mnemonic) it.mnemonic = (wchar_t)towlower(left[i + 1]);
            continue;
        }
        it.text += left[i];
    }
}

std::vector<Item> ReadMenu(HMENU m) {
    std::vector<Item> out;
    const int n = GetMenuItemCount(m);
    for (int i = 0; i < n; ++i) {
        MENUITEMINFOW mi = { sizeof(mi) };
        mi.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_DATA | MIIM_STRING;
        mi.dwTypeData = nullptr;
        if (!GetMenuItemInfoW(m, (UINT)i, TRUE, &mi)) continue;
        Item it;
        it.pos = i;
        if (mi.fType & MFT_SEPARATOR) {
            it.sep = true;
            if (out.empty() || out.back().sep) continue;          // no leading / double separators
            out.push_back(it);
            continue;
        }
        std::wstring raw;
        if (mi.cch) {
            raw.resize(mi.cch + 1);
            mi.dwTypeData = &raw[0];
            mi.cch++;
            GetMenuItemInfoW(m, (UINT)i, TRUE, &mi);
            raw.resize(wcslen(raw.c_str()));
        }
        SplitText(raw, it);
        it.id = mi.wID;
        it.sub = mi.hSubMenu;
        it.enabled = !(mi.fState & (MFS_DISABLED | MFS_GRAYED));
        it.checked = (mi.fState & MFS_CHECKED) != 0;
        it.icon = (const wchar_t*)mi.dwItemData;
        for (auto& s : s_sliders) if (s->menu == m && s->id == it.id) it.slider = s.get();
        for (const Side& s : s_sides) if (s.menu == m && s.id == it.id) { it.side = s.sideId; it.sideGlyph = s.glyph; }
        out.push_back(it);
    }
    while (!out.empty() && out.back().sep) out.pop_back();
    return out;
}

void Layout(Level& L, float itemH = kItemH) {
    HDC dc = GetDC(nullptr);
    {
        UiGraphics g(dc);
        StringFormat sf(StringFormat::GenericTypographic());
        float textW = 0, keysW = 0;
        for (auto& it : L.items) {
            if (it.icon || it.checked) L.iconCol = true;
            if (it.sub) L.arrows = true;
            if (it.side) L.sides = true;
            if (it.sep) continue;
            RectF b;
            g.MeasureString(it.text.c_str(), -1, s_fText.get(), PointF(0, 0), &sf, &b);
            textW = std::max(textW, b.Width + (it.slider ? S(80) : 0));    // (room for "300 %")
            if (!it.keys.empty()) {
                g.MeasureString(it.keys.c_str(), -1, s_fKeys.get(), PointF(0, 0), &sf, &b);
                keysW = std::max(keysW, b.Width);
            }
        }
        float w = S(kPad) * 2 + (L.iconCol ? S(kIconX + kIconW + kTextGap) : S(kRightPad)) + textW +
                  (keysW > 0 ? S(kKeysGap) + keysW : 0) + (L.arrows ? S(kArrowW) : 0) + (L.sides ? S(kSideW) : 0) + S(kRightPad);
        w = std::clamp(w, S(kMinW), S(kMaxW));
        L.w = (int)std::ceil(w);
    }
    ReleaseDC(nullptr, dc);
    float y = S(kPad);
    for (auto& it : L.items) {
        it.y = y;
        it.h = it.sep ? S(kSepH * itemH / kItemH) : S(it.slider ? kSliderH * itemH / kItemH : itemH);
        y += it.h;
    }
    L.full = y + S(kPad);
    L.h = (int)std::ceil(L.full);
}

RectF ItemRect(const Level& L, const Item& it) { return RectF(S(kPad), it.y - L.scroll, (float)L.w - S(kPad) * 2, it.h); }

RectF SideRect(const Level& L, const Item& it) {
    const RectF r = ItemRect(L, it);
    return it.side ? RectF(r.GetRight() - S(kSideW + 3), r.Y + S(3), S(kSideW), r.Height - S(6)) : RectF();
}

// The track of a slider item: under its text, from there to the right edge.
RectF TrackRect(const Level& L, const Item& it) {
    const RectF r = ItemRect(L, it);
    const float x = L.iconCol ? r.X + S(kIconX) - S(kPad) + S(kIconW + kTextGap) : r.X + S(kRightPad) - S(kPad);
    return RectF(x + S(7), r.Y + r.Height * 0.68f, std::max(1.f, r.GetRight() - S(kRightPad) + S(kPad) - S(9) - x), S(4));
}

void SliderSet(int li, int idx, int value) {
    Level& L = s_levels[li];
    Slider& s = *L.items[idx].slider;
    value = std::clamp(value, 0, s.max);
    if (value == s.value) return;
    s.value = value;
    InvalidateRect(L.wnd, nullptr, FALSE);
    if (s.changed) s.changed(value);
}

void SliderDrag(POINT pt) {
    if (s_dragLevel < 0 || s_dragLevel >= (int)s_levels.size()) return;
    const Level& L = s_levels[s_dragLevel];
    const Item& it = L.items[s_dragItem];
    ScreenToClient(L.wnd, &pt);
    const RectF t = TrackRect(L, it);
    int v = (int)std::lround(std::clamp(((float)pt.x - t.X) / t.Width, 0.f, 1.f) * it.slider->max);
    v = (v + kSliderStep / 2) / kSliderStep * kSliderStep;
    if (std::abs(v - 100) <= std::max(5, it.slider->max / 40)) v = 100;    // the usual value is easy to hit
    SliderSet(s_dragLevel, s_dragItem, v);
}

int LevelOf(HWND h) {
    for (size_t i = 0; i < s_levels.size(); ++i) if (s_levels[i].wnd == h) return (int)i;
    return -1;
}

void Paint(Level& L, HDC hdc) {
    RECT rc = { 0, 0, L.w, L.h };
    PaintBuffered(hdc, rc, true, [&](UiGraphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(MenuBg());
        g.FillRectangle(&bg, 0, 0, L.w, L.h);
        const GraphicsState whole = g.Save();
        if (L.Scrolls()) {
            const float top = L.scroll > 0.5f ? S(kStripH) : 0, bottom = L.scroll < L.MaxScroll() - 0.5f ? S(kStripH) : 0;
            g.SetClip(RectF(0, top, (float)L.w, (float)L.h - top - bottom));
        }
        if (L.pillA > 0.01f) {
            const bool pressed = s_downInside && (GetKeyState(VK_LBUTTON) & 0x8000) && L.hover >= 0;
            FillRound(g, WithAlpha(pressed ? T.pressed : T.hover, L.pillA), RectF(S(kPad), L.pillY - L.scroll, (float)L.w - S(kPad) * 2, L.pillH), S(6));
        }
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        sf.SetLineAlignment(StringAlignmentCenter);
        StringFormat rf(&sf);
        rf.SetAlignment(StringAlignmentFar);
        Pen sep(T.sep, 1.f);
        for (size_t i = 0; i < L.items.size(); ++i) {
            const Item& it = L.items[i];
            const RectF r = ItemRect(L, it);
            if (r.GetBottom() < 0 || r.Y > (float)L.h) continue;
            if (it.sep) {
                const float y = std::floor(r.Y + r.Height / 2) + 0.5f;
                g.DrawLine(&sep, r.X + S(8), y, r.GetRight() - S(8), y);
                continue;
            }
            const Color text = it.enabled ? T.text : T.iconDis;
            if (it.slider) {
                const Slider& s = *it.slider;
                const RectF t = TrackRect(L, it);
                const float line = r.Height * 0.52f, cy = t.Y + t.Height / 2;
                if (it.icon) DrawGlyph(g, it.icon, RectF(r.X + S(kIconX) - S(kPad), r.Y, S(kIconW), line), T.icon, s_fIcon.get());
                SolidBrush tb2(text), vb(s.value == 100 ? T.text2 : T.accent), fill(T.accent), knob(Color(255, 255, 255));
                g.DrawString(it.text.c_str(), -1, s_fText.get(), RectF(t.X - S(7), r.Y, t.Width, line), &sf, &tb2);
                g.DrawString((std::to_wstring(s.value) + L"%").c_str(), -1, s_fKeys.get(), RectF(t.X, r.Y, t.Width + S(7), line), &rf, &vb);
                const float at = t.X + t.Width * (float)s.value / (float)std::max(1, s.max);
                FillRound(g, Color(70, T.text2.GetR(), T.text2.GetG(), T.text2.GetB()), t, S(2));
                if (at > t.X + 1) FillRound(g, T.accent, RectF(t.X, t.Y, at - t.X, t.Height), S(2));
                // The mark of 100 %.
                const float usual = t.X + t.Width * 100.f / (float)std::max(1, s.max);
                if (s.max > 100) g.FillRectangle(&vb, usual - S(0.5f), t.GetBottom() + S(3), S(1), S(3));
                const float kr = S(7);
                g.FillEllipse(&fill, at - kr, cy - kr, kr * 2, kr * 2);
                g.FillEllipse(&knob, at - S(3), cy - S(3), S(6), S(6));
                continue;
            }
            float x = r.X + S(kRightPad) - S(kPad);
            if (L.iconCol) {
                const RectF ir(r.X + S(kIconX) - S(kPad), r.Y, S(kIconW), r.Height);
                if (it.icon) DrawGlyph(g, it.icon, ir, it.enabled ? (it.checked ? T.accent : T.icon) : T.iconDis, s_fIcon.get());
                else if (it.checked) DrawGlyph(g, L"", ir, it.enabled ? T.accent : T.iconDis, s_fIcon.get());
                x = ir.GetRight() + S(kTextGap);
            }
            float right = r.GetRight() - S(kRightPad) + S(kPad);
            if (L.arrows) {
                if (it.sub) DrawGlyph(g, L"", RectF(right - S(kArrowW) + S(4), r.Y, S(kArrowW), r.Height), it.enabled ? T.text2 : T.iconDis, s_fIconSm.get());
                right -= S(kArrowW);
            }
            if (L.sides) {
                if (it.side) {
                    const RectF b = SideRect(L, it);
                    const bool on = s_overSide && L.hover == (int)i;
                    if (on) FillRound(g, T.pressed, b, S(5));
                    DrawGlyph(g, it.sideGlyph, b, on ? T.icon : T.text2, s_fIconSm.get());
                }
                right -= S(kSideW);
            }
            if (it.checked && it.icon) {                 // the icon is tinted; a check mark on the right too
                DrawGlyph(g, L"", RectF(right - S(16), r.Y, S(16), r.Height), it.enabled ? T.accent : T.iconDis, s_fIconSm.get());
                right -= S(24);
            }
            SolidBrush tb(text), kb(it.enabled ? T.text2 : T.iconDis);
            float keysW = 0;
            if (!it.keys.empty()) {
                RectF b;
                g.MeasureString(it.keys.c_str(), -1, s_fKeys.get(), PointF(0, 0), &sf, &b);
                keysW = b.Width;
                g.DrawString(it.keys.c_str(), -1, s_fKeys.get(), RectF(right - keysW - S(2), r.Y, keysW + S(2), r.Height), &rf, &kb);
                keysW += S(16);
            }
            g.DrawString(it.text.c_str(), -1, s_fText.get(), RectF(x, r.Y, std::max(0.f, right - keysW - x), r.Height), &sf, &tb);
        }
        g.Restore(whole);
        if (L.Scrolls()) {
            if (L.scroll > 0.5f) DrawGlyph(g, L"\uE70E", RectF(0, 0, (float)L.w, S(kStripH)), T.text2, s_fIconSm.get());
            if (L.scroll < L.MaxScroll() - 0.5f) DrawGlyph(g, L"\uE70D", RectF(0, (float)L.h - S(kStripH), (float)L.w, S(kStripH)), T.text2, s_fIconSm.get());
        }
    });
}

// The highlight follows the hovered item: it glides there (or appears on the spot when nothing
// was highlighted) and fades out when the pointer leaves the items.
bool PillTick();

void PillTarget(Level& L, bool jump) {
    if (L.hover >= 0 && L.hover < (int)L.items.size()) {
        const Item& it = L.items[L.hover];
        if (L.pillA < 0.05f || jump || !AnimHoverEnabled()) { L.pillY = it.y; L.pillH = it.h; }
    }
    if (!AnimHoverEnabled()) L.pillA = L.hover >= 0 ? 1.f : 0.f;
    L.lastStep = AnimMs();
    L.pillMoving = true;
    AnimAddTicker(PillTick);
    InvalidateRect(L.wnd, nullptr, FALSE);
}

bool PillStep(Level& L) {
    const double now = AnimMs();
    const float dt = std::clamp((float)(now - L.lastStep) / 1000.f, 0.001f, 0.05f);
    L.lastStep = now;
    bool moving = false;
    const float k = AnimHoverEnabled() ? AnimFactor(dt, 32.f) : 1.f;
    const float ka = AnimHoverEnabled() ? AnimFactor(dt, 45.f) : 1.f;
    if (L.hover >= 0 && L.hover < (int)L.items.size()) {
        const Item& it = L.items[L.hover];
        L.pillY += (it.y - L.pillY) * k;
        L.pillH += (it.h - L.pillH) * k;
        L.pillA += (1.f - L.pillA) * ka;
        if (std::fabs(it.y - L.pillY) > 0.3f || std::fabs(it.h - L.pillH) > 0.3f || L.pillA < 0.995f) moving = true;
        else { L.pillY = it.y; L.pillH = it.h; L.pillA = 1.f; }
    } else {
        L.pillA += (0.f - L.pillA) * ka;
        if (L.pillA > 0.01f) moving = true; else L.pillA = 0.f;
    }
    InvalidateRect(L.wnd, nullptr, FALSE);
    return moving;
}

// The highlights of the open menus, on the frame clock (each refresh of the display).
bool PillTick() {
    bool any = false;
    for (auto& L : s_levels) {
        if (!L.pillMoving || !L.wnd) continue;
        L.pillMoving = PillStep(L);
        any = any || L.pillMoving;
    }
    return any;
}

// Which end of a scrolling menu the point (client coordinates) is on: -1 the arrow up, 1 the arrow down.
int StripAt(const Level& L, float y) {
    if (!L.Scrolls()) return 0;
    if (L.scroll > 0.5f && y < S(kStripH)) return -1;
    return L.scroll < L.MaxScroll() - 0.5f && y >= (float)L.h - S(kStripH) ? 1 : 0;
}

void ScrollBy(Level& L, float by) {
    const float to = std::clamp(L.scroll + by, 0.f, L.MaxScroll());
    if (to == L.scroll) return;
    L.scroll = to;
    InvalidateRect(L.wnd, nullptr, FALSE);
}

// The item reached with the keyboard comes into view.
void ScrollTo(Level& L, const Item& it) {
    if (!L.Scrolls()) return;
    const float gap = S(kStripH) + S(4), y = it.y - L.scroll;
    if (y < gap) ScrollBy(L, y - gap);
    else if (y + it.h > (float)L.h - gap) ScrollBy(L, y + it.h - ((float)L.h - gap));
}

void SetHover(int li, int idx, bool jump = false) {
    if (li < 0 || li >= (int)s_levels.size()) return;
    Level& L = s_levels[li];
    if (idx >= 0 && (idx >= (int)L.items.size() || L.items[idx].sep)) idx = -1;
    if (L.hover == idx) return;
    L.hover = idx;
    s_overSide = false;
    PillTarget(L, jump);
}

LRESULT CALLBACK MenuProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam);

void CloseLevelsFrom(int li) {
    while ((int)s_levels.size() > std::max(li, 0)) {
        HWND w = s_levels.back().wnd;
        s_levels.pop_back();
        if (w && li <= 0) PopupFadeOut(w);              // the whole menu goes: it fades (submenus just close)
        if (w) { PopupRevealStop(w); DestroyWindow(w); }
    }
    if (s_subLevel >= (int)s_levels.size()) s_subLevel = -1;
}

bool OpenLevel(HMENU menu, int x, int y, UINT flags, const RECT* parentItem) {
    Level L;
    L.menu = menu;
    L.items = ReadMenu(menu);
    if (L.items.empty()) return false;
    Layout(L);

    POINT anchor = { x, y };
    if (parentItem) anchor = { parentItem->right, parentItem->top };
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    const RECT wa = mi.rcWork;
    for (float ih = kItemH - 2; L.h > wa.bottom - wa.top && ih >= kMinItemH; ih -= 2) Layout(L, ih);
    L.h = std::min(L.h, (int)(wa.bottom - wa.top));      // (still too tall: it scrolls)
    int left, top;
    if (parentItem) {
        left = parentItem->right - (int)S(2);
        if (left + L.w > wa.right) left = parentItem->left - L.w + (int)S(2);
        top = parentItem->top - (int)S(kPad);
        if (top + L.h > wa.bottom) top = wa.bottom - L.h;
    } else {
        left = (flags & TPM_RIGHTALIGN) ? x - L.w : (flags & TPM_CENTERALIGN) ? x - L.w / 2 : x;
        top = (flags & TPM_BOTTOMALIGN) ? y - L.h : y;
        if (left + L.w > wa.right) left = (flags & TPM_RIGHTALIGN) ? wa.right - L.w : std::max((LONG)wa.left, (LONG)(x - L.w));
        if (top + L.h > wa.bottom) top = (y - L.h >= wa.top) ? y - L.h : wa.bottom - L.h;
    }
    left = std::max((int)wa.left, std::min(left, (int)wa.right - L.w));
    top = std::max((int)wa.top, top);

    HWND owner = s_levels.empty() ? s_owner : s_levels.back().wnd;
    L.wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"LyraMenu", L"", WS_POPUP,
                            left, top, L.w, L.h, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!L.wnd) return false;
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(L.wnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(L.wnd, kDwmDarkMode, &dark, sizeof(dark));
    s_levels.push_back(std::move(L));
    PopupShow(s_levels.back().wnd, false);
    return true;
}

void OpenSub(int li, int idx, bool keyboard) {
    if (li < 0 || li >= (int)s_levels.size()) return;
    Level& L = s_levels[li];
    if (idx < 0 || idx >= (int)L.items.size() || !L.items[idx].sub || !L.items[idx].enabled) return;
    if ((int)s_levels.size() > li + 1 && s_levels[li + 1].menu == L.items[idx].sub) {
        if (keyboard) for (size_t i = 0; i < s_levels[li + 1].items.size(); ++i)
            if (s_levels[li + 1].items[i].Selectable()) { SetHover(li + 1, (int)i, true); break; }
        return;
    }
    CloseLevelsFrom(li + 1);
    const RectF r = ItemRect(L, L.items[idx]);
    RECT wr;
    GetWindowRect(L.wnd, &wr);
    RECT pr = { wr.left + (LONG)r.X, wr.top + (LONG)r.Y, wr.left + (LONG)r.GetRight(), wr.top + (LONG)r.GetBottom() };
    HMENU sub = s_levels[li].items[idx].sub;
    if (!OpenLevel(sub, 0, 0, 0, &pr)) return;
    if (keyboard) {
        Level& S2 = s_levels.back();
        for (size_t i = 0; i < S2.items.size(); ++i) if (S2.items[i].Selectable()) { SetHover((int)s_levels.size() - 1, (int)i, true); break; }
    }
}

// The level and item under a point on the screen.
void HitAt(POINT pt, int& li, int& idx) {
    li = idx = -1;
    for (int i = (int)s_levels.size() - 1; i >= 0; --i) {
        RECT wr;
        GetWindowRect(s_levels[i].wnd, &wr);
        if (!PtInRect(&wr, pt)) continue;
        li = i;
        const float cy = (float)(pt.y - wr.top), cx = (float)(pt.x - wr.left);
        const Level& L = s_levels[i];
        if (StripAt(L, cy)) return;
        for (size_t k = 0; k < L.items.size(); ++k) {
            const RectF r = ItemRect(L, L.items[k]);
            if (cy >= r.Y && cy < r.GetBottom() && cx >= r.X && cx < r.GetRight()) { idx = (int)k; break; }
        }
        return;
    }
}

void Choose(int li, int idx) {
    const Item& it = s_levels[li].items[idx];
    s_result = (int)(s_overSide && it.side ? it.side : it.id);
    s_resultMenu = s_levels[li].menu;
    s_resultPos = it.pos;
    s_done = true;
    Log("menu: chose item %d (id %u)", it.pos, it.id);
}

void Cancel() { s_result = 0; s_resultMenu = nullptr; s_resultPos = -1; s_done = true; }

void Activate(int li, int idx, bool keyboard) {
    if (li < 0 || idx < 0 || idx >= (int)s_levels[li].items.size()) return;
    const Item& it = s_levels[li].items[idx];
    if (!it.Selectable()) return;
    if (it.slider) return;
    if (it.sub) OpenSub(li, idx, keyboard);
    else Choose(li, idx);
}

void OnMouseMove(POINT pt) {
    int li, idx;
    HitAt(pt, li, idx);
    if (li < 0) {
        // Outside: the deepest menu loses its highlight unless it leads to an open submenu.
        const int last = (int)s_levels.size() - 1;
        if (last >= 0) SetHover(last, -1);
        return;
    }
    const Level& L = s_levels[li];
    {
        POINT c = pt;
        ScreenToClient(L.wnd, &c);
        if (StripAt(L, (float)c.y)) SetTimer(L.wnd, kTimerScroll, 15, nullptr);     // (it stops by itself)
    }
    if (idx >= 0 && !L.items[idx].enabled) idx = -1;
    bool side = false;
    if (idx >= 0 && L.items[idx].side) {
        POINT c = pt;
        ScreenToClient(L.wnd, &c);
        side = SideRect(L, L.items[idx]).Contains((float)c.x, (float)c.y);
    }
    if (L.hover == idx) {
        if (side != s_overSide) { s_overSide = side; InvalidateRect(L.wnd, nullptr, FALSE); }
        return;
    }
    SetHover(li, idx);
    s_overSide = side;
    // Hovering an item of a menu closes the submenus beyond it (unless this item opens it).
    if ((int)s_levels.size() > li + 1 && !(idx >= 0 && L.items[idx].sub == s_levels[li + 1].menu)) CloseLevelsFrom(li + 1);
    if (idx >= 0 && L.items[idx].sub) {
        s_subLevel = li;
        s_subItem = idx;
        SetTimer(s_levels[0].wnd, kTimerSub, kSubDelayMs, nullptr);
    }
}

void MoveHover(int dir) {
    Level& L = s_levels.back();
    const int n = (int)L.items.size();
    if (!n) return;
    int i = L.hover;
    for (int step = 0; step < n; ++step) {
        i = (i < 0) ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
        if (L.items[i].Selectable()) { ScrollTo(L, L.items[i]); SetHover((int)s_levels.size() - 1, i); return; }
    }
}

bool HandleKey(UINT msg, WPARAM vk) {
    const int last = (int)s_levels.size() - 1;
    Level& L = s_levels[last];
    if (msg == WM_SYSKEYDOWN && (vk == VK_MENU || vk == VK_F10)) { Cancel(); return true; }
    switch (vk) {
    case VK_DOWN: MoveHover(1); break;
    case VK_UP: MoveHover(-1); break;
    case VK_HOME: SetHover(last, -1); MoveHover(1); break;
    case VK_END: SetHover(last, -1); MoveHover(-1); break;
    case VK_RIGHT:
        if (L.hover >= 0 && L.items[L.hover].slider) SliderSet(last, L.hover, L.items[L.hover].slider->value + kSliderStep);
        else if (L.hover >= 0 && L.items[L.hover].sub) OpenSub(last, L.hover, true);
        else if (L.hover >= 0 && L.items[L.hover].side) { s_overSide = true; InvalidateRect(L.wnd, nullptr, FALSE); }
        break;
    case VK_LEFT:
        if (s_overSide) { s_overSide = false; InvalidateRect(L.wnd, nullptr, FALSE); break; }
        if (L.hover >= 0 && L.items[L.hover].slider) SliderSet(last, L.hover, L.items[L.hover].slider->value - kSliderStep);
        else if (last > 0) CloseLevelsFrom(last);
        break;
    case VK_ESCAPE:
        if (last > 0) CloseLevelsFrom(last); else Cancel();
        break;
    case VK_RETURN: case VK_SPACE:
        if (L.hover >= 0) Activate(last, L.hover, true);
        break;
    default: break;
    }
    return true;
}

void HandleChar(wchar_t ch) {
    const int last = (int)s_levels.size() - 1;
    Level& L = s_levels[last];
    ch = (wchar_t)towlower(ch);
    for (size_t i = 0; i < L.items.size(); ++i) {
        const Item& it = L.items[i];
        if (!it.Selectable()) continue;
        const wchar_t first = it.mnemonic ? it.mnemonic : (it.text.empty() ? 0 : (wchar_t)towlower(it.text[0]));
        if (first == ch) { ScrollTo(L, it); SetHover(last, (int)i); if (it.mnemonic) Activate(last, (int)i, true); return; }
    }
}

// Messages of the menu loop. Returns true when the message was used up here.
bool Filter(MSG& m) {
    switch (m.message) {
    case WM_MOUSEMOVE: case WM_NCMOUSEMOVE:
        if (s_dragLevel >= 0) { SliderDrag(m.pt); return true; }
        // Windows sends one also when only what lies under a resting pointer has changed (the menu
        // scrolled with the keyboard): that must not take the highlight from the item reached.
        if (m.pt.x != s_movePt.x || m.pt.y != s_movePt.y) { s_movePt = m.pt; OnMouseMove(m.pt); }
        return true;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_NCLBUTTONDOWN: case WM_NCRBUTTONDOWN: case WM_NCMBUTTONDOWN:
    case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: {
        int li, idx;
        HitAt(m.pt, li, idx);
        if (li < 0) { Cancel(); return true; }
        s_downInside = true;
        if (idx >= 0 && s_levels[li].items[idx].slider) {
            s_dragLevel = li;
            s_dragItem = idx;
            SliderDrag(m.pt);
            return true;
        }
        if (idx >= 0) InvalidateRect(s_levels[li].wnd, nullptr, FALSE);
        return true;
    }
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_NCLBUTTONUP: case WM_NCRBUTTONUP: {
        if (s_dragLevel >= 0) { s_dragLevel = s_dragItem = -1; s_downInside = false; OnMouseMove(m.pt); return true; }
        int li, idx;
        HitAt(m.pt, li, idx);
        // The release of the click that opened the menu does not choose anything.
        const bool moved = std::abs(m.pt.x - s_openPt.x) > 3 || std::abs(m.pt.y - s_openPt.y) > 3;
        const bool ok = s_downInside || moved || GetTickCount() - s_openedAt > 300;
        s_downInside = false;
        if (li >= 0 && idx >= 0 && ok) Activate(li, idx, false);
        else if (li >= 0) InvalidateRect(s_levels[li].wnd, nullptr, FALSE);
        return true;
    }
    case WM_MOUSEWHEEL: {
        int li, idx;
        HitAt(m.pt, li, idx);
        if (idx >= 0 && s_levels[li].items[idx].slider)
            SliderSet(li, idx, s_levels[li].items[idx].slider->value + (GET_WHEEL_DELTA_WPARAM(m.wParam) > 0 ? kSliderStep : -kSliderStep));
        else if (li >= 0 && s_levels[li].Scrolls()) {
            CloseLevelsFrom(li + 1);
            ScrollBy(s_levels[li], -(float)GET_WHEEL_DELTA_WPARAM(m.wParam) / WHEEL_DELTA * S(kItemH) * 3);
            OnMouseMove(m.pt);
        }
        return true;
    }
    case WM_MBUTTONUP: case WM_XBUTTONUP: case WM_MOUSEHWHEEL:
        return true;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        return HandleKey(m.message, m.wParam);
    case WM_CHAR:
        HandleChar((wchar_t)m.wParam);
        return true;
    case WM_KEYUP: case WM_SYSKEYUP: case WM_SYSCHAR: case WM_DEADCHAR: case WM_SYSDEADCHAR:
        return true;
    }
    return false;
}

LRESULT CALLBACK MenuProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        const int li = LevelOf(h);
        if (li >= 0) Paint(s_levels[li], hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_TIMER: {
        const int li = LevelOf(h);
        if (wParam == kTimerPill) {
            if (li < 0 || !PillStep(s_levels[li])) KillTimer(h, kTimerPill);
            return 0;
        }
        if (wParam == kTimerScroll) {                    // the pointer rests on an arrow
            POINT p;
            GetCursorPos(&p);
            RECT r;
            GetWindowRect(h, &r);
            const int way = li >= 0 && PtInRect(&r, p) ? StripAt(s_levels[li], (float)(p.y - r.top)) : 0;
            if (!way) { KillTimer(h, kTimerScroll); return 0; }
            CloseLevelsFrom(li + 1);
            ScrollBy(s_levels[li], way * S(5));
            return 0;
        }
        if (wParam == kTimerSub) {
            KillTimer(h, kTimerSub);
            if (s_subLevel >= 0 && s_subLevel < (int)s_levels.size() && s_levels[s_subLevel].hover == s_subItem)
                OpenSub(s_subLevel, s_subItem, false);
            s_subLevel = s_subItem = -1;
            return 0;
        }
        break;
    }
    case WM_CANCELMODE:
        Cancel();
        return 0;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

}  // namespace

void MenuSetIcon(HMENU menu, UINT id, const wchar_t* glyph) {
    MENUITEMINFOW mi = { sizeof(mi) };
    mi.fMask = MIIM_DATA;
    mi.dwItemData = (ULONG_PTR)glyph;
    SetMenuItemInfoW(menu, id, FALSE, &mi);
}

void MenuSetSlider(HMENU menu, UINT id, int value, int max, std::function<void(int)> changed) {
    s_sliders.push_back(std::make_unique<Slider>(Slider{ menu, id, std::clamp(value, 0, max), max, std::move(changed) }));
}

void MenuSetSide(HMENU menu, UINT id, UINT sideId, const wchar_t* glyph) { s_sides.push_back({ menu, id, sideId, glyph }); }

bool MenuActive() { return s_active; }
void MenuCancel() { if (s_active) Cancel(); }

int MenuTrack(HMENU menu, UINT flags, int x, int y, HWND owner, HMENU* chosenMenu, int* chosenPos) {
    if (chosenMenu) *chosenMenu = nullptr;
    if (chosenPos) *chosenPos = -1;
    if (s_active || !menu) return 0;
    if (owner == g_hWnd && g_hWnd) {                       // on the rows at the bottom of the window: upwards
        POINT p = { x, y };
        ScreenToClient(g_hWnd, &p);
        if (ChromeMenuPoint(p)) {
            ClientToScreen(g_hWnd, &p);
            y = p.y;
            flags |= TPM_BOTTOMALIGN;
        }
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = MenuProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"LyraMenu";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return 0;
        registered = true;
    }
    s_fText = UiFont(S(13));
    s_fKeys = UiFont(S(12));
    s_fIcon = MakeIconFont(S(15));
    s_fIconSm = MakeIconFont(S(12));
    s_owner = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
    if (owner && owner != s_owner && IsWindowVisible(owner)) s_owner = owner;
    s_levels.reserve(8);
    s_active = true;
    s_done = s_downInside = false;
    s_result = 0;
    s_resultMenu = nullptr;
    s_resultPos = -1;
    s_subLevel = s_subItem = -1;
    s_dragLevel = s_dragItem = -1;
    s_movePt = { LONG_MIN, LONG_MIN };
    s_openedAt = GetTickCount();
    GetCursorPos(&s_openPt);
    if (!OpenLevel(menu, x, y, flags, nullptr)) { s_active = false; return 0; }
    HWND root = s_levels[0].wnd;
    Log("menu: open, %zu item(s)", s_levels[0].items.size());
    SetCapture(root);
    SetCursor(LoadCursor(nullptr, IDC_ARROW));
    HWND fg = GetForegroundWindow();

    MSG m;
    while (!s_done) {
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got == 0) { PostQuitMessage((int)m.wParam); break; }
        if (got < 0) break;
        if (!Filter(m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (s_done) break;
        // Another window took the mouse, or the user switched to another program.
        if (GetCapture() != root || GetForegroundWindow() != fg) {
            Log("menu: dismissed (%ls)", GetCapture() != root ? L"the mouse capture was taken" : L"another window came to the front");
            Cancel();
        }
    }

    if (GetCapture() == root) ReleaseCapture();
    CloseLevelsFrom(0);
    s_sliders.clear();
    s_sides.clear();
    s_overSide = false;
    s_active = false;
    if (chosenMenu) *chosenMenu = s_resultMenu;
    if (chosenPos) *chosenPos = s_resultPos;
    return s_result;
}
