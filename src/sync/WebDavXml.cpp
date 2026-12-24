// Lyra - synchronization: what a WebDAV server says about the files of a folder (see WebDav.h).
#include "sync/WebDav.h"

#include <cstdlib>
#include <cstring>

static std::string Plain(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (end == std::string::npos || end - i > 8) { out += s[i]; continue; }
        const std::string e = s.substr(i + 1, end - i - 1);
        const int n = e.size() > 1 && e[0] == '#' ? (int)strtol(e.c_str() + (e[1] == 'x' ? 2 : 1), nullptr, e[1] == 'x' ? 16 : 10) : 0;
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else if (n > 0 && n < 128) out += (char)n;
        else { out += s[i]; continue; }
        i = end;
    }
    const size_t a = out.find_first_not_of(" \t\r\n"), b = out.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : out.substr(a, b - a + 1);
}

// "Thu, 24 Dec 2026 18:03:07 GMT"
static long long MsOfDate(const std::string& t) {
    int d, y, h, mi, s;
    char mon[4] = {};
    const size_t comma = t.find(',');
    if (comma == std::string::npos || sscanf_s(t.c_str() + comma + 1, "%d %3s %d %d:%d:%d", &d, mon, 4u, &y, &h, &mi, &s) != 6) return 0;
    const char* months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char* at = strstr(months, mon);
    if (!at || strlen(mon) != 3) return 0;
    const int m = (int)(at - months) / 3 + 1, yy = y - (m <= 2);
    // The days since 1970-01-01, with years that begin in March.
    const long long days = 365LL * yy + yy / 4 - yy / 100 + yy / 400 + (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1 - 719468;
    return (((days * 24 + h) * 60 + mi) * 60 + s) * 1000;
}

static std::string LastPart(const std::string& href) {
    const std::string path = href.substr(0, href.find_first_of("?#"));
    const std::string part = path.substr(path.rfind('/') + 1);
    std::string out;
    for (size_t i = 0; i < part.size(); ++i) {
        if (part[i] == '%' && i + 2 < part.size()) { out += (char)strtol(part.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else out += part[i];
    }
    return out;
}

// Each server has its own prefixes for the names of the tags, so only what is after the colon counts. What a
// server does not know about a file it lists again, empty: what is there already stays.
std::vector<SyncFile> WebDavFiles(const std::string& xml) {
    std::vector<SyncFile> files;
    std::string href, tag, date, size;
    bool folder = false;
    for (size_t p = xml.find('<'); p != std::string::npos; p = xml.find('<', p)) {
        if (xml.compare(p, 4, "<!--") == 0) { p = xml.find("-->", p); if (p == std::string::npos) break; continue; }
        const size_t end = xml.find('>', p);
        if (end == std::string::npos) break;
        const bool closes = xml[p + 1] == '/';
        const size_t from = p + (closes ? 2 : 1);
        std::string name = xml.substr(from, std::min(xml.find_first_of(" \t\r\n/>", from), end) - from);
        name.erase(0, name.find(':') + 1);
        p = end + 1;
        if (closes) {
            if (name != "response") continue;
            const std::string file = LastPart(href);
            if (!folder && !file.empty()) files.push_back({ file, file, tag + "/" + date + "/" + size, MsOfDate(date) });
            continue;
        }
        if (name == "response") { href.clear(); tag.clear(); date.clear(); size.clear(); folder = false; }
        else if (name == "collection") folder = true;
        else if (std::string* to = name == "href" ? &href : name == "getetag" ? &tag : name == "getlastmodified" ? &date : name == "getcontentlength" ? &size : nullptr)
            if (to->empty() && xml[end - 1] != '/') *to = Plain(xml.substr(p, xml.find('<', p) - p));
    }
    return files;
}
