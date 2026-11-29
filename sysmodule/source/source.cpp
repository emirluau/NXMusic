#include "source.hpp"
#include "ytm/http.hpp"
#include "ytm/config.hpp"
#include <cstring>
#include <algorithm>

// ---------------------------------------------------------------- FileSource

bool FileSource::open(const char *path) {
    m_f = fopen(path, "rb");
    if (!m_f) return false;
    setvbuf(m_f, nullptr, _IOFBF, 64 * 1024);
    fseek(m_f, 0, SEEK_END);
    m_size = ftell(m_f);
    fseek(m_f, 0, SEEK_SET);
    return true;
}

FileSource::~FileSource() { if (m_f) fclose(m_f); }

int64_t FileSource::read(void *buf, size_t n) {
    size_t r = fread(buf, 1, n, m_f);
    m_pos += (int64_t)r;
    if (r == 0 && ferror(m_f)) return -1;
    return (int64_t)r;
}

bool FileSource::seek(int64_t pos) {
    if (fseek(m_f, (long)pos, SEEK_SET) != 0) return false;
    m_pos = pos;
    return true;
}

// ---------------------------------------------------------------- HttpSource

static constexpr int64_t kChunk = 256 * 1024;       // bytes per ranged request
static constexpr int64_t kKeepBehind = 64 * 1024;   // allow small backward seeks

HttpSource::HttpSource(const ytm::StreamInfo &info, size_t capacity)
    : m_info(info), m_buf(capacity), m_cap(capacity) {
    m_size = info.contentLength;
}

HttpSource::~HttpSource() {
    abort();
    if (m_threadStarted) {
        threadWaitForExit(&m_thread);
        threadClose(&m_thread);
    }
}

bool HttpSource::start() {
    // curl + mbedTLS handshakes need a generous stack.
    if (R_FAILED(threadCreate(&m_thread, threadEntry, this, nullptr, 0x20000, 0x2C, -2))) return false;
    if (R_FAILED(threadStart(&m_thread))) { threadClose(&m_thread); return false; }
    m_threadStarted = true;
    return true;
}

void HttpSource::threadEntry(void *arg) { ((HttpSource *)arg)->fetchLoop(); }

void HttpSource::abort() {
    m_abort = true;
    m_cv.notify_all();
}

int HttpSource::bufferedPct() const {
    std::lock_guard<std::mutex> lk(m_mtx);
    int64_t ahead = m_bufEnd - m_readPos;
    if (m_eof) return 100;
    int pct = (int)(ahead * 100 / (int64_t)m_cap);
    return std::clamp(pct, 0, 100);
}

void HttpSource::fetchLoop() {
    int retries = 0;
    while (!m_abort) {
        int64_t from;
        uint32_t gen;
        {
            std::unique_lock<std::mutex> lk(m_mtx);
            // Wait until there is room for a full chunk (or we are told to stop).
            m_cv.wait(lk, [&] {
                if (m_abort) return true;
                if (m_eof || m_failed) return false;
                // Drop data that is far behind the reader.
                int64_t minKeep = std::max<int64_t>(m_bufStart, m_readPos - kKeepBehind);
                if (minKeep > m_bufStart) m_bufStart = std::min(minKeep, m_bufEnd);
                return (int64_t)m_cap - (m_bufEnd - m_bufStart) >= kChunk;
            });
            if (m_abort) break;
            from = m_bufEnd;
            gen = m_gen;
            if (m_size >= 0 && from >= m_size) { m_eof = true; m_cv.notify_all(); continue; }
        }

        ytm::http::Request req;
        req.url = m_info.url;
        req.userAgent = m_info.userAgent;
        req.headers = m_info.headers;
        req.rangeStart = from;
        req.rangeEnd = from + kChunk - 1;
        if (m_size >= 0 && req.rangeEnd >= m_size) req.rangeEnd = m_size - 1;

        int64_t got = 0;
        bool stale = false;
        auto resp = ytm::http::stream(req, [&](const char *data, size_t n) -> bool {
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_abort) return false;
            if (m_gen != gen) { stale = true; return false; }
            for (size_t i = 0; i < n;) {
                size_t off = (size_t)(m_bufEnd % (int64_t)m_cap);
                size_t len = std::min(n - i, m_cap - off);
                memcpy(&m_buf[off], data + i, len);
                m_bufEnd += (int64_t)len;
                i += len;
            }
            got += (int64_t)n;
            m_cv.notify_all();
            return true;
        });
        if (m_abort) break;
        if (stale) { retries = 0; continue; }

        std::lock_guard<std::mutex> lk(m_mtx);
        if (resp.totalLength > 0 && m_size < 0 && resp.status == 206) m_size = resp.totalLength;
        if (resp.status == 200 && got > 0 && m_size < 0) {
            // Server ignored the Range header and sent the full body.
            m_size = m_bufEnd; m_eof = true;
        } else if (resp.status == 416 || (got == 0 && resp.error.empty() && resp.status >= 200 && resp.status < 300)) {
            m_eof = true;
        } else if (!resp.error.empty() || resp.status >= 400) {
            if (++retries > 4) {
                ytm::logf("http source failed: %ld %s", resp.status, resp.error.c_str());
                m_failed = true;
            }
        } else {
            retries = 0;
            if (got < req.rangeEnd - req.rangeStart + 1 && m_size >= 0 && m_bufEnd >= m_size) m_eof = true;
        }
        m_cv.notify_all();
    }
}

int64_t HttpSource::read(void *buf, size_t n) {
    std::unique_lock<std::mutex> lk(m_mtx);
    m_cv.wait(lk, [&] { return m_abort || m_failed || m_eof || m_bufEnd > m_readPos; });
    if (m_abort) return -1;
    int64_t avail = m_bufEnd - m_readPos;
    if (avail <= 0) return m_failed ? -1 : 0;
    size_t want = (size_t)std::min<int64_t>((int64_t)n, avail);
    uint8_t *out = (uint8_t *)buf;
    for (size_t i = 0; i < want;) {
        size_t off = (size_t)(m_readPos % (int64_t)m_cap);
        size_t len = std::min(want - i, m_cap - off);
        memcpy(out + i, &m_buf[off], len);
        m_readPos += (int64_t)len;
        i += len;
    }
    m_cv.notify_all();
    return (int64_t)want;
}

bool HttpSource::seek(int64_t pos) {
    std::lock_guard<std::mutex> lk(m_mtx);
    if (pos < 0) return false;
    if (m_size >= 0 && pos > m_size) pos = m_size;
    if (pos >= m_bufStart && pos <= m_bufEnd + kChunk) {
        // Inside (or just past) the window: let the fetcher catch up.
        if (pos <= m_bufEnd) { m_readPos = pos; m_cv.notify_all(); return true; }
    }
    m_gen++;
    m_bufStart = m_bufEnd = m_readPos = pos;
    m_eof = false;
    m_failed = false;
    m_cv.notify_all();
    return true;
}
