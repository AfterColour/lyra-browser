// Lyra - synchronization: one HTTP request at a time, for the drives (GoogleDrive, WebDav).
#pragma once

#include <string>

// The status of the answer, 0 without one. No redirect is followed: what signs Lyra in goes to `url` only.
// `untrusted`: there was no answer because the certificate of the server is not to be trusted.
int SyncHttp(const char* method, const std::string& url, const std::string& headers, const std::string& body, std::string& answer, bool* untrusted = nullptr);

std::string SyncUrlEncode(const std::string& s);
std::string SyncUrlDecode(const std::string& s, bool plusIsSpace);
long long SyncNowMs();                          // Unix ms

// Tests: LYRA_SYNC_SERVER=http://127.0.0.1:<port> (tests/sync/drive.py); empty otherwise.
const std::string& SyncTestServer();
