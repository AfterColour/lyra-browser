// Lyra - the tab overview.
//
// One window over the page area, put together by the graphics card from DirectComposition visuals:
// a card per tab (picture, title), frames around the groups, a ring around the chosen card. Opening
// it is a camera moving back: at first the open tab's card fills the page area exactly, then the
// whole sheet shrinks until all cards fit. Opening a tab is the same the other way around. The
// page itself stays where it is underneath; once the sheet is still, the open tab's card shows it
// live (a DWM thumbnail of the window), the other cards show their last picture.
#include "ui/Overview.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/Favicons.h"
#include "browser/Session.h"
#include "browser/SplitView.h"
#include "browser/Tab.h"
#include "browser/TabGroups.h"
#include "browser/TabManager.h"
#include "browser/Workspaces.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/AddressBar.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/Compositor.h"
#include "ui/Customize.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/Suggestions.h"
#include "ui/TabTransition.h"
#include "ui/Theme.h"

#include <WebKit/WKPagePrivate.h>
#include <dwmapi.h>
#include <functional>
#include <map>
#include <set>

using Microsoft::WRL::ComPtr;

namespace {

using Surface = ComPtr<IDCompositionSurface>;

struct Layer {
    ComPtr<IDCompositionVisual> v;
    ComPtr<IDCompositionRectangleClip> clip;
    ComPtr<IDCompositionEffectGroup> fx;
    float op = -1;
};

struct Card {
    unsigned long long id = 0;
    RectF to, cur;                   // the picture's place on the sheet (the title is under it)
    float op = 0, opTo = 1;
    bool  placed = false;            // has been somewhere already: moves from there
    bool  gone = false;              // its tab closed: fades
    int   block = 0;                 // index into s_blocks
    std::wstring look;               // what the title and picture were drawn from
    ULONGLONG thumbAt = 0;
    int   pw = 0, ph = 0;            // the picture's size
    Layer box, pic, full, title, edge;
};

struct Block {                       // the tabs without a group, or a group
    unsigned group = 0;
    RectF frame;
    std::wstring look;
    Layer l;
    float op = 0;
};

std::map<unsigned long long, std::unique_ptr<TabThumb>> s_thumbs;
constexpr size_t kMaxThumbs = 60;

HWND s_wnd = nullptr, s_live = nullptr;
HTHUMBNAIL s_thumb = nullptr;
ComPtr<IDCompositionTarget> s_target;
ComPtr<IDCompositionVisual> s_root, s_scene;
ComPtr<IDCompositionRectangleClip> s_rootClip;
Layer s_back, s_ring, s_hoverRing, s_close, s_plus, s_bar, s_note;
Surface s_edgePic, s_ringPic, s_hoverPic, s_closePic, s_closeHotPic, s_fullPic, s_barPic;
std::vector<std::unique_ptr<Card>> s_cards;
std::vector<Block> s_blocks;

bool  s_open = false, s_closing = false, s_busy = false, s_fielding = false;
int   s_w = 0, s_h = 0;              // the page area
float s_cw = 0, s_ch = 0, s_titleH = 0, s_gap = 0;
int   s_cols = 1;
float s_sheetH = 0;
float s_scroll = 0, s_scrollTo = 0;
RectF s_plusRect;
bool  s_plusOn = false;

float s_cam = 0, s_camFrom = 0, s_camTo = 0;   // 0: the page fills the window, 1: the whole sheet
double s_camAt = 0, s_last = 0;
unsigned long long s_focus = 0;      // the card the camera goes to or comes from (0: the "new tab" tile)
unsigned long long s_fullId = 0;     // whose whole picture s_fullPic is
int   s_fullW = 0, s_fullH = 0;

unsigned long long s_sel = 0, s_hover = 0;
bool  s_hoverClose = false, s_hoverPlus = false;
std::wstring s_filter;
std::wstring s_seen;                 // the tabs as they were last laid out

unsigned long long s_press = 0, s_drag = 0;
bool  s_pressClose = false, s_pressPlus = false;
POINT s_pressAt = {}, s_mouse = {};
int   s_dropBlock = -1;
unsigned long long s_dropBy = 0;     // dropped beside this card
bool  s_dropAfter = false;

std::vector<unsigned long long> s_ask;   // tabs whose picture the engine is still to give
bool  s_asking = false;
int   s_frames = 0;

constexpr UINT_PTR kSyncTimer = 1, kFocusTimer = 2;
constexpr UINT kSetCue = 0x1501;     // EM_SETCUEBANNER

float Clamp(float v, float a, float b) { return std::max(a, std::min(b, v)); }
float Ramp(float x, float a, float b) { return Clamp((x - a) / (b - a), 0, 1); }
float Mix(float a, float b, float k) { return a + (b - a) * k; }

RECT Area() { return RECT{ (LONG)g_L.pageL, (LONG)g_L.pageT, (LONG)g_L.pageR, (LONG)g_L.pageB }; }

int Columns(float w) {
    const float avail = w - 2 * S(24);
    return std::max(1, std::min(6, (int)std::floor((avail + S(16)) / S(264) + 0.35f)));
}
float CardWidth(float w, int cols) {
    return std::max(S(80), std::floor(std::min(S(420), (w - 2 * S(24) - (cols - 1) * S(16)) / cols)));
}

Card* Find(unsigned long long id) {
    for (auto& c : s_cards) if (c->id == id && !c->gone) return c.get();
    return nullptr;
}

// ---- visuals -------------------------------------------------------------------------------------
bool Make(Layer& l, IDCompositionVisual* parent, IDCompositionSurface* s, bool clip = false) {
    l = Layer();
    if (FAILED(g_comp.dc->CreateVisual(&l.v)) || FAILED(g_comp.dc->CreateEffectGroup(&l.fx))) return false;
    if (clip && SUCCEEDED(g_comp.dc->CreateRectangleClip(&l.clip))) l.v->SetClip(l.clip.Get());
    if (s) l.v->SetContent(s);
    l.v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
    l.v->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT);
    l.v->SetEffect(l.fx.Get());
    parent->AddVisual(l.v.Get(), FALSE, nullptr);          // over the ones before it
    return true;
}
void Opacity(Layer& l, float o) {
    o = Clamp(o, 0, 1);
    if (!l.v || l.op == o) return;
    l.op = o;
    l.fx->SetOpacity(o);
}
void Move(Layer& l, float x, float y, float sx = 1, float sy = 1) {
    if (!l.v) return;
    D2D_MATRIX_3X2_F m = { sx, 0, 0, sy, x, y };
    l.v->SetTransform(m);
}
void Clip(Layer& l, float w, float h, float r) {
    if (!l.clip) return;
    auto& c = l.clip;
    c->SetLeft(0.f); c->SetTop(0.f); c->SetRight(w); c->SetBottom(h);
    c->SetTopLeftRadiusX(r); c->SetTopRightRadiusX(r); c->SetBottomLeftRadiusX(r); c->SetBottomRightRadiusX(r);
    c->SetTopLeftRadiusY(r); c->SetTopRightRadiusY(r); c->SetBottomLeftRadiusY(r); c->SetBottomRightRadiusY(r);
}
void Raise(Layer& l) {                                     // over everything else on the sheet
    if (!l.v) return;
    s_scene->RemoveVisual(l.v.Get());
    s_scene->AddVisual(l.v.Get(), FALSE, nullptr);
}
Surface Paint(float w, float h, const std::function<void(UiGraphics&)>& draw) {
    Bitmap b(std::max(1, (int)std::ceil(w)), std::max(1, (int)std::ceil(h)), PixelFormat32bppPARGB);
    {
        UiGraphics g(&b);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        draw(g);
    }
    return CompUpload(b);
}
void StrokeRound(UiGraphics& g, const Color& c, const RectF& r, float rad, float width) {
    GraphicsPath p;
    AddRound(p, r, rad);
    Pen pen(c, width);
    g.DrawPath(&pen, &p);
}
Color With(const Color& c, int alpha) { return Color((BYTE)alpha, c.GetR(), c.GetG(), c.GetB()); }
Color Back() { return With(g_th.frame, 255); }

// ---- pictures ------------------------------------------------------------------------------------
std::wstring TitleOf(const Tab& t) {
    if (!t.title.empty()) return t.title;
    const std::wstring host = HostOf(t.url);
    return host.empty() ? std::wstring(Tr(L"New tab", L"Новая вкладка")) : host;
}

std::wstring Marks(const Tab& t) {
    return std::wstring(t.sleeping ? L"s" : L"") + (t.pinned ? L"p" : L"") + (t.muted ? L"m" : t.audible ? L"a" : L"") + (!t.privateTab && FaviconFor(t.url) ? L"i" : L"");
}

void DrawCard(Card& c, const Tab& t) {
    const std::wstring look = TitleOf(t) + L"\x1f" + t.url + L"\x1f" + Marks(t) + std::to_wstring((int)s_cw);
    auto th = s_thumbs.find(t.id);
    const ULONGLONG at = th == s_thumbs.end() ? 1 : th->second->at;
    const bool newLook = look != c.look;
    if (newLook) {
        c.look = look;
        c.title.v->SetContent(Paint(s_cw, s_titleH, [&](UiGraphics& g) {
            const float ic = std::floor(S(16)), y = std::floor((s_titleH - ic) / 2);
            float x = S(2), right = s_cw - S(2);
            DrawTabIcon(g, t, RectF(x, y, ic, ic));
            x += ic + S(7);
            auto mark = [&](const wchar_t* glyph) {
                right -= S(18);
                DrawGlyph(g, glyph, RectF(right, 0, S(18), s_titleH), g_th.icon, g_fCaption.get());
            };
            if (t.pinned) mark(L"\uE718");
            if (t.muted) mark(L"\uE74F"); else if (t.audible) mark(L"\uE767");
            if (t.sleeping) mark(L"\uE708");
            StringFormat f(StringFormat::GenericTypographic());
            f.SetFormatFlags(StringFormatFlagsNoWrap);
            f.SetTrimming(StringTrimmingEllipsisCharacter);
            f.SetLineAlignment(StringAlignmentCenter);
            SolidBrush b(g_th.text);
            const std::wstring s = TitleOf(t);
            g.DrawString(s.c_str(), -1, g_fTab.get(), RectF(x, 0, std::max(1.f, right - x - S(4)), s_titleH), &f, &b);
        }).Get());
    }
    if (at != 1 && at != c.thumbAt) {
        const TabThumb& m = *th->second;
        c.pw = m.w; c.ph = m.h;
        c.pic.v->SetContent(CompUpload(m.px.data(), m.w * 4, m.w, m.h, true).Get());
        c.thumbAt = at;
    } else if (at == 1 && (newLook || c.thumbAt != 1)) {   // no picture: the site's icon
        c.pw = (int)s_cw; c.ph = (int)std::ceil(s_ch);
        c.pic.v->SetContent(Paint(s_cw, s_ch, [&](UiGraphics& g) {
            g.Clear(With(g_th.page, 255));
            const float k = 2.5f, d = std::floor(S(16));
            g.TranslateTransform(std::floor((s_cw - d * k) / 2), std::floor((s_ch - d * k) / 2));
            g.ScaleTransform(k, k);
            DrawTabIcon(g, t, RectF(0, 0, d, d));
        }).Get());
        c.thumbAt = 1;
    }
}

void SharedPictures() {
    const float m = S(5), rad = S(8);
    s_edgePic = Paint(s_cw, s_ch, [&](UiGraphics& g) {
        StrokeRound(g, g_dark ? Color(38, 255, 255, 255) : Color(34, 0, 0, 0), RectF(.5f, .5f, std::floor(s_cw) - 1, std::floor(s_ch) - 1), rad, 1);
    });
    auto ring = [&](const Color& c, float width) {
        return Paint(s_cw + 2 * m, s_ch + 2 * m, [&](UiGraphics& g) {
            StrokeRound(g, c, RectF(m - S(3), m - S(3), s_cw + S(6), s_ch + S(6)), rad + S(3), width);
        });
    };
    s_ringPic = ring(g_th.accent, S(2));
    s_hoverPic = ring(With(g_th.text, 70), S(1.5f));
    const float d = std::floor(S(22));
    auto close = [&](bool hot) {
        return Paint(d, d, [&](UiGraphics& g) {
            FillRound(g, Back(), RectF(0, 0, d, d), S(6));
            if (hot) FillRound(g, g_th.hover, RectF(0, 0, d, d), S(6));
            DrawGlyph(g, L"\uE711", RectF(0, 0, d, d), hot ? g_th.text : g_th.icon, g_fCaption.get());
        });
    };
    s_closePic = close(false);
    s_closeHotPic = close(true);
    s_barPic = Paint(S(3), s_ch, [&](UiGraphics& g) { FillRound(g, g_th.accent, RectF(0, 0, S(3), s_ch), S(1.5f)); });
}

void Run();
void OnPicture(const void* pixels, uint32_t w, uint32_t h, uint32_t stride, void* ctx);

void AskNext() {
    while (!s_asking && s_open && !s_closing && !s_ask.empty()) {
        const unsigned long long id = s_ask.front();
        s_ask.erase(s_ask.begin());
        TabHere t = FindTab(id);
        if (!t || !t->page || t->edge || !t->hwnd || t->state != TabState::Live || t->lazyPending || t->sleeping || t == ActiveTab()) continue;
        if (t->url.empty() || t->url == L"about:blank") continue;
        s_asking = true;
        const int w = OverviewThumbWidth();
        WKPageTakeSnapshot(t->page, (uint32_t)w, (uint32_t)w, OnPicture, (void*)(uintptr_t)id);
    }
}

void OnPicture(const void* pixels, uint32_t w, uint32_t h, uint32_t stride, void* ctx) {
    s_asking = false;
    const unsigned long long id = (unsigned long long)(uintptr_t)ctx;
    TabHere t = FindTab(id);
    if (pixels && w && h && t) {
        auto th = std::make_unique<TabThumb>();
        th->w = (int)w; th->h = (int)h;
        th->px.resize((size_t)w * h);
        for (uint32_t y = 0; y < h; ++y) {
            const DWORD* src = (const DWORD*)((const BYTE*)pixels + (size_t)y * stride);
            for (uint32_t x = 0; x < w; ++x) th->px[(size_t)y * w + x] = src[x] | 0xFF000000u;
        }
        OverviewKeepThumb(id, std::move(th));
        if (s_open) if (Card* c = Find(id)) { DrawCard(*c, *t); Run(); }
    }
    AskNext();
}

// The tabs whose picture is missing or a while old, asked for one after another.
void AskPictures() {
    s_ask.clear();
    const ULONGLONG now = GetTickCount64();
    for (int pass = 0; pass < 2; ++pass)                   // first those without any
        for (auto& c : s_cards) {
            auto it = s_thumbs.find(c->id);
            const bool none = it == s_thumbs.end();
            if (pass == 0 ? none : !none && now - it->second->at > 20000) s_ask.push_back(c->id);
        }
    AskNext();
}

// The whole picture of a tab, for the moment its card is as large as the page.
void FullPicture(unsigned long long id, HBITMAP bmp) {
    s_fullPic.Reset();
    s_fullId = id;
    DIBSECTION d = {};
    if (bmp && GetObject(bmp, sizeof(d), &d) && d.dsBm.bmBits) {
        GdiFlush();
        s_fullW = d.dsBm.bmWidth;
        s_fullH = std::abs(d.dsBm.bmHeight);
        s_fullPic = CompUpload(d.dsBm.bmBits, d.dsBm.bmWidthBytes, s_fullW, s_fullH, true);
    }
    for (auto& c : s_cards) if (c->full.v) c->full.v->SetContent(c->id == id ? s_fullPic.Get() : nullptr);
}

// ---- the sheet -----------------------------------------------------------------------------------
std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

bool Matches(const Tab& t) {
    if (s_filter.empty()) return true;
    const TabGroup* g = FindTabGroup(t.group);
    const std::wstring hay = Lower(t.title + L" " + t.url + L" " + (g ? g->name : std::wstring()));
    size_t i = 0;
    while (i < s_filter.size()) {
        size_t e = s_filter.find(L' ', i);
        if (e == std::wstring::npos) e = s_filter.size();
        if (e > i && hay.find(s_filter.substr(i, e - i)) == std::wstring::npos) return false;
        i = e + 1;
    }
    return true;
}

std::wstring Snapshot() {
    std::wstring s;
    for (int i = 0, n = WsTabEnd(); i < n; ++i) {
        const Tab& t = *g_tabs[i];
        s += std::to_wstring(t.id) + L":" + std::to_wstring(t.group) + Marks(t) + t.title + L"\n";
    }
    for (const TabGroup& g : g_groups) s += std::to_wstring(g.id) + L"/" + std::to_wstring(g.color) + g.name + L"\n";
    return s + s_filter;
}

void Arrange() {
    s_seen = Snapshot();
    const float pad = S(24), in = S(7), label = S(26);
    s_gap = S(16);
    s_titleH = std::floor(S(30));
    const float shape = Clamp((float)s_h / (float)std::max(1, s_w), .5f, .8f), below = s_titleH + std::floor(S(10));
    s_cols = Columns((float)s_w);
    // Many tabs: smaller cards, until all are in sight or the cards would get too small to tell apart.
    const int all = WsTabEnd() + 1;
    while (s_cols < 8 && CardWidth((float)s_w, s_cols + 1) >= S(168) &&
           pad + ((all + s_cols - 1) / s_cols) * (CardWidth((float)s_w, s_cols) * shape + below) > s_h) ++s_cols;
    const float cw = CardWidth((float)s_w, s_cols), ch = std::floor(cw * shape);
    if (cw != s_cw || ch != s_ch || !s_edgePic) {
        s_cw = cw; s_ch = ch;
        SharedPictures();
        for (auto& c : s_cards) { c->look.clear(); c->thumbAt = 0; if (c->edge.v) c->edge.v->SetContent(s_edgePic.Get()); }
        s_ring.v->SetContent(s_ringPic.Get());
        s_hoverRing.v->SetContent(s_hoverPic.Get());
        s_bar.v->SetContent(s_barPic.Get());
        s_plus.v->SetContent(Paint(s_cw, s_ch, [&](UiGraphics& g) {
            GraphicsPath p;
            AddRound(p, RectF(.5f, .5f, std::floor(s_cw) - 1, std::floor(s_ch) - 1), S(8));
            SolidBrush b(With(g_th.text, g_dark ? 14 : 11));
            g.FillPath(&b, &p);
            DrawGlyph(g, L"\uE710", RectF(0, 0, s_cw, s_ch), g_th.icon, g_fIcon.get());
        }).Get());
    }
    // Which tab is in which block: the ones without a group first, then group after group.
    std::vector<std::vector<int>> tabs(1);
    std::vector<unsigned> groups{ 0 };
    int matches = 0;
    std::set<unsigned long long> there;
    for (int i = 0, n = WsTabEnd(); i < n; ++i) {
        const Tab& t = *g_tabs[i];
        there.insert(t.id);
        if (!Find(t.id)) {
            auto c = std::make_unique<Card>();
            c->id = t.id;
            if (!Make(c->box, s_scene.Get(), nullptr) || !Make(c->pic, c->box.v.Get(), nullptr, true) || !Make(c->title, c->box.v.Get(), nullptr) ||
                !Make(c->full, c->box.v.Get(), nullptr, true) || !Make(c->edge, c->box.v.Get(), s_edgePic.Get())) continue;
            Opacity(c->box, 0);
            s_cards.push_back(std::move(c));
        }
        if (!Matches(t)) continue;
        ++matches;
        size_t b = 0;
        if (s_filter.empty() && t.group && FindTabGroup(t.group)) {
            b = std::find(groups.begin(), groups.end(), t.group) - groups.begin();
            if (b == groups.size()) { groups.push_back(t.group); tabs.emplace_back(); }
        }
        tabs[b].push_back(i);
    }
    for (auto& c : s_cards) {
        c->opTo = 0;
        if (!there.count(c->id)) c->gone = true;
        else if (TabHere t = FindTab(c->id)) DrawCard(*c, *t);
    }
    s_plusOn = s_filter.empty() && WsTabEnd() < metrics::kMaxTabs;
    const int loose = (int)tabs[0].size() + (s_plusOn ? 1 : 0);
    // One short row only: in the middle.
    const int across = groups.size() == 1 ? std::min(s_cols, std::max(1, loose)) : s_cols;
    const float x0 = std::floor((s_w - (across * s_cw + (across - 1) * s_gap)) / 2);
    const float rowH = s_ch + below;
    float y = pad;
    std::vector<Block> blocks(groups.size());
    int col = 0;
    float lineH = 0;
    for (size_t b = 0; b < groups.size(); ++b) {
        const bool first = b == 0;
        const int count = first ? loose : (int)tabs[b].size();
        if (!count) continue;
        const int span = first ? s_cols : std::min(s_cols, count), rows = (count + span - 1) / span;
        if (!first && col && col + span > s_cols) { y += lineH; col = 0; lineH = 0; }
        const float bx = x0 + col * (s_cw + s_gap), by = first ? y : y + label;
        for (int k = 0; k < count; ++k) {
            const RectF r(bx + (k % span) * (s_cw + s_gap), by + (k / span) * rowH, s_cw, s_ch);
            if (k == (int)tabs[b].size()) { s_plusRect = r; continue; }
            Card* c = Find(g_tabs[tabs[b][k]]->id);
            if (!c) continue;
            c->to = r;
            c->opTo = 1;
            c->block = (int)b;
            if (!c->placed) { c->cur = r; c->placed = true; }
        }
        blocks[b].group = groups[b];
        if (first) { y += rows * rowH + S(6); continue; }
        blocks[b].frame = RectF(bx - in, y - S(2), span * s_cw + (span - 1) * s_gap + 2 * in, label + rows * rowH - S(2));
        col += span;
        lineH = std::max(lineH, label + rows * rowH + s_gap);
    }
    s_sheetH = y + lineH + S(10);
    s_scrollTo = Clamp(s_scrollTo, 0, std::max(0.f, s_sheetH - s_h));

    for (size_t b = 1; b < blocks.size(); ++b) {           // the frames
        Block& n = blocks[b];
        for (Block& o : s_blocks)
            if (o.group == n.group && o.l.v) { n.l = std::move(o.l); n.look = std::move(o.look); n.op = o.op; o.l = Layer(); break; }
        const TabGroup& g = *FindTabGroup(n.group);
        const std::wstring look = std::to_wstring((int)n.frame.Width) + L"x" + std::to_wstring((int)n.frame.Height) + L"/" + std::to_wstring(g.color) + g.name;
        if (!n.l.v) {
            if (!Make(n.l, s_scene.Get(), nullptr)) continue;
            s_scene->RemoveVisual(n.l.v.Get());            // under the cards
            s_scene->AddVisual(n.l.v.Get(), TRUE, nullptr);
        }
        if (look != n.look) {
            n.look = look;
            n.l.v->SetContent(Paint(n.frame.Width, n.frame.Height, [&](UiGraphics& gr) {
                const Color c = TabGroupColor(g.color);
                const RectF r(.75f, .75f, std::floor(n.frame.Width) - 1.5f, std::floor(n.frame.Height) - 1.5f);
                FillRound(gr, With(c, g_dark ? 22 : 16), r, S(12));
                StrokeRound(gr, With(c, 150), r, S(12), S(1));
                const float d = S(8), lx = in + S(2);
                SolidBrush dot(c), ink(g_th.text);
                gr.FillEllipse(&dot, RectF(lx, S(2) + (label - d) / 2, d, d));
                StringFormat f(StringFormat::GenericTypographic());
                f.SetFormatFlags(StringFormatFlagsNoWrap);
                f.SetTrimming(StringTrimmingEllipsisCharacter);
                f.SetLineAlignment(StringAlignmentCenter);
                gr.DrawString(g.name.c_str(), -1, g_fTabBold.get(), RectF(lx + d + S(7), S(2), n.frame.Width - lx - d - S(16), label), &f, &ink);
            }).Get());
        }
    }
    for (Block& o : s_blocks) if (o.l.v) s_scene->RemoveVisual(o.l.v.Get());
    s_blocks = std::move(blocks);

    // The chosen card: the one typed for, or the open tab.
    const Card* sel = Find(s_sel);
    if (!sel || sel->opTo == 0) {
        s_sel = 0;
        const Tab* a = ActiveTab();
        if (a && s_filter.empty()) s_sel = a->id;
        else if (!tabs[0].empty()) s_sel = g_tabs[tabs[0][0]]->id;
    }
    if (!matches && !s_filter.empty()) {
        const float w = std::min((float)s_w, S(560)), h = S(60);
        s_note.v->SetContent(Paint(w, h, [&](UiGraphics& g) {
            StringFormat f;
            f.SetAlignment(StringAlignmentCenter);
            SolidBrush b(g_th.text2);
            const std::wstring s = Tr(L"No such tab. Press Enter to open the address or search.",
                                      L"Такой вкладки нет. Enter откроет адрес или поиск.");
            g.DrawString(s.c_str(), -1, g_fTab.get(), RectF(0, 0, w, h), &f, &b);
        }).Get());
        Move(s_note, std::floor((s_w - w) / 2), S(72));
        Opacity(s_note, 1);
    } else Opacity(s_note, 0);
    for (Layer* l : { &s_ring, &s_hoverRing, &s_close, &s_bar }) Raise(*l);
}

void Show(const RectF& r, bool animate) {                  // scrolls it into view
    const float top = r.Y - S(34), bottom = r.GetBottom() + s_titleH + S(14);
    if (top < s_scrollTo) s_scrollTo = top;
    else if (bottom > s_scrollTo + s_h) s_scrollTo = bottom - s_h;
    s_scrollTo = Clamp(s_scrollTo, 0, std::max(0.f, s_sheetH - s_h));
    if (!animate) s_scroll = s_scrollTo;
}

RectF FocusRect() {
    if (const Card* c = Find(s_focus)) if (c->placed) return c->cur;
    return s_plusRect;
}

// ---- the open tab, live --------------------------------------------------------------------------
void LiveHide() {
    if (s_thumb) { DwmUnregisterThumbnail(s_thumb); s_thumb = nullptr; }
    if (s_live && IsWindowVisible(s_live)) ShowWindow(s_live, SW_HIDE);
}

void LiveShow() {
    const Tab* a = ActiveTab();
    const Card* c = a ? Find(a->id) : nullptr;
    RectF r = c ? c->cur : RectF();
    r.Y -= s_scroll;
    RectF v;
    if (!c || c->op < 1 || s_drag || MenuActive() || !a->hwnd || !IsWindowVisible(a->hwnd) || TransitionCovering() ||
        !RectF::Intersect(v, r, RectF(0, 0, (float)s_w, (float)s_h)) || v.Height < S(20)) { LiveHide(); return; }
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
            if (m == WM_NCHITTEST) return HTTRANSPARENT;   // (the overview under it, the same thread's)
            if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
            return DefWindowProcW(h, m, w, l);
        };
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraOverviewLive";
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        registered = RegisterClassW(&wc) != 0;
    }
    if (!s_live) {
        s_live = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"LyraOverviewLive", L"", WS_POPUP, 0, 0, 1, 1, s_wnd, nullptr, hi, nullptr);
        if (!s_live) return;
        const int round = 2 /* DWMWCP_ROUND */;
        const COLORREF none = 0xFFFFFFFE /* DWMWA_COLOR_NONE */;
        DwmSetWindowAttribute(s_live, 33, &round, sizeof(round));
        DwmSetWindowAttribute(s_live, 34, &none, sizeof(none));
    }
    if (!s_thumb && FAILED(DwmRegisterThumbnail(s_live, g_hWnd, &s_thumb))) { s_thumb = nullptr; LiveHide(); return; }
    const RECT pa = Area();
    const float k = (float)s_w / s_cw;                     // page pixels per card pixel
    const int x = (int)std::lround(v.X), y = (int)std::lround(v.Y), w = (int)std::lround(v.Width), h = (int)std::lround(v.Height);
    DWM_THUMBNAIL_PROPERTIES p = {};
    p.dwFlags = DWM_TNP_RECTSOURCE | DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY | DWM_TNP_OPACITY;
    p.rcDestination = { 0, 0, w, h };
    p.rcSource = { pa.left, pa.top + (LONG)std::lround((v.Y - r.Y) * k), pa.right,
                   std::min(pa.bottom, pa.top + (LONG)std::lround((v.Y - r.Y + v.Height) * k)) };
    p.fVisible = TRUE;
    p.fSourceClientAreaOnly = TRUE;
    p.opacity = 255;
    DwmUpdateThumbnailProperties(s_thumb, &p);
    POINT o = { pa.left + x, pa.top + y };
    ClientToScreen(g_hWnd, &o);
    SetWindowPos(s_live, HWND_TOP, o.x, o.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ---- frames --------------------------------------------------------------------------------------
void Frame() {
    const float k = s_cam;
    const RectF f = FocusRect();
    const float fy = f.Y - s_scroll;
    const float z = f.Width > 0 ? (float)s_w / f.Width : 1.f;          // the sheet's size at cam 0
    const float s = std::exp(std::log(z) * (1 - k));
    // The point that stays in place while the sheet grows from 1 to z and the card ends up at 0, 0.
    const float cx = z > 1.001f ? z * f.X / (z - 1) : 0, cy = z > 1.001f ? z * fy / (z - 1) : 0;
    {
        D2D_MATRIX_3X2_F m = { s, 0, 0, s, (1 - s) * cx, (1 - s) * cy - s * s_scroll };
        s_scene->SetTransform(m);
    }
    const float rest = Ramp(k, .25f, .9f);                 // what shows only with the whole sheet
    for (auto& c : s_cards) {
        const bool focus = c->id == s_focus && !c->gone;
        const bool drag = c->id == s_drag && !c->gone;
        float x = c->cur.X, y = c->cur.Y;
        if (drag) { x += (float)(s_mouse.x - s_pressAt.x); y += (float)(s_mouse.y - s_pressAt.y); }
        Move(c->box, x, y);
        Opacity(c->box, focus && s_cam < 1 ? 1.f : c->op * Ramp(k, 0, .5f) * (drag ? .85f : 1.f));
        if (!c->pw) continue;
        const float q = s_cw / c->pw;
        Move(c->pic, 0, 0, q, q);
        Clip(c->pic, (float)c->pw, std::min((float)c->ph, s_ch / q), S(8) / q);
        Move(c->title, 0, s_ch);
        Opacity(c->title, rest);
        Opacity(c->edge, rest);
        if (focus && s_fullPic && s_fullId == c->id) {
            const float fq = s_cw / s_fullW;
            Move(c->full, 0, 0, fq, fq);
            Clip(c->full, (float)s_fullW, Mix((float)s_fullH, std::min((float)s_fullH, s_ch / fq), k), S(8) / fq * k);
            Opacity(c->full, c->thumbAt == 1 ? 1.f : Ramp(s, 1.f, 1.35f));   // the small picture is sharper in the small card
        } else Opacity(c->full, 0);
    }
    for (Block& b : s_blocks) if (b.l.v) { Move(b.l, b.frame.X, b.frame.Y); Opacity(b.l, b.op * rest); }
    Move(s_plus, s_plusRect.X, s_plusRect.Y);
    Opacity(s_plus, !s_plusOn ? 0 : !s_focus && s_closing ? 1 : rest * (s_hoverPlus ? 1.f : .7f));
    const float m = S(5);
    auto ring = [&](Layer& l, unsigned long long id, bool on) {
        const Card* c = Find(id);
        on = on && c && c->opTo > 0 && !s_drag;
        if (on) Move(l, c->cur.X - m, c->cur.Y - m);
        Opacity(l, on ? rest * c->op : 0);
    };
    ring(s_ring, s_sel, true);
    ring(s_hoverRing, s_hover, s_hover != s_sel);
    if (const Card* c = Find(s_hover); c && !s_drag && k >= 1) {
        s_close.v->SetContent((s_hoverClose ? s_closeHotPic : s_closePic).Get());
        Move(s_close, c->cur.X + s_cw - std::floor(S(22)), c->cur.Y + s_ch + std::floor((s_titleH - S(22)) / 2));
        Opacity(s_close, 1);
    } else Opacity(s_close, 0);
    const Card* by = s_drag ? Find(s_dropBy) : nullptr;
    if (by) Move(s_bar, by->cur.X + (s_dropAfter ? s_cw + (s_gap - S(3)) / 2 : -(s_gap + S(3)) / 2), by->cur.Y);
    Opacity(s_bar, by ? 1.f : 0);
    g_comp.dc->Commit();
}

void Release() {
    LiveHide();
    if (s_live) { DestroyWindow(s_live); s_live = nullptr; }
    s_cards.clear();
    s_blocks.clear();
    for (Layer* l : { &s_back, &s_ring, &s_hoverRing, &s_close, &s_plus, &s_bar, &s_note }) *l = Layer();
    s_edgePic = s_ringPic = s_hoverPic = s_closePic = s_closeHotPic = s_fullPic = s_barPic = nullptr;
    s_scene.Reset();
    s_root.Reset();
    s_rootClip.Reset();
    s_target.Reset();
    if (g_comp.dc) g_comp.dc->Commit();
    s_open = s_closing = false;
    if (s_wnd) { HWND w = s_wnd; s_wnd = nullptr; DestroyWindow(w); }
    s_ask.clear();
    s_sel = s_hover = s_press = s_drag = s_focus = s_fullId = 0;
    s_hoverClose = s_hoverPlus = false;
    s_filter.clear();
    s_cw = s_ch = 0;
}

bool Tick() {
    if (!s_open) return false;
    const double now = AnimMs();
    const float dt = (float)std::max(0.0, std::min(60.0, now - s_last)) / 1000.f;
    s_last = now;
    ++s_frames;
    bool moving = false;
    if (s_cam != s_camTo || s_closing) {                  // (closed before the first frame: no way to go)
        const float ms = 340.f * 100.f / (float)std::max(25, g_prefs.animSpeed);
        const float t = AnimTabsEnabled() ? std::min(1.f, (float)(now - s_camAt) / ms) : 1.f;
        s_cam = t >= 1 ? s_camTo : Mix(s_camFrom, s_camTo, 1 - (1 - t) * (1 - t) * (1 - t) * (1 - t));
        moving = true;
        if (s_cam == s_camTo && s_closing) {
            Frame();
            g_comp.dc->WaitForCommitCompletion();
            Log("overview: closed, %d frames in %u ms", s_frames, (unsigned)(now - s_camAt));
            OverviewHide();
            return false;
        }
        if (s_cam == s_camTo) Log("overview: open, %zu tabs, %d frames in %u ms", s_cards.size(), s_frames, (unsigned)(now - s_camAt));
    }
    const float f = AnimTabsEnabled() ? AnimFactor(dt, 62) : 1.f;
    auto go = [&](float& v, float to, float eps) {
        if (v == to) return;
        v += (to - v) * f;
        if (std::fabs(v - to) < eps) v = to; else moving = true;
    };
    for (size_t i = 0; i < s_cards.size();) {
        Card& c = *s_cards[i];
        if (c.opTo > 0 && c.op <= 0.01f && !c.gone) c.cur = c.to;        // comes back: at its place
        go(c.cur.X, c.to.X, .3f);
        go(c.cur.Y, c.to.Y, .3f);
        c.cur.Width = s_cw;
        c.cur.Height = s_ch;
        go(c.op, c.gone ? 0 : c.opTo, .01f);
        if (c.gone && c.op <= 0) {
            s_scene->RemoveVisual(c.box.v.Get());
            s_cards.erase(s_cards.begin() + i);
            continue;
        }
        ++i;
    }
    for (Block& b : s_blocks) go(b.op, 1, .01f);
    go(s_scroll, s_scrollTo, .3f);
    Frame();
    if (s_cam >= 1 && !s_closing) LiveShow(); else LiveHide();
    return moving;
}
bool s_ticking = false;
void Run() {
    if (s_ticking) return;
    s_ticking = true;
    s_last = AnimMs();
    AnimAddTicker([] { const bool more = Tick(); if (!more) s_ticking = false; return more; });
}

void Camera(float to) {
    s_camFrom = s_cam;
    s_camTo = to;
    s_camAt = AnimMs();
    s_frames = 0;
    Run();
}

void BeginClose(unsigned long long id) {
    if (!s_open || s_closing) return;
    s_closing = true;
    if (g_urlEdit) SendMessageW(g_urlEdit, kSetCue, TRUE, (LPARAM)L"");
    s_drag = s_press = s_hover = 0;
    if (GetCapture() == s_wnd) ReleaseCapture();
    KillTimer(s_wnd, kSyncTimer);
    LiveHide();
    Card* c = Find(id);
    s_focus = c && c->placed ? id : 0;
    if (s_focus && c->opTo == 0) { c->opTo = c->op = 1; c->cur = c->to; }   // the filter had hidden it
    if (s_fullId != s_focus || !s_fullPic) FullPicture(s_focus, TransitionPicture(id));
    Show(FocusRect(), true);
    if (s_focus) Raise(c->box);
    Camera(0);
}

void OpenCard(unsigned long long id) {
    int i = -1;
    if (!FindTabHere(id, &i)) return;
    if (i == g_active) OverviewClose(); else SelectTab(i);  // (SelectTab: OverviewTabSelected)
}

void CloseCard(unsigned long long id) {
    int i = -1;
    if (!FindTabHere(id, &i)) return;
    if (WsTabEnd() <= 1) OverviewHide();                    // the window closes, or a new tab takes its place
    s_busy = true;                                          // another tab may open: the overview stays
    CloseTab(i);
    s_busy = false;
    if (!s_open) return;
    if (s_sel == id) s_sel = 0;
    if (s_hover == id) s_hover = 0;
    if (!IsEditing()) OverviewRefocus();
    Arrange();
    Run();
}

// ---- the pointer ---------------------------------------------------------------------------------
Card* CardAt(int x, int y, bool* close = nullptr) {
    const float fx = (float)x, fy = (float)y + s_scroll;
    for (auto& c : s_cards) {
        if (c->gone || c->opTo == 0 || c->id == s_drag) continue;
        if (fx >= c->cur.X && fx < c->cur.X + s_cw && fy >= c->cur.Y && fy < c->cur.Y + s_ch + s_titleH) {
            if (close) *close = fx >= c->cur.X + s_cw - S(24) && fy >= c->cur.Y + s_ch;
            return c.get();
        }
    }
    return nullptr;
}
bool PlusAt(int x, int y) { return s_plusOn && s_plusRect.Contains((float)x, (float)y + s_scroll); }

void Hover(int x, int y) {
    bool close = false;
    const Card* c = s_cam >= 1 ? CardAt(x, y, &close) : nullptr;
    const unsigned long long id = c ? c->id : 0;
    const bool plus = !c && PlusAt(x, y);
    if (id == s_hover && close == s_hoverClose && plus == s_hoverPlus) return;
    s_hover = id;
    s_hoverClose = close;
    s_hoverPlus = plus;
    Run();
}

void DragTo(int x, int y) {
    s_mouse = { x, y };
    s_dropBlock = 0;
    s_dropBy = 0;
    const float fx = (float)x, fy = (float)y + s_scroll;
    for (size_t b = 1; b < s_blocks.size(); ++b) if (s_blocks[b].group && s_blocks[b].frame.Contains(fx, fy)) s_dropBlock = (int)b;
    float best = 1e9f;
    for (auto& c : s_cards) {
        if (c->gone || c->opTo == 0 || c->id == s_drag || c->block != s_dropBlock) continue;
        const float dx = std::max({ c->cur.X - s_gap / 2 - fx, 0.f, fx - c->cur.X - s_cw - s_gap / 2 });
        const float dy = std::max({ c->cur.Y - fy, 0.f, fy - c->cur.Y - s_ch - s_titleH });
        const float d = dx + dy * 2;
        if (d < best) { best = d; s_dropBy = c->id; s_dropAfter = fx > c->cur.X + s_cw / 2; }
    }
    if (best > s_cw) s_dropBy = 0;
    Run();
}

void Drop() {
    const unsigned long long id = s_drag, by = s_dropBy;
    s_drag = 0;
    if (Card* c = Find(id)) { c->cur.X += (float)(s_mouse.x - s_pressAt.x); c->cur.Y += (float)(s_mouse.y - s_pressAt.y); }
    int from = -1, at = -1;
    TabHere t = FindTab(id, &from);
    TabHere n = FindTab(by, &at);
    if (t && n) {
        const unsigned group = n->group;
        if (t->pinned != n->pinned) SetTabPinned(from, n->pinned);
        if (FindTabHere(id, &from) && t->group != group) { if (group) TabGroupAddTab(group, from); else TabGroupRemoveTab(from); }
        if (FindTabHere(id, &from) && FindTabHere(by, &at)) {
            int to = at + (s_dropAfter ? 1 : 0);
            if (to > from) --to;
            if (to != from) MoveTab(from, to);
            Log("overview: tab#%llu moved to %d, group %u", id, to, group);
        }
        RefreshLayout(true);
        InvalidateChrome();
    }
    Arrange();
    Run();
}

void Scroll(float by) {
    s_scrollTo = Clamp(s_scrollTo + by, 0, std::max(0.f, s_sheetH - s_h));
    Run();
}

void Wheel(WPARAM w) {
    const int d = GET_WHEEL_DELTA_WPARAM(w);
    if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) {              // spreading two fingers: into the card under them
        static int sum = 0;
        static DWORD last = 0;
        if (GetTickCount() - last > 400) sum = 0;
        last = GetTickCount();
        sum += d;
        if (sum >= WHEEL_DELTA && s_cam >= 1) { sum = 0; if (s_hover) OpenCard(s_hover); else OverviewClose(); }
        return;
    }
    Scroll(-(float)d / WHEEL_DELTA * S(110));
}

// The nearest card in a direction.
void Step(int dx, int dy) {
    const Card* a = Find(s_sel);
    if (!a) return;
    const Card* best = nullptr;
    float bd = 1e9f;
    for (auto& c : s_cards) {
        if (c.get() == a || c->gone || c->opTo == 0) continue;
        const float x = c->to.X - a->to.X, y = c->to.Y - a->to.Y;
        float d;
        if (dy) {
            if (y * dy < s_ch / 2) continue;
            d = std::fabs(y) * 3 + std::fabs(x);
        } else if (std::fabs(y) < s_ch / 2) {               // along the row
            if (x * dx <= 1) continue;
            d = std::fabs(x);
        } else {                                            // then on to the next one
            if (y * dx <= 0) continue;
            d = 1e5f + std::fabs(y) * 10 + (dx > 0 ? c->to.X : (float)s_w - c->to.X);
        }
        if (d < bd) { bd = d; best = c.get(); }
    }
    if (!best) return;
    s_sel = best->id;
    Show(best->to, true);
    Run();
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    const int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
    switch (m) {
    case WM_MOUSEACTIVATE:
        if (GetForegroundWindow() != g_hWnd) SetForegroundWindow(g_hWnd);
        return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, IDC_ARROW)); return TRUE;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
        TrackMouseEvent(&t);
        if (s_closing) return 0;
        if (s_press && !s_drag && !s_pressClose && s_filter.empty() &&
            (std::abs(x - s_pressAt.x) > (int)S(6) || std::abs(y - s_pressAt.y) > (int)S(6))) {
            if (Card* c = Find(s_press)) { s_drag = s_press; Raise(c->box); Raise(s_bar); }
        }
        if (s_drag) DragTo(x, y); else Hover(x, y);
        return 0;
    }
    case WM_MOUSELEAVE: if (!s_drag && !s_closing) Hover(-9999, -9999); return 0;
    case WM_LBUTTONDOWN: {
        if (s_closing) return 0;
        bool close = false;
        const Card* c = CardAt(x, y, &close);
        s_press = c ? c->id : 0;
        s_pressClose = c && close;
        s_pressPlus = !c && PlusAt(x, y);
        s_pressAt = s_mouse = { x, y };
        SetCapture(h);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (s_closing || GetCapture() != h) return 0;
        const unsigned long long id = s_press;
        s_press = 0;
        if (s_drag) { DragTo(x, y); Drop(); ReleaseCapture(); return 0; }
        ReleaseCapture();
        bool close = false;
        const Card* c = CardAt(x, y, &close);
        if (s_pressPlus) { if (PlusAt(x, y)) RunCommand(CMD_NEWTAB); }
        else if (id) { if (c && c->id == id && s_pressClose == close) { if (close) CloseCard(id); else OpenCard(id); } }
        else if (!c) OverviewClose();                       // beside the cards
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (s_drag) { s_drag = s_press = 0; Run(); }
        return 0;
    case WM_MBUTTONUP:
        if (!s_closing) if (const Card* c = CardAt(x, y)) CloseCard(c->id);
        return 0;
    case WM_RBUTTONUP: {
        if (s_closing) return 0;
        const Card* c = CardAt(x, y);
        int i = -1;
        if (!c || !FindTabHere(c->id, &i)) return 0;
        LiveHide();
        POINT p = { x, y };
        ClientToScreen(h, &p);
        s_busy = true;
        TabContextMenu(g_hWnd, i, p);
        s_busy = false;
        if (s_open && !s_closing) { if (!IsEditing()) OverviewRefocus(); Arrange(); Run(); }
        return 0;
    }
    case WM_MOUSEWHEEL: if (!s_closing) Wheel(w); return 0;
    case WM_TIMER:
        if (w == kSyncTimer && !s_closing && !s_drag) {
            if (Snapshot() != s_seen) { Arrange(); Run(); }
        } else if (w == kFocusTimer) {
            KillTimer(h, kFocusTimer);
            // The focus went to the page or a button of this window: the overview is done. (Another
            // program or one of Lyra's menus: it stays.)
            if (s_open && !s_closing && !s_busy && !IsEditing() && !MenuActive() && GetForegroundWindow() == g_hWnd) {
                wchar_t cls[64] = {};
                GetClassNameW(GetFocus(), cls, 64);
                Log("overview: the focus went to %ls", cls);
                OverviewClose();
            }
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void PlaceWindow() {
    const RECT a = Area();
    s_w = (int)std::max(1L, a.right - a.left);
    s_h = (int)std::max(1L, a.bottom - a.top);
    POINT o = { a.left, a.top };
    ClientToScreen(g_hWnd, &o);
    SetWindowPos(s_wnd, HWND_TOP, o.x, o.y, s_w, s_h, SWP_NOACTIVATE);
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const float r = IsZoomed(g_hWnd) ? 0 : S(8) - 1;        // the window's own round corners (a pixel less: no page shows through)
    const float bl = a.left <= 0 && a.bottom >= cr.bottom ? r : 0, br = a.right >= cr.right && a.bottom >= cr.bottom ? r : 0;
    s_rootClip->SetLeft(0.f); s_rootClip->SetTop(0.f); s_rootClip->SetRight((float)s_w); s_rootClip->SetBottom((float)s_h);
    s_rootClip->SetBottomLeftRadiusX(bl); s_rootClip->SetBottomLeftRadiusY(bl);
    s_rootClip->SetBottomRightRadiusX(br); s_rootClip->SetBottomRightRadiusY(br);
    Move(s_back, 0, 0, s_w / 8.f, s_h / 8.f);
}

bool Build() {
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = InWindow<Proc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraOverview";
        registered = RegisterClassW(&wc) != 0;
    }
    s_wnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"LyraOverview", L"", WS_POPUP, 0, 0, 1, 1, g_hWnd, nullptr, hi, nullptr);
    if (!s_wnd) return false;
    auto& dc = g_comp.dc;
    if (FAILED(dc->CreateTargetForHwnd(s_wnd, TRUE, &s_target)) || FAILED(dc->CreateVisual(&s_root)) || FAILED(dc->CreateVisual(&s_scene)) ||
        FAILED(dc->CreateRectangleClip(&s_rootClip))) return false;
    s_root->SetClip(s_rootClip.Get());
    s_target->SetRoot(s_root.Get());
    const Color b = Back();
    std::vector<DWORD> sq(64, 0xFF000000u | ((DWORD)b.GetR() << 16) | ((DWORD)b.GetG() << 8) | b.GetB());
    if (!Make(s_back, s_root.Get(), CompUpload(sq.data(), 32, 8, 8, true).Get())) return false;
    s_back.v->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD);
    s_back.v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    s_root->AddVisual(s_scene.Get(), FALSE, nullptr);
    for (Layer* l : { &s_plus, &s_ring, &s_hoverRing, &s_close, &s_bar }) if (!Make(*l, s_scene.Get(), nullptr)) return false;
    return Make(s_note, s_root.Get(), nullptr);
}

void Field(const std::wstring& text) {                      // the address field as the search field
    s_fielding = true;
    ShowUrlEdit();
    SendMessageW(g_urlEdit, kSetCue, TRUE, (LPARAM)Tr(L"Search tabs", L"Поиск по вкладкам"));
    SetWindowTextW(g_urlEdit, text.c_str());
    SendMessageW(g_urlEdit, EM_SETSEL, text.size(), text.size());
    SuggestHide();
    s_fielding = false;
}

void Open() {
    Tab* a = ActiveTab();
    if (!a || !g_hWnd || g_closing || IsIconic(g_hWnd) || CustomizeActive() || g_L.pageR - g_L.pageL < S(200) || g_L.pageB - g_L.pageT < S(120)) return;
    if (!CompEnsure(true)) { Log("overview: no graphics device"); return; }
    const ULONGLONG t0 = GetTickCount64();
    SuggestHide();
    const HBITMAP whole = TransitionPictureNow(*a);
    s_filter.clear();
    if (!Build()) { Log("overview: no window"); Release(); return; }
    s_open = true;
    s_closing = false;
    Field(L"");
    s_cam = 0;
    s_scroll = s_scrollTo = 0;
    s_focus = s_sel = a->id;
    PlaceWindow();
    Arrange();
    for (auto& c : s_cards) c->op = c->opTo;
    for (Block& b : s_blocks) b.op = 1;
    FullPicture(a->id, whole);
    if (Card* c = Find(a->id)) { Show(c->to, false); Raise(c->box); }
    Frame();
    ShowWindow(s_wnd, SW_SHOWNOACTIVATE);
    g_comp.dc->WaitForCommitCompletion();
    SetTimer(s_wnd, kSyncTimer, 350, nullptr);
    Log("overview: prepared in %u ms, %zu cards", (unsigned)(GetTickCount64() - t0), s_cards.size());
    Camera(1);
    AskPictures();
}

}  // namespace

std::unique_ptr<TabThumb> ThumbOf(HBITMAP picture, int maxW) {
    DIBSECTION d = {};
    if (!picture || !GetObject(picture, sizeof(d), &d) || !d.dsBm.bmBits || d.dsBm.bmBitsPixel != 32) return nullptr;
    GdiFlush();
    const int w = d.dsBm.bmWidth, h = std::abs(d.dsBm.bmHeight);
    const int tw = std::max(1, std::min(w, maxW)), th = std::max(1, (int)((long long)h * tw / w));
    auto out = std::make_unique<TabThumb>();
    out->w = tw; out->h = th;
    out->at = GetTickCount64();
    out->px.resize((size_t)tw * th);
    std::vector<int> x1(tw + 1);
    for (int x = 0; x <= tw; ++x) x1[x] = (int)((long long)x * w / tw);
    std::vector<unsigned> sum((size_t)tw * 3);
    for (int y = 0; y < th; ++y) {                          // each pixel: the mean of the ones it stands for
        const int a = (int)((long long)y * h / th), b = std::max(a + 1, (int)((long long)(y + 1) * h / th));
        std::fill(sum.begin(), sum.end(), 0u);
        for (int sy = a; sy < b; ++sy) {
            const DWORD* src = (const DWORD*)((const BYTE*)d.dsBm.bmBits + (size_t)sy * d.dsBm.bmWidthBytes);
            for (int x = 0; x < tw; ++x) {
                unsigned r = 0, g = 0, bl = 0;
                for (int sx = x1[x]; sx < x1[x + 1]; ++sx) { const DWORD p = src[sx]; r += p >> 16 & 255; g += p >> 8 & 255; bl += p & 255; }
                sum[x * 3] += r; sum[x * 3 + 1] += g; sum[x * 3 + 2] += bl;
            }
        }
        for (int x = 0; x < tw; ++x) {
            const unsigned n = (unsigned)((x1[x + 1] - x1[x]) * (b - a));
            out->px[(size_t)y * tw + x] = 0xFF000000u | (sum[x * 3] / n) << 16 | (sum[x * 3 + 1] / n) << 8 | (sum[x * 3 + 2] / n);
        }
    }
    return out;
}

int OverviewThumbWidth() { return std::max(64, (int)CardWidth(std::max(1.f, (float)(g_L.pageR - g_L.pageL)), Columns((float)(g_L.pageR - g_L.pageL)))); }

void OverviewKeepThumb(unsigned long long tabId, std::unique_ptr<TabThumb> thumb) {
    if (!thumb) return;
    if (!thumb->at) thumb->at = GetTickCount64();
    s_thumbs[tabId] = std::move(thumb);
    while (s_thumbs.size() > kMaxThumbs) {
        auto oldest = s_thumbs.begin();
        for (auto it = s_thumbs.begin(); it != s_thumbs.end(); ++it) if (it->second->at < oldest->second->at) oldest = it;
        s_thumbs.erase(oldest);
    }
}
void OverviewForget(unsigned long long tabId) { s_thumbs.erase(tabId); }

bool OverviewActive() { return s_open; }
HWND OverviewWindow() { return s_open ? s_wnd : nullptr; }

void OverviewToggle() {
    if (!s_open) Open();
    else if (!s_closing) OverviewClose();
}

void OverviewClose() {
    const Tab* a = ActiveTab();
    if (!s_open || s_closing) return;
    BeginClose(a ? a->id : 0);
    if (IsEditing()) FocusWebView();
}

void OverviewHide() {
    if (!s_open) return;
    const bool searching = !s_closing && IsEditing();
    if (s_wnd) ShowWindow(s_wnd, SW_HIDE);
    if (g_urlEdit) SendMessageW(g_urlEdit, kSetCue, TRUE, (LPARAM)L"");
    Release();
    if (searching) FocusWebView();                          // (the field is the address again)
}

void OverviewShutdown() { OverviewHide(); s_thumbs.clear(); }

bool OverviewFilter() {
    if (!s_open || s_closing) return false;
    if (s_fielding) return true;
    wchar_t b[256] = {};
    GetWindowTextW(g_urlEdit, b, 256);
    std::wstring s = Lower(TrimWs(b));
    if (s == s_filter) return true;
    s_filter = s;
    s_sel = 0;
    s_scrollTo = 0;
    Arrange();
    Run();
    return true;
}

bool OverviewTakesField() {
    if (!s_open || s_closing || s_fielding || s_busy) return false;
    OverviewRefocus();
    return true;
}

bool OverviewCloseChosen() {
    if (!s_open || s_closing || !s_sel) return false;
    CloseCard(s_sel);
    return true;
}

bool OverviewFieldKey(UINT msg, WPARAM w, LPARAM) {
    if (!s_open || s_closing) return false;
    if (msg == WM_MOUSEWHEEL) { Wheel(w); return true; }
    if (msg != WM_KEYDOWN) return false;
    const bool mod = (GetKeyState(VK_SHIFT) & 0x8000) || (GetKeyState(VK_CONTROL) & 0x8000);
    switch (w) {
    case VK_ESCAPE: OverviewClose(); return true;
    case VK_RETURN:
        if (s_sel) { OpenCard(s_sel); return true; }
        if (s_filter.empty()) return true;
        OverviewHide();                                     // an address or a search, as ever
        return false;
    case VK_LEFT:  if (mod) return false; Step(-1, 0); return true;
    case VK_RIGHT: if (mod) return false; Step(1, 0); return true;
    case VK_UP:    Step(0, -1); return true;
    case VK_DOWN:  Step(0, 1); return true;
    case VK_PRIOR: Scroll(-(float)s_h * .8f); return true;
    case VK_NEXT:  Scroll((float)s_h * .8f); return true;
    case VK_DELETE: if (!s_filter.empty() || !s_sel) return false; CloseCard(s_sel); return true;
    }
    return false;
}

void OverviewFieldLeft() {
    if (s_open && !s_closing && !s_busy) SetTimer(s_wnd, kFocusTimer, 40, nullptr);
}

bool OverviewRefocus() {
    if (!s_open || s_closing) return false;
    Field(std::wstring(s_filter));
    return true;
}

void OverviewTabSelected() {
    if (!s_open || s_closing || s_busy) return;             // (busy: closed or moved from here, it stays open)
    const Tab* a = ActiveTab();
    BeginClose(a ? a->id : 0);
}

void OverviewAreaChanged() {
    if (!s_open || !s_wnd) return;
    const int w = s_w, h = s_h;
    PlaceWindow();
    if (w == s_w && h == s_h) { if (!s_closing && s_cam >= 1) Run(); return; }
    if (s_closing) return;
    Arrange();
    for (auto& c : s_cards) c->cur = c->to;
    Run();
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_wnd, s_live, s_thumb, s_target, s_root, s_scene, s_rootClip, s_back, s_ring, s_hoverRing,
                  s_close, s_plus, s_bar, s_note, s_edgePic, s_ringPic, s_hoverPic, s_closePic, s_closeHotPic,
                  s_fullPic, s_barPic, s_cards, s_blocks, s_open, s_closing, s_busy, s_fielding, s_w, s_h,
                  s_cw, s_ch, s_titleH, s_gap, s_cols, s_sheetH, s_scroll, s_scrollTo, s_plusRect, s_plusOn,
                  s_cam, s_camFrom, s_camTo, s_camAt, s_last, s_focus, s_fullId, s_fullW, s_fullH, s_sel,
                  s_hover, s_hoverClose, s_hoverPlus, s_filter, s_seen, s_press, s_drag, s_pressClose,
                  s_pressPlus, s_pressAt, s_mouse, s_dropBlock, s_dropBy, s_dropAfter, s_ask, s_asking,
                  s_frames, s_ticking);
