#include "updater.hpp"
#include <switch.h>
#include "ytm/config.hpp"
#include "ytm/http.hpp"
#include "json.hpp"
#include <zlib.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <sys/stat.h>
#include <vector>

using json = nlohmann::json;

namespace updater {
namespace {

std::string g_nro = "sdmc:/switch/nxmusic/nxmusic.nro";

uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

void mkdirs(const std::string &path) {
    // path is "sdmc:/a/b/file": create sdmc:/a and sdmc:/a/b
    for (size_t p = path.find('/', 6); p != std::string::npos; p = path.find('/', p + 1))
        mkdir(path.substr(0, p).c_str(), 0777);
}

bool writeFileAtomic(const std::string &path, const uint8_t *data, size_t n, bool keepTmp = false) {
    mkdirs(path);
    std::string tmp = keepTmp ? path : path + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = n == 0 || fwrite(data, 1, n, f) == n;
    fclose(f);
    if (!ok) { remove(tmp.c_str()); return false; }
    if (keepTmp) return true;
    remove(path.c_str());
    return rename(tmp.c_str(), path.c_str()) == 0;
}

bool inflateRaw(const uint8_t *src, size_t srcLen, std::vector<uint8_t> &out, size_t outLen) {
    out.resize(outLen);
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
    zs.next_in = (Bytef *)src;
    zs.avail_in = (uInt)srcLen;
    zs.next_out = out.data();
    zs.avail_out = (uInt)outLen;
    int rc = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    return rc == Z_STREAM_END && zs.total_out == outLen;
}

} // namespace

void setNroPath(const char *argv0) {
    if (argv0 && !strncmp(argv0, "sdmc:/", 6) && strstr(argv0, ".nro")) g_nro = argv0;
}

int compareVersions(const std::string &a, const std::string &b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        long x = 0, y = 0;
        while (i < a.size() && isdigit((unsigned char)a[i])) x = x * 10 + (a[i++] - '0');
        while (j < b.size() && isdigit((unsigned char)b[j])) y = y * 10 + (b[j++] - '0');
        if (x != y) return x < y ? -1 : 1;
        while (i < a.size() && !isdigit((unsigned char)a[i])) i++;
        while (j < b.size() && !isdigit((unsigned char)b[j])) j++;
    }
    return 0;
}

Release checkLatest(const std::string &repoIn, const std::string &current, bool nightly) {
    Release r;
    std::string repo = repoIn;
    size_t gh = repo.find("github.com/");
    if (gh != std::string::npos) repo = repo.substr(gh + 11);
    while (!repo.empty() && (repo.back() == '/' || repo.back() == ' ')) repo.pop_back();
    if (repo.size() > 4 && repo.substr(repo.size() - 4) == ".git") repo.resize(repo.size() - 4);
    if (repo.find('/') == std::string::npos) { r.error = "set the update source as owner/repo"; return r; }

    ytm::http::Request rq;
    rq.url = "https://api.github.com/repos/" + repo + (nightly ? "/releases?per_page=15" : "/releases/latest");
    rq.headers = {"Accept: application/vnd.github+json"};
    rq.userAgent = "NXMusic-updater";
    rq.timeoutSec = 15;
    auto rs = ytm::http::perform(rq);
    if (rs.status == 404) { r.error = "no release found"; return r; }
    if (!rs.ok()) { r.error = rs.error.empty() ? "HTTP " + std::to_string(rs.status) : rs.error; return r; }
    json j = json::parse(rs.body, nullptr, false);
    if (nightly && j.is_array()) {   // pick the highest version among releases and pre-releases
        json best;
        std::string bestV;
        for (auto &x : j) {
            if (!x.is_object() || x.value("draft", false)) continue;
            std::string v = x.value("tag_name", "");
            while (!v.empty() && !isdigit((unsigned char)v[0])) v.erase(0, 1);
            if (best.is_null() || compareVersions(v, bestV) > 0) { best = x; bestV = v; }
        }
        if (best.is_null()) { r.error = "no release found"; return r; }
        j = best;
    }
    if (!j.is_object()) { r.error = "bad reply from GitHub"; return r; }
    r.prerelease = j.value("prerelease", false);
    r.tag = j.value("tag_name", "");
    if (j.contains("body") && j["body"].is_string()) r.notes = j["body"].get<std::string>();
    r.version = r.tag;
    while (!r.version.empty() && !isdigit((unsigned char)r.version[0])) r.version.erase(0, 1);
    if (j.contains("assets") && j["assets"].is_array()) {
        for (auto &a : j["assets"]) {
            std::string n = a.value("name", ""), u = a.value("browser_download_url", "");
            if (n.size() < 4 || n.substr(n.size() - 4) != ".zip") continue;
            if (r.zipUrl.empty() || n == "nxmusic.zip") r.zipUrl = u;
        }
    }
    if (r.zipUrl.empty()) { r.error = "release " + r.tag + " has no .zip"; return r; }
    r.newer = compareVersions(r.version, current) > 0;
    return r;
}

bool install(const Release &r, std::string &err, int *filesWritten) {
    ytm::http::Request rq;
    rq.url = r.zipUrl;
    rq.userAgent = "NXMusic-updater";
    rq.timeoutSec = 120;
    std::string zip;
    auto rs = ytm::http::stream(rq, [&](const char *d, size_t n) {
        zip.append(d, n);
        return zip.size() < 200u * 1024 * 1024;
    });
    if (!rs.ok()) { err = rs.error.empty() ? "download failed (HTTP " + std::to_string(rs.status) + ")" : rs.error; return false; }
    const uint8_t *z = (const uint8_t *)zip.data();
    size_t n = zip.size();

    // End of central directory.
    size_t eocd = std::string::npos;
    for (size_t i = n >= 22 ? n - 22 : 0; i + 22 <= n && i + 65557 >= n; i--) {
        if (rd32(z + i) == 0x06054b50) { eocd = i; break; }
        if (i == 0) break;
    }
    if (eocd == std::string::npos) { err = "not a zip file"; return false; }
    uint16_t count = rd16(z + eocd + 10);
    size_t cd = rd32(z + eocd + 16);

    int written = 0;
    bool sawNro = false;
    for (uint16_t e = 0; e < count; e++) {
        if (cd + 46 > n || rd32(z + cd) != 0x02014b50) { err = "broken zip"; return false; }
        uint16_t method = rd16(z + cd + 10);
        uint32_t csize = rd32(z + cd + 20), usize = rd32(z + cd + 24);
        uint16_t nlen = rd16(z + cd + 28), xlen = rd16(z + cd + 30), clen = rd16(z + cd + 32);
        uint32_t lho = rd32(z + cd + 42);
        std::string name((const char *)z + cd + 46, nlen);
        cd += 46 + nlen + xlen + clen;

        if (name.empty() || name.back() == '/') continue;                 // directory
        if (name.find("..") != std::string::npos || name[0] == '/') continue;
        if (name.rfind("config/", 0) == 0 || name.rfind("music/", 0) == 0) continue;   // never touch user data
        if (lho + 30 > n || rd32(z + lho) != 0x04034b50) { err = "broken zip"; return false; }
        size_t data = lho + 30 + rd16(z + lho + 26) + rd16(z + lho + 28);
        if (data + csize > n) { err = "broken zip"; return false; }

        std::vector<uint8_t> buf;
        const uint8_t *bytes;
        if (method == 0) bytes = z + data;
        else if (method == 8) {
            if (!inflateRaw(z + data, csize, buf, usize)) { err = "cannot unpack " + name; return false; }
            bytes = buf.data();
        } else { err = "unsupported zip compression"; return false; }

        bool isNro = name == "switch/nxmusic/nxmusic.nro";
        bool ok = isNro ? writeFileAtomic(g_nro + ".new", bytes, usize, true)
                        : writeFileAtomic("sdmc:/" + name, bytes, usize);
        if (!ok) { err = "cannot write " + name; return false; }
        sawNro |= isNro;
        written++;
        ytm::logf("update: wrote %s (%u bytes)", name.c_str(), usize);
    }
    if (!written) { err = "the zip has no NXMusic files"; return false; }
    if (filesWritten) *filesWritten = written;
    (void)sawNro;
    return true;
}

bool applyPendingAndRelaunch() {
    std::string next = g_nro + ".new";
    struct stat st;
    if (stat(next.c_str(), &st) != 0 || st.st_size < 1024) return false;
    applyPending();
    if (stat(next.c_str(), &st) == 0) return false;          // swap failed: keep running this one
    ytm::logf("update: new app installed, relaunching %s", g_nro.c_str());
    // hbloader starts this path once we exit (same form hbmenu uses).
    if (!envHasNextLoad()) return false;
    std::string arg = "\"" + g_nro + "\"";
    return R_SUCCEEDED(envSetNextLoad(g_nro.c_str(), arg.c_str()));
}

void applyPending() {
    std::string next = g_nro + ".new";
    struct stat st;
    if (stat(next.c_str(), &st) != 0 || st.st_size < 1024) return;
    std::string old = g_nro + ".old";
    remove(old.c_str());
    if (rename(g_nro.c_str(), old.c_str()) != 0) remove(g_nro.c_str());
    if (rename(next.c_str(), g_nro.c_str()) == 0) remove(old.c_str());
    else rename(old.c_str(), g_nro.c_str());   // put the old one back
}

} // namespace updater
