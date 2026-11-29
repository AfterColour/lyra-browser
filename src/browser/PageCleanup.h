// Lyra — чистка страниц: щелчком скрыть элемент сайта (баннер, всплывашку, блок), запоминается для сайта.
#pragma once

#include "common/Platform.h"

struct Tab;

// "Hide elements" puts the page in picking mode: the element under the mouse gets an outline, a
// click hides it (ArrowUp takes its parent instead), Esc or "Done" ends it. What was hidden stays
// hidden on that site (host without "www.") from then on: hidden-elements.tsv in the profile, a
// <style> injected at document start. Private tabs' picks are kept in memory only.
void PageCleanupInit();                          // after AdBlockInit (the user content controller)
bool PageCleanupCanPick(const Tab& t);           // an http(s) page
void PageCleanupStart(Tab& t, bool fromContextMenu = false);   // from the menu: starts on the right-clicked element
void PageCleanupCommitted(Tab& t);               // a page committed (picking ends; private rules)
int  PageCleanupCount(const Tab& t);             // elements hidden on the tab's site
void PageCleanupReset(Tab& t);                   // "Show hidden elements": the site's rules removed
