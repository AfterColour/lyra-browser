// Lyra: the way of the Edge engine's tabs through the VPN. That engine takes no SOCKS proxy with a
// password, so it gets an HTTP proxy on 127.0.0.1, which passes everything on to the pages' own one
// (browser/VpnDoor). Its port and password stay while Lyra runs; without a connection it refuses.
#pragma once
#include <string>

void EdgeProxySet(int socksPort, const std::string& password);   // the VPN's proxy now; 0: none
int EdgeProxyPort();                                             // opens it; 0: no port to be had
const std::string& EdgeProxyPassword();                          // of the user "lyra"
