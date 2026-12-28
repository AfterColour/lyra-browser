// Lyra: a VPN for the browser only, over WireGuard. The connection itself is made by wireproxy.exe
// beside Lyra.exe: it speaks WireGuard and offers a proxy on 127.0.0.1, so neither a driver nor
// administrator rights are needed. The servers come from the .conf files VPN services give out.
#pragma once

#include "common/Platform.h"

struct Place;
struct Tab;

struct VpnServer {
    std::string id;
    std::wstring name;                   // the file's, or the service's own
    std::string zone;                    // its place: a zone of resources\places.json; empty: unknown
    std::string conf;                    // the settings of the tunnel, with the private key
};

enum class VpnState { Off, Connecting, On, Lost };

void VpnInit();                          // before anything of Lyra's reaches the network
void VpnShutdown();
void VpnEvent(WPARAM run, LPARAM event); // WM_APP_VPN

VpnState VpnNow();
bool VpnSlow();                          // still connecting after a few seconds
bool VpnBroken();                        // wireproxy.exe does not start with this server's file
const std::vector<VpnServer>& VpnServers();
const VpnServer* VpnChosen();            // null: there are none
std::wstring VpnTitle(const VpnServer& server);   // the city, or the name
const Place* VpnPlace();                 // what sites are told while it is on, or null

void VpnTurn(bool on);
void VpnChoose(const std::string& id);
void VpnReconnect();
void VpnFollowSet(bool on);              // sites are told the place of the server
void VpnRemove(const std::string& id);
void VpnSetZone(const std::string& id, const std::string& zone);
bool VpnAddFile(const std::wstring& path, std::wstring* error);
void VpnPickFile(HWND owner);            // the Open dialog

// Pages wait while there is no connection, instead of going around it (browser/SiteWarnings).
bool VpnHolds(const std::wstring& url);

// A downloaded server file: the panel offers to add it.
void VpnDownloaded(const std::wstring& path);
const std::wstring& VpnFound();
void VpnAddFound();
void VpnForgetFound();

// Where a file can be had: the page of the account, and what to press there.
struct VpnService { const wchar_t* name; std::wstring note; const wchar_t* url; std::vector<std::wstring> steps; };
std::vector<VpnService> VpnServices();
