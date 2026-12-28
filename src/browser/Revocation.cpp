// Lyra - revoked certificates (see Revocation.h).
#include "browser/Revocation.h"
#include "ui/Windows.h"
#include "app/Http.h"
#include "app/Log.h"
#include "browser/SiteWarnings.h"
#include "browser/SystemProxy.h"
#include "browser/Tab.h"
#include "core/Constants.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/MainWindow.h"

#include <wincrypt.h>
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <set>

namespace {

using Der = std::vector<BYTE>;
enum class Verdict { Unknown, Good, Revoked };

constexpr DWORD kFetchTimeoutMs = 15000;
constexpr DWORD kMaxListBytes = 10 * 1024 * 1024;
constexpr ULONGLONG kGoodMs = 4ULL * 3600 * 1000;        // an open Lyra looks again after this
constexpr ULONGLONG kUnknownMs = 10ULL * 60 * 1000;
constexpr ULONGLONG kListFreshDays = 3;                  // a kept list issued earlier is fetched again

struct Known { Verdict verdict; ULONGLONG until; };
std::map<std::string, Known> s_known;                    // by the SHA-256 of the site's certificate
std::map<std::string, std::set<std::wstring>> s_pending; // being looked up: the hosts that use it

struct Job { std::string id; std::vector<Der> chain; Verdict verdict = Verdict::Unknown; std::wstring source; };

struct CertFree { void operator()(const CERT_CONTEXT* c) const { CertFreeCertificateContext(c); } };
struct CrlFree { void operator()(const CRL_CONTEXT* c) const { CertFreeCRLContext(c); } };
using Cert = std::unique_ptr<const CERT_CONTEXT, CertFree>;
using Crl = std::unique_ptr<const CRL_CONTEXT, CrlFree>;

ULONGLONG Ticks(const FILETIME& t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }

std::string Fingerprint(const Der& der) {
    BYTE hash[32]; DWORD n = sizeof(hash);
    if (!CryptHashCertificate2(L"SHA256", 0, nullptr, der.data(), (DWORD)der.size(), hash, &n)) return {};
    return std::string((const char*)hash, n);
}

Crl Retrieve(const std::wstring& url, DWORD flags) {
    CRYPT_RETRIEVE_AUX_INFO aux = { sizeof(aux) };
    aux.dwMaxUrlRetrievalByteCount = kMaxListBytes;
    void* p = nullptr;
    if (!CryptRetrieveObjectByUrlW(url.c_str(), CONTEXT_OID_CRL, flags, kFetchTimeoutMs, &p, nullptr, nullptr, nullptr, &aux)) return nullptr;
    return Crl((PCCRL_CONTEXT)p);
}

// While the VPN is on: Windows would fetch the list past it. Kept until Lyra ends.
Crl RetrieveThroughVpn(const std::wstring& url) {
    static std::mutex lock;
    static std::map<std::wstring, std::string> kept;
    std::string der;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (auto it = kept.find(url); it != kept.end()) der = it->second;
    }
    std::wstring error;
    if (der.empty() && !HttpFetch(url, &der, L"", 0, nullptr, error, kMaxListBytes)) return nullptr;
    Crl crl(CertCreateCRLContext(X509_ASN_ENCODING, (const BYTE*)der.data(), (DWORD)der.size()));
    std::lock_guard<std::mutex> hold(lock);
    if (crl) kept[url] = std::move(der);
    return crl;
}

// The list at `url`: the copy Windows keeps while it is recent, else a new one.
Crl List(const std::wstring& url) {
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    const ULONGLONG now = Ticks(ft);
    Crl kept = Retrieve(url, CRYPT_CACHE_ONLY_RETRIEVAL);
    if (kept && Ticks(kept->pCrlInfo->NextUpdate) > now &&
        Ticks(kept->pCrlInfo->ThisUpdate) + kListFreshDays * 24 * 3600 * 10000000ULL > now) return kept;
    Crl fresh = OwnProxyServer().empty() ? Retrieve(url, CRYPT_WIRE_ONLY_RETRIEVAL) : RetrieveThroughVpn(url);
    return fresh ? std::move(fresh) : std::move(kept);
}

std::vector<std::wstring> ListUrls(PCCERT_CONTEXT cert) {
    std::vector<std::wstring> urls;
    DWORD size = 0;
    if (!CryptGetObjectUrl(URL_OID_CERTIFICATE_CRL_DIST_POINT, (void*)cert, CRYPT_GET_URL_FROM_EXTENSION, nullptr, &size, nullptr, nullptr, nullptr) || !size)
        return urls;
    std::vector<BYTE> buf(size);
    auto* a = (CRYPT_URL_ARRAY*)buf.data();
    if (!CryptGetObjectUrl(URL_OID_CERTIFICATE_CRL_DIST_POINT, (void*)cert, CRYPT_GET_URL_FROM_EXTENSION, a, &size, nullptr, nullptr, nullptr))
        return urls;
    for (DWORD i = 0; i < a->cUrl && urls.size() < 3; ++i)      // (ldap:, file: and the like: never)
        if (a->rgwszUrl[i] && (!_wcsnicmp(a->rgwszUrl[i], L"http://", 7) || !_wcsnicmp(a->rgwszUrl[i], L"https://", 8)))
            urls.push_back(a->rgwszUrl[i]);
    return urls;
}

Verdict CheckOne(PCCERT_CONTEXT cert, PCCERT_CONTEXT issuer, std::wstring& source) {
    for (const std::wstring& url : ListUrls(cert)) {
        Crl crl = List(url);
        if (!crl) continue;
        // Lists come over plain http: only one the certificate's own issuer signed counts.
        if (!CertCompareCertificateName(X509_ASN_ENCODING, &crl->pCrlInfo->Issuer, &cert->pCertInfo->Issuer) ||
            !CryptVerifyCertificateSignatureEx(0, X509_ASN_ENCODING, CRYPT_VERIFY_CERT_SIGN_SUBJECT_CRL, (void*)crl.get(),
                                               CRYPT_VERIFY_CERT_SIGN_ISSUER_CERT, (void*)issuer, 0, nullptr) ||
            !CertIsValidCRLForCertificate(cert, crl.get(), 0, nullptr)) continue;
        source = url;
        PCRL_ENTRY entry = nullptr;
        if (CertFindCertificateInCRL(cert, crl.get(), 0, nullptr, &entry) && entry) return Verdict::Revoked;
        FILETIME now; GetSystemTimeAsFileTime(&now);
        if (Ticks(crl->pCrlInfo->NextUpdate) && Ticks(crl->pCrlInfo->NextUpdate) < Ticks(now)) continue;   // an old list clears nobody
        return Verdict::Good;
    }
    return Verdict::Unknown;
}

// The site's certificate and those between it and the root.
Verdict CheckChain(const std::vector<Der>& chain, std::wstring& source) {
    std::vector<Cert> certs;
    for (const Der& der : chain)
        if (Cert c{ CertCreateCertificateContext(X509_ASN_ENCODING, der.data(), (DWORD)der.size()) }) certs.push_back(std::move(c));
    Verdict site = Verdict::Unknown;
    for (size_t i = 0; i < certs.size(); ++i) {
        PCCERT_CONTEXT c = certs[i].get(), issuer = nullptr;
        if (CertCompareCertificateName(X509_ASN_ENCODING, &c->pCertInfo->Subject, &c->pCertInfo->Issuer)) continue;   // a root
        for (auto& o : certs)
            if (CertCompareCertificateName(X509_ASN_ENCODING, &o->pCertInfo->Subject, &c->pCertInfo->Issuer)) { issuer = o.get(); break; }
        if (!issuer) continue;
        std::wstring from;
        const Verdict v = CheckOne(c, issuer, from);
        if (v == Verdict::Revoked) { source = from; return v; }
        if (i == 0) { site = v; source = from; }
    }
    return site;
}

void CALLBACK Work(PTP_CALLBACK_INSTANCE instance, void* p) {
    CallbackMayRunLong(instance);
    auto* job = (Job*)p;
    job->verdict = CheckChain(job->chain, job->source);
    if (!g_appWnd || !PostMessageW(g_appWnd, WM_APP_REVOCATION, 0, (LPARAM)job)) delete job;   // (closing: dropped)
}

} // namespace

std::vector<Der> PageCertificates(WKPageRef page, int* error, std::wstring* description) {
    std::vector<Der> out;
    WKFrameRef frame = page ? WKPageGetMainFrame(page) : nullptr;
    if (!frame) return out;
    int code = 0;
    WKStringRef text = nullptr;
    if (WKArrayRef chain = WKFrameCopyCertificateChain(frame, &code, &text)) {
        for (size_t i = 0; i < WKArrayGetSize(chain); ++i) {
            WKTypeRef d = WKArrayGetItemAtIndex(chain, i);
            if (!d || WKGetTypeID(d) != WKDataGetTypeID()) continue;
            const BYTE* b = WKDataGetBytes((WKDataRef)d);
            const DWORD n = (DWORD)WKDataGetSize((WKDataRef)d);
            // The curl backend keeps PEM text; Windows wants DER.
            if (n > 10 && memcmp(b, "-----BEGIN", 10) == 0) {
                DWORD size = 0;
                if (!CryptStringToBinaryA((const char*)b, n, CRYPT_STRING_BASE64HEADER, nullptr, &size, nullptr, nullptr) || !size) continue;
                Der der(size);
                if (CryptStringToBinaryA((const char*)b, n, CRYPT_STRING_BASE64HEADER, der.data(), &size, nullptr, nullptr)) {
                    der.resize(size);
                    out.push_back(std::move(der));
                }
            } else out.emplace_back(b, b + n);
        }
        WKRelease(chain);
    }
    if (text) {
        if (description) *description = ToWide(WKStrUtf8(text));
        WKRelease(text);
    }
    if (error) *error = code;
    return out;
}

void RevocationPageCommitted(Tab& t) {
    if (!g_prefs.revokedCertificates || t.warnKind || _wcsnicmp(t.pageUrl.c_str(), L"https:", 6) != 0) return;
    const std::wstring host = UrlHost(t.pageUrl);
    std::vector<Der> chain = PageCertificates(t.page);
    if (host.empty() || chain.size() < 2) return;        // (one certificate: its own issuer, or the issuer is unknown)
    const std::string id = Fingerprint(chain[0]);
    if (id.empty()) return;
    auto known = s_known.find(id);
    if (known != s_known.end() && (known->second.verdict == Verdict::Revoked || known->second.until > GetTickCount64())) {
        if (known->second.verdict == Verdict::Revoked) SiteWarningsRevoked(host);
        return;
    }
    std::set<std::wstring>& hosts = s_pending[id];
    hosts.insert(host);
    if (hosts.size() > 1) return;
    auto* job = new Job{ id, std::move(chain) };
    if (!TrySubmitThreadpoolCallback(Work, job, nullptr)) { delete job; s_pending.erase(id); }
}

void RevocationResult(LPARAM lParam) {
    std::unique_ptr<Job> job((Job*)lParam);
    const bool good = job->verdict == Verdict::Good, revoked = job->verdict == Verdict::Revoked;
    s_known[job->id] = { job->verdict, GetTickCount64() + (good ? kGoodMs : kUnknownMs) };
    std::set<std::wstring> hosts = std::move(s_pending[job->id]);
    s_pending.erase(job->id);
    for (const std::wstring& host : hosts) {
        Log("revocation: %ls %s (%ls)", host.c_str(), revoked ? "REVOKED" : good ? "good" : "unknown",
            job->source.empty() ? L"no list" : job->source.c_str());
        if (revoked && g_prefs.revokedCertificates) SiteWarningsRevoked(host);
    }
}
