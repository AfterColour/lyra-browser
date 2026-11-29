// Lyra — предпросмотр ссылки: страница в плавающей карточке поверх текущей (Alt+клик).
#pragma once

#include "common/Platform.h"

// Alt+click on a link (or "Preview link" in the page's menu) opens the link in a card over the
// page, which is dimmed behind it. Esc, a click on the dimmed page or on the toolbar closes it;
// the card's button (or Ctrl+Enter) makes it a normal tab, already loaded.
void LinkPreviewInit();                                  // the main window exists (mouse hook)
void LinkPreviewOpen(const std::wstring& url);           // over the active tab
void LinkPreviewClose();
bool LinkPreviewVisible();
void LinkPreviewReposition();                            // the main window moved or changed size
void LinkPreviewTick();                                  // the UI timer: the open tab changed?
bool LinkPreviewHandleKey(const MSG& m);                 // before dispatch: Esc, Ctrl+Enter, Ctrl+W
// createNewPage from a page whose context reaches no tab: if it is the previewed page (target=_blank,
// window.open), the new page opens as a normal tab in front, the preview closes, and the new page is
// returned (+1, for WebKit). Otherwise nullptr.
WKPageRef LinkPreviewNewPage(const void* clientInfo, WKPageConfigurationRef conf);
