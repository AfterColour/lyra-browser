// Lyra — удаление меток слежки из адресов (utm_*, fbclid, gclid и т. п.).
#pragma once

#include "common/Platform.h"

// "https://site/page?id=5&utm_source=x&fbclid=y#top" -> "https://site/page?id=5#top".
// Only http(s) addresses change; parameters that pages need stay. Used when a page is opened
// in a tab (main frame navigations, Settings > Privacy) and when a link or the address is copied.
std::wstring StripTrackingParams(const std::wstring& url);
