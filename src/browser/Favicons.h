// Lyra — значки сайтов: загрузка /favicon.ico, кэш в памяти и на диске.
#pragma once

#include "common/Platform.h"

// The icon of the site of `pageUrl` (32x32), or nullptr while it is unknown. Asking starts a
// download of https://<site>/favicon.ico in the background; when it arrives the main window
// gets WM_APP_FAVICON and repaints.
// A black sign without a background (GitHub's) comes light in the dark theme; `own`: as the site has it.
Bitmap* FaviconFor(const std::wstring& pageUrl, bool own = false);

// Folder with the cached icons as file:/// URL (<host>.png), for Lyra's own pages.
std::wstring FaviconFolderUrl();
// Name of the cached icon of `pageUrl` inside that folder ("" if not a web page).
std::wstring FaviconKey(const std::wstring& pageUrl);

// For other pictures of a site (browser/WebApps), on a thread of the caller's: GET, "" unless it is
// a 200 no larger than `limit`; and whether GDI+ can decode the answer.
std::string FaviconDownload(const std::wstring& url, size_t limit);
bool FaviconLooksLikeImage(const std::string& bytes);

// Deletes the saved icons of all sites but those of `pages`: they say where the user has been. Open
// tabs keep theirs in memory.
void FaviconsKeepOnly(const std::vector<std::wstring>& pages);

// Main window: a download finished (lParam from WM_APP_FAVICON).
void FaviconArrived(LPARAM lParam);
void FaviconsRetry();                    // the connection is another one: ask again for what did not come
void FaviconsShutdown();
