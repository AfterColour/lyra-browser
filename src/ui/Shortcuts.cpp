// Lyra — сочетания клавиш: какая клавиша какую команду выполняет, свои сочетания пользователя.
#include "ui/Shortcuts.h"
#include "app/Log.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "ui/CommandPalette.h"
#include "ui/settings/SettingsWindow.h"

#include <fstream>
#include <map>

namespace {

enum : unsigned { kCtrl = 1, kAlt = 2, kShift = 4 };
struct Combo {
    unsigned mods = 0, key = 0;
    bool operator==(const Combo& o) const { return mods == o.mods && key == o.key; }
};
typedef std::vector<Combo> Combos;

struct KeyName { unsigned key; const wchar_t* name; };
const KeyName kNames[] = {
    { VK_SPACE, L"Space" }, { VK_TAB, L"Tab" }, { VK_DELETE, L"Del" }, { VK_INSERT, L"Ins" }, { VK_HOME, L"Home" }, { VK_END, L"End" },
    { VK_PRIOR, L"PgUp" }, { VK_NEXT, L"PgDn" }, { VK_LEFT, L"Left" }, { VK_RIGHT, L"Right" }, { VK_UP, L"Up" }, { VK_DOWN, L"Down" },
    { VK_RETURN, L"Enter" }, { VK_BACK, L"Backspace" }, { VK_PAUSE, L"Pause" },
    { VK_OEM_PLUS, L"Plus" }, { VK_OEM_MINUS, L"-" }, { VK_OEM_COMMA, L"," }, { VK_OEM_PERIOD, L"." },
};

// The defaults. The first keys are the ones the menus show.
const std::map<std::string, const wchar_t*>& Defaults() {
    static const std::map<std::string, const wchar_t*> d = {
        { "new-tab", L"Ctrl+T" }, { "new-window", L"Ctrl+N" }, { "private-tab", L"Ctrl+Shift+N" }, { "close-tab", L"Ctrl+W" }, { "reopen-tab", L"Ctrl+Shift+T" },
        { "next-tab", L"Ctrl+Tab" }, { "previous-tab", L"Ctrl+Shift+Tab" }, { "search-tabs", L"Ctrl+Shift+A" }, { "overview", L"Ctrl+Shift+Space" },
        { "address", L"Ctrl+L" }, { "reload", L"Ctrl+R|F5" }, { "back", L"Alt+Left" }, { "forward", L"Alt+Right" },
        { "find", L"Ctrl+F" }, { "find-next", L"F3|Ctrl+G" }, { "find-previous", L"Shift+F3|Ctrl+Shift+G" }, { "reader", L"F9" },
        { "print", L"Ctrl+P" }, { "screenshot", L"Ctrl+Shift+S" }, { "bookmark", L"Ctrl+D" }, { "bookmark-all", L"Ctrl+Shift+D" },
        { "zoom-in", L"Ctrl+Plus" }, { "zoom-out", L"Ctrl+-" }, { "zoom-reset", L"Ctrl+0" }, { "full-screen", L"F11" },
        { "bookmarks-bar", L"Ctrl+Shift+B" }, { "sidebar", L"Ctrl+Shift+E" },
        { "palette", L"Ctrl+K" }, { "history", L"Ctrl+H" }, { "bookmarks", L"Ctrl+Shift+O" }, { "downloads", L"Ctrl+J" },
        { "settings", L"Ctrl+," }, { "clear-data", L"Ctrl+Shift+Del" }, { "devtools", L"F12|Ctrl+Shift+I" },
    };
    return d;
}

std::map<std::string, Combos> s_own;                     // what the user changed
bool s_loaded = false;

std::string s_rec;                                       // the command whose keys are being recorded
std::string s_other;                                     // Taken: the command that has s_new
Combo s_new;
std::wstring s_message;

Combo ParseCombo(std::wstring s) {
    Combo c;
    auto take = [&](const wchar_t* word, unsigned mod) {
        const size_t n = wcslen(word);
        if (s.size() > n && s.compare(0, n, word) == 0) { s.erase(0, n); c.mods |= mod; }
    };
    take(L"Ctrl+", kCtrl); take(L"Alt+", kAlt); take(L"Shift+", kShift);
    for (const KeyName& k : kNames) if (s == k.name) { c.key = k.key; return c; }
    if (s.size() == 1 && ((s[0] >= L'A' && s[0] <= L'Z') || (s[0] >= L'0' && s[0] <= L'9'))) c.key = s[0];
    else if (s.size() > 1 && s[0] == L'F') { const int n = _wtoi(s.c_str() + 1); if (n >= 1 && n <= 24) c.key = VK_F1 + n - 1; }
    else if (s.size() > 1 && s[0] == L'#') { const int n = _wtoi(s.c_str() + 1); if (n > 0 && n < 255) c.key = n; }
    return c;
}

Combos ParseCombos(const std::wstring& s) {
    Combos list;
    for (size_t p = 0; p < s.size();) {
        size_t e = s.find(L'|', p);
        if (e == std::wstring::npos) e = s.size();
        const Combo c = ParseCombo(s.substr(p, e - p));
        if (c.key) list.push_back(c);
        p = e + 1;
    }
    return list;
}

std::wstring KeyText(unsigned key, bool shown) {
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::wstring(1, (wchar_t)key);
    if (key >= VK_F1 && key <= VK_F24) return L"F" + std::to_wstring(key - VK_F1 + 1);
    if (shown) switch (key) {
    case VK_SPACE: return Tr(L"Space", L"Пробел");
    case VK_LEFT:  return L"\x2190";
    case VK_RIGHT: return L"\x2192";
    case VK_UP:    return L"\x2191";
    case VK_DOWN:  return L"\x2193";
    case VK_OEM_PLUS: return L"+";
    }
    for (const KeyName& k : kNames) if (k.key == key) return k.name;
    if (!shown) return L"#" + std::to_wstring(key);
    const wchar_t c = (wchar_t)(MapVirtualKeyW(key, MAPVK_VK_TO_CHAR) & 0xFFFF);   // the key's own sign: / ; [ ]
    return c > L' ' ? std::wstring(1, (wchar_t)towupper(c)) : L"#" + std::to_wstring(key);
}

// As they are written on the keyboards of the interface's language.
std::wstring ModName(bool ctrl) {
    const std::string l = UiLangCode();
    if (ctrl) return l == "de" ? L"Strg" : L"Ctrl";
    return l == "de" ? L"Umschalt" : l == "fr" ? L"Maj" : l == "es" ? L"May\x00FAs" : l == "it" ? L"Maiusc" : L"Shift";
}

std::wstring ModsText(unsigned mods, bool shown) {
    std::wstring s;
    if (mods & kCtrl)  s += shown ? ModName(true) + L"+" : std::wstring(L"Ctrl+");
    if (mods & kAlt)   s += L"Alt+";
    if (mods & kShift) s += shown ? ModName(false) + L"+" : std::wstring(L"Shift+");
    return s;
}

std::wstring ComboText(const Combo& c, bool shown) { return ModsText(c.mods, shown) + KeyText(c.key, shown); }

std::wstring File() { return g_settingsDir + L"\\shortcuts.tsv"; }

void Load() {
    if (s_loaded) return;
    s_loaded = true;
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t t = line.find('\t');
        if (t == std::string::npos || !t) continue;
        s_own[line.substr(0, t)] = ParseCombos(ToWide(line.substr(t + 1)));
    }
}

void Save() {
    if (s_own.empty()) { DeleteFileW(File().c_str()); return; }
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (const auto& e : s_own) {
            std::wstring keys;
            for (const Combo& c : e.second) keys += (keys.empty() ? L"" : L"|") + ComboText(c, false);
            f << e.first << '\t' << ToUtf8(keys) << '\n';
        }
        if (!f.flush()) return;
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

Combos DefaultOf(const std::string& id) {
    auto it = Defaults().find(id);
    return it == Defaults().end() ? Combos() : ParseCombos(it->second);
}

Combos KeysOf(const std::string& id) {
    Load();
    auto it = s_own.find(id);
    return it != s_own.end() ? it->second : DefaultOf(id);
}

void SetKeys(const std::string& id, const Combos& keys) {
    if (keys == DefaultOf(id)) s_own.erase(id);
    else s_own[id] = keys;
}

const CommandDef* Find(const std::string& id) {
    for (const CommandDef& c : Commands()) if (id == c.id) return &c;
    return nullptr;
}

const CommandDef* Owner(const Combo& combo) {
    for (const CommandDef& c : Commands()) {
        if (!*c.id) continue;
        for (const Combo& k : KeysOf(c.id)) if (k == combo) return &c;
    }
    return nullptr;
}

unsigned SameKey(WPARAM k) {                             // the number pad's + - 0 work as the others
    return k == VK_ADD ? VK_OEM_PLUS : k == VK_SUBTRACT ? VK_OEM_MINUS : k == VK_NUMPAD0 ? '0' : (unsigned)k;
}

bool Down(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }
unsigned Mods() { return (Down(VK_CONTROL) ? kCtrl : 0) | (Down(VK_MENU) ? kAlt : 0) | (Down(VK_SHIFT) ? kShift : 0); }

// What cannot be a shortcut, and why.
const wchar_t* Refusal(const Combo& c) {
    const bool function = c.key >= VK_F1 && c.key <= VK_F24;
    if (!function && !(c.mods & (kCtrl | kAlt)))
        return Tr(L"Add Ctrl or Alt: this key is needed for typing.", L"Добавьте Ctrl или Alt: эта клавиша нужна для ввода текста.");
    const bool digit = c.key >= '1' && c.key <= '9';
    if (digit && (c.mods == kCtrl || c.mods == (kCtrl | kAlt)))
        return Tr(L"These keys switch tabs and workspaces.", L"Эти клавиши переключают вкладки и пространства.");
    if (c.mods == kCtrl && (strchr("ACVXYZ", (int)c.key) || c.key == VK_RETURN || c.key == VK_BACK || c.key == VK_DELETE || c.key == VK_INSERT ||
                            c.key == VK_LEFT || c.key == VK_RIGHT || c.key == VK_HOME || c.key == VK_END))
        return Tr(L"These keys are needed for editing text.", L"Эти клавиши нужны для работы с текстом.");
    if (c.mods == (kCtrl | kShift) && (c.key == 'V' || c.key == 'Z' || c.key == VK_LEFT || c.key == VK_RIGHT || c.key == VK_HOME || c.key == VK_END))
        return Tr(L"These keys are needed for editing text.", L"Эти клавиши нужны для работы с текстом.");
    if ((c.mods & kAlt) && (c.key == VK_TAB || c.key == VK_SPACE || c.key == VK_F4))
        return Tr(L"Windows uses these keys itself.", L"Эти клавиши занимает сама Windows.");
    return nullptr;
}

void Finish(const Combos& keys) {
    Log("shortcuts: %s = %ls", s_rec.c_str(), keys.empty() ? L"none" : ComboText(keys[0], false).c_str());
    SetKeys(s_rec, keys);
    Save();
    s_rec.clear();
    s_other.clear();
    s_message.clear();
}

} // namespace

const std::vector<ShortcutGroup>& ShortcutGroups() {
    static const std::vector<ShortcutGroup> groups = {
        { L"Tabs", L"Вкладки", { "new-tab", "new-window", "private-tab", "close-tab", "reopen-tab", "next-tab", "previous-tab", "search-tabs", "overview",
                                 "duplicate-tab", "detach-tab", "make-app", "pin-tab", "sleep-others", "split", "split-swap", "new-workspace", "next-workspace", "previous-workspace" } },
        { L"Page", L"Страница", { "address", "back", "forward", "reload", "find", "find-next", "find-previous", "reader", "translate", "darken",
                                  "print", "screenshot", "bookmark", "bookmark-all", "reading-list", "copy-address", "qr-code", "pip",
                                  "hide-elements", "site-info", "adblock-site" } },
        { L"View", L"Вид", { "zoom-in", "zoom-out", "zoom-reset", "full-screen", "bookmarks-bar", "sidebar", "notes", "customize" } },
        { L"Browser", L"Браузер", { "palette", "history", "bookmarks", "downloads", "settings", "passwords", "vpn", "clear-data", "devtools" } },
    };
    return groups;
}

static const CommandDef* CommandOf(bool ctrl, bool alt, bool shift, WPARAM key) {
    if (ctrl && alt && Down(VK_RMENU)) return nullptr;     // AltGr types a character
    const Combo c = { (ctrl ? kCtrl : 0u) | (alt ? kAlt : 0u) | (shift ? kShift : 0u), SameKey(key) };
    const CommandDef* d = Owner(c);
    if (!d) {                                            // Ctrl+Shift+R reloads as Ctrl+R does, Ctrl+F5 as F5
        Combo plain = c;
        if (ctrl && shift && !alt) plain.mods = kCtrl;
        else if (c.key == VK_F5 || c.key == VK_F12) plain.mods = 0;
        if (plain == c) return nullptr;
        for (const auto& e : Defaults())                 // (keys taken away from a command do nothing)
            for (const Combo& k : ParseCombos(e.second)) if (k == c) return nullptr;
        d = Owner(plain);
    }
    return d && d->shown && !d->keysAlways && !d->shown() ? nullptr : d;
}

bool ShortcutsKnow(bool ctrl, bool alt, bool shift, WPARAM key) { return CommandOf(ctrl, alt, shift, key) != nullptr; }

bool ShortcutsRun(bool ctrl, bool alt, bool shift, WPARAM key) {
    const CommandDef* d = CommandOf(ctrl, alt, shift, key);
    if (d) d->run();
    return d != nullptr;
}

std::wstring ShortcutText(const char* id) {
    std::wstring s;
    if (id && *id) for (const Combo& c : KeysOf(id)) s += (s.empty() ? L"" : L"  /  ") + ComboText(c, true);
    return s;
}

static std::wstring FirstKeys(const char* id) {
    const Combos keys = KeysOf(id);
    return keys.empty() ? std::wstring() : ComboText(keys[0], true);
}

std::wstring Keyed(const char* id, const wchar_t* label) {
    std::wstring s = label;
    s.resize(std::min(s.size(), s.find(L'\t')));
    const std::wstring keys = FirstKeys(id);
    return keys.empty() ? s : s + L"\t" + keys;
}

std::wstring KeyedDesc(const char* id, const wchar_t* text) {
    std::wstring s = text;
    const size_t at = s.find_last_of(L" \x3002");        // (also after the full stop of Chinese and Japanese)
    if (at != std::wstring::npos && s.find(L'+', at) != std::wstring::npos) s.resize(at + 1);
    return TrimWs(s + FirstKeys(id));
}

bool ShortcutChanged(const char* id) { Load(); return s_own.count(id) != 0; }
bool ShortcutsAnyChanged() { Load(); return !s_own.empty(); }

ShortcutState ShortcutRecording(const char* id, std::wstring* message) {
    if (s_rec.empty() || s_rec != id) return ShortcutState::Idle;
    if (message) *message = !s_message.empty() ? s_message
        : std::wstring(Tr(L"Esc cancels, Backspace leaves the command without keys.", L"Esc отменяет, Backspace оставляет команду без клавиш."));
    return s_other.empty() ? ShortcutState::Recording : ShortcutState::Taken;
}

void ShortcutRecord(const std::string& id) {
    s_rec = Find(id) ? id : std::string();
    s_other.clear();
    s_message.clear();
}

void ShortcutTake() {
    if (s_rec.empty() || s_other.empty()) return;
    Combos rest;
    for (const Combo& c : KeysOf(s_other)) if (!(c == s_new)) rest.push_back(c);
    SetKeys(s_other, rest);
    Finish({ s_new });
}

void ShortcutReset(const std::string& id) {
    Load();
    ShortcutRecord("");
    if (id.empty()) s_own.clear();
    else {
        // Its own keys may belong to another command by now: that one gives them back.
        for (const Combo& c : DefaultOf(id))
            if (const CommandDef* o = Owner(c); o && id != o->id) {
                Combos rest;
                for (const Combo& k : KeysOf(o->id)) if (!(k == c)) rest.push_back(k);
                SetKeys(o->id, rest);
            }
        s_own.erase(id);
    }
    Save();
}

bool ShortcutsCapture(const MSG& m) {
    if (s_rec.empty() || !(m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN || m.message == WM_KEYUP || m.message == WM_SYSKEYUP)) return false;
    if (!g_setHwnd || !(m.hwnd == g_setHwnd || IsChild(g_setHwnd, m.hwnd))) {
        ShortcutRecord("");
        SettingsPush();
        return false;
    }
    const WPARAM k = m.wParam;
    const bool down = m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN;
    if (k == VK_CONTROL || k == VK_SHIFT || k == VK_MENU || k == VK_LWIN || k == VK_RWIN || k == VK_CAPITAL) {
        if (s_other.empty()) SettingsShowKeys(ModsText(Mods(), true));
        return true;
    }
    if (!down) return true;
    const Combo c = { Mods(), SameKey(k) };
    if (!c.mods && k == VK_ESCAPE) { ShortcutRecord(""); SettingsPush(); return true; }
    if (!s_other.empty()) {                              // the question is open: Enter agrees, other keys start again
        if (!c.mods && k == VK_RETURN) { ShortcutTake(); SettingsPush(); return true; }
        s_other.clear();
    }
    s_message.clear();
    if (!c.mods && (k == VK_BACK || k == VK_DELETE)) { Finish({}); SettingsPush(); return true; }
    if (const wchar_t* why = Refusal(c)) s_message = ComboText(c, true) + L" \x2014 " + why;
    else if (const CommandDef* o = Owner(c); o && s_rec != o->id) {
        s_new = c;
        s_other = o->id;
        s_message = ComboText(c, true) + L" \x2014 " + Tr(L"already used by: ", L"уже занято: ") + Tr(o->en, o->ru);
    } else Finish({ c });
    SettingsPush();
    return true;
}
