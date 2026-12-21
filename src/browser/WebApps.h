// Lyra — сайты как приложения: список, значки, ярлыки, своя кнопка на панели задач.
#pragma once

#include "common/Platform.h"

// A site kept as an app opens in a window of its own without tabs and address field
// (ui/MiniWindow.cpp), from its own shortcut and with its own taskbar button. It is the same
// profile: sign-ins are shared with the tabs. The list is <profile>\apps.txt, the icons are in
// <profile>\Apps; the shortcut runs "Lyra.exe --profile=<profile> --app=<id>".
struct WebApp {
    std::wstring id, name, url;
    RECT place = {};                     // the window's last one (empty: none yet)
    bool maximized = false;
};

const std::vector<WebApp>& WebAppsList();
const WebApp* WebAppFind(const std::wstring& id);
const WebApp* WebAppForUrl(const std::wstring& url);      // the app that was made from this address or its site's start page
bool WebAppPossible(const std::wstring& url);             // http(s) pages only
// Makes the app and its shortcuts; `source`: the best picture of the site, may be null.
// Returns its id, "" when it could not be saved.
std::wstring WebAppCreate(const std::wstring& name, const std::wstring& url, Bitmap* source, bool startMenu, bool desktop);
void WebAppRemove(const std::wstring& id);                // with its window, shortcuts and icon
void WebAppRemember(const std::wstring& id, const RECT& place, bool maximized);
// Before the profile `id` is deleted: its apps' shortcuts would lead nowhere.
void WebAppsForgetProfile(const std::wstring& id);

std::wstring WebAppIconFile(const std::wstring& id);
void WebAppSetupWindow(HWND hwnd, const WebApp& app);     // the taskbar button: its own, with its name and icon
bool WebAppOwnUrl(const WebApp& app, const std::wstring& url);   // a page of the app's site

// The picture for an app at `px`: the site's own one, or a tile with its small icon or first letter.
std::unique_ptr<Bitmap> WebAppPicture(Bitmap* source, const std::wstring& name, int px);

// What the site itself says about its name, start page and icon (its web app manifest, its
// <link> icons). `done` runs on the main thread, never inside this call.
struct WebAppInfo { std::wstring name, url; std::shared_ptr<Bitmap> icon; };
void WebAppAsk(WKPageRef page, const std::wstring& pageUrl, std::function<void(const WebAppInfo&)> done);
void WebAppAnswered(LPARAM lParam);                       // main window: WM_APP_WEBAPP

// "--app=<id>" is taken out of the command line.
std::wstring WebAppTakeArg(std::wstring& cmd);
