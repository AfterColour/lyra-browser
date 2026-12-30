// Lyra — панель сайта по клику на замок: соединение и сертификат, разрешения, масштаб, реклама, данные.
//
// A small window owned by the main window, under the lock, built like the bookmark bubble: it
// takes the focus and closes when it loses it. Every row acts at once (no "Apply"); deleting the
// site's data asks for a second click.
#include "ui/SiteInfo.h"
#include "ui/Windows.h"
#include "browser/Revocation.h"
#include "browser/AdBlock.h"
#include "browser/DarkPages.h"
#include "browser/Location.h"
#include "browser/PageCleanup.h"
#include "browser/Passwords.h"
#include "browser/Permissions.h"
#include "browser/SiteLook.h"
#include "browser/SiteZoom.h"
#include "browser/Tab.h"
#include "ui/EdgePanel.h"
#include "browser/TabManager.h"
#include "browser/TrackingProtection.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "app/Log.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Draw.h"
#include "ui/LookPanel.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/Theme.h"
#include "ui/settings/SettingsPages.h"

#include <WebKit/WKArray.h>
#include <WebKit/WKData.h>
#include <WebKit/WKFrame.h>
#include <WebKit/WKPage.h>
#include <WebKit/WKWebsiteDataStoreRef.h>
#include <cryptuiapi.h>
#include <wincrypt.h>

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "cryptui.lib")

namespace {

enum Item {
    kNone, kConnection, kPermFirst, kPermLast = kPermFirst + 3, kAdBlock, kBlocked, kTracking, kPlace, kDark, kLook, kZoomOut, kZoomValue, kZoomIn,
    kHidden, kHide, kPasswords, kDataDelete, kSettings,
};
const char* const kPermKinds[4] = { "camera", "microphone", "geolocation", "notifications" };

struct Row { int id; RectF r; };

HWND s_popup = nullptr;
bool s_inMenu = false, s_closing = false, s_tracking = false;
DWORD s_closedAt = 0;
int s_hover = kNone, s_down = kNone;
std::vector<Row> s_rows;
float s_height = 0;
std::unique_ptr<Font> s_fTitle, s_fText, s_fBold, s_fSmall, s_fGlyph, s_fGlyphSm;

// The page the panel is about (taken when it opens).
unsigned long long s_tabId = 0;
std::wstring s_url, s_host;
std::string s_origin;
bool s_https = false;
// Certificate: the leaf's issuer and expiry, the verification error, the DER chain for the viewer.
std::wstring s_issuer, s_expires, s_certError;
std::vector<std::vector<BYTE>> s_chain;
// The site's cookies and data: -1 being measured, else bytes (s_records 0: nothing kept).
long long s_dataSize = -1;
unsigned s_records = 0;
unsigned s_generation = 0;           // answers for an earlier panel are dropped
bool s_confirmDelete = false, s_deleting = false;
constexpr UINT_PTR kConfirmTimer = 1;

constexpr float kW = 360, kPad = 14, kRowH = 36;

Tab* PanelTab() {
    int index = -1;
    return s_tabId ? FindTab(s_tabId, &index).get() : nullptr;
}

Color PopupBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }
Color Red() { return g_dark ? Color(255, 138, 128) : Color(196, 43, 28); }
Color Green() { return g_dark ? Color(110, 205, 140) : Color(16, 124, 65); }
Color Amber() { return g_dark ? Color(255, 196, 92) : Color(176, 98, 0); }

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

std::wstring FormatSize(long long bytes) {
    wchar_t buf[64];
    if (bytes < 1024) swprintf_s(buf, L"%lld %ls", bytes, Tr(L"B", L"Б"));
    else if (bytes < 1024 * 1024) swprintf_s(buf, L"%.0f %ls", bytes / 1024.0, Tr(L"KB", L"КБ"));
    else if (bytes < 1024LL * 1024 * 1024) swprintf_s(buf, L"%.1f %ls", bytes / 1048576.0, Tr(L"MB", L"МБ"));
    else swprintf_s(buf, L"%.1f %ls", bytes / 1073741824.0, Tr(L"GB", L"ГБ"));
    std::wstring s = buf;
    for (auto& c : s) if (c == L'.') c = UiDecimalSeparator();
    return s;
}

// ---- certificate --------------------------------------------------------------------------

void ReadCertificate(WKPageRef page) {
    s_issuer.clear(); s_expires.clear(); s_certError.clear();
    int error = 0;
    s_chain = PageCertificates(page, &error, &s_certError);
    if (error != 0 && s_certError.empty()) s_certError = Tr(L"The certificate could not be verified.", L"Сертификат не прошёл проверку.");
    if (s_chain.empty()) return;
    PCCERT_CONTEXT c = CertCreateCertificateContext(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, s_chain[0].data(), (DWORD)s_chain[0].size());
    if (!c) return;
    wchar_t buf[256] = {};
    if (CertGetNameStringW(c, CERT_NAME_ATTR_TYPE, CERT_NAME_ISSUER_FLAG, (void*)szOID_ORGANIZATION_NAME, buf, ARRAYSIZE(buf)) > 1) s_issuer = buf;
    else if (CertGetNameStringW(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, CERT_NAME_ISSUER_FLAG, nullptr, buf, ARRAYSIZE(buf)) > 1) s_issuer = buf;
    SYSTEMTIME utc, local;
    if (FileTimeToSystemTime(&c->pCertInfo->NotAfter, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
        wchar_t date[64] = {};
        if (GetDateFormatEx(UiLocaleName(), DATE_LONGDATE, &local, nullptr, date, ARRAYSIZE(date), nullptr)) s_expires = date;
    }
    CertFreeCertificateContext(c);
}

// The Windows certificate viewer with the whole chain (the intermediates in a memory store).
void ShowCertificate() {
    if (s_chain.empty()) return;
    PCCERT_CONTEXT leaf = CertCreateCertificateContext(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, s_chain[0].data(), (DWORD)s_chain[0].size());
    if (!leaf) return;
    HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    for (size_t i = 1; store && i < s_chain.size(); ++i)
        CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, s_chain[i].data(), (DWORD)s_chain[i].size(),
                                         CERT_STORE_ADD_USE_EXISTING, nullptr);
    CRYPTUI_VIEWCERTIFICATE_STRUCTW v = {};
    v.dwSize = sizeof(v);
    v.hwndParent = g_hWnd;
    v.pCertContext = leaf;
    const std::wstring title = s_host;
    v.szTitle = title.c_str();
    if (store) { v.cStores = 1; v.rghStores = &store; }
    BOOL changed = FALSE;
    CryptUIDlgViewCertificateW(&v, &changed);
    if (store) CertCloseStore(store, 0);
    CertFreeCertificateContext(leaf);
}

// ---- site data ----------------------------------------------------------------------------

WKWebsiteDataStoreRef Store() {
    Tab* t = PanelTab();
    return t && t->page ? WKPageGetWebsiteDataStore(t->page) : nullptr;
}

void MeasureData() {
    WKWebsiteDataStoreRef store = Store();
    if (!store || s_host.empty()) { s_dataSize = 0; s_records = 0; return; }
    s_dataSize = -1;
    WKStringRef host = WKStringCreateWithUTF8CString(ToUtf8(s_host).c_str());
    WKWebsiteDataStoreGetDataSizeForSite(store, kWKWebsiteDataCookiesAndSiteData | kWKWebsiteDataCaches, host,
        (void*)(uintptr_t)s_generation, [](uint64_t size, uint32_t records, void* ctx) {
            if ((unsigned)(uintptr_t)ctx != s_generation) return;
            s_dataSize = (long long)size;
            s_records = records;
            if (s_popup) InvalidateRect(s_popup, nullptr, FALSE);
        });
    WKRelease(host);
}

void DeleteData() {
    WKWebsiteDataStoreRef store = Store();
    if (!store || s_host.empty() || s_deleting) return;
    s_deleting = true;
    Log("site panel: deleting the data of %s", ToUtf8(s_host).c_str());
    WKStringRef host = WKStringCreateWithUTF8CString(ToUtf8(s_host).c_str());
    WKWebsiteDataStoreRemoveDataForSite(store, kWKWebsiteDataCookiesAndSiteData | kWKWebsiteDataCaches, host,
        (void*)(uintptr_t)s_generation, [](void* ctx) {
            s_deleting = false;
            if ((unsigned)(uintptr_t)ctx != s_generation) return;
            // The page still holds what it read: load it again without its data.
            if (Tab* t = PanelTab()) if (t->page) WKPageReload(t->page);
            MeasureData();
            if (s_popup) InvalidateRect(s_popup, nullptr, FALSE);
        });
    WKRelease(host);
}

// ---- layout -------------------------------------------------------------------------------

const Row* RowOf(int id) {
    for (const Row& r : s_rows) if (r.id == id) return &r;
    return nullptr;
}

// What the ad blocker stopped: on this page, and in all (without the page where it is switched off).
constexpr float kBlockedH = 20;
bool BlockedHere() { return g_prefs.adBlock && AdBlockAllowedOn(s_url); }

std::wstring Grouped(long long n) {
    std::wstring s = std::to_wstring(n);
    wchar_t sep[8] = {};
    if (!GetLocaleInfoEx(UiLocaleName(), LOCALE_STHOUSAND, sep, ARRAYSIZE(sep))) return s;
    for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert((size_t)i, sep);
    return s;
}

// Rows from top to bottom; the window is as tall as they need.
void Build() {
    s_rows.clear();
    Tab* t = PanelTab();
    const float x = S(6), w = S(kW - 12);
    float y = S(48);                                      // under the site's name
    s_rows.push_back({ kConnection, RectF(x, y, w, S(s_https && !s_chain.empty() && s_certError.empty() ? 68 : 54)) });
    y += s_rows.back().r.Height + S(8) + S(26);           // separator + "Permissions"
    for (int i = 0; i < 4; ++i) { s_rows.push_back({ kPermFirst + i, RectF(x, y, w, S(kRowH)) }); y += S(kRowH); }
    y += S(9);                                             // separator
    s_rows.push_back({ kAdBlock, RectF(x, y, w, S(kRowH)) });
    y += S(kRowH);
    s_rows.push_back({ kBlocked, RectF(x, y, w, S(kBlockedH * (BlockedHere() ? 2 : 1) + 6)) });
    y += s_rows.back().r.Height;
    if (g_prefs.hideFromTrackers) { s_rows.push_back({ kTracking, RectF(x, y, w, S(kRowH)) }); y += S(kRowH); }
    if (LocationShown()) { s_rows.push_back({ kPlace, RectF(x, y, w, S(kRowH)) }); y += S(kRowH); }
    if (t && DarkPagesCan(*t)) {
        s_rows.push_back({ kDark, RectF(x, y, w, S(kRowH)) });
        y += S(kRowH);
        s_rows.push_back({ kLook, RectF(x, y, w, S(kRowH)) });
        y += S(kRowH);
    }
    {   // zoom: − 100% +
        const float bw = S(28), vw = S(52), right = x + w - S(8);
        s_rows.push_back({ kZoomIn, RectF(right - bw, y + S(4), bw, S(kRowH - 8)) });
        s_rows.push_back({ kZoomValue, RectF(right - bw - vw, y + S(4), vw, S(kRowH - 8)) });
        s_rows.push_back({ kZoomOut, RectF(right - bw * 2 - vw, y + S(4), bw, S(kRowH - 8)) });
        y += S(kRowH);
    }
    const bool canPick = t && PageCleanupCanPick(*t);
    if (t && PageCleanupCount(*t) > 0) { s_rows.push_back({ kHidden, RectF(x, y, w, S(kRowH)) }); y += S(kRowH); }
    if (canPick) { s_rows.push_back({ kHide, RectF(x, y, w, S(kRowH)) }); y += S(kRowH); }
    if (g_prefs.savePasswords && PasswordsCountForUrl(s_url) > 0) { s_rows.push_back({ kPasswords, RectF(x, y, w, S(kRowH)) }); y += S(kRowH); }
    s_rows.push_back({ kDataDelete, RectF(x, y, w, S(kRowH + 6)) });
    y += S(kRowH + 6) + S(9);
    s_rows.push_back({ kSettings, RectF(x, y, w, S(kRowH)) });
    y += S(kRowH) + S(6);
    s_height = y;
}

int HitAt(int px, int py) {
    const float fx = (float)px, fy = (float)py;
    // The zoom buttons sit inside the zoom row: test them first.
    for (int id : { kZoomOut, kZoomValue, kZoomIn })
        if (const Row* r = RowOf(id)) if (r->r.Contains(fx, fy)) return id;
    for (const Row& r : s_rows) {
        if (r.id == kZoomOut || r.id == kZoomValue || r.id == kZoomIn) continue;
        if (r.id == kBlocked) continue;                         // (only says something)
        if (r.id == kConnection && s_chain.empty()) continue;   // nothing to open
        if (r.r.Contains(fx, fy)) return r.id;
    }
    return kNone;
}

// ---- painting -----------------------------------------------------------------------------

const wchar_t* PermGlyph(int i) {
    static const wchar_t* g[4] = { L"\uE722", L"\uE720", L"\uE707", L"\uEA8F" };
    return g[i];
}
const wchar_t* PermName(int i) {
    switch (i) {
    case 0: return Tr(L"Camera", L"Камера");
    case 1: return Tr(L"Microphone", L"Микрофон");
    case 2: return Tr(L"Location", L"Местоположение");
    default: return Tr(L"Notifications", L"Уведомления");
    }
}
const wchar_t* StateName(int state) {
    return state == 1 ? Tr(L"Allowed", L"Разрешено") : state == 0 ? Tr(L"Blocked", L"Заблокировано") : Tr(L"Ask", L"Спрашивать");
}

void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_popup, &rc);
    Tab* t = PanelTab();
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
        std::unique_ptr<StringFormat> rfp(sf.Clone()), cfp(sf.Clone());
        StringFormat& rf = *rfp;
        StringFormat& cf = *cfp;
        rf.SetAlignment(StringAlignmentFar);
        cf.SetAlignment(StringAlignmentCenter);
        SolidBrush text(T.text), text2(T.text2);
        const float W = S(kW);

        auto hoverBg = [&](int id, const RectF& r) {
            if (s_hover == id) FillRound(g, s_down == id ? T.pressed : T.hover, r, S(7));
        };
        auto separator = [&](float y) {
            SolidBrush line(T.sep);
            g.FillRectangle(&line, S(kPad), y, W - S(kPad * 2), 1.f);
        };
        auto label = [&](const RectF& r, const wchar_t* glyph, const wchar_t* name, const Color& gc) {
            DrawGlyph(g, glyph, RectF(r.X + S(8), r.Y, S(22), r.Height), gc, s_fGlyph.get());
            g.DrawString(name, -1, s_fText.get(), RectF(r.X + S(40), r.Y, r.Width - S(150), r.Height), &sf, &text);
        };
        auto chevron = [&](const RectF& r) {
            DrawGlyph(g, L"\uE76C", RectF(r.GetRight() - S(26), r.Y, S(18), r.Height), T.text2, s_fGlyphSm.get());
        };

        // The site's name
        g.DrawString(FitSite(g, s_host, s_fTitle.get(), W - S(kPad * 2 + 30)).c_str(), -1, s_fTitle.get(), RectF(S(kPad + 2), S(12), W - S(kPad * 2 + 30), S(26)), &sf, &text);
        if (t && t->privateTab)
            DrawGlyph(g, L"\uED1A", RectF(W - S(kPad + 22), S(12), S(22), S(26)), T.text2, s_fGlyph.get());

        // The connection
        if (const Row* r = RowOf(kConnection)) {
            if (!s_chain.empty()) hoverBg(kConnection, r->r);
            const bool bad = !s_https || !s_certError.empty();
            const Color c = !s_https ? Amber() : bad ? Red() : Green();
            DrawGlyph(g, s_https && !bad ? L"\uE72E" : L"\uE7BA", RectF(r->r.X + S(8), r->r.Y + S(6), S(22), S(22)), c, s_fGlyph.get());
            const wchar_t* head = !s_https ? Tr(L"Connection is not secure", L"Соединение не защищено")
                                : bad ? Tr(L"Certificate problem", L"Проблема с сертификатом")
                                      : Tr(L"Connection is secure", L"Соединение защищено");
            SolidBrush hb(bad ? c : T.text);
            g.DrawString(head, -1, s_fBold.get(), RectF(r->r.X + S(40), r->r.Y + S(6), r->r.Width - S(70), S(22)), &sf, &hb);
            std::wstring detail;
            if (!s_https) detail = Tr(L"Don't enter passwords or card details on this site.", L"Не вводите на этом сайте пароли и данные карт.");
            else if (!s_certError.empty()) detail = s_certError;
            else if (!s_issuer.empty()) {
                detail = Tr(L"Issued by ", L"Выдан: ") + s_issuer;
                if (!s_expires.empty()) detail += Tr(L"\nValid until ", L"\nДействителен до ") + s_expires;
            } else detail = Tr(L"The page came over an encrypted connection.", L"Страница получена по зашифрованному соединению.");
            StringFormat wf(StringFormat::GenericTypographic());
            wf.SetTrimming(StringTrimmingEllipsisCharacter);
            g.DrawString(detail.c_str(), -1, s_fSmall.get(), RectF(r->r.X + S(40), r->r.Y + S(29), r->r.Width - S(70), r->r.Height - S(30)), &wf, &text2);
            if (!s_chain.empty()) chevron(r->r);
            separator(r->r.GetBottom() + S(4));
            g.DrawString(Tr(L"Permissions", L"Разрешения"), -1, s_fSmall.get(),
                         RectF(S(kPad + 2), r->r.GetBottom() + S(10), W, S(22)), &sf, &text2);
        }

        // Permissions: ask / allowed / blocked, each a menu
        for (int i = 0; i < 4; ++i) {
            const Row* r = RowOf(kPermFirst + i);
            if (!r) continue;
            hoverBg(kPermFirst + i, r->r);
            label(r->r, PermGlyph(i), PermName(i), T.icon);
            const int state = PermissionsGet(s_origin, kPermKinds[i]);
            SolidBrush vb(state == 0 ? Red() : state == 1 ? T.text : T.text2);
            g.DrawString(StateName(state), -1, s_fText.get(), RectF(r->r.X, r->r.Y, r->r.Width - S(30), r->r.Height), &rf, &vb);
            DrawGlyph(g, L"\uE70D", RectF(r->r.GetRight() - S(26), r->r.Y, S(18), r->r.Height), T.text2, s_fGlyphSm.get());
            if (i == 3) separator(r->r.GetBottom() + S(4));
        }

        // Ad blocking and the dark theme: switches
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
        if (const Row* r = RowOf(kAdBlock)) {
            hoverBg(kAdBlock, r->r);
            label(r->r, L"\uEA18", Tr(L"Block ads and trackers", L"Блокировать рекламу и трекеры"), T.icon);
            drawSwitch(r->r, AdBlockAllowedOn(s_url));
        }
        if (const Row* r = RowOf(kBlocked)) {
            float y = r->r.Y;
            auto line = [&](const wchar_t* name, long long n) {
                const RectF box(r->r.X + S(40), y, r->r.Width - S(50), S(kBlockedH));
                g.DrawString(name, -1, s_fSmall.get(), RectF(box.X, box.Y, box.Width - S(70), box.Height), &sf, &text2);
                g.DrawString(Grouped(n).c_str(), -1, s_fSmall.get(), box, &rf, &text2);
                y += S(kBlockedH);
            };
            if (BlockedHere()) line(Tr(L"Blocked on this page", L"Заблокировано на странице"), t ? t->blockedAds : 0);
            line(Tr(L"Blocked in all", L"За всё время"), AdBlockTotalBlocked());
        }
        if (const Row* r = RowOf(kTracking)) {
            hoverBg(kTracking, r->r);
            label(r->r, L"\uE928", Tr(L"Fingerprinting protection", L"Защита от отпечатка"), T.icon);
            drawSwitch(r->r, TrackingProtectionOn(s_url));
        }
        if (const Row* r = RowOf(kPlace)) {
            hoverBg(kPlace, r->r);
            const Place* place = LocationShown();
            DrawGlyph(g, L"\uE707", RectF(r->r.X + S(8), r->r.Y, S(22), r->r.Height), T.icon, s_fGlyph.get());
            if (place) g.DrawString(Fill(Tr(L"Shown to sites: {place}", L"Сайты видят: {place}"), L"{place}", place->title).c_str(), -1, s_fText.get(),
                                    RectF(r->r.X + S(40), r->r.Y, r->r.Width - S(68), r->r.Height), &sf, &text);
            chevron(r->r);
        }
        if (const Row* r = RowOf(kDark)) {
            hoverBg(kDark, r->r);
            label(r->r, L"\uE708", Tr(L"Dark theme", L"Тёмная тема"), T.icon);
            drawSwitch(r->r, t && DarkPagesOn(*t));
        }

        if (const Row* r = RowOf(kLook)) {
            hoverBg(kLook, r->r);
            label(r->r, L"\uE790", Tr(L"Look of the site", L"Вид сайта"), T.icon);
            if (t && SiteLookIsCustom(*t)) {
                SolidBrush ab(T.accent);
                g.DrawString(Tr(L"Changed", L"Изменён"), -1, s_fText.get(), RectF(r->r.X, r->r.Y, r->r.Width - S(30), r->r.Height), &rf, &ab);
            }
            chevron(r->r);
        }

        // Zoom
        if (const Row* in = RowOf(kZoomIn)) {
            const RectF row(S(6), in->r.Y - S(4), S(kW - 12), S(kRowH));
            label(row, L"\uE71E", Tr(L"Zoom", L"Масштаб"), T.icon);
            const int pct = t && t->page ? (int)std::lround(WKPageGetPageZoomFactor(t->page) * 100) : 100;
            const bool custom = t && SiteZoomIsCustom(*t);
            for (int id : { kZoomOut, kZoomValue, kZoomIn }) {
                const Row* b = RowOf(id);
                hoverBg(id, b->r);
                if (id == kZoomValue) {
                    SolidBrush vb(custom ? T.accent : T.text);
                    g.DrawString((std::to_wstring(pct) + L"%").c_str(), -1, s_fText.get(), b->r, &cf, &vb);
                } else DrawGlyph(g, id == kZoomOut ? L"\uE738" : L"\uE710", b->r, T.icon, s_fGlyphSm.get());
            }
        }

        // Hidden elements, hiding one
        if (const Row* r = RowOf(kHidden)) {
            hoverBg(kHidden, r->r);
            label(r->r, L"\uE7B3", Tr(L"Hidden elements", L"Скрытые элементы"), T.icon);
            const std::wstring v = Tr(L"Show again (", L"Вернуть (") + std::to_wstring(t ? PageCleanupCount(*t) : 0) + L")";
            SolidBrush ab(T.accent);
            g.DrawString(v.c_str(), -1, s_fText.get(), RectF(r->r.X, r->r.Y, r->r.Width - S(12), r->r.Height), &rf, &ab);
        }
        if (const Row* r = RowOf(kHide)) {
            hoverBg(kHide, r->r);
            label(r->r, L"\uED1A", Tr(L"Hide an element\x2026", L"Скрыть элемент\x2026"), T.icon);
            chevron(r->r);
        }
        if (const Row* r = RowOf(kPasswords)) {
            hoverBg(kPasswords, r->r);
            label(r->r, L"\uE8D7", Tr(L"Saved passwords", L"Сохранённые пароли"), T.icon);
            g.DrawString(std::to_wstring(PasswordsCountForUrl(s_url)).c_str(), -1, s_fText.get(),
                         RectF(r->r.X, r->r.Y, r->r.Width - S(30), r->r.Height), &rf, &text2);
            chevron(r->r);
        }

        // Cookies and site data: the size and a delete button (a second click deletes)
        if (const Row* r = RowOf(kDataDelete)) {
            DrawGlyph(g, L"\uE8B7", RectF(r->r.X + S(8), r->r.Y, S(22), S(24)), T.icon, s_fGlyph.get());
            g.DrawString(Tr(L"Cookies and site data", L"Cookie и данные сайта"), -1, s_fText.get(),
                         RectF(r->r.X + S(40), r->r.Y + S(3), r->r.Width - S(150), S(18)), &sf, &text);
            const std::wstring size = s_deleting ? std::wstring(Tr(L"Deleting\x2026", L"Удаление\x2026"))
                                    : s_dataSize < 0 ? std::wstring(Tr(L"Measuring\x2026", L"Подсчёт\x2026"))
                                    : s_records == 0 ? std::wstring(Tr(L"Nothing stored", L"Ничего не хранится"))
                                    : FormatSize(s_dataSize);
            g.DrawString(size.c_str(), -1, s_fSmall.get(), RectF(r->r.X + S(40), r->r.Y + S(21), r->r.Width - S(150), S(17)), &sf, &text2);
            if (s_records > 0 && !s_deleting) {
                const wchar_t* bt = s_confirmDelete ? Tr(L"Delete for sure?", L"Точно удалить?") : Tr(L"Delete", L"Удалить");
                RectF m;
                g.MeasureString(bt, -1, s_fText.get(), PointF(0, 0), &sf, &m);
                const RectF b(r->r.GetRight() - S(8) - m.Width - S(24), r->r.Y + S(7), m.Width + S(24), r->r.Height - S(14));
                if (s_confirmDelete) FillRound(g, Red(), b, S(7));
                else {
                    if (s_hover == kDataDelete) FillRound(g, T.hover, b, S(7));
                    GraphicsPath p;
                    AddRound(p, b, S(7));
                    Pen pen(T.fieldBorder, 1.f);
                    g.DrawPath(&pen, &p);
                }
                SolidBrush tb(s_confirmDelete ? Color(255, 255, 255) : Red());
                g.DrawString(bt, -1, s_confirmDelete ? s_fBold.get() : s_fText.get(), b, &cf, &tb);
            }
            separator(r->r.GetBottom() + S(4));
        }
        if (const Row* r = RowOf(kSettings)) {
            hoverBg(kSettings, r->r);
            label(r->r, L"\uE713", Tr(L"All site permissions", L"Разрешения всех сайтов"), T.icon);
            chevron(r->r);
        }
    });
}

// ---- actions ------------------------------------------------------------------------------

void Refresh() {
    if (!s_popup) return;
    const float before = s_height;
    Build();
    if (std::abs(before - s_height) > 0.5f) {
        RECT wr;
        GetWindowRect(s_popup, &wr);
        const bool up = g_L.footH > 0;                     // (it stands on the field: its bottom stays)
        SetWindowPos(s_popup, nullptr, wr.left, up ? wr.bottom - (int)s_height : wr.top, wr.right - wr.left, (int)s_height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    InvalidateRect(s_popup, nullptr, FALSE);
    InvalidateChrome();
}

void PermissionMenu(int i) {
    const Row* r = RowOf(kPermFirst + i);
    if (!r) return;
    const int state = PermissionsGet(s_origin, kPermKinds[i]);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (state < 0 ? MF_CHECKED : 0), 1, Tr(L"Ask", L"Спрашивать"));
    AppendMenuW(m, MF_STRING | (state == 1 ? MF_CHECKED : 0), 2, Tr(L"Allow", L"Разрешить"));
    AppendMenuW(m, MF_STRING | (state == 0 ? MF_CHECKED : 0), 3, Tr(L"Block", L"Блокировать"));
    POINT pt = { (LONG)(r->r.GetRight() - S(130)), (LONG)r->r.GetBottom() };
    ClientToScreen(s_popup, &pt);
    s_inMenu = true;
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, s_popup);
    s_inMenu = false;
    DestroyMenu(m);
    if (!s_popup) return;
    if (cmd >= 1 && cmd <= 3) {
        PermissionsSet(s_origin, kPermKinds[i], cmd == 1 ? -1 : cmd == 2 ? 1 : 0);
        Refresh();
    }
    SetFocus(s_popup);
}

void Act(int id) {
    Tab* t = PanelTab();
    if (!t) { SiteInfoClose(); return; }
    if (id != kDataDelete && s_confirmDelete) { s_confirmDelete = false; KillTimer(s_popup, kConfirmTimer); }
    switch (id) {
    case kConnection: SiteInfoClose(); ShowCertificate(); return;
    case kAdBlock: AdBlockSetAllowedOn(s_url, !AdBlockAllowedOn(s_url)); break;
    case kTracking:                                           // the page counts what it reads from its start
        TrackingProtectionSet(s_url, !TrackingProtectionOn(s_url));
        if (t->page) WKPageReload(t->page);
        break;
    case kPlace: SiteInfoClose(); OpenLocationSettings(); return;
    case kDark: DarkPagesToggle(*t); break;
    case kLook: SiteInfoClose(); LookPanelToggle(); return;
    case kZoomOut: SiteZoomStep(-1); break;
    case kZoomIn: SiteZoomStep(+1); break;
    case kZoomValue: SiteZoomReset(); break;
    case kHidden: PageCleanupReset(*t); break;
    case kHide: SiteInfoClose(); PageCleanupStart(*t); return;
    case kPasswords: SiteInfoClose(); PasswordsSiteMenu(); return;
    case kSettings: SiteInfoClose(); OpenSitePermissionsSettings(); return;
    case kDataDelete:
        if (s_records == 0 || s_deleting) return;
        if (!s_confirmDelete) {
            s_confirmDelete = true;
            SetTimer(s_popup, kConfirmTimer, 4000, nullptr);     // the question goes away by itself
        } else {
            s_confirmDelete = false;
            KillTimer(s_popup, kConfirmTimer);
            DeleteData();
        }
        break;
    default:
        if (id >= kPermFirst && id <= kPermLast) { PermissionMenu(id - kPermFirst); return; }
        return;
    }
    Refresh();
}

LRESULT CALLBACK PopupProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        Paint(hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !s_inMenu) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (h == s_popup) SiteInfoClose();
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) SiteInfoClose();
        return 0;
    case WM_TIMER:
        if (wParam == kConfirmTimer) {
            KillTimer(h, kConfirmTimer);
            s_confirmDelete = false;
            InvalidateRect(h, nullptr, FALSE);
        }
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
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        const int down = s_down;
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

bool SiteInfoAvailable() {
    const Tab* t = ActiveTab();
    if (!t || !t->page || IsInternalPageUrl(t->url)) return false;
    return t->url.compare(0, 7, L"http://") == 0 || t->url.compare(0, 8, L"https://") == 0;
}

void SiteInfoBlockedChanged() {
    if (s_popup) InvalidateRect(s_popup, nullptr, FALSE);    // (the total counts every tab)
}

bool SiteInfoVisible() { return s_popup != nullptr; }

void SiteInfoClose() {
    if (!s_popup || s_closing) return;
    s_closing = true;
    HWND h = s_popup;
    s_popup = nullptr;
    ++s_generation;                                      // late size answers are dropped
    s_confirmDelete = false;
    PopupFadeOut(h);
    PopupRevealStop(h);
    DestroyWindow(h);
    s_closing = false;
    s_closedAt = GetTickCount();
    InvalidateChrome();
}

void SiteInfoToggle() {
    if (s_popup) { SiteInfoClose(); return; }            // a second click on the lock closes it
    if (GetTickCount() - s_closedAt < 300) return;       // ...or already did, when the click took the focus
    if (!SiteInfoAvailable() || !g_hWnd) return;
    Tab* t = ActiveTab();
    if (t->edge) { EdgePanelToggle(); return; }              // (nothing here is about that engine)
    s_tabId = t->id;
    s_url = t->url;
    s_host = HostOf(t->url);
    if (s_host.compare(0, 4, L"www.") == 0 && s_host.size() > 4) s_host = s_host.substr(4);
    s_origin = PermissionsOriginOfUrl(t->url);
    s_https = t->url.compare(0, 8, L"https://") == 0 && !t->errorPage;   // (nothing came from the site)
    ReadCertificate(t->page);
    ++s_generation;
    s_deleting = false;
    s_confirmDelete = false;

    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<PopupProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraSiteInfo";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }
    MakeFonts();
    Build();

    // Under the lock, its left edge a little left of it, inside the window.
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const RectF a = SiteInfoAnchor();
    const float w = S(kW);
    float x = std::min(a.X - S(14), (float)cr.right - S(8) - w);
    x = std::max(S(8), x);
    POINT tl = { (LONG)x, (LONG)ChromePopupY(g_L.pill, s_height, S(6)) };
    ClientToScreen(g_hWnd, &tl);
    s_popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"LyraSiteInfo", L"", WS_POPUP,
                              tl.x, tl.y, (int)w, (int)s_height, g_hWnd, nullptr, hi, nullptr);
    if (!s_popup) return;
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s_popup, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(s_popup, kDwmDarkMode, &dark, sizeof(dark));
    MeasureData();
    PopupShow(s_popup, true);
    SetForegroundWindow(s_popup);
    SetFocus(s_popup);
    InvalidateChrome();
}

// Test hook: LYRA_TEST_SITEINFO=<ms>[,delete] opens the panel for the active tab after <ms>;
// with ",delete" it then deletes the site's data (both clicks) once its size is known.
void SiteInfoInit() {
    wchar_t buf[64] = {};
    if (!GetEnvironmentVariableW(L"LYRA_TEST_SITEINFO", buf, ARRAYSIZE(buf))) return;
    static bool del = false;
    del = wcsstr(buf, L"delete") != nullptr;
    SetTimer(nullptr, 0, (UINT)std::max(500, _wtoi(buf)), [](HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        SiteInfoToggle();
        Log("site panel test: open=%d host=%s https=%d issuer=%s expires=%s chain=%u error=%s", s_popup != nullptr,
            ToUtf8(s_host).c_str(), s_https, ToUtf8(s_issuer).c_str(), ToUtf8(s_expires).c_str(), (unsigned)s_chain.size(),
            ToUtf8(s_certError).c_str());
        if (!del) return;
        SetTimer(nullptr, 0, 1500, [](HWND, UINT, UINT_PTR id2, DWORD) {
            KillTimer(nullptr, id2);
            Log("site panel test: data before delete size=%lld records=%u", s_dataSize, s_records);
            if (!s_popup) return;
            Act(kDataDelete);
            Act(kDataDelete);
            SetTimer(nullptr, 0, 2500, [](HWND, UINT, UINT_PTR id3, DWORD) {
                KillTimer(nullptr, id3);
                Log("site panel test: data after delete size=%lld records=%u", s_dataSize, s_records);
            });
        });
    });
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_popup, s_inMenu, s_closing, s_tracking, s_closedAt, s_hover, s_down, s_rows, s_height,
                  s_fTitle, s_fText, s_fBold, s_fSmall, s_fGlyph, s_fGlyphSm, s_tabId, s_url, s_host, s_origin,
                  s_https, s_issuer, s_expires, s_certError, s_chain, s_dataSize, s_records, s_generation,
                  s_confirmDelete, s_deleting);
