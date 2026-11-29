#include "ytm/resolver.hpp"
#include "ytm/http.hpp"
#include "json.hpp"
#include <set>
#include <mutex>

using nlohmann::json;
using namespace nlohmann::literals;

namespace ytm {

namespace {

// Clients known to return direct (non-ciphered) URLs. Tried in order.
struct NativeClient {
    const char *name;
    const char *version;
    int         id;
    const char *ua;
    const char *extraClient;  // extra JSON fields merged into context.client
};

// VISIONOS is the client yt-dlp itself uses when no JavaScript runtime is
// available (its _DEFAULT_JSLESS_CLIENTS). It returns plain URLs that stay
// fully range-readable, but most videos need a visitorData id or the server
// answers "Sign in to confirm you're not a bot".
const char *kVisionUA =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15";

const NativeClient kClients[] = {
    { "VISIONOS", "1.02", 101, kVisionUA,
      R"({"deviceMake":"Apple","deviceModel":"RealityDevice17,1","osName":"visionOS","osVersion":"26.5.23O471"})" },
    { "ANDROID_VR", "1.65.10", 28,
      "com.google.android.apps.youtube.vr.oculus/1.65.10 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip",
      R"({"deviceMake":"Oculus","deviceModel":"Quest 3","androidSdkVersion":32,"osName":"Android","osVersion":"12L"})" },
    { "IOS", "20.10.4", 5,
      "com.google.ios.youtube/20.10.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)",
      R"({"deviceMake":"Apple","deviceModel":"iPhone16,2","osName":"iPhone","osVersion":"18.3.2.22D82"})" },
};

// Anonymous visitor id, the same one yt-dlp scrapes from sw.js_data.
// Fetched once and reused; refreshed if a request still gets bot-checked.
std::string g_visitorData;
std::mutex  g_visitorMutex;

std::string visitorData(bool refresh) {
    std::lock_guard<std::mutex> lk(g_visitorMutex);
    if (!g_visitorData.empty() && !refresh) return g_visitorData;
    http::Request req;
    req.url = "https://www.youtube.com/sw.js_data";
    req.userAgent = kVisionUA;
    req.timeoutSec = 15;
    http::Response r = http::perform(req);
    if (!r.ok()) { logf("visitorData: HTTP %ld %s", r.status, r.error.c_str()); return g_visitorData; }
    size_t start = r.body.find('[');
    if (start == std::string::npos) return g_visitorData;
    json j = json::parse(r.body.begin() + start, r.body.end(), nullptr, false);
    try {
        std::string vd = j.at(0).at(2).at(0).at(0).at(13).get<std::string>();
        if (!vd.empty()) g_visitorData = vd;
    } catch (...) {
        logf("visitorData: unexpected sw.js_data layout");
    }
    return g_visitorData;
}

bool tryNative(const NativeClient &c, const std::string &videoId, const Config &cfg, StreamInfo &out,
               bool refreshVisitor = false, int videoMaxH = 0) {
    json client = json::parse(c.extraClient);
    const std::string vd = visitorData(refreshVisitor);
    if (!vd.empty()) client["visitorData"] = vd;
    client["clientName"] = c.name;
    client["clientVersion"] = c.version;
    client["hl"] = cfg.hl;
    client["gl"] = cfg.gl;

    json body = {
        {"context", {{"client", client}}},
        {"videoId", videoId},
        {"contentCheckOk", true},
        {"racyCheckOk", true},
    };

    http::Request req;
    req.method = "POST";
    req.url = "https://www.youtube.com/youtubei/v1/player?prettyPrint=false";
    req.userAgent = c.ua;
    req.body = body.dump();
    req.headers = {
        "Content-Type: application/json",
        std::string("X-YouTube-Client-Name: ") + std::to_string(c.id),
        std::string("X-YouTube-Client-Version: ") + c.version,
        "Origin: https://www.youtube.com",
    };
    if (!vd.empty()) req.headers.push_back("X-Goog-Visitor-Id: " + vd);
    http::Response r = http::perform(req);
    if (!r.ok()) {
        out.error = std::string(c.name) + ": HTTP " + std::to_string(r.status) + " " + r.error;
        return false;
    }

    // Only keep the parts we need: keeps memory low inside the sysmodule.
    static const std::set<std::string> keep = {"playabilityStatus", "streamingData", "videoDetails", "playerConfig"};
    json j = json::parse(r.body,
        [](int depth, json::parse_event_t ev, json &parsed) {
            if (depth == 1 && ev == json::parse_event_t::key)
                return keep.count(parsed.get<std::string>()) > 0;
            return true;
        }, false);
    r.body.clear();
    r.body.shrink_to_fit();
    if (j.is_discarded()) { out.error = "invalid player JSON"; return false; }

    std::string status = j.value("/playabilityStatus/status"_json_pointer, std::string());
    if (status != "OK") {
        std::string reason = j.value("/playabilityStatus/reason"_json_pointer, status);
        out.error = std::string(c.name) + ": " + reason;
        return false;
    }

    {
        auto ld = j.find("playerConfig");
        if (ld != j.end() && ld->is_object()) {
            auto ac = ld->find("audioConfig");
            if (ac != ld->end() && ac->is_object() && ac->contains("loudnessDb") && (*ac)["loudnessDb"].is_number()) {
                out.loudnessDb = (*ac)["loudnessDb"].get<float>();
                out.hasLoudness = true;
            }
        }
    }
    const json *best = nullptr;
    long bestRate = 0;
    const json &fmts = j["streamingData"]["adaptiveFormats"];
    if (!fmts.is_array()) { out.error = "no adaptiveFormats"; return false; }
    // "ATV" = audio track with a still image; OMV/UGC = a real music video.
    std::string mvType = j.value("/videoDetails/musicVideoType"_json_pointer, std::string());
    out.isMusicVideo = mvType.empty() || mvType.find("ATV") == std::string::npos;
    if (videoMaxH > 0) {
        // Video only (H.264 mp4): largest height up to videoMaxH.
        int bestH = 0;
        for (const json &f : fmts) {
            std::string mime = f.value("mimeType", "");
            if (mime.find("video/mp4") != 0 || mime.find("avc1") == std::string::npos || !f.contains("url")) continue;
            int h = f.value("height", 0);
            if (h > videoMaxH || h <= bestH) continue;
            best = &f;
            bestH = h;
        }
        if (!best) { out.error = std::string(c.name) + ": no h264 video stream"; return false; }
        out.url = (*best)["url"].get<std::string>();
        out.mime = best->value("mimeType", "");
        out.contentLength = std::stoll(best->value("contentLength", std::string("-1")));
        out.userAgent = c.ua;
        out.via = "native";
        out.error.clear();
        return true;
    }
    for (const json &f : fmts) {
        std::string mime = f.value("mimeType", "");
        if (mime.find("audio/webm") != 0 || mime.find("opus") == std::string::npos) continue;
        if (!f.contains("url")) continue;     // ciphered -> unusable here
        long rate = f.value("bitrate", 0L);
        bool better = cfg.highQuality ? rate > bestRate : (best == nullptr || rate < bestRate);
        if (better) { best = &f; bestRate = rate; }
    }
    if (!best) { out.error = std::string(c.name) + ": no direct opus stream"; return false; }

    out.url = (*best)["url"].get<std::string>();
    out.mime = best->value("mimeType", "");
    out.contentLength = std::stoll(best->value("contentLength", std::string("-1")));
    out.durationMs = (uint32_t)std::stoul(best->value("approxDurationMs", std::string("0")));
    out.userAgent = c.ua;
    out.via = "native";

    // Without a PO token YouTube serves only the first ~1 MB of these URLs and
    // answers 403 afterwards. Probe the middle of the file before trusting it.
    if (out.contentLength > 2 * 1024 * 1024) {
        http::Request probe;
        probe.url = out.url;
        probe.userAgent = out.userAgent;
        probe.rangeStart = out.contentLength / 2;
        probe.rangeEnd = probe.rangeStart + 1023;
        probe.timeoutSec = 15;
        http::Response pr = http::perform(probe);
        if (pr.status != 206 && pr.status != 200) {
            out.error = std::string(c.name) + ": stream blocked (HTTP " + std::to_string(pr.status) + ", PO token required)";
            out.url.clear();
            return false;
        }
    }
    out.error.clear();
    return true;
}

} // namespace

bool resolveVideo(const std::string &videoId, const Config &cfg, int maxHeight, StreamInfo &out) {
    std::string errors;
    for (const auto &c : kClients) {
        if (tryNative(c, videoId, cfg, out, false, maxHeight)) return true;
        errors += out.error + "; ";
    }
    out.error = errors;
    return false;
}

bool resolveStream(const std::string &videoId, const Config &cfg, StreamInfo &out) {
    std::string errors;
    for (const auto &c : kClients) {
        if (tryNative(c, videoId, cfg, out)) return true;
        // A stale visitor id also triggers the bot check: retry once fresh.
        if (out.error.find("not a bot") != std::string::npos &&
            tryNative(c, videoId, cfg, out, true)) return true;
        errors += out.error + "; ";
    }
    out.error = errors;
    logf("resolve %s failed: %s", videoId.c_str(), errors.c_str());
    return false;
}

} // namespace ytm
