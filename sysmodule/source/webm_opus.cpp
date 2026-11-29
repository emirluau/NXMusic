// Minimal streaming Matroska/WebM demuxer + libopus decoder.
// Handles the subset YouTube produces: one Opus audio track, SimpleBlocks or
// BlockGroups without lacing, optional Cues for fast seeking.
#include "decoders.hpp"
#include "ytm/config.hpp"
#include <opus/opus.h>
#include <cstring>
#include <algorithm>

namespace {

enum : uint32_t {
    ID_EBML        = 0x1A45DFA3,
    ID_SEGMENT     = 0x18538067,
    ID_SEEKHEAD    = 0x114D9B74,
    ID_INFO        = 0x1549A966,
    ID_TIMESCALE   = 0x2AD7B1,
    ID_DURATION    = 0x4489,
    ID_TRACKS      = 0x1654AE6B,
    ID_TRACKENTRY  = 0xAE,
    ID_TRACKNUMBER = 0xD7,
    ID_TRACKTYPE   = 0x83,
    ID_CODECID     = 0x86,
    ID_CODECPRIV   = 0x63A2,
    ID_CODECDELAY  = 0x56AA,
    ID_AUDIO       = 0xE1,
    ID_CHANNELS    = 0x9F,
    ID_CUES        = 0x1C53BB6B,
    ID_CUEPOINT    = 0xBB,
    ID_CUETIME     = 0xB3,
    ID_CUETRACKPOS = 0xB7,
    ID_CUECLUSTPOS = 0xF1,
    ID_CLUSTER     = 0x1F43B675,
    ID_TIMECODE    = 0xE7,
    ID_SIMPLEBLOCK = 0xA3,
    ID_BLOCKGROUP  = 0xA0,
    ID_BLOCK       = 0xA1,
};

constexpr uint64_t kUnknownSize = ~0ULL;

struct Cue { uint64_t timeMs; uint64_t clusterPos; };

class WebmOpusDecoder : public Decoder {
public:
    explicit WebmOpusDecoder(std::unique_ptr<ByteSource> src) : m_src(std::move(src)) {}
    ~WebmOpusDecoder() override { if (m_opus) opus_decoder_destroy(m_opus); }

    bool init(std::string &err);
    int      sampleRate() const override { return 48000; }
    int      channels() const override { return m_channels; }
    int      read(int16_t *out, int maxFrames) override;
    bool     seekMs(uint32_t ms) override;
    uint32_t durationMs() const override { return m_durationMs; }

private:
    bool readVint(uint64_t &v, bool keepMarker, int *lenOut = nullptr);
    bool readElementHeader(uint32_t &id, uint64_t &size);
    bool readUInt(uint64_t size, uint64_t &v);
    bool readFloat(uint64_t size, double &v);
    bool readBytes(uint64_t size, std::vector<uint8_t> &out);
    bool parseTracks(uint64_t size);
    bool parseCues(uint64_t size);
    bool parseInfo(uint64_t size);
    // Reads the next audio packet. Returns false on EOF/error.
    bool nextPacket(std::vector<uint8_t> &pkt, int64_t &tsMs);
    bool resyncToCluster();

    std::unique_ptr<ByteSource> m_src;
    OpusDecoder *m_opus = nullptr;
    int      m_channels = 2;
    uint64_t m_track = 1;
    uint64_t m_timescale = 1000000;   // ns per tick
    uint32_t m_durationMs = 0;
    int64_t  m_segStart = -1;
    int64_t  m_firstCluster = -1;
    uint64_t m_clusterTc = 0;
    int      m_preSkip = 0;
    int      m_skipFrames = 0;        // frames still to drop (pre-skip / seek)
    int64_t  m_seekTargetMs = -1;
    std::vector<Cue> m_cues;
    std::vector<uint8_t> m_pkt;
    int16_t  m_pcm[5760 * 2];
    int      m_pcmFrames = 0, m_pcmPos = 0;
};

bool WebmOpusDecoder::readVint(uint64_t &v, bool keepMarker, int *lenOut) {
    uint8_t first;
    if (m_src->read(&first, 1) != 1) return false;
    int len = 1;
    uint8_t mask = 0x80;
    while (len <= 8 && !(first & mask)) { mask >>= 1; len++; }
    if (len > 8) return false;
    uint64_t val = keepMarker ? first : (first & (mask - 1));
    bool allOnes = (first & (mask - 1)) == (mask - 1);
    for (int i = 1; i < len; i++) {
        uint8_t b;
        if (m_src->read(&b, 1) != 1) return false;
        if (b != 0xFF) allOnes = false;
        val = (val << 8) | b;
    }
    if (!keepMarker && allOnes) val = kUnknownSize;
    v = val;
    if (lenOut) *lenOut = len;
    return true;
}

bool WebmOpusDecoder::readElementHeader(uint32_t &id, uint64_t &size) {
    uint64_t rawId;
    if (!readVint(rawId, true)) return false;
    id = (uint32_t)rawId;
    return readVint(size, false);
}

bool WebmOpusDecoder::readUInt(uint64_t size, uint64_t &v) {
    if (size > 8) return false;
    uint8_t b[8];
    if (m_src->read(b, size) != (int64_t)size) return false;
    v = 0;
    for (uint64_t i = 0; i < size; i++) v = (v << 8) | b[i];
    return true;
}

bool WebmOpusDecoder::readFloat(uint64_t size, double &v) {
    uint64_t raw;
    if (!readUInt(size, raw)) return false;
    if (size == 4) { uint32_t r32 = (uint32_t)raw; float f; memcpy(&f, &r32, 4); v = f; }
    else if (size == 8) { memcpy(&v, &raw, 8); }
    else return false;
    return true;
}

bool WebmOpusDecoder::readBytes(uint64_t size, std::vector<uint8_t> &out) {
    if (size > 16 * 1024 * 1024) return false;
    out.resize(size);
    size_t got = 0;
    while (got < size) {
        int64_t r = m_src->read(out.data() + got, size - got);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

bool WebmOpusDecoder::parseInfo(uint64_t size) {
    int64_t end = m_src->tell() + (int64_t)size;
    double duration = 0;
    while (m_src->tell() < end) {
        uint32_t id; uint64_t sz;
        if (!readElementHeader(id, sz)) return false;
        if (id == ID_TIMESCALE) { if (!readUInt(sz, m_timescale)) return false; }
        else if (id == ID_DURATION) { if (!readFloat(sz, duration)) return false; }
        else if (!m_src->skip(sz)) return false;
    }
    if (duration > 0) m_durationMs = (uint32_t)(duration * (double)m_timescale / 1e6);
    return true;
}

bool WebmOpusDecoder::parseTracks(uint64_t size) {
    int64_t end = m_src->tell() + (int64_t)size;
    bool found = false;
    while (m_src->tell() < end) {
        uint32_t id; uint64_t sz;
        if (!readElementHeader(id, sz)) return false;
        if (id != ID_TRACKENTRY) { if (!m_src->skip(sz)) return false; continue; }
        int64_t tend = m_src->tell() + (int64_t)sz;
        uint64_t num = 0, type = 0, channels = 2;
        std::string codec;
        std::vector<uint8_t> priv;
        while (m_src->tell() < tend) {
            uint32_t cid; uint64_t csz;
            if (!readElementHeader(cid, csz)) return false;
            if (cid == ID_TRACKNUMBER) readUInt(csz, num);
            else if (cid == ID_TRACKTYPE) readUInt(csz, type);
            else if (cid == ID_CODECID) { std::vector<uint8_t> b; readBytes(csz, b); codec.assign(b.begin(), b.end()); }
            else if (cid == ID_CODECPRIV) readBytes(csz, priv);
            else if (cid == ID_AUDIO) {
                int64_t aend = m_src->tell() + (int64_t)csz;
                while (m_src->tell() < aend) {
                    uint32_t aid; uint64_t asz;
                    if (!readElementHeader(aid, asz)) return false;
                    if (aid == ID_CHANNELS) readUInt(asz, channels);
                    else m_src->skip(asz);
                }
            } else m_src->skip(csz);
        }
        if (!found && codec == "A_OPUS") {
            found = true;
            m_track = num;
            m_channels = (int)std::clamp<uint64_t>(channels, 1, 2);
            // OpusHead: magic(8) version(1) channels(1) preskip(2 LE) ...
            if (priv.size() >= 12 && memcmp(priv.data(), "OpusHead", 8) == 0) {
                m_channels = std::clamp<int>(priv[9], 1, 2);
                m_preSkip = priv[10] | (priv[11] << 8);
            }
        }
    }
    return found;
}

bool WebmOpusDecoder::parseCues(uint64_t size) {
    int64_t end = m_src->tell() + (int64_t)size;
    while (m_src->tell() < end) {
        uint32_t id; uint64_t sz;
        if (!readElementHeader(id, sz)) return false;
        if (id != ID_CUEPOINT) { m_src->skip(sz); continue; }
        int64_t pend = m_src->tell() + (int64_t)sz;
        Cue cue{0, 0};
        while (m_src->tell() < pend) {
            uint32_t cid; uint64_t csz;
            if (!readElementHeader(cid, csz)) return false;
            if (cid == ID_CUETIME) { uint64_t t; readUInt(csz, t); cue.timeMs = t * m_timescale / 1000000; }
            else if (cid == ID_CUETRACKPOS) {
                int64_t tend = m_src->tell() + (int64_t)csz;
                while (m_src->tell() < tend) {
                    uint32_t tid; uint64_t tsz;
                    if (!readElementHeader(tid, tsz)) return false;
                    if (tid == ID_CUECLUSTPOS) readUInt(tsz, cue.clusterPos);
                    else m_src->skip(tsz);
                }
            } else m_src->skip(csz);
        }
        m_cues.push_back(cue);
    }
    return true;
}

bool WebmOpusDecoder::init(std::string &err) {
    bool haveTracks = false;
    while (true) {
        int64_t pos = m_src->tell();
        uint32_t id; uint64_t size;
        if (!readElementHeader(id, size)) { err = "webm: unexpected EOF in header"; return false; }
        switch (id) {
        case ID_EBML: m_src->skip(size); break;
        case ID_SEGMENT: m_segStart = m_src->tell(); break;            // descend
        case ID_INFO: if (!parseInfo(size)) { err = "webm: bad Info"; return false; } break;
        case ID_TRACKS: if (!parseTracks(size)) { err = "webm: no Opus track"; return false; } haveTracks = true; break;
        case ID_CUES: parseCues(size); break;
        case ID_CLUSTER:
            if (!haveTracks) { err = "webm: cluster before tracks"; return false; }
            m_firstCluster = pos;
            m_src->seek(pos);    // let nextPacket() parse it
            goto done;
        default:
            if (size == kUnknownSize || !m_src->skip(size)) { err = "webm: cannot skip element"; return false; }
        }
    }
done:
    int e = 0;
    m_opus = opus_decoder_create(48000, m_channels, &e);
    if (!m_opus) { err = "opus_decoder_create failed"; return false; }
    m_skipFrames = m_preSkip;
    return true;
}

bool WebmOpusDecoder::nextPacket(std::vector<uint8_t> &pkt, int64_t &tsMs) {
    while (true) {
        uint32_t id; uint64_t size;
        if (!readElementHeader(id, size)) return false;
        switch (id) {
        case ID_SEGMENT: case ID_CLUSTER: case ID_BLOCKGROUP:
            break;   // master elements: descend
        case ID_TIMECODE:
            if (!readUInt(size, m_clusterTc)) return false;
            break;
        case ID_SIMPLEBLOCK: case ID_BLOCK: {
            if (!readBytes(size, pkt)) return false;
            // Block: track(vint) | timecode(int16) | flags | data
            size_t p = 0;
            uint8_t first = pkt[0];
            int vlen = 1; uint8_t mask = 0x80;
            while (vlen <= 8 && !(first & mask)) { mask >>= 1; vlen++; }
            if (vlen > 4 || pkt.size() < (size_t)vlen + 3) continue;
            uint64_t track = first & (mask - 1);
            for (int i = 1; i < vlen; i++) track = (track << 8) | pkt[i];
            p = vlen;
            int16_t rel = (int16_t)((pkt[p] << 8) | pkt[p + 1]);
            uint8_t flags = pkt[p + 2];
            p += 3;
            if (track != m_track) continue;
            if (flags & 0x06) { ytm::logf("webm: laced blocks unsupported"); continue; }
            tsMs = (int64_t)(((int64_t)m_clusterTc + rel) * (int64_t)m_timescale / 1000000);
            pkt.erase(pkt.begin(), pkt.begin() + p);
            return true;
        }
        case ID_CUES: case ID_INFO: case ID_TRACKS: case ID_SEEKHEAD:
        default:
            if (size == kUnknownSize) return false;
            if (!m_src->skip(size)) return false;
        }
    }
}

int WebmOpusDecoder::read(int16_t *out, int maxFrames) {
    int written = 0;
    while (written < maxFrames) {
        if (m_pcmPos >= m_pcmFrames) {
            int64_t ts;
            if (!nextPacket(m_pkt, ts)) return written > 0 ? written : 0;
            int n = opus_decode(m_opus, m_pkt.data(), (opus_int32)m_pkt.size(), m_pcm, 5760, 0);
            if (n < 0) continue;     // corrupt packet: skip
            m_pcmFrames = n;
            m_pcmPos = 0;
            if (m_seekTargetMs >= 0) {
                // Drop audio before the exact seek target inside the cluster.
                int64_t endMs = ts + n / 48;
                if (endMs <= m_seekTargetMs) { m_pcmPos = n; continue; }
                if (ts < m_seekTargetMs) m_pcmPos = (int)((m_seekTargetMs - ts) * 48);
                m_seekTargetMs = -1;
            }
            if (m_skipFrames > 0) {
                int s = std::min(m_skipFrames, m_pcmFrames - m_pcmPos);
                m_pcmPos += s;
                m_skipFrames -= s;
            }
        }
        int take = std::min(maxFrames - written, m_pcmFrames - m_pcmPos);
        memcpy(out + written * m_channels, m_pcm + m_pcmPos * m_channels, take * m_channels * sizeof(int16_t));
        written += take;
        m_pcmPos += take;
    }
    return written;
}

bool WebmOpusDecoder::resyncToCluster() {
    // Scan forward for the Cluster ID (1F 43 B6 75).
    uint32_t win = 0;
    uint8_t buf[4096];
    int64_t base = m_src->tell();
    for (int iter = 0; iter < 512; iter++) {
        int64_t n = m_src->read(buf, sizeof(buf));
        if (n <= 0) return false;
        for (int64_t i = 0; i < n; i++) {
            win = (win << 8) | buf[i];
            if (win == ID_CLUSTER) {
                m_src->seek(base + i - 3);
                return true;
            }
        }
        base += n;
    }
    return false;
}

bool WebmOpusDecoder::seekMs(uint32_t ms) {
    if (m_firstCluster < 0) return false;
    opus_decoder_ctl(m_opus, OPUS_RESET_STATE);
    m_pcmFrames = m_pcmPos = 0;
    m_skipFrames = 0;
    m_seekTargetMs = ms;

    if (!m_cues.empty() && m_segStart >= 0) {
        const Cue *best = &m_cues[0];
        for (const auto &c : m_cues) if (c.timeMs <= ms) best = &c; else break;
        return m_src->seek(m_segStart + (int64_t)best->clusterPos);
    }
    if (ms == 0) return m_src->seek(m_firstCluster);
    // No cues: estimate by byte position, then resync to the next cluster.
    int64_t total = m_src->size();
    if (total <= 0 || m_durationMs == 0) return m_src->seek(m_firstCluster);
    int64_t target = m_firstCluster + (int64_t)((double)(total - m_firstCluster) * ms / m_durationMs);
    target = std::max<int64_t>(m_firstCluster, target - 64 * 1024);
    if (!m_src->seek(target)) return false;
    return resyncToCluster();
}

} // namespace

std::unique_ptr<Decoder> openWebmOpus(std::unique_ptr<ByteSource> src, std::string &err) {
    auto d = std::make_unique<WebmOpusDecoder>(std::move(src));
    if (!d->init(err)) return nullptr;
    return d;
}
