#include "downloads.hpp"
#include "ytm/resolver.hpp"
#include "ytm/http.hpp"
#include "json.hpp"
#include "local_tags.hpp"
#include "i18n.hpp"
#include <map>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>

using nlohmann::json;

namespace {
std::mutex g_cacheMtx;
std::set<std::string> g_downloaded;
bool g_scanned = false;

void rescanCache() {
    std::set<std::string> ids;
    if (DIR *d = opendir(ytm::kDownloadDir)) {
        while (struct dirent *e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 5 && n.compare(n.size() - 5, 5, ".webm") == 0) ids.insert(n.substr(0, n.size() - 5));
        }
        closedir(d);
    }
    std::lock_guard<std::mutex> lk(g_cacheMtx);
    g_downloaded.swap(ids);
    g_scanned = true;
}

std::string base(const std::string &id) { return std::string(ytm::kDownloadDir) + "/" + id; }

std::string lowerExt(const std::string &name) {
    auto d = name.rfind('.');
    if (d == std::string::npos) return "";
    std::string e = name.substr(d + 1);
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    return e;
}
}

void DownloadManager::start() {
    m_run = true;
    m_thread = std::thread([this] { loop(); });
}

void DownloadManager::stop() {
    m_run = false;
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void DownloadManager::setConfig(const ytm::Config &cfg) {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_cfg = cfg;
}

void DownloadManager::enqueue(const ytm::Item &item) {
    if (item.videoId.empty()) return;
    std::lock_guard<std::mutex> lk(m_mtx);
    for (auto &j : m_jobs) if (j.item.videoId == item.videoId && j.state < 2) return;
    DownloadJob job;
    job.item = item;
    m_jobs.push_back(job);
    m_cv.notify_all();
}

std::vector<DownloadJob> DownloadManager::jobs() {
    std::lock_guard<std::mutex> lk(m_mtx);
    return {m_jobs.begin(), m_jobs.end()};
}

bool DownloadManager::busy() {
    std::lock_guard<std::mutex> lk(m_mtx);
    for (auto &j : m_jobs) if (j.state < 2) return true;
    return false;
}

void DownloadManager::clearFinished() {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_jobs.erase(std::remove_if(m_jobs.begin(), m_jobs.end(), [](const DownloadJob &j) { return j.state >= 2; }), m_jobs.end());
}

void DownloadManager::loop() {
    while (m_run) {
        DownloadJob *job = nullptr;
        ytm::Config cfg;
        {
            std::unique_lock<std::mutex> lk(m_mtx);
            m_cv.wait(lk, [&] {
                if (!m_run) return true;
                for (auto &j : m_jobs) if (j.state == 0) return true;
                return false;
            });
            if (!m_run) return;
            for (auto &j : m_jobs) if (j.state == 0) { job = &j; break; }
            job->state = 1;
            cfg = m_cfg;
        }
        // deque never reallocates existing elements on push_back/erase at ends,
        // but clearFinished() only removes finished jobs, so `job` stays valid.
        DownloadJob work = *job;
        bool ok = runJob(work, cfg);
        std::lock_guard<std::mutex> lk(m_mtx);
        for (auto &j : m_jobs) {
            if (j.item.videoId == work.item.videoId && j.state == 1) {
                j.state = ok ? 2 : 3;
                j.error = work.error;
                j.progress = ok ? 1.0f : j.progress;
            }
        }
    }
}

// Cover URL at about `px` pixels: YouTube Music art (=wN-hN) or video thumbnails (i.ytimg.com).
static std::string sizedThumb(const std::string &url, int px) {
    auto p = url.rfind("=w");
    if (p != std::string::npos && url.find("googleusercontent") != std::string::npos)
        return url.substr(0, p) + "=w" + std::to_string(px) + "-h" + std::to_string(px) + "-l90-rj";
    auto vi = url.find("/vi/");
    if (vi != std::string::npos) {
        auto slash = url.find('/', vi + 4);
        const char *name = px <= 120 ? "default" : px <= 320 ? "mqdefault" : px <= 480 ? "hqdefault" : "sddefault";
        if (slash != std::string::npos) return url.substr(0, slash) + "/" + name + ".jpg";
    }
    return url;
}

bool DownloadManager::runJob(DownloadJob &job, const ytm::Config &cfg) {
    ytm::ensureDirs();
    const std::string &id = job.item.videoId;
    if (isDownloaded(id)) return true;

    ytm::StreamInfo info;
    ytm::Config dcfg = cfg;
    dcfg.highQuality = cfg.downloadHighQuality;
    if (!ytm::resolveStream(id, dcfg, info)) { job.error = info.error; return false; }

    std::string part = base(id) + ".part";
    FILE *f = fopen(part.c_str(), "wb");
    if (!f) { job.error = "cannot write to SD card"; return false; }

    // Ranged chunks: avoids throttling of long single requests.
    const int64_t chunk = 2 * 1024 * 1024;
    int64_t total = info.contentLength, got = 0;
    int retries = 0;
    while (m_run) {
        ytm::http::Request req;
        req.url = info.url;
        req.userAgent = info.userAgent;
        req.headers = info.headers;
        req.rangeStart = got;
        req.rangeEnd = got + chunk - 1;
        if (total > 0 && req.rangeEnd >= total) req.rangeEnd = total - 1;
        int64_t before = got;
        auto resp = ytm::http::stream(req, [&](const char *d, size_t n) {
            if (!m_run) return false;
            fwrite(d, 1, n, f);
            got += (int64_t)n;
            if (total > 0) {
                std::lock_guard<std::mutex> lk(m_mtx);
                for (auto &j : m_jobs) if (j.item.videoId == id && j.state == 1) j.progress = (float)got / (float)total;
            }
            return true;
        });
        if (total < 0 && resp.totalLength > 0 && resp.status == 206) total = resp.totalLength;
        if (resp.status == 200 && got > before && total < 0) break;          // full body in one go
        if (!resp.error.empty() || resp.status >= 400) {
            if (++retries > 3) { job.error = resp.error.empty() ? "HTTP " + std::to_string(resp.status) : resp.error; break; }
            fseek(f, (long)before, SEEK_SET);
            got = before;
            continue;
        }
        retries = 0;
        if (got == before) break;
        if (total > 0 && got >= total) break;
    }
    fclose(f);
    if (!m_run || !job.error.empty() || got == 0) { ::remove(part.c_str()); if (job.error.empty()) job.error = "cancelled"; return false; }
    std::string final = base(id) + ".webm";
    ::remove(final.c_str());
    rename(part.c_str(), final.c_str());
    { std::lock_guard<std::mutex> lk(g_cacheMtx); g_downloaded.insert(id); }

    // Metadata sidecar + cover art.
    json meta = {
        {"id", id}, {"title", job.item.title}, {"artist", job.item.artist.empty() ? job.item.subtitle : job.item.artist},
        {"album", job.item.album}, {"duration_ms", job.item.durationMs ? job.item.durationMs : info.durationMs},
    };
    if (info.hasLoudness) meta["loudness_db"] = info.loudnessDb;
    std::string thumbUrl = job.item.thumb;
    if (!thumbUrl.empty()) {
        ytm::http::Request req;
        req.url = sizedThumb(thumbUrl, cfg.downloadCoverSize);
        auto r = ytm::http::perform(req);
        if ((!r.ok() || r.body.empty()) && req.url != thumbUrl) { req.url = thumbUrl; r = ytm::http::perform(req); }   // size not available
        if (r.ok() && !r.body.empty()) {
            std::string jp = base(id) + ".jpg";
            if (FILE *tf = fopen(jp.c_str(), "wb")) { fwrite(r.body.data(), 1, r.body.size(), tf); fclose(tf); meta["thumb"] = jp; }
        }
    }
    std::string js = meta.dump(2);
    if (FILE *mf = fopen((base(id) + ".json").c_str(), "wb")) { fwrite(js.data(), 1, js.size(), mf); fclose(mf); }
    return true;
}

bool DownloadManager::isDownloaded(const std::string &id) {
    if (id.empty()) return false;
    if (!g_scanned) rescanCache();
    std::lock_guard<std::mutex> lk(g_cacheMtx);
    return g_downloaded.count(id) > 0;
}

std::string DownloadManager::audioPath(const std::string &id) { return base(id) + ".webm"; }

bool DownloadManager::remove(const std::string &id) {
    bool ok = ::remove(audioPath(id).c_str()) == 0;
    { std::lock_guard<std::mutex> lk(g_cacheMtx); g_downloaded.erase(id); }
    ::remove((base(id) + ".json").c_str());
    ::remove((base(id) + ".jpg").c_str());
    return ok;
}

std::vector<ytm::Item> DownloadManager::list() {
    rescanCache();
    std::vector<ytm::Item> out;
    DIR *d = opendir(ytm::kDownloadDir);
    if (!d) return out;
    while (struct dirent *e = readdir(d)) {
        std::string name = e->d_name;
        if (lowerExt(name) != "webm") continue;
        std::string id = name.substr(0, name.size() - 5);
        ytm::Item it;
        it.type = ytm::ItemType::Song;
        it.videoId = id;
        it.localPath = audioPath(id);
        it.title = id;
        if (FILE *f = fopen((base(id) + ".json").c_str(), "rb")) {
            std::string data; char buf[2048]; size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
            fclose(f);
            json j = json::parse(data, nullptr, false);
            if (j.is_object()) {
                it.title = j.value("title", id);
                it.artist = j.value("artist", "");
                it.album = j.value("album", "");
                it.thumb = j.value("thumb", "");
                it.durationMs = j.value("duration_ms", 0u);
            }
        }
        it.subtitle = it.artist + (it.album.empty() ? "" : " \xE2\x80\xA2 " + it.album);
        out.push_back(it);
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const ytm::Item &a, const ytm::Item &b) { return a.title < b.title; });
    return out;
}

namespace {
std::mutex g_musicScanMtx;
std::vector<ytm::Item> g_musicScan;
bool g_musicScanned = false;
}

std::vector<ytm::Item> DownloadManager::scanMusicFolder(bool cached) {
    {
        std::lock_guard<std::mutex> lk(g_musicScanMtx);
        if (cached && g_musicScanned) return g_musicScan;
    }
    std::vector<ytm::Item> out;
    std::function<void(const std::string &, int)> scan = [&](const std::string &dir, int depth) {
        if (depth > 5 || out.size() > 3000) return;
        DIR *d = opendir(dir.c_str());
        if (!d) return;
        std::vector<std::string> subdirs;
        while (struct dirent *e = readdir(d)) {
            std::string name = e->d_name;
            if (name == "." || name == "..") continue;
            std::string path = dir + "/" + name;
            if (e->d_type == DT_DIR) { subdirs.push_back(path); continue; }
            std::string ext = lowerExt(name);
            if (ext != "mp3" && ext != "flac" && ext != "wav" && ext != "ogg" && ext != "opus" && ext != "webm" && ext != "weba") continue;
            ytm::Item it;
            it.type = ytm::ItemType::Song;
            it.localPath = path;
            std::string folder = dir.substr(dir.rfind('/') + 1);
            LocalTags tags;
            readLocalTags(path, tags);
            it.title = tags.title.empty() ? name.substr(0, name.rfind('.')) : tags.title;
            it.artist = tags.artist;
            it.album = tags.album.empty() ? folder : tags.album;
            it.params = dir;   // folder, for browsing by folder
            it.subtitle = (tags.artist.empty() ? folder : tags.artist) + " \xE2\x80\xA2 " + (tags.album.empty() ? ext : tags.album);
            // Cover art: folder.jpg / cover.jpg next to the file.
            for (const char *c : {"/cover.jpg", "/folder.jpg", "/Cover.jpg", "/Folder.jpg"}) {
                struct stat st;
                if (stat((dir + c).c_str(), &st) == 0) { it.thumb = dir + c; break; }
            }
            // Otherwise the picture embedded in the file (read when drawn).
            if (it.thumb.empty()) it.thumb = path;
            out.push_back(it);
        }
        closedir(d);
        std::sort(subdirs.begin(), subdirs.end());
        for (auto &s : subdirs) scan(s, depth + 1);
    };
    scan(ytm::kMusicDir, 0);
    std::lock_guard<std::mutex> lk(g_musicScanMtx);
    g_musicScan = out;
    g_musicScanned = true;
    return out;
}

// kind: "folder" | "artist" | "album"
static std::string groupKey(const ytm::Item &it, const std::string &kind) {
    if (kind == "folder") return it.params;
    if (kind == "artist") return it.artist.empty() ? std::string("?") : it.artist;
    return it.album;
}

std::vector<ytm::Item> DownloadManager::musicGroups(const std::string &kind) {
    auto songs = scanMusicFolder(true);
    std::map<std::string, std::vector<const ytm::Item *>> groups;
    for (auto &s : songs) groups[groupKey(s, kind)].push_back(&s);
    std::vector<ytm::Item> out;
    for (auto &g : groups) {
        ytm::Item it;
        it.type = kind == "artist" ? ytm::ItemType::Artist : kind == "album" ? ytm::ItemType::Album : ytm::ItemType::Playlist;
        std::string name = g.first;
        if (kind == "folder") name = name.size() > strlen(ytm::kMusicDir) ? name.substr(name.rfind('/') + 1) : std::string("music");
        if (name == "?") name = T("local.unknown_artist");
        it.title = name;
        std::string sub = i18n::trf("page.tracks", std::to_string(g.second.size()));
        if (kind == "album" && !g.second[0]->artist.empty()) sub = g.second[0]->artist + " \xE2\x80\xA2 " + sub;
        if (kind == "folder") sub = g.first.substr(std::min(g.first.size(), strlen("sdmc:"))) + " \xE2\x80\xA2 " + sub;
        it.subtitle = sub;
        it.thumb = g.second[0]->thumb;
        it.browseId = "nx:local:" + kind + ":" + g.first;
        out.push_back(it);
    }
    return out;
}

std::vector<ytm::Item> DownloadManager::musicGroupSongs(const std::string &kind, const std::string &key) {
    std::vector<ytm::Item> out;
    for (auto &s : scanMusicFolder(true)) if (groupKey(s, kind) == key) out.push_back(s);
    return out;
}
