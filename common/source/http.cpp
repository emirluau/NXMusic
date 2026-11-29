#include "ytm/http.hpp"
#include "ytm/config.hpp"
#include <curl/curl.h>
#include <thread>
#include <chrono>
#include <sys/stat.h>
#include <cstring>
#include <cstdlib>
#include <cctype>

namespace ytm::http {

static bool g_haveCa = false;

void globalInit() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    struct stat st;
    g_haveCa = stat(kCaBundle, &st) == 0;
}

void globalExit() { curl_global_cleanup(); }

std::string urlEncode(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

namespace {

struct Ctx {
    Response *resp;
    const std::function<bool(const char *, size_t)> *sink;
};

size_t writeCb(char *ptr, size_t size, size_t nmemb, void *ud) {
    Ctx *c = (Ctx *)ud;
    size_t n = size * nmemb;
    if (c->sink) return (*c->sink)(ptr, n) ? n : 0;
    c->resp->body.append(ptr, n);
    return n;
}

size_t headerCb(char *buf, size_t size, size_t nitems, void *ud) {
    Ctx *c = (Ctx *)ud;
    size_t n = size * nitems;
    std::string line(buf, n);
    std::string lower = line;
    for (auto &ch : lower) ch = (char)tolower((unsigned char)ch);
    if (lower.rfind("content-range:", 0) == 0) {
        auto slash = line.rfind('/');
        if (slash != std::string::npos) {
            long long total = atoll(line.c_str() + slash + 1);
            if (total > 0) c->resp->totalLength = total;
        }
    } else if (lower.rfind("content-length:", 0) == 0 && c->resp->totalLength < 0) {
        long long len = atoll(line.c_str() + 15);
        if (len > 0) c->resp->totalLength = len;
    } else if (lower.rfind("content-type:", 0) == 0) {
        std::string v = line.substr(13);
        while (!v.empty() && (v.front() == ' ')) v.erase(v.begin());
        while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
        c->resp->contentType = v;
    }
    return n;
}

Response run(const Request &req, const std::function<bool(const char *, size_t)> *sink) {
    Response resp;
    CURL *curl = curl_easy_init();
    if (!curl) { resp.error = "curl_easy_init failed"; return resp; }

    Ctx ctx{&resp, sink};
    struct curl_slist *hdrs = nullptr;
    for (auto &h : req.headers) hdrs = curl_slist_append(hdrs, h.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    // The Switch network stack has no usable IPv6; asking for AAAA records
    // only slows resolution down or makes it fail.
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
    if (!sink) curl_easy_setopt(curl, CURLOPT_TIMEOUT, req.timeoutSec);
    // Abort streams that stall for 20s.
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 64L * 1024L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, req.userAgent.empty() ? kDesktopUA : req.userAgent.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
    if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    if (g_haveCa) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, kCaBundle);
    } else {
        // No CA bundle on the SD card: the Switch has no system trust store
        // usable by mbedTLS, so peer verification has to be disabled.
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    if (req.method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req.body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)req.body.size());
    } else if (req.method == "HEAD") {
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    }

    char range[64];
    if (req.rangeStart >= 0) {
        if (req.rangeEnd >= 0) snprintf(range, sizeof(range), "%lld-%lld", (long long)req.rangeStart, (long long)req.rangeEnd);
        else snprintf(range, sizeof(range), "%lld-", (long long)req.rangeStart);
        curl_easy_setopt(curl, CURLOPT_RANGE, range);
    }

    CURLcode rc = curl_easy_perform(curl);
    // DNS can fail right after the console (re)connects to Wi-Fi: retry once.
    if (rc == CURLE_COULDNT_RESOLVE_HOST && resp.body.empty()) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        rc = curl_easy_perform(curl);
        if (rc == CURLE_COULDNT_RESOLVE_HOST) logf("http: couldn't resolve %s", req.url.substr(0, 60).c_str());
    }
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status);
    if (rc != CURLE_OK && !(sink && rc == CURLE_WRITE_ERROR)) resp.error = curl_easy_strerror(rc);
    if (rc == CURLE_WRITE_ERROR && sink) resp.error = "aborted";

    if (hdrs) curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    return resp;
}

} // namespace

Response perform(const Request &req) { return run(req, nullptr); }

Response stream(const Request &req, const std::function<bool(const char *, size_t)> &sink) {
    return run(req, &sink);
}

} // namespace ytm::http
