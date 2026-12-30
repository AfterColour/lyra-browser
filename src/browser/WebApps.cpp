// Lyra — сайты как приложения: список, значки, ярлыки, своя кнопка на панели задач.
#include "browser/WebApps.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "app/Profiles.h"
#include "browser/Favicons.h"
#include "browser/WebAuthn.h"
#include "core/Constants.h"
#include "core/Json.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/MiniWindow.h"
#include "ui/Theme.h"
#include "ui/settings/SettingsWindow.h"

#include <fstream>
#include <propkey.h>
#include <propvarutil.h>
#include <sstream>
#include <thread>

namespace {

std::vector<WebApp> s_apps;
bool s_loaded = false;

std::wstring ListFile() { return g_settingsDir + L"\\apps.txt"; }
std::wstring IconFolder() { return g_settingsDir + L"\\Apps"; }
std::wstring ProfileName() { return g_profileId.empty() ? L"main" : g_profileId; }

std::wstring Exe() {
    wchar_t buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return buf;
}

std::wstring Arguments(const std::wstring& id) { return L"--profile=" + ProfileName() + L" --app=" + id; }
std::wstring AppId(const std::wstring& id) { return L"AfterColour.Lyra.App." + ProfileName() + L"." + id; }

bool ValidId(const std::wstring& id) {
    return !id.empty() && id.size() <= 32 && std::all_of(id.begin(), id.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'); });
}

// One line of text without what would break the list or a shortcut.
std::wstring Clean(std::wstring s, size_t limit) {
    for (auto& c : s) if (c < 32) c = L' ';
    s = TrimWs(s);
    if (s.size() > limit) s = TrimWs(s.substr(0, limit));
    return s;
}

void Load() {
    if (s_loaded) return;
    s_loaded = true;
    std::ifstream f(ListFile(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> v;
        std::stringstream ss(line);
        for (std::string part; std::getline(ss, part, '\t');) v.push_back(part);
        if (v.size() < 3) continue;
        WebApp a;
        a.id = ToWide(v[0]);
        a.name = ToWide(v[1]);
        a.url = ToWide(v[2]);
        if (!ValidId(a.id) || a.name.empty() || !WebAppPossible(a.url)) continue;
        if (v.size() >= 8) {
            a.place = { atoi(v[3].c_str()), atoi(v[4].c_str()), atoi(v[5].c_str()), atoi(v[6].c_str()) };
            a.maximized = v[7] == "1";
        }
        s_apps.push_back(a);
    }
}

bool Save() {
    const std::wstring tmp = ListFile() + L".new";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        for (const WebApp& a : s_apps)
            f << ToUtf8(a.id) << '\t' << ToUtf8(a.name) << '\t' << ToUtf8(a.url) << '\t' << a.place.left << '\t' << a.place.top << '\t'
              << a.place.right << '\t' << a.place.bottom << '\t' << (a.maximized ? 1 : 0) << '\n';
        if (!f.good()) return false;
    }
    return MoveFileExW(tmp.c_str(), ListFile().c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

// ---- shortcuts ------------------------------------------------------------------------------------
std::wstring ShortcutFolder(bool desktop) {
    wchar_t test[MAX_PATH] = {};             // LYRA_TEST_SHORTCUTS=<folder> (tests): not the user's own places
    if (GetEnvironmentVariableW(L"LYRA_TEST_SHORTCUTS", test, MAX_PATH)) {
        const std::wstring dir = std::wstring(test) + (desktop ? L"\\Desktop" : L"\\Start");
        CreateDirectoryW(test, nullptr);
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }
    PWSTR path = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(desktop ? FOLDERID_Desktop : FOLDERID_Programs, 0, nullptr, &path))) dir = path;
    CoTaskMemFree(path);
    return dir;
}

bool MakeShortcut(const WebApp& a, bool desktop) {
    const std::wstring dir = ShortcutFolder(desktop);
    if (dir.empty()) return false;
    std::wstring file = a.name;
    for (auto& c : file) if (wcschr(L"\\/:*?\"<>|", c)) c = L' ';
    while (!file.empty() && (file.back() == L'.' || file.back() == L' ')) file.pop_back();
    if (file.empty()) file = L"App";
    std::wstring lnk = dir + L"\\" + file + L".lnk";
    for (int i = 2; GetFileAttributesW(lnk.c_str()) != INVALID_FILE_ATTRIBUTES && i < 100; ++i)   // never over another program's
        lnk = dir + L"\\" + file + L" (" + std::to_wstring(i) + L").lnk";
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    const std::wstring exe = Exe();
    link->SetPath(exe.c_str());
    link->SetArguments(Arguments(a.id).c_str());
    link->SetIconLocation(WebAppIconFile(a.id).c_str(), 0);
    link->SetDescription(a.name.c_str());
    link->SetWorkingDirectory(exe.substr(0, exe.find_last_of(L'\\')).c_str());
    IPropertyStore* store = nullptr;         // the same taskbar button as the app's window
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
        PROPVARIANT v;
        if (SUCCEEDED(InitPropVariantFromString(AppId(a.id).c_str(), &v))) {
            store->SetValue(PKEY_AppUserModel_ID, v);
            store->Commit();
            PropVariantClear(&v);
        }
        store->Release();
    }
    IPersistFile* pf = nullptr;
    const bool ok = SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf))) && SUCCEEDED(pf->Save(lnk.c_str(), TRUE));
    if (pf) pf->Release();
    link->Release();
    if (ok) SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, lnk.c_str(), nullptr);
    Log("web app %ls: %s shortcut %s", a.id.c_str(), desktop ? "desktop" : "Start menu", ok ? "made" : "failed");
    return ok;
}

// Deletes the shortcuts of Lyra whose arguments begin with `args` (also when the user renamed them).
void RemoveShortcuts(const std::wstring& args, bool whole) {
    for (const bool desktop : { false, true }) {
        const std::wstring dir = ShortcutFolder(desktop);
        if (dir.empty()) continue;
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW((dir + L"\\*.lnk").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring lnk = dir + L"\\" + fd.cFileName;
            IShellLinkW* link = nullptr;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) break;
            bool ours = false;
            IPersistFile* pf = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) {
                wchar_t target[MAX_PATH] = {}, a[1024] = {};
                if (SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ)) && SUCCEEDED(link->GetPath(target, MAX_PATH, nullptr, 0)) && SUCCEEDED(link->GetArguments(a, 1024)))
                    ours = _wcsicmp(target, Exe().c_str()) == 0 && (whole ? args == a : wcsncmp(a, args.c_str(), args.size()) == 0);
                pf->Release();
            }
            link->Release();
            if (ours && DeleteFileW(lnk.c_str())) SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, lnk.c_str(), nullptr);
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
}

// ---- pictures --------------------------------------------------------------------------------------
std::string PngBytes(Bitmap& bmp) {
    static const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    std::string out;
    IStream* s = SHCreateMemStream(nullptr, 0);
    if (!s) return out;
    if (bmp.Save(s, &png, nullptr) == Ok) {
        STATSTG st = {};
        s->Stat(&st, STATFLAG_NONAME);
        out.resize((size_t)st.cbSize.QuadPart);
        LARGE_INTEGER zero = {};
        s->Seek(zero, STREAM_SEEK_SET, nullptr);
        ULONG got = 0;
        s->Read(out.data(), (ULONG)out.size(), &got);
        out.resize(got);
    }
    s->Release();
    return out;
}

// An .ico with every size Windows asks for (PNG inside, read by Windows since Vista).
bool SaveIcon(const std::wstring& path, Bitmap* source, const std::wstring& name) {
    static const int kSizes[] = { 16, 20, 24, 32, 40, 48, 64, 128, 256 };
    const int count = ARRAYSIZE(kSizes);
    std::string head, body;
    auto u16 = [&head](unsigned v) { head += (char)(v & 0xFF); head += (char)(v >> 8 & 0xFF); };
    auto u32 = [&](unsigned v) { u16(v & 0xFFFF); u16(v >> 16); };
    u16(0); u16(1); u16(count);
    for (const int px : kSizes) {
        auto bmp = WebAppPicture(source, name, px);
        const std::string png = bmp ? PngBytes(*bmp) : std::string();
        if (png.empty()) return false;
        head += (char)(px & 0xFF);           // (256 is written as 0)
        head += (char)(px & 0xFF);
        u16(0); u16(1); u16(32);
        u32((unsigned)png.size());
        u32((unsigned)(6 + 16 * count + body.size()));
        body += png;
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << head << body;
    return f.good();
}

std::shared_ptr<Bitmap> Decode(const std::string& bytes) {
    if (bytes.size() < 16) return nullptr;
    IStream* s = SHCreateMemStream((const BYTE*)bytes.data(), (UINT)bytes.size());
    if (!s) return nullptr;
    std::shared_ptr<Bitmap> out;
    {
        Bitmap d(s);
        const int w = (int)d.GetWidth(), h = (int)d.GetHeight();
        if (d.GetLastStatus() == Ok && w > 0 && h > 0 && w <= 4096 && h <= 4096) {
            const int side = std::min(512, std::max(w, h));      // square, not larger than needed
            out = std::make_shared<Bitmap>(side, side, PixelFormat32bppPARGB);
            UiGraphics g(out.get());
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            const float k = (float)side / (float)std::max(w, h);
            g.DrawImage(&d, RectF((side - w * k) / 2, (side - h * k) / 2, w * k, h * k));
        }
    }
    s->Release();
    return out;
}

// ---- what the site says about itself (its own thread) ---------------------------------------------
struct Candidate { std::wstring url; int size; };
struct Answer { std::wstring name, url; std::string icon; std::function<void(const WebAppInfo&)> done; };

std::wstring Absolute(const std::wstring& base, const std::wstring& rel) {
    wchar_t out[2084] = {};
    DWORD len = ARRAYSIZE(out);
    if (rel.empty() || FAILED(UrlCombineW(base.c_str(), rel.c_str(), out, &len, 0))) return {};
    return WebAppPossible(out) ? out : L"";
}

int SizeOf(const std::string& sizes) {       // "48x48 192x192": the largest; "any" and nothing: 0
    int best = 0;
    for (size_t i = 0; i < sizes.size(); ++i)
        if (isdigit((unsigned char)sizes[i]) && (!i || !isdigit((unsigned char)sizes[i - 1]))) best = std::max(best, atoi(sizes.c_str() + i));
    return best;
}

void Work(const std::string& json, const std::wstring& pageUrl, Answer* a) {
    JsonValue page;
    std::vector<Candidate> icons;
    if (JsonParse(json, page)) {
        a->name = ToWide(page.str("name"));
        const std::wstring manifest = Absolute(pageUrl, ToWide(page.str("manifest")));
        JsonValue m;
        if (!manifest.empty() && JsonParse(FaviconDownload(manifest, 1u << 20), m) && m.isObject()) {
            const std::string name = !m.str("name").empty() ? m.str("name") : m.str("short_name");
            if (!name.empty()) a->name = ToWide(name);
            const std::wstring start = Absolute(manifest, ToWide(m.str("start_url")));
            if (!start.empty() && HostOf(start) == HostOf(pageUrl)) a->url = start;
            if (const JsonValue* list = m.get("icons"); list && list->isArray())
                for (const JsonValue& i : list->items) {
                    const std::string purpose = i.str("purpose", "any");
                    if (purpose.find("any") == std::string::npos) continue;      // (a mask has wide margins)
                    icons.push_back({ Absolute(manifest, ToWide(i.str("src"))), SizeOf(i.str("sizes")) });
                }
        }
        if (const JsonValue* list = page.get("icons"); list && list->isArray())
            for (const JsonValue& i : list->items)
                icons.push_back({ Absolute(pageUrl, ToWide(i.str("href"))), std::max(SizeOf(i.str("sizes")), i.flag("apple") ? 180 : 0) });
    }
    // From 192 px up the smallest first, then what is below it, the largest first.
    std::stable_sort(icons.begin(), icons.end(), [](const Candidate& x, const Candidate& y) {
        const bool bx = x.size >= 192, by = y.size >= 192;
        return bx != by ? bx : bx ? x.size < y.size : x.size > y.size;
    });
    int tries = 0;
    for (const Candidate& c : icons) {
        if (c.url.empty() || (c.size && c.size < 48) || ++tries > 4) continue;
        std::string bytes = FaviconDownload(c.url, 2u << 20);
        if (!FaviconLooksLikeImage(bytes)) continue;             // (an SVG, a WebP: GDI+ cannot draw those)
        a->icon = std::move(bytes);
        break;
    }
    if (!g_appWnd || !PostMessageW(g_appWnd, WM_APP_WEBAPP, 0, (LPARAM)a)) delete a;
}

struct Ask { std::wstring url; Answer* answer; };

void OnPageAnswer(WKTypeRef result, WKErrorRef, void* ctx) {
    std::unique_ptr<Ask> ask((Ask*)ctx);
    std::string json;
    if (result && WKGetTypeID(result) == WKStringGetTypeID()) json = ToUtf8(WKStr((WKStringRef)result));
    if (json.size() > (256u << 10)) json.clear();
    std::thread(Work, std::move(json), ask->url, ask->answer).detach();
}

}  // namespace

const std::vector<WebApp>& WebAppsList() { Load(); return s_apps; }

const WebApp* WebAppFind(const std::wstring& id) {
    Load();
    for (const WebApp& a : s_apps) if (a.id == id) return &a;
    return nullptr;
}

bool WebAppPossible(const std::wstring& url) {
    return url.size() < 2000 && (_wcsnicmp(url.c_str(), L"https://", 8) == 0 || _wcsnicmp(url.c_str(), L"http://", 7) == 0) && !HostOf(url).empty();
}

bool WebAppOwnUrl(const WebApp& app, const std::wstring& url) {
    return WebAppPossible(url) && SameSite(ToUtf8(HostOf(app.url)), ToUtf8(HostOf(url)));
}

const WebApp* WebAppForUrl(const std::wstring& url) {
    Load();
    for (const WebApp& a : s_apps) if (a.url == url) return &a;
    for (const WebApp& a : s_apps) if (HostOf(a.url) == HostOf(url)) return &a;
    return nullptr;
}

std::wstring WebAppIconFile(const std::wstring& id) { return IconFolder() + L"\\" + id + L".ico"; }

std::wstring WebAppCreate(const std::wstring& name, const std::wstring& url, Bitmap* source, bool startMenu, bool desktop) {
    Load();
    WebApp a;
    a.name = Clean(name, 60);
    a.url = Clean(url, 2000);
    if (!WebAppPossible(a.url)) return {};
    a.name.erase(0, a.name.find_first_not_of(L"@ "));        // "@file,-1": Windows would take the name out of that file
    if (a.name.empty()) a.name = HostOf(a.url);
    GUID guid = {};
    if (FAILED(CoCreateGuid(&guid))) return {};
    wchar_t id[24] = {};
    swprintf_s(id, L"%08lx%04x", guid.Data1, guid.Data2);
    a.id = id;
    CreateDirectoryW(IconFolder().c_str(), nullptr);
    if (!SaveIcon(WebAppIconFile(a.id), source, a.name)) Log("web app %ls: no icon", id);
    s_apps.push_back(a);
    if (!Save()) {
        Log("web app: the list cannot be saved");
        s_apps.pop_back();
        DeleteFileW(WebAppIconFile(a.id).c_str());
        return {};
    }
    if (startMenu) MakeShortcut(a, false);
    if (desktop) MakeShortcut(a, true);
    SettingsRebuild();
    Log("web app %ls made", id);
    return a.id;
}

void WebAppRemove(const std::wstring& id) {
    const WebApp* a = WebAppFind(id);
    if (!a) return;
    MiniWindowCloseApp(id);
    RemoveShortcuts(Arguments(id), true);
    DeleteFileW(WebAppIconFile(id).c_str());
    std::erase_if(s_apps, [&](const WebApp& x) { return x.id == id; });
    Save();
    SettingsRebuild();
    Log("web app %ls removed", id.c_str());
}

void WebAppRemember(const std::wstring& id, const RECT& place, bool maximized) {
    Load();
    for (WebApp& a : s_apps) {
        if (a.id != id || (EqualRect(&a.place, &place) && a.maximized == maximized)) continue;
        a.place = place;
        a.maximized = maximized;
        Save();
    }
}

void WebAppsForgetProfile(const std::wstring& id) {
    if (!id.empty()) RemoveShortcuts(L"--profile=" + id + L" --app=", false);
}

void WebAppSetupWindow(HWND hwnd, const WebApp& app) {
    const std::wstring icon = WebAppIconFile(app.id);
    const UINT dpi = GetDpiForWindow(hwnd);
    auto load = [&](int metric) {
        const int px = GetSystemMetricsForDpi(metric, dpi);
        return (LPARAM)LoadImageW(nullptr, icon.c_str(), IMAGE_ICON, px, px, LR_LOADFROMFILE);
    };
    if (const LPARAM big = load(SM_CXICON)) SendMessageW(hwnd, WM_SETICON, ICON_BIG, big);
    if (const LPARAM small_ = load(SM_CXSMICON)) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, small_);
    IPropertyStore* store = nullptr;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store)))) return;
    auto set = [&](const PROPERTYKEY& key, const std::wstring& value) {
        PROPVARIANT v;
        if (FAILED(InitPropVariantFromString(value.c_str(), &v))) return;
        store->SetValue(key, v);
        PropVariantClear(&v);
    };
    // (the ID last: the shell reads the others when it changes)
    set(PKEY_AppUserModel_RelaunchCommand, L"\"" + Exe() + L"\" " + Arguments(app.id));
    set(PKEY_AppUserModel_RelaunchDisplayNameResource, app.name);
    set(PKEY_AppUserModel_RelaunchIconResource, icon + L",0");
    set(PKEY_AppUserModel_ID, AppId(app.id));
    store->Release();
}

std::unique_ptr<Bitmap> WebAppPicture(Bitmap* source, const std::wstring& name, int px) {
    auto out = std::make_unique<Bitmap>(px, px, PixelFormat32bppARGB);
    UiGraphics g(out.get());
    g.SetSmoothingMode(SmoothingModeHighQuality);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.Clear(Color(0, 0, 0, 0));
    const RectF all(0, 0, (float)px, (float)px);
    const int w = source ? (int)source->GetWidth() : 0;
    ImageAttributes edge;                    // no dark seam at the edges of a scaled picture
    edge.SetWrapMode(WrapModeTileFlipXY);
    if (w >= 48 || (w && px <= w)) {
        // A picture that fills its square to the corners gets round ones, like the other icons.
        bool full = true;
        for (const int x : { 1, w - 2 }) for (const int y : { 1, w - 2 }) {
            Color c;
            source->GetPixel(x, y, &c);
            full = full && c.GetA() > 250;
        }
        if (!full) {
            g.DrawImage(source, all, 0, 0, (float)w, (float)w, UnitPixel, &edge);
            return out;
        }
        Bitmap scaled(px, px, PixelFormat32bppPARGB);
        {
            UiGraphics gs(&scaled);
            gs.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            gs.SetPixelOffsetMode(PixelOffsetModeHalf);
            gs.DrawImage(source, all, 0, 0, (float)w, (float)w, UnitPixel, &edge);
        }
        TextureBrush brush(&scaled);
        GraphicsPath p;
        AddRound(p, all, px * 0.2f);
        g.FillPath(&brush, &p);
        return out;
    }
    if (source) {                            // only a small icon: on a light tile, not blown up
        FillRound(g, Color(245, 246, 248), all, px * 0.2f);
        const float side = px * 0.6f;
        g.DrawImage(source, RectF((px - side) / 2, (px - side) / 2, side, side), 0, 0, (float)w, (float)w, UnitPixel, &edge);
        return out;
    }
    FillRound(g, g_th.accent, all, px * 0.2f);
    std::wstring letter = name.empty() ? L"?" : name.substr(0, 1);
    CharUpperBuffW(letter.data(), (DWORD)letter.size());
    Font font(L"Segoe UI", px * 0.56f, FontStyleBold, UnitPixel);
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    SolidBrush white(Color(255, 255, 255));
    g.DrawString(letter.c_str(), -1, &font, all, &sf, &white);
    return out;
}

void WebAppAsk(WKPageRef page, const std::wstring& pageUrl, std::function<void(const WebAppInfo&)> done) {
    static const char kScript[] =
        "(() => { const m = document.querySelector('link[rel~=\"manifest\"]');"
        " const n = document.querySelector('meta[name=\"application-name\"], meta[property=\"og:site_name\"]');"
        " return JSON.stringify({ manifest: m ? String(m.href) : '', name: n ? String(n.content).slice(0, 80) : '',"
        " icons: [...document.querySelectorAll('link[rel~=\"icon\"], link[rel^=\"apple-touch-icon\"]')].slice(0, 20).map(l =>"
        " ({ href: String(l.href), sizes: String(l.sizes), apple: l.rel.startsWith('apple') })) }); })()";
    auto* ask = new Ask{ pageUrl, new Answer{ L"", L"", "", std::move(done) } };
    WKStringRef s = WKStringCreateWithUTF8CString(kScript);
    WKPageEvaluateJavaScriptInMainFrame(page, s, ask, OnPageAnswer);
    WKRelease(s);
}

void WebAppAnswered(LPARAM lParam) {
    std::unique_ptr<Answer> a((Answer*)lParam);
    if (a && a->done) a->done({ Clean(a->name, 60), a->url, Decode(a->icon) });
}

std::wstring WebAppTakeArg(std::wstring& cmd) {
    const std::wstring key = L"--app=";
    const size_t at = cmd.find(key);
    if (at == std::wstring::npos || (at > 0 && cmd[at - 1] != L' ')) return {};
    const size_t end = std::min(cmd.find(L' ', at), cmd.size());
    const std::wstring id = cmd.substr(at + key.size(), end - at - key.size());
    cmd.erase(at, end - at);
    cmd = TrimWs(cmd);
    return ValidId(id) ? id : std::wstring();
}
