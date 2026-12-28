// Lyra: pages go through the proxy Windows is set to (Settings > Network > Proxy), as in other browsers.
#pragma once

#include "common/Platform.h"

void SystemProxyInit();                              // after g_dataStore exists: apply, then follow changes
void SystemProxyShutdown();
void SystemProxyApply(WKWebsiteDataStoreRef store);  // a data store made later (private tabs)
void SystemProxyForget(WKWebsiteDataStoreRef store); // before it is released
// The VPN (browser/Vpn): while `url` is not empty, pages go through this proxy whatever Windows is set
// to; only this computer and the local network are reached directly.
void SystemProxyOverride(const std::string& url);
extern const char* const kDirectHosts;               // libcurl's list of those

// Lyra's own requests (WinHTTP): through the VPN while it is on, else as Windows is set.
struct OwnProxy { std::wstring server, user, password; };   // "127.0.0.1:1234"; empty: no VPN
void OwnProxySet(const OwnProxy& proxy);
std::wstring OwnProxyServer();
void* OwnHttpSession(const wchar_t* agent);          // HINTERNET, or null
// WinHttpSendRequest and WinHttpReceiveResponse, with the password for the VPN's proxy.
bool OwnHttpSend(void* request, const wchar_t* headers = nullptr, const std::string& body = std::string());
void SystemProxyChanged(LPARAM pick);                // WM_APP_PROXY on the UI thread
