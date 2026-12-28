// Lyra — контекстное меню страницы: по-русски, в порядке как в других браузерах, с пунктами Lyra.
#include "browser/ContextMenu.h"
#include "browser/SplitView.h"
#include "browser/PageCleanup.h"
#include "browser/Extensions.h"
#include "app/Log.h"
#include "browser/PictureInPicture.h"
#include "browser/Tab.h"
#include "browser/VideoSpeed.h"
#include "browser/TabManager.h"
#include "core/CleanUrl.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Commands.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/settings/SettingsPages.h"

#include <WebKit/WKContextMenuItem.h>
#include <cmath>
#include <WebKit/WKHitTestResultRef.h>
#include <WebKit/WKPageContextMenuClient.h>

namespace {

// Lyra's items (WebKit hands them back through customContextMenuItemSelected).
enum : WKContextMenuItemTag {
    kOpenLinkInNewTab = kWKContextMenuItemBaseApplicationTag + 1,
    kOpenLinkInPrivateTab,
    kOpenLinkInSplit,
    kPreviewLink,
    kCopyLinkText,
    kOpenImageInNewTab,
    kCopyImageAddress,
    kSearchSelection,
    kUndo,
    kRedo,
    kSelectAll,
    kPrint,
    kTranslate,
    kReader,
    kPictureInPicture,
    kHideElement,
    kShowHidden,
    kCopyLinkAddress,           // without tracking parameters (Settings > Privacy)
};

// What the menu is about: filled when it is built, used when an item is chosen.
struct MenuContext {
    unsigned long long tabId = 0;
    std::wstring link, linkLabel, image, media, selectionText, pageUrl;
    bool editable = false, selection = false;
    double speed = 1;           // the media element's playback speed (the Speed submenu)
};
MenuContext s_menu;

// Extensions' items in the menu shown now: command id - kExtCommand = index.
constexpr UINT kExtCommand = 0xA000;
// The Speed submenu over media: command id - kSpeedCommand = index into kVideoSpeeds.
constexpr UINT kSpeedCommand = 0x9F00;
std::vector<std::pair<std::wstring, std::string>> s_extCommands;
void RequestMenuSelection(Tab& t);

// The items of the menu that is about to be shown (ContextMenuShow), and where.
WKArrayRef s_pendingItems = nullptr;
POINT s_pendingPt = {};

std::wstring UrlString(WKURLRef u) {
    std::wstring s;
    if (!u) return s;
    if (WKStringRef str = WKURLCopyString(u)) { s = WKStr(str); WKRelease(str); }
    WKRelease(u);
    return s;
}
std::wstring String(WKStringRef s) {
    std::wstring out;
    if (s) { out = WKStr(s); WKRelease(s); }
    return out;
}

std::wstring SearchEngineName() {
    for (int i = 0; i < kEngineCount; ++i)
        if (g_searchEngine == kEngines[i].url) return kEngines[i].name;
    std::wstring host = HostOf(g_searchEngine);
    return host.empty() ? std::wstring(Tr(L"the web", L"интернете")) : host;
}

class Builder {
public:
    explicit Builder(WKArrayRef proposed) {
        const size_t n = proposed ? WKArrayGetSize(proposed) : 0;
        for (size_t i = 0; i < n; ++i) {
            WKContextMenuItemRef item = (WKContextMenuItemRef)WKArrayGetItemAtIndex(proposed, i);
            if (!item || WKGetTypeID(item) != WKContextMenuItemGetTypeID()) continue;
            const WKContextMenuItemType type = WKContextMenuItemGetType(item);
            const WKContextMenuItemTag tag = WKContextMenuItemGetTag(item);
            if (type == kWKContextMenuItemTypeSeparator) continue;
            if (tag == kWKContextMenuItemTagSpellingGuess || tag == kWKContextMenuItemTagNoGuessesFound ||
                tag == kWKContextMenuItemTagIgnoreSpelling || tag == kWKContextMenuItemTagLearnSpelling)
                m_spelling.push_back(item);
            else if (type != kWKContextMenuItemTypeSubmenu && !m_have.count(tag))
                m_have[tag] = item;
        }
        m_items = WKMutableArrayCreate();
    }
    ~Builder() { WKRelease(m_items); }
    bool Has(WKContextMenuItemTag tag) const { return m_have.count(tag) != 0; }
    std::wstring TitleOf(WKContextMenuItemTag tag) const {
        auto it = m_have.find(tag);
        return it == m_have.end() ? std::wstring() : String(WKContextMenuItemCopyTitle(it->second));
    }
    // One of WebKit's own items, with Lyra's title (nothing if WebKit did not propose it here).
    void Engine(WKContextMenuItemTag tag, const std::wstring& title) {
        auto it = m_have.find(tag);
        if (it == m_have.end()) return;
        WKStringRef t = WKStringCreateWithUTF8CString(ToUtf8(title).c_str());
        WKContextMenuItemRef item = WKContextMenuItemGetType(it->second) == kWKContextMenuItemTypeCheckableAction
            ? WKContextMenuItemCreateAsCheckableAction(tag, t, WKContextMenuItemGetEnabled(it->second), WKContextMenuItemGetChecked(it->second))
            : WKContextMenuItemCreateAsAction(tag, t, WKContextMenuItemGetEnabled(it->second));
        WKRelease(t);
        Append(item);
    }
    void Lyra(WKContextMenuItemTag tag, const std::wstring& title, bool enabled = true, bool checked = false, bool checkable = false) {
        WKStringRef t = WKStringCreateWithUTF8CString(ToUtf8(title).c_str());
        Append(checkable ? WKContextMenuItemCreateAsCheckableAction(tag, t, enabled, checked) : WKContextMenuItemCreateAsAction(tag, t, enabled));
        WKRelease(t);
    }
    void Separator() {
        if (!m_count || m_lastSeparator) return;
        WKArrayAppendItem(m_items, WKContextMenuItemSeparatorItem());
        m_lastSeparator = true;
    }
    // Corrections for the misspelled word under the pointer (WebKit's items: the suggestions as
    // they are, the rest with Lyra's titles).
    void Spelling() {
        for (WKContextMenuItemRef item : m_spelling) {
            const WKContextMenuItemTag tag = WKContextMenuItemGetTag(item);
            const wchar_t* title = tag == kWKContextMenuItemTagLearnSpelling ? Tr(L"Add to dictionary", L"Добавить в словарь")
                                 : tag == kWKContextMenuItemTagIgnoreSpelling ? Tr(L"Ignore", L"Пропустить")
                                 : tag == kWKContextMenuItemTagNoGuessesFound ? Tr(L"No suggestions", L"Нет вариантов")
                                 : nullptr;
            if (!title) { WKArrayAppendItem(m_items, item); ++m_count; m_lastSeparator = false; continue; }
            if (tag == kWKContextMenuItemTagIgnoreSpelling) Separator();   // (after the suggestions)
            WKStringRef t = WKStringCreateWithUTF8CString(ToUtf8(title).c_str());
            Append(WKContextMenuItemCreateAsAction(tag, t, WKContextMenuItemGetEnabled(item)));
            WKRelease(t);
        }
        Separator();
    }
    // Drops a separator at the end.
    WKArrayRef Finish() {
        if (m_lastSeparator && m_count) {
            WKMutableArrayRef trimmed = WKMutableArrayCreate();
            const size_t n = WKArrayGetSize(m_items);
            for (size_t i = 0; i + 1 < n; ++i) WKArrayAppendItem(trimmed, WKArrayGetItemAtIndex(m_items, i));
            WKRelease(m_items);
            m_items = trimmed;
        }
        return m_items;
    }

private:
    void Append(WKContextMenuItemRef item) {
        WKArrayAppendItem(m_items, item);
        WKRelease(item);
        ++m_count;
        m_lastSeparator = false;
    }
    std::map<WKContextMenuItemTag, WKContextMenuItemRef> m_have;
    std::vector<WKContextMenuItemRef> m_spelling;
    WKMutableArrayRef m_items = nullptr;
    int m_count = 0;
    bool m_lastSeparator = false;
};

WKArrayRef BuildMenu(WKArrayRef proposed, const Tab& t, Builder& b) {
    const MenuContext& c = s_menu;
    const bool mini = t.window != nullptr;              // a mini window: without what needs the main one
    b.Spelling();
    if (!c.link.empty()) {
        b.Lyra(kOpenLinkInNewTab, Tr(L"Open link in new tab", L"Открыть ссылку в новой вкладке"));
        if (!mini && _wcsnicmp(c.link.c_str(), L"http", 4) == 0)
            b.Lyra(kPreviewLink, Tr(L"Preview link", L"Предпросмотр ссылки"));
        if (!t.pinned && !mini) b.Lyra(kOpenLinkInSplit, Tr(L"Open link in split view", L"Открыть ссылку в разделённом экране"));
        b.Lyra(kOpenLinkInPrivateTab, Tr(L"Open link in private tab", L"Открыть ссылку в приватной вкладке"));
        b.Engine(kWKContextMenuItemTagDownloadLinkToDisk, Tr(L"Save link as\x2026", L"Сохранить ссылку как\x2026"));
        b.Lyra(kCopyLinkAddress, Tr(L"Copy link address", L"Копировать адрес ссылки"));
        if (!c.linkLabel.empty() && c.image.empty()) b.Lyra(kCopyLinkText, Tr(L"Copy link text", L"Копировать текст ссылки"));
        b.Separator();
    }
    if (!c.image.empty()) {
        b.Lyra(kOpenImageInNewTab, Tr(L"Open image in new tab", L"Открыть изображение в новой вкладке"));
        b.Engine(kWKContextMenuItemTagDownloadImageToDisk, Tr(L"Save image as\x2026", L"Сохранить изображение как\x2026"));
        b.Engine(kWKContextMenuItemTagCopyImageToClipboard, Tr(L"Copy image", L"Копировать изображение"));
        if (b.Has(kWKContextMenuItemTagCopyImageURLToClipboard))
            b.Engine(kWKContextMenuItemTagCopyImageURLToClipboard, Tr(L"Copy image address", L"Копировать адрес изображения"));
        else
            b.Lyra(kCopyImageAddress, Tr(L"Copy image address", L"Копировать адрес изображения"));
        b.Separator();
    }
    if (!c.media.empty()) {
        const bool pause = b.TitleOf(kWKContextMenuItemTagMediaPlayPause).find(L"Pause") != std::wstring::npos;
        b.Engine(kWKContextMenuItemTagMediaPlayPause, pause ? Tr(L"Pause", L"Пауза") : Tr(L"Play", L"Воспроизвести"));
        const bool unmute = b.TitleOf(kWKContextMenuItemTagMediaMute).find(L"Unmute") != std::wstring::npos;
        b.Engine(kWKContextMenuItemTagMediaMute, unmute ? Tr(L"Unmute", L"Включить звук") : Tr(L"Mute", L"Выключить звук"));
        b.Engine(kWKContextMenuItemTagToggleMediaLoop, Tr(L"Loop", L"Повторять"));
        b.Engine(kWKContextMenuItemTagToggleMediaControls, Tr(L"Show controls", L"Показывать элементы управления"));
        b.Engine(kWKContextMenuItemTagEnterVideoFullscreen, Tr(L"Full screen", L"Во весь экран"));
        b.Engine(kWKContextMenuItemTagToggleVideoFullscreen, Tr(L"Full screen", L"Во весь экран"));
        if (!mini && (b.Has(kWKContextMenuItemTagEnterVideoFullscreen) || b.Has(kWKContextMenuItemTagToggleVideoFullscreen)))
            b.Lyra(kPictureInPicture, Tr(L"Picture in picture", L"Картинка в картинке"), true, PipActive(), true);
        b.Engine(kWKContextMenuItemTagCopyMediaLinkToClipboard, Tr(L"Copy video address", L"Копировать адрес видео"));
        b.Engine(kWKContextMenuItemTagDownloadMediaToDisk, Tr(L"Save video as\x2026", L"Сохранить видео как\x2026"));
        b.Separator();
    }
    if (c.editable) {
        b.Lyra(kUndo, Tr(L"Undo", L"Отменить"));
        b.Lyra(kRedo, Tr(L"Redo", L"Повторить"));
        b.Separator();
        b.Engine(kWKContextMenuItemTagCut, Tr(L"Cut", L"Вырезать"));
        b.Engine(kWKContextMenuItemTagCopy, Tr(L"Copy", L"Копировать"));
        b.Engine(kWKContextMenuItemTagPaste, Tr(L"Paste", L"Вставить"));
        b.Lyra(kSelectAll, Tr(L"Select all", L"Выделить всё"));
        b.Separator();
    } else if (c.selection) {
        b.Engine(kWKContextMenuItemTagCopy, Tr(L"Copy", L"Копировать"));
        b.Engine(kWKContextMenuItemTagCopyLinkWithHighlight, Tr(L"Copy link to text", L"Копировать ссылку на текст"));
        b.Lyra(kSearchSelection, Tr(L"Search for the selection with ", L"Найти выделенное в ") + SearchEngineName());
        b.Separator();
    }
    if (c.link.empty() && c.image.empty() && c.media.empty() && !c.editable && !c.selection) {
        b.Engine(kWKContextMenuItemTagGoBack, Tr(L"Back", L"Назад"));
        b.Engine(kWKContextMenuItemTagGoForward, Tr(L"Forward", L"Вперёд"));
        b.Engine(kWKContextMenuItemTagReload, Tr(L"Reload", L"Обновить"));
        b.Engine(kWKContextMenuItemTagStop, Tr(L"Stop", L"Остановить"));
        b.Separator();
        b.Lyra(kSelectAll, Tr(L"Select all", L"Выделить всё"));
        if (!mini) b.Lyra(kPrint, Tr(L"Print\x2026", L"Печать\x2026"));
        if (mini) { }
        else if (t.translated) b.Lyra(kTranslate, Tr(L"Show original", L"Показать оригинал"));
        else if (t.translatable) b.Lyra(kTranslate, Tr(L"Translate page", L"Перевести страницу"));
        if (t.readerable && !mini) b.Lyra(kReader, Tr(L"Reader view", L"Режим чтения"));
        b.Separator();
    }
    b.Separator();
    if (!mini && PageCleanupCanPick(t)) {
        b.Lyra(kHideElement, Tr(L"Hide element\x2026", L"Скрыть элемент\x2026"));
        if (const int n = PageCleanupCount(t))
            b.Lyra(kShowHidden, Tr(L"Show hidden elements (", L"Показать скрытые элементы (") + std::to_wstring(n) + L")");
    }
    b.Engine(kWKContextMenuItemTagInspectElement, Tr(L"Inspect element", L"Исследовать элемент"));
    (void)proposed;
    return b.Finish();
}

void OnGetMenu(WKPageRef, WKArrayRef proposed, WKArrayRef* newMenu, WKHitTestResultRef hit, WKTypeRef, const void* clientInfo) {
    TabHere t = ResolveTab(clientInfo, "contextMenu");
    if (!t || !hit) { if (proposed) WKRetain(proposed); *newMenu = proposed; return; }
    s_menu = MenuContext();
    s_menu.tabId = t->id;
    s_menu.pageUrl = t->url;
    s_menu.link = UrlString(WKHitTestResultCopyAbsoluteLinkURL(hit));
    s_menu.linkLabel = TrimWs(String(WKHitTestResultCopyLinkLabel(hit)));
    s_menu.image = UrlString(WKHitTestResultCopyAbsoluteImageURL(hit));
    s_menu.media = UrlString(WKHitTestResultCopyAbsoluteMediaURL(hit));
    s_menu.editable = WKHitTestResultIsContentEditable(hit);
    Builder b(proposed);
    s_menu.selection = !s_menu.editable && b.Has(kWKContextMenuItemTagCopy);   // WebKit offers Copy for a selection
    WKArrayRef items = BuildMenu(proposed, *t, b);
    Log("context menu: tab#%llu link=%d image=%d media=%d editable=%d selection=%d, %zu of %zu item(s)", t->id,
        !s_menu.link.empty(), !s_menu.image.empty(), !s_menu.media.empty(), s_menu.editable, s_menu.selection,
        WKArrayGetSize(items), proposed ? WKArrayGetSize(proposed) : 0);
    if (!WKArrayGetSize(items)) items = proposed;       // never an empty menu
    // WebKit gets an empty menu (its Windows menu then does not appear at all) and Lyra shows these
    // items itself once this callback has returned. The choice goes back to WebKit the way its own
    // menu would send it (WM_MENUCOMMAND to the view), so its actions and Lyra's both work as before.
    if (s_pendingItems) WKRelease(s_pendingItems);
    s_pendingItems = items;
    if (items) WKRetain(items);
    GetCursorPos(&s_pendingPt);
    *newMenu = WKArrayCreate(nullptr, 0);               // WebKit adopts the array
    // Extensions' items may show the selected text ("Search for "%s"") and get it when chosen: the
    // menu waits for it (a few milliseconds).
    const bool needSelection = (s_menu.selection || s_menu.editable) && ExtensionsHaveMenus();
    if (!s_menu.media.empty()) {
        // Over a video the Speed submenu marks the current speed: ask the page first (a few ms).
        const unsigned long long tabId = t->id;
        VideoSpeedQuery(*t, s_menu.media, [tabId, needSelection](double rate) {
            if (s_menu.tabId != tabId) return;
            s_menu.speed = rate;
            TabHere tab = FindTab(tabId);
            if (needSelection && tab) RequestMenuSelection(*tab);
            else PostMessageW(g_hWnd, WM_APP_PAGE_MENU, 0, 0);
        });
    } else if (needSelection) RequestMenuSelection(*t);
    else PostMessageW(g_hWnd, WM_APP_PAGE_MENU, 0, 0);
}

const wchar_t* IconFor(WKContextMenuItemTag tag, const std::wstring& title) {
    switch (tag) {
    case kOpenLinkInNewTab: case kOpenImageInNewTab: return L"\uE8A7";
    case kOpenLinkInPrivateTab: return L"\uED1A";
    case kOpenLinkInSplit: return L"\uE8A0";
    case kPreviewLink: return L"";
    case kCopyLinkText: return L"\uE8C8";
    case kCopyImageAddress: return L"\uE71B";
    case kSearchSelection: return L"\uE721";
    case kUndo: return L"\uE7A7";
    case kRedo: return L"\uE7A6";
    case kSelectAll: return L"\uE8B3";
    case kPrint: return L"\uE749";
    case kTranslate: return L"\uE8C1";
    case kReader: return L"\uE736";
    case kPictureInPicture: return L"\uE8B9";
    case kHideElement: return L"\uED1A";
    case kShowHidden: return L"\uE7B3";
    case kWKContextMenuItemTagDownloadLinkToDisk: case kWKContextMenuItemTagDownloadImageToDisk:
    case kWKContextMenuItemTagDownloadMediaToDisk: return L"\uE74E";
    case kWKContextMenuItemTagCopyLinkToClipboard: case kWKContextMenuItemTagCopyImageURLToClipboard: case kCopyLinkAddress:
    case kWKContextMenuItemTagCopyMediaLinkToClipboard: case kWKContextMenuItemTagCopyLinkWithHighlight: return L"\uE71B";
    case kWKContextMenuItemTagCopyImageToClipboard: case kWKContextMenuItemTagCopy: return L"\uE8C8";
    case kWKContextMenuItemTagCut: return L"\uE8C6";
    case kWKContextMenuItemTagPaste: return L"\uE77F";
    case kWKContextMenuItemTagGoBack: return L"\uE72B";
    case kWKContextMenuItemTagGoForward: return L"\uE72A";
    case kWKContextMenuItemTagReload: return L"\uE72C";
    case kWKContextMenuItemTagStop: return L"\uE711";
    case kWKContextMenuItemTagInspectElement: return L"\uE943";
    case kWKContextMenuItemTagMediaPlayPause: return title == Tr(L"Pause", L"\u041f\u0430\u0443\u0437\u0430") ? L"\uE769" : L"\uE768";
    case kWKContextMenuItemTagMediaMute: return title == Tr(L"Mute", L"\u0412\u044b\u043a\u043b\u044e\u0447\u0438\u0442\u044c \u0437\u0432\u0443\u043a") ? L"\uE74F" : L"\uE767";
    case kWKContextMenuItemTagToggleMediaLoop: return L"\uE8EE";
    case kWKContextMenuItemTagToggleMediaControls: return L"\uE714";
    case kWKContextMenuItemTagEnterVideoFullscreen: case kWKContextMenuItemTagToggleVideoFullscreen: return L"\uE740";
    default: return nullptr;
    }
}

// The selected text (in a text field too), asked of the page when "search" is chosen.
const char kSelectionJs[] =
    "(function(){var a=document.activeElement;"
    "if(a&&(a.tagName==='TEXTAREA'||(a.tagName==='INPUT'&&/^(text|search|url|email|tel|)$/i.test(a.type)))&&typeof a.selectionStart==='number')"
    "return a.value.substring(a.selectionStart,a.selectionEnd);"
    "return String(getSelection());})()";

void OnSelectionForSearch(WKTypeRef result, WKErrorRef, void* ctx) {
    const unsigned long long tabId = (unsigned long long)(uintptr_t)ctx;
    TabHere t = FindTab(tabId);
    if (!t || !result || WKGetTypeID(result) != WKStringGetTypeID()) return;
    std::wstring text = TrimWs(WKStr((WKStringRef)result));
    for (auto& ch : text) if (ch == L'\n' || ch == L'\r' || ch == L'\t') ch = L' ';
    if (text.empty()) return;
    if (text.size() > 300) text.resize(300);
    OpenInNewTab(g_searchEngine + ToWide(UrlEncode(ToUtf8(text))), false, t->privateTab);
}

void OnSelectionForMenu(WKTypeRef result, WKErrorRef, void* ctx) {
    TabHere t = FindTab((unsigned long long)(uintptr_t)ctx);       // (its window)
    if ((unsigned long long)(uintptr_t)ctx == s_menu.tabId && result && WKGetTypeID(result) == WKStringGetTypeID())
        s_menu.selectionText = TrimWs(WKStr((WKStringRef)result));
    PostMessageW(g_hWnd, WM_APP_PAGE_MENU, 0, 0);
}

void RequestMenuSelection(Tab& t) {
    WKStringRef js = WKStringCreateWithUTF8CString(kSelectionJs);
    WKPageEvaluateJavaScriptInMainFrame(t.page, js, (void*)(uintptr_t)t.id, OnSelectionForMenu);
    WKRelease(js);
}

ExtensionMenuContext ExtContext() {
    ExtensionMenuContext c;
    c.pageUrl = s_menu.pageUrl;
    c.link = s_menu.link;
    c.linkText = s_menu.linkLabel;
    c.image = s_menu.image;
    c.media = s_menu.media;
    c.editable = s_menu.editable;
    c.selectionText = s_menu.selectionText;
    c.selection = s_menu.selection || !s_menu.selectionText.empty();
    return c;
}

void AddExtEntry(HMENU parent, const ExtensionMenuEntry& e) {
    if (e.separator) { AppendMenuW(parent, MF_SEPARATOR, 0, nullptr); return; }
    if (!e.children.empty()) {
        HMENU sub = CreatePopupMenu();
        for (auto& c : e.children) AddExtEntry(sub, c);
        AppendMenuW(parent, MF_POPUP | (e.enabled ? 0 : MF_GRAYED), (UINT_PTR)sub, e.title.c_str());
        return;
    }
    const UINT id = kExtCommand + (UINT)s_extCommands.size();
    s_extCommands.push_back({ e.extId, e.itemId });
    AppendMenuW(parent, MF_STRING | (e.enabled ? 0 : MF_GRAYED) | (e.checkable && e.checked ? MF_CHECKED : 0), id, e.title.c_str());
}

void OnItemSelected(WKPageRef, WKContextMenuItemRef item, const void* clientInfo) {
    TabHere t = ResolveTab(clientInfo, "contextMenuItem");
    if (!t) return;
    // Out of WebKit's callback: tabs are created and dialogs shown on the main loop.
    PostMessageW(g_hWnd, WM_APP_CONTEXT_MENU, (WPARAM)WKContextMenuItemGetTag(item), 0);
}

void CopyText(const std::wstring& text) {
    if (text.empty() || !OpenClipboard(g_hWnd)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(h), text.c_str(), bytes);
        GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
}

void Execute(Tab& t, const char* command) {
    WKStringRef c = WKStringCreateWithUTF8CString(command);
    WKPageExecuteCommand(t.page, c);
    WKRelease(c);
}

} // namespace

void ContextMenuSetClient(WKPageRef page, TabCtx* ctx) {
    WKPageContextMenuClientV3 cm = {};
    cm.base.version = 3;
    cm.base.clientInfo = ctx;
    cm.customContextMenuItemSelected = OnItemSelected;
    cm.getContextMenuFromProposedMenu = OnGetMenu;
    WKPageSetPageContextMenuClient(page, &cm.base);
}

void ContextMenuClearClient(WKPageRef page) {
    WKPageContextMenuClientV0 cm = {};
    cm.base.version = 0;
    WKPageSetPageContextMenuClient(page, &cm.base);
}

void ContextMenuShow() {
    WKArrayRef items = s_pendingItems;
    s_pendingItems = nullptr;
    if (!items) return;
    const unsigned long long tabId = s_menu.tabId;
    TabHere t = FindTab(tabId);
    HWND view = t ? (t->hwnd ? t->hwnd : t->pipHwnd) : nullptr;
    if (!t || !view || !IsWindow(view) || MenuActive()) { WKRelease(items); return; }
    HMENU m = CreatePopupMenu();
    const size_t n = WKArrayGetSize(items);
    for (size_t i = 0; i < n; ++i) {
        WKContextMenuItemRef item = (WKContextMenuItemRef)WKArrayGetItemAtIndex(items, i);
        if (!item || WKGetTypeID(item) != WKContextMenuItemGetTypeID()) continue;
        const WKContextMenuItemType type = WKContextMenuItemGetType(item);
        if (type == kWKContextMenuItemTypeSeparator) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); continue; }
        if (type == kWKContextMenuItemTypeSubmenu) continue;           // (Lyra's menu has none)
        const WKContextMenuItemTag tag = WKContextMenuItemGetTag(item);
        const std::wstring title = String(WKContextMenuItemCopyTitle(item));
        UINT flags = MF_STRING;
        if (!WKContextMenuItemGetEnabled(item)) flags |= MF_GRAYED;
        if (type == kWKContextMenuItemTypeCheckableAction && WKContextMenuItemGetChecked(item)) flags |= MF_CHECKED;
        AppendMenuW(m, flags, (UINT_PTR)tag, title.c_str());
        if (const wchar_t* icon = IconFor(tag, title)) MenuSetIcon(m, (UINT)tag, icon);
    }
    // Over media: the Speed submenu, after Loop (or after the media items WebKit gave).
    if (!s_menu.media.empty()) {
        HMENU sub = CreatePopupMenu();
        for (int i = 0; i < kVideoSpeedCount; ++i)
            AppendMenuW(sub, MF_STRING | (std::fabs(kVideoSpeeds[i] - s_menu.speed) < 0.001 ? MF_CHECKED : 0),
                        kSpeedCommand + i, VideoSpeedLabel(kVideoSpeeds[i]).c_str());
        int at = -1;
        const int count = GetMenuItemCount(m);
        for (int i = 0; i < count && at < 0; ++i) {
            const UINT id = GetMenuItemID(m, i);
            if (id == (UINT)kWKContextMenuItemTagToggleMediaLoop || id == (UINT)kWKContextMenuItemTagMediaMute) {
                int j = i + 1;   // past Mute / Loop, whichever comes last
                while (j < count && (GetMenuItemID(m, j) == (UINT)kWKContextMenuItemTagToggleMediaLoop)) ++j;
                at = j;
            }
        }
        std::wstring title = Tr(L"Speed", L"Скорость");
        if (std::fabs(s_menu.speed - 1) > 0.001) title += L" (" + VideoSpeedLabel(s_menu.speed) + L")";
        if (at < 0) AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, title.c_str());
        else InsertMenuW(m, (UINT)at, MF_BYPOSITION | MF_POPUP, (UINT_PTR)sub, title.c_str());
    }
    // Extensions' items: one item of an extension as it is, more in a submenu with its name.
    s_extCommands.clear();
    const ExtensionMenuContext ec = ExtContext();
    const auto groups = ExtensionMenus(ec);
    if (!groups.empty() && GetMenuItemCount(m) > 0) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (auto& g : groups) {
        if (g.items.size() == 1) { AddExtEntry(m, g.items[0]); continue; }
        HMENU sub = CreatePopupMenu();
        for (auto& e : g.items) AddExtEntry(sub, e);
        AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, g.name.c_str());
    }
    HMENU chosen = nullptr;
    int pos = -1;
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, s_pendingPt.x, s_pendingPt.y, t->window ? t->window : g_hWnd, &chosen, &pos);
    if (cmd >= (int)kSpeedCommand && cmd < (int)kSpeedCommand + kVideoSpeedCount) {
        if (TabHere st = FindTab(tabId)) VideoSpeedSet(*st, s_menu.media, kVideoSpeeds[cmd - kSpeedCommand]);
    } else if (cmd >= (int)kExtCommand && cmd - kExtCommand < s_extCommands.size()) {
        const auto [extId, itemId] = s_extCommands[cmd - kExtCommand];
        ExtensionMenuClicked(extId, itemId, ec, tabId);
    }
    // WebKit reads the item (its id and title) from the menu and position it is given.
    else if (chosen && pos >= 0 && FindTab(tabId) && IsWindow(view)) SendMessageW(view, WM_MENUCOMMAND, (WPARAM)pos, (LPARAM)chosen);
    DestroyMenu(m);
    WKRelease(items);
}

void ContextMenuCommand(WPARAM tag) {
    const MenuContext c = s_menu;
    TabHere t = FindTab(c.tabId);
    if (!t) return;
    Log("context menu: item %u", (unsigned)(tag - kWKContextMenuItemBaseApplicationTag));
    switch ((WKContextMenuItemTag)tag) {
    case kOpenLinkInNewTab:     OpenInNewTab(c.link, true, t->privateTab); break;
    case kOpenLinkInPrivateTab: OpenInNewTab(c.link, false, true); if (t->window) MainWindowForward(); break;
    case kOpenLinkInSplit:      SplitOpenLink(t->id, c.link, t->privateTab); break;
    case kPreviewLink:          PostMessageW(g_hWnd, WM_APP_LINK_PREVIEW, 0, (LPARAM)new std::wstring(c.link)); break;
    case kCopyLinkText:         CopyText(c.linkLabel); break;
    case kCopyLinkAddress:      CopyText(g_prefs.stripTracking ? StripTrackingParams(c.link) : c.link); break;
    case kOpenImageInNewTab:    OpenInNewTab(c.image, true, t->privateTab); break;
    case kCopyImageAddress:     CopyText(c.image); break;
    case kSearchSelection: {
        WKStringRef js = WKStringCreateWithUTF8CString(kSelectionJs);
        WKPageEvaluateJavaScriptInMainFrame(t->page, js, (void*)(uintptr_t)t->id, OnSelectionForSearch);
        WKRelease(js);
        break;
    }
    case kUndo:                 Execute(*t, "Undo"); break;
    case kRedo:                 Execute(*t, "Redo"); break;
    case kSelectAll:            Execute(*t, "SelectAll"); break;
    case kPrint:                RunCommand(CMD_PRINT); break;
    case kTranslate:            RunCommand(CMD_TRANSLATE); break;
    case kReader:               RunCommand(CMD_READER); break;
    case kPictureInPicture:     RunCommand(CMD_PIP); break;
    case kHideElement:          PageCleanupStart(*t, true); break;
    case kShowHidden:           PageCleanupReset(*t); break;
    default: break;
    }
}
