// Minimal libcurl wrapper shared by the app and the sysmodule.
#pragma once
#include <string>
#include <vector>
#include <functional>
#include <cstdint>

namespace ytm::http {

struct Request {
    std::string url;
    std::string method = "GET";        // GET, POST, HEAD
    std::string body;
    std::vector<std::string> headers;  // "Name: value"
    std::string userAgent;
    long timeoutSec = 20;
    // Optional byte range (inclusive end). end < 0 => open ended.
    int64_t rangeStart = -1;
    int64_t rangeEnd   = -1;
};

struct Response {
    long status = 0;
    std::string body;
    std::string error;
    std::string contentType;
    int64_t totalLength = -1;          // from Content-Range or Content-Length
    bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

void globalInit();
void globalExit();

// Buffered request.
Response perform(const Request &req);

// Streaming request: `sink` receives body chunks and may return false to abort.
Response stream(const Request &req, const std::function<bool(const char *, size_t)> &sink);

std::string urlEncode(const std::string &s);

constexpr const char *kDesktopUA =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

} // namespace ytm::http
