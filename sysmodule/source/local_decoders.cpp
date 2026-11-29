// Local file decoders: dr_libs (mp3/flac/wav), opusfile (ogg opus), WebM opus.
#include "decoders.hpp"
#include <opusfile.h>
#include <algorithm>
#include <cctype>

#include "dr_mp3.h"
#include "dr_flac.h"
#include "dr_wav.h"

namespace {

std::string lowerExt(const std::string &path) {
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return "";
    std::string e = path.substr(dot + 1);
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    return e;
}

class Mp3Decoder : public Decoder {
public:
    ~Mp3Decoder() override { if (m_ok) drmp3_uninit(&m_mp3); }
    bool open(const std::string &p) {
        m_ok = drmp3_init_file(&m_mp3, p.c_str(), nullptr);
        if (m_ok) m_total = drmp3_get_pcm_frame_count(&m_mp3);
        return m_ok;
    }
    int sampleRate() const override { return (int)m_mp3.sampleRate; }
    int channels() const override { return (int)m_mp3.channels; }
    int read(int16_t *out, int n) override { return (int)drmp3_read_pcm_frames_s16(&m_mp3, n, out); }
    bool seekMs(uint32_t ms) override { return drmp3_seek_to_pcm_frame(&m_mp3, (drmp3_uint64)ms * m_mp3.sampleRate / 1000); }
    uint32_t durationMs() const override { return m_mp3.sampleRate ? (uint32_t)(m_total * 1000 / m_mp3.sampleRate) : 0; }
private:
    drmp3 m_mp3{};
    bool m_ok = false;
    drmp3_uint64 m_total = 0;
};

class FlacDecoder : public Decoder {
public:
    ~FlacDecoder() override { if (m_f) drflac_close(m_f); }
    bool open(const std::string &p) { m_f = drflac_open_file(p.c_str(), nullptr); return m_f != nullptr; }
    int sampleRate() const override { return (int)m_f->sampleRate; }
    int channels() const override { return (int)m_f->channels; }
    int read(int16_t *out, int n) override { return (int)drflac_read_pcm_frames_s16(m_f, n, out); }
    bool seekMs(uint32_t ms) override { return drflac_seek_to_pcm_frame(m_f, (drflac_uint64)ms * m_f->sampleRate / 1000); }
    uint32_t durationMs() const override { return (uint32_t)(m_f->totalPCMFrameCount * 1000 / m_f->sampleRate); }
private:
    drflac *m_f = nullptr;
};

class WavDecoder : public Decoder {
public:
    ~WavDecoder() override { if (m_ok) drwav_uninit(&m_w); }
    bool open(const std::string &p) { m_ok = drwav_init_file(&m_w, p.c_str(), nullptr); return m_ok; }
    int sampleRate() const override { return (int)m_w.sampleRate; }
    int channels() const override { return (int)m_w.channels; }
    int read(int16_t *out, int n) override { return (int)drwav_read_pcm_frames_s16(&m_w, n, out); }
    bool seekMs(uint32_t ms) override { return drwav_seek_to_pcm_frame(&m_w, (drwav_uint64)ms * m_w.sampleRate / 1000); }
    uint32_t durationMs() const override { return (uint32_t)(m_w.totalPCMFrameCount * 1000 / m_w.sampleRate); }
private:
    drwav m_w{};
    bool m_ok = false;
};

class OggOpusDecoder : public Decoder {
public:
    ~OggOpusDecoder() override { if (m_of) op_free(m_of); }
    bool open(const std::string &p) {
        int err = 0;
        m_of = op_open_file(p.c_str(), &err);
        if (m_of) { ogg_int64_t t = op_pcm_total(m_of, -1); m_dur = t > 0 ? (uint32_t)(t / 48) : 0; }
        return m_of != nullptr;
    }
    int sampleRate() const override { return 48000; }
    int channels() const override { return 2; }
    int read(int16_t *out, int n) override {
        int r;
        do { r = op_read_stereo(m_of, out, n * 2); } while (r == OP_HOLE);
        return r;
    }
    bool seekMs(uint32_t ms) override { return op_pcm_seek(m_of, (ogg_int64_t)ms * 48) == 0; }
    uint32_t durationMs() const override { return m_dur; }
private:
    OggOpusFile *m_of = nullptr;
    uint32_t m_dur = 0;
};

template <typename T>
std::unique_ptr<Decoder> tryOpen(const std::string &path) {
    auto d = std::make_unique<T>();
    if (!d->open(path)) return nullptr;
    return d;
}

} // namespace

std::unique_ptr<Decoder> openLocalFile(const std::string &path, std::string &err) {
    std::string ext = lowerExt(path);
    std::unique_ptr<Decoder> d;
    if (ext == "mp3") d = tryOpen<Mp3Decoder>(path);
    else if (ext == "flac") d = tryOpen<FlacDecoder>(path);
    else if (ext == "wav") d = tryOpen<WavDecoder>(path);
    else if (ext == "ogg" || ext == "opus") d = tryOpen<OggOpusDecoder>(path);
    else if (ext == "webm" || ext == "weba" || ext == "mka") {
        auto src = std::make_unique<FileSource>();
        if (!src->open(path.c_str())) { err = "cannot open file"; return nullptr; }
        return openWebmOpus(std::move(src), err);
    } else {
        err = "unsupported format: " + ext;
        return nullptr;
    }
    if (!d) err = "cannot decode " + path;
    return d;
}
