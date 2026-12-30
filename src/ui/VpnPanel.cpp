// Lyra — панель VPN под кнопкой: включить, выбрать сервер, добавить новый.
//
// Built like the site panel (ui/SiteInfo): a small window owned by the main window that closes when
// it loses the focus. Three views: the servers, the services that give out WireGuard files, and what
// to do on the page of one of them.
#include "ui/VpnPanel.h"
#include "browser/Location.h"
#include "browser/TabManager.h"
#include "browser/Vpn.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/Windows.h"
#include "ui/settings/SettingsPages.h"
#include "ui/settings/SettingsWindow.h"

namespace {

enum Item { kNone, kSwitch, kFound, kFoundNo, kRetry, kFollow, kAdd, kServices, kSettings, kBack, kOpen, kServerFirst = 100, kServiceFirst = 200 };
struct Row { int id; RectF r; };

HWND s_popup = nullptr;
bool s_closing = false, s_tracking = false;
DWORD s_closedAt = 0;
int s_hover = kNone, s_down = kNone;
int s_view = 0;                                          // 0 the servers, 1 the services, 2... one service
std::vector<Row> s_rows;
float s_height = 0, s_noteY = 0;
std::unique_ptr<Font> s_fTitle, s_fText, s_fSmall, s_fGlyph, s_fGlyphSm;

constexpr float kW = 340, kPad = 16, kRowH = 36;
constexpr size_t kShown = 8;                             // servers; the rest are in Settings

Color PopupBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }

void MakeFonts() {
    auto make = [](float px, int style) {
        auto f = std::make_unique<Font>(L"Segoe UI Variable Text", px, style, UnitPixel);
        if (!f->IsAvailable()) f = std::make_unique<Font>(L"Segoe UI", px, style, UnitPixel);
        return f;
    };
    s_fTitle = make(S(15), FontStyleBold);
    s_fText = make(S(13), FontStyleRegular);
    s_fSmall = make(S(12), FontStyleRegular);
    s_fGlyph = MakeIconFont(S(15));
    s_fGlyphSm = MakeIconFont(S(10));
}

float TextH(const std::wstring& text, const Font* f, float width) {
    if (text.empty()) return 0;
    static Bitmap bmp(1, 1, PixelFormat32bppPARGB);
    UiGraphics g(&bmp);
    StringFormat sf(StringFormat::GenericTypographic());
    RectF box;
    g.MeasureString(text.c_str(), -1, f, RectF(0, 0, width, 2000), &sf, &box);
    return std::ceil(box.Height) + S(1);
}

const Row* RowOf(int id) {
    for (const Row& r : s_rows) if (r.id == id) return &r;
    return nullptr;
}

// ---- what it says -------------------------------------------------------------------------------

std::wstring Title() {
    if (VpnServers().empty()) return Tr(L"VPN for the browser", L"VPN для браузера");
    switch (VpnNow()) {
    case VpnState::On:         return Tr(L"VPN is on", L"VPN включён");
    case VpnState::Connecting: return Tr(L"Connecting\x2026", L"Подключаюсь\x2026");
    case VpnState::Lost:       return Tr(L"The VPN has disconnected", L"Связь с VPN прервалась");
    default:                   return Tr(L"VPN is off", L"VPN выключен");
    }
}

std::wstring Sub() {
    const VpnServer* server = VpnChosen();
    if (!server) return Tr(L"Sites see another IP address. Other programs keep the usual connection.",
                           L"Сайты видят другой IP-адрес. Остальные программы работают как обычно.");
    if (VpnNow() == VpnState::Lost) return Tr(L"Pages are stopped", L"Страницы остановлены");
    if (VpnBroken()) return Tr(L"The VPN program does not start", L"Программа VPN не запускается");
    if (VpnSlow()) return Tr(L"The server does not answer yet", L"Сервер пока не отвечает");
    if (VpnNow() == VpnState::Off) return Tr(L"The usual connection", L"Обычное соединение");
    return VpnTitle(*server);
}

// What a site could notice, and what does not work meanwhile.
std::wstring Note() {
    if (VpnNow() == VpnState::Off || !VpnChosen()) return std::wstring();
    std::wstring s;
    const int i = PlaceIndex(VpnChosen()->zone);
    const Place* shown = LocationShown();
    if (i < 0) s = Tr(L"The country of this server is not known. Choose its city in the settings.", L"Страна этого сервера неизвестна. Укажите его город в настройках.");
    else if (!shown) s = Tr(L"The clock of the computer can show that you are not in that country.", L"Часы компьютера могут выдать, что вы не в этой стране.");
    else if (shown->country != Places()[(size_t)i].country)
        s = Tr(L"The location differs from the country of the VPN. Sites can notice that.", L"Местоположение не совпадает со страной VPN. Сайты могут это заметить.");
    return s + (s.empty() ? L"" : L"\n") + Tr(L"Calls on sites are off: they would show your real address.", L"Звонки на сайтах выключены: они выдали бы ваш настоящий адрес.");
}

// ---- layout -------------------------------------------------------------------------------------

void Build() {
    s_rows.clear();
    const float x = S(6), w = S(kW - 12), inner = S(kW - kPad * 2);
    float y = S(14);
    auto row = [&](int id, float h) { s_rows.push_back({ id, RectF(x, y, w, h) }); y += h; };
    s_noteY = 0;
    const bool none = VpnServers().empty();
    if (s_view == 0) {
        const float subH = TextH(Sub(), s_fSmall.get(), none ? inner : inner - S(56));
        if (!none) s_rows.push_back({ kSwitch, RectF(S(kW - kPad - 40), y + S(6), S(40), S(24)) });
        y += S(24) + subH + S(12);
        if (VpnNow() == VpnState::Lost || VpnSlow()) row(kRetry, S(kRowH));
        if (!VpnFound().empty()) {
            s_rows.push_back({ kFoundNo, RectF(x + w - S(32), y + S(10), S(26), S(26)) });
            row(kFound, S(46));
            y += S(4);
        }
        y += S(9);                                       // a line
        for (size_t i = 0; i < std::min(kShown, VpnServers().size()); ++i) row(kServerFirst + (int)i, S(kRowH));
        if (none) for (size_t i = 0; i < VpnServices().size(); ++i) row(kServiceFirst + (int)i, S(kRowH));
        row(kAdd, S(kRowH));
        if (!none) row(kServices, S(kRowH));
        if (!none) {
            y += S(9);
            row(kFollow, S(kRowH));
            const float h = TextH(Note(), s_fSmall.get(), inner);
            if (h > 0) { s_noteY = y + S(2); y += h + S(8); }
        }
        y += S(9);
        row(kSettings, S(kRowH));
    } else if (s_view == 1) {
        s_rows.push_back({ kBack, RectF(x, S(10), S(32), S(32)) });
        y = S(50);
        for (size_t i = 0; i < VpnServices().size(); ++i) row(kServiceFirst + (int)i, S(kRowH));
    } else {
        s_rows.push_back({ kBack, RectF(x, S(10), S(32), S(32)) });
        y = S(52);
        const auto all = VpnServices();
        for (const std::wstring& step : all[(size_t)std::min<int>(s_view - 2, (int)all.size() - 1)].steps)
            y += TextH(step, s_fText.get(), inner - S(24)) + S(8);
        y += S(6);
        s_rows.push_back({ kOpen, RectF(S(kPad), y, inner, S(34)) });
        y += S(34) + S(8);
    }
    s_height = std::ceil(y + S(6));
}

int HitAt(int px, int py) {
    const float x = (float)px, y = (float)py;
    if (const Row* r = RowOf(kFoundNo); r && r->r.Contains(x, y)) return kFoundNo;
    for (const Row& r : s_rows) if (r.r.Contains(x, y)) return r.id;
    return kNone;
}

void PutPopup() {
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const RectF a = g_L.vpnBtn.Width > 0 && !g_L.inField[kItemVpn] ? g_L.vpnBtn
        : RectF(g_L.pill.GetRight() - S(30), g_L.pill.Y, S(30), g_L.pill.Height);
    const float w = S(kW);
    const float x = std::max(S(8), std::min(a.X, (float)cr.right - S(8) - w));
    POINT tl = { (LONG)x, (LONG)ChromePopupY(a, s_height, S(6)) };
    ClientToScreen(g_hWnd, &tl);
    if (s_popup) SetWindowPos(s_popup, nullptr, tl.x, tl.y, (int)w, (int)s_height, SWP_NOZORDER | SWP_NOACTIVATE);
}

void Rebuild() {
    if (!s_popup) return;
    Build();
    PopupRevealStop(s_popup);
    PutPopup();
    s_hover = kNone;
    InvalidateRect(s_popup, nullptr, FALSE);
}

// ---- painting -----------------------------------------------------------------------------------

void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_popup, &rc);
    PaintBuffered(hdc, rc, true, [&](UiGraphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(PopupBg());
        g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        sf.SetLineAlignment(StringAlignmentCenter);
        std::unique_ptr<StringFormat> rf(sf.Clone()), cf(sf.Clone());
        rf->SetAlignment(StringAlignmentFar);
        cf->SetAlignment(StringAlignmentCenter);
        StringFormat wrap(StringFormat::GenericTypographic());
        SolidBrush text(T.text), text2(T.text2);
        const float pad = S(kPad), inner = S(kW - kPad * 2);

        auto hoverBg = [&](int id, const RectF& r) { if (s_hover == id) FillRound(g, s_down == id ? T.pressed : T.hover, r, S(7)); };
        auto line = [&](float y) { SolidBrush b(T.sep); g.FillRectangle(&b, pad, y, inner, 1.f); };
        auto drawSwitch = [&](const RectF& row, bool on) {
            const RectF track(row.GetRight() - S(48), row.Y + (row.Height - S(20)) / 2, S(38), S(20));
            if (on) FillRound(g, T.accent, track, S(10));
            else {
                GraphicsPath p;
                AddRound(p, track, S(10));
                Pen pen(T.text2, S(1.2f));
                g.DrawPath(&pen, &p);
            }
            const float k = S(12), kx = on ? track.GetRight() - S(4) - k : track.X + S(4);
            SolidBrush knob(on ? Color(255, 255, 255) : T.text2);
            g.FillEllipse(&knob, kx, track.Y + (track.Height - k) / 2, k, k);
        };
        auto entry = [&](int id, const wchar_t* glyph, const std::wstring& name, const std::wstring& right, bool chevron, const Color& ink) {
            const Row* r = RowOf(id);
            if (!r) return;
            hoverBg(id, r->r);
            DrawGlyph(g, glyph, RectF(r->r.X + S(8), r->r.Y, S(22), r->r.Height), ink, s_fGlyph.get());
            const float end = r->r.GetRight() - S(chevron ? 30 : 12);
            RectF box;
            if (!right.empty()) g.MeasureString(right.c_str(), -1, s_fSmall.get(), PointF(0, 0), &sf, &box);
            const float rw = std::min(box.Width + S(2), r->r.Width * 0.5f), at = r->r.X + S(40);
            g.DrawString(name.c_str(), -1, s_fText.get(), RectF(at, r->r.Y, end - at - (rw > S(2) ? rw + S(8) : 0), r->r.Height), &sf, &text);
            if (!right.empty()) g.DrawString(right.c_str(), -1, s_fSmall.get(), RectF(end - rw, r->r.Y, rw, r->r.Height), rf.get(), &text2);
            if (chevron) DrawGlyph(g, L"\uE76C", RectF(r->r.GetRight() - S(26), r->r.Y, S(18), r->r.Height), T.text2, s_fGlyphSm.get());
        };
        const auto services = VpnServices();
        auto drawServices = [&] {
            for (size_t i = 0; i < services.size(); ++i) entry(kServiceFirst + (int)i, L"\uE774", services[i].name, services[i].note, true, T.icon);
        };
        auto head = [&](const std::wstring& title) {
            if (const Row* r = RowOf(kBack)) { hoverBg(kBack, r->r); DrawGlyph(g, L"\uE72B", r->r, T.icon, s_fGlyph.get()); }
            g.DrawString(title.c_str(), -1, s_fTitle.get(), RectF(S(46), S(10), S(kW - 62), S(32)), &sf, &text);
        };

        if (s_view == 1) {
            head(Tr(L"Where to get a server", L"Где взять сервер"));
            drawServices();
            return;
        }
        if (s_view >= 2) {
            const VpnService& v = services[(size_t)std::min<int>(s_view - 2, (int)services.size() - 1)];
            head(v.name);
            float y = S(52);
            int n = 0;
            for (const std::wstring& step : v.steps) {
                const float h = TextH(step, s_fText.get(), inner - S(24));
                g.DrawString((std::to_wstring(++n) + L".").c_str(), -1, s_fText.get(), PointF(pad, y), &wrap, &text2);
                g.DrawString(step.c_str(), -1, s_fText.get(), RectF(pad + S(24), y, inner - S(24), h + S(4)), &wrap, &text);
                y += h + S(8);
            }
            if (const Row* r = RowOf(kOpen)) {
                FillRound(g, T.accent, r->r, S(8));
                if (s_hover == kOpen) FillRound(g, Color(s_down == kOpen ? 40 : 24, 0, 0, 0), r->r, S(8));
                SolidBrush white(Color(255, 255, 255));
                g.DrawString(Tr(L"Open the page", L"Открыть страницу"), -1, s_fText.get(), r->r, cf.get(), &white);
            }
            return;
        }

        const bool none = VpnServers().empty();
        const float headW = none ? inner : inner - S(56);
        SolidBrush titleInk(VpnNow() == VpnState::Lost ? VpnRed() : VpnNow() == VpnState::On ? VpnGreen() : T.text);
        g.DrawString(Title().c_str(), -1, s_fTitle.get(), RectF(pad, S(12), headW, S(24)), &sf, &titleInk);
        const std::wstring sub = Sub();
        g.DrawString(sub.c_str(), -1, s_fSmall.get(), RectF(pad, S(38), headW, TextH(sub, s_fSmall.get(), headW) + S(4)), &wrap, &text2);
        if (const Row* r = RowOf(kSwitch)) drawSwitch(RectF(r->r.X, r->r.Y, r->r.Width + S(10), r->r.Height), VpnNow() != VpnState::Off);
        entry(kRetry, L"\uE72C", Tr(L"Connect again", L"Подключиться снова"), L"", false, T.accent);
        if (const Row* r = RowOf(kFound)) {
            FillRound(g, Color(g_dark ? 50 : 30, T.accent.GetR(), T.accent.GetG(), T.accent.GetB()), r->r, S(8));
            hoverBg(kFound, r->r);
            DrawGlyph(g, L"\uE896", RectF(r->r.X + S(8), r->r.Y, S(22), r->r.Height), T.accent, s_fGlyph.get());
            const float at = r->r.X + S(40), tw = r->r.Width - S(78);
            g.DrawString(Tr(L"Add the downloaded server", L"Добавить скачанный сервер"), -1, s_fText.get(), RectF(at, r->r.Y + S(5), tw, S(20)), &sf, &text);
            const std::wstring& path = VpnFound();
            g.DrawString(path.c_str() + path.find_last_of(L'\\') + 1, -1, s_fSmall.get(), RectF(at, r->r.Y + S(23), tw, S(18)), &sf, &text2);
            if (const Row* no = RowOf(kFoundNo)) { hoverBg(kFoundNo, no->r); DrawGlyph(g, L"\uE711", no->r, T.text2, s_fGlyphSm.get()); }
        }
        if (const Row* r = RowOf(none ? (int)kServiceFirst : (int)kServerFirst)) line(r->r.Y - S(5));
        if (none) drawServices();
        const VpnServer* chosen = VpnChosen();
        for (size_t i = 0; i < std::min(kShown, VpnServers().size()); ++i) {
            const VpnServer& s = VpnServers()[i];
            const std::wstring title = VpnTitle(s);
            const bool on = chosen && chosen->id == s.id;
            entry(kServerFirst + (int)i, on ? L"\uE73E" : L"", title, title == s.name ? L"" : s.name, false, T.accent);
        }
        entry(kAdd, L"\uE8E5", Tr(L"Add a WireGuard file\x2026", L"Добавить файл WireGuard\x2026"), L"", false, T.icon);
        entry(kServices, L"\uE774", Tr(L"Where to get a server", L"Где взять сервер"), L"", true, T.icon);
        if (const Row* r = RowOf(kFollow)) {
            line(r->r.Y - S(5));
            entry(kFollow, L"\uE707", Tr(L"Location as the VPN's", L"Местоположение как у VPN"), L"", false, T.icon);
            drawSwitch(r->r, g_prefs.vpnPlace && !g_prefs.otherPlace);
        }
        if (s_noteY > 0) g.DrawString(Note().c_str(), -1, s_fSmall.get(), RectF(pad, s_noteY, inner, s_height - s_noteY), &wrap, &text2);
        if (const Row* r = RowOf(kSettings)) line(r->r.Y - S(5));
        entry(kSettings, L"\uE713", Tr(L"VPN settings", L"Настройки VPN"), L"", true, T.icon);
    });
}

void Act(int id) {
    if (id >= kServiceFirst) { s_view = 2 + id - kServiceFirst; Rebuild(); return; }
    if (id >= kServerFirst) {
        const auto& all = VpnServers();
        if ((size_t)(id - kServerFirst) < all.size()) { const std::string server = all[(size_t)(id - kServerFirst)].id; VpnChoose(server); }
        return;
    }
    switch (id) {
    case kSwitch:   VpnTurn(VpnNow() == VpnState::Off); break;
    case kRetry:    VpnReconnect(); break;
    case kFound:    VpnAddFound(); break;
    case kFoundNo:  VpnForgetFound(); Rebuild(); break;
    case kFollow:   VpnFollowSet(!(g_prefs.vpnPlace && !g_prefs.otherPlace)); break;
    case kAdd:      VpnPanelClose(); VpnPickFile(g_hWnd); break;
    case kServices: s_view = 1; Rebuild(); break;
    case kSettings: VpnPanelClose(); OpenLocationSettings(); break;
    case kBack:     s_view = s_view >= 2 && !VpnServers().empty() ? 1 : 0; Rebuild(); break;
    case kOpen: {
        const auto all = VpnServices();
        const std::wstring url = all[(size_t)std::min<int>(s_view - 2, (int)all.size() - 1)].url;
        VpnPanelClose();
        CreateTab(url);
        break;
    }
    }
}

LRESULT CALLBACK PopupProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        if (h == s_popup) Paint(hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (h == s_popup) VpnPanelClose();
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) VpnPanelClose();
        return 0;
    case WM_MOUSEMOVE: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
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
    case WM_LBUTTONDOWN:
        s_down = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)), down = s_down;
        s_down = kNone;
        InvalidateRect(h, nullptr, FALSE);
        if (hit == down && hit != kNone) Act(hit);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == h) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            SetCursor(LoadCursor(nullptr, HitAt(pt.x, pt.y) ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_DESTROY:
        s_tracking = false;
        s_hover = s_down = kNone;
        return 0;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

}  // namespace

Color VpnRed() { return g_dark ? Color(255, 138, 128) : Color(196, 43, 28); }
Color VpnGreen() { return g_dark ? Color(110, 205, 140) : Color(16, 124, 65); }

bool VpnPanelVisible() { return s_popup != nullptr; }

void VpnPanelChanged() {
    EachWindow([] {
        if (s_view && !VpnServers().empty() && !VpnFound().empty()) s_view = 0;
        Rebuild();
    });
}

void VpnPanelClose() {
    if (!s_popup || s_closing) return;
    s_closing = true;
    HWND h = s_popup;
    s_popup = nullptr;
    PopupFadeOut(h);
    PopupRevealStop(h);
    DestroyWindow(h);
    s_closing = false;
    s_closedAt = GetTickCount();
    InvalidateChrome();
}

void VpnPanelToggle() {
    if (s_popup) { VpnPanelClose(); return; }            // a second click on the button closes it
    if (GetTickCount() - s_closedAt < 300) return;       // ...or already did, when the click took the focus
    VpnPanelShow();
}

void VpnPanelShow() {
    s_view = 0;
    if (s_popup) { Rebuild(); return; }
    if (!g_hWnd || IsIconic(g_hWnd)) return;
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<PopupProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraVpnPanel";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }
    MakeFonts();
    Build();
    s_popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"LyraVpnPanel", L"", WS_POPUP, 0, 0, (int)S(kW), (int)s_height, g_hWnd, nullptr, hi, nullptr);
    if (!s_popup) return;
    PutPopup();
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s_popup, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(s_popup, kDwmDarkMode, &dark, sizeof(dark));
    PopupShow(s_popup, true);
    SetForegroundWindow(s_popup);
    SetFocus(s_popup);
    InvalidateChrome();
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_popup, s_closing, s_tracking, s_closedAt, s_hover, s_down, s_view, s_rows, s_height, s_noteY,
                  s_fTitle, s_fText, s_fSmall, s_fGlyph, s_fGlyphSm);
