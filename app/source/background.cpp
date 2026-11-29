#include "background.hpp"
#include "ytm/config.hpp"
#include "ytm/http.hpp"
#include <SDL2/SDL_image.h>
#include <switch.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#include "stb/stb_image.h"
#pragma GCC diagnostic pop

#if __has_include(<libavformat/avformat.h>)
#define NX_HAVE_FFMPEG 1
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}
#endif

namespace {

std::string lowerExt(const std::string &name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos) return "";
    std::string e = name.substr(dot + 1);
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    return e;
}

const char *kStill[] = {"png", "jpg", "jpeg", "jfif", "bmp", "webp", "tga", "psd", "pnm", "ppm", "pgm", "pcx", "tif", "tiff", "xpm", "lbm", "ico", "cur"};
const char *kVideo[] = {"mp4", "m4v", "mov", "mkv", "webm", "avi", "flv", "mpg", "mpeg", "ts", "3gp", "ogv", "wmv"};

bool in(const char *const *list, size_t n, const std::string &e) {
    for (size_t i = 0; i < n; i++) if (e == list[i]) return true;
    return false;
}

// Big images are scaled down so textures stay reasonable.
constexpr int kMaxW = 1920, kMaxH = 1080;
constexpr size_t kGifBudget = 160u * 1024 * 1024;   // decoded bytes for all GIF frames

u64 msNow() { return armTicksToNs(armGetSystemTick()) / 1000000ULL; }

} // namespace

bool Background::videoSupported() {
#ifdef NX_HAVE_FFMPEG
    return true;
#else
    return false;
#endif
}

bool Background::isSupported(const std::string &name) {
    std::string e = lowerExt(name);
    if (e == "gif") return true;
    if (in(kStill, sizeof(kStill) / sizeof(*kStill), e)) return true;
    return videoSupported() && in(kVideo, sizeof(kVideo) / sizeof(*kVideo), e);
}

std::vector<std::string> Background::list() {
    std::vector<std::string> out;
    DIR *d = opendir(ytm::kBackgroundDir);
    if (!d) return out;
    while (dirent *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (isSupported(e->d_name)) out.push_back(e->d_name);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

void Background::clear() {
    m_stop = true;
    m_gen++;
    if (m_thread.joinable()) m_thread.join();
    m_stop = false;
    freeTextures();
    std::lock_guard<std::mutex> lk(m_mtx);
    m_frames.clear();
    m_delays.clear();
    m_videoFrame.clear();
    m_ready = m_videoNew = false;
    m_active = false;
    m_kind = None;
    m_error.clear();
}

void Background::freeTextures() {
    for (auto *t : m_tex) SDL_DestroyTexture(t);
    m_tex.clear();
    if (m_videoTex) SDL_DestroyTexture(m_videoTex);
    m_videoTex = nullptr;
}

void Background::load(const std::string &path) {
    clear();
    if (path.empty()) return;
    unsigned gen = m_gen;
    std::string e = lowerExt(path);
    m_active = true;
    if (in(kVideo, sizeof(kVideo) / sizeof(*kVideo), e)) {
        m_kind = Video;
        m_thread = std::thread([this, path, gen] { videoWorker(path, gen); });
    } else {
        m_kind = e == "gif" ? Gif : Still;
        m_thread = std::thread([this, path, gen] { loadWorker(path, gen); });
    }
}

void Background::loadUrl(const std::string &url, const std::string &userAgent, int64_t size, uint32_t startMs) {
    clear();
    if (url.empty()) return;
    unsigned gen = m_gen;
    m_ua = userAgent;
    m_size = size;
    m_startMs = startMs;
    m_active = true;
    m_kind = Video;
    m_thread = std::thread([this, url, gen] { videoWorker(url, gen); });
}

#ifdef NX_HAVE_FFMPEG
namespace {
// ffmpeg here has no https protocol: feed it through our curl client with
// ranged GETs (1 MB blocks).
struct HttpIo {
    std::string url, ua;
    int64_t size = -1, pos = 0, bufStart = 0;
    std::string buf;
    const std::atomic<bool> *stop;
};

int httpRead(void *opaque, uint8_t *dst, int n) {
    HttpIo *io = (HttpIo *)opaque;
    if (io->size >= 0 && io->pos >= io->size) return AVERROR_EOF;
    if (io->pos < io->bufStart || io->pos >= io->bufStart + (int64_t)io->buf.size()) {
        if (*io->stop) return AVERROR_EXIT;
        ytm::http::Request rq;
        rq.url = io->url;
        rq.userAgent = io->ua;
        rq.rangeStart = io->pos;
        rq.rangeEnd = io->pos + 1024 * 1024 - 1;
        if (io->size >= 0) rq.rangeEnd = std::min<int64_t>(rq.rangeEnd, io->size - 1);
        rq.timeoutSec = 20;
        ytm::http::Response r = ytm::http::perform(rq);
        if ((r.status != 206 && r.status != 200) || r.body.empty()) {
            ytm::logf("background video: HTTP %ld at %lld %s", r.status, (long long)io->pos, r.error.c_str());
            return AVERROR(EIO);
        }
        io->bufStart = io->pos;
        io->buf = std::move(r.body);
    }
    int64_t off = io->pos - io->bufStart;
    int k = (int)std::min<int64_t>(n, (int64_t)io->buf.size() - off);
    memcpy(dst, io->buf.data() + off, k);
    io->pos += k;
    return k;
}

int64_t httpSeek(void *opaque, int64_t offset, int whence) {
    HttpIo *io = (HttpIo *)opaque;
    if (whence & AVSEEK_SIZE) return io->size;
    whence &= ~AVSEEK_FORCE;
    if (whence == SEEK_SET) io->pos = offset;
    else if (whence == SEEK_CUR) io->pos += offset;
    else if (whence == SEEK_END && io->size >= 0) io->pos = io->size + offset;
    else return -1;
    return io->pos;
}
} // namespace
#endif

void Background::loadWorker(std::string path, unsigned gen) {
    std::vector<std::vector<uint8_t>> frames;
    std::vector<int> delays;
    int w = 0, h = 0;
    std::string err;

    if (m_kind == Gif) {
        FILE *f = fopen(path.c_str(), "rb");
        std::vector<uint8_t> data;
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0 && n < 64 * 1024 * 1024) {
                data.resize(n);
                if (fread(data.data(), 1, n, f) != (size_t)n) data.clear();
            }
            fclose(f);
        }
        int *dl = nullptr, z = 0, comp = 0;
        stbi_uc *px = data.empty() ? nullptr : stbi_load_gif_from_memory(data.data(), (int)data.size(), &dl, &w, &h, &z, &comp, 4);
        if (!px) err = "cannot read GIF";
        else {
            size_t frameBytes = (size_t)w * h * 4;
            int keep = std::max(1, (int)std::min<size_t>(z, kGifBudget / std::max<size_t>(1, frameBytes)));
            for (int i = 0; i < keep && m_gen == gen; i++) {
                frames.emplace_back(px + i * frameBytes, px + (i + 1) * frameBytes);
                delays.push_back(dl && dl[i] > 10 ? dl[i] : 100);
            }
            stbi_image_free(px);
            if (dl) stbi_image_free(dl);
        }
    } else {
        SDL_Surface *s = IMG_Load(path.c_str());
        if (!s) err = IMG_GetError();
        else {
            SDL_Surface *rgba = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ABGR8888, 0);   // RGBA bytes
            SDL_FreeSurface(s);
            if (rgba) {
                // downscale very large pictures
                int tw = rgba->w, th = rgba->h;
                if (tw > kMaxW || th > kMaxH) {
                    float k = std::min((float)kMaxW / tw, (float)kMaxH / th);
                    tw = std::max(1, (int)(tw * k));
                    th = std::max(1, (int)(th * k));
                    SDL_Surface *sc = SDL_CreateRGBSurfaceWithFormat(0, tw, th, 32, SDL_PIXELFORMAT_ABGR8888);
                    if (sc) {
                        SDL_SetSurfaceBlendMode(rgba, SDL_BLENDMODE_NONE);
                        SDL_BlitScaled(rgba, nullptr, sc, nullptr);
                        SDL_FreeSurface(rgba);
                        rgba = sc;
                    }
                }
                w = rgba->w;
                h = rgba->h;
                std::vector<uint8_t> px((size_t)w * h * 4);
                for (int y = 0; y < h; y++) memcpy(px.data() + (size_t)y * w * 4, (uint8_t *)rgba->pixels + (size_t)y * rgba->pitch, (size_t)w * 4);
                frames.push_back(std::move(px));
                delays.push_back(0);
                SDL_FreeSurface(rgba);
            }
        }
    }

    std::lock_guard<std::mutex> lk(m_mtx);
    if (m_gen != gen) return;
    if (!err.empty() || frames.empty()) { m_error = err.empty() ? "cannot read file" : err; ytm::logf("background: %s: %s", path.c_str(), m_error.c_str()); return; }
    m_w = w;
    m_h = h;
    m_frames = std::move(frames);
    m_delays = std::move(delays);
    m_ready = true;
}

void Background::videoWorker(std::string path, unsigned gen) {
#ifdef NX_HAVE_FFMPEG
    AVFormatContext *fmt = nullptr;
    auto fail = [&](const char *msg) {
        std::lock_guard<std::mutex> lk(m_mtx);
        if (m_gen == gen) m_error = msg;
        ytm::logf("background video: %s: %s", path.c_str(), msg);
    };
    bool remote = path.rfind("http", 0) == 0;
    HttpIo io;
    AVIOContext *avio = nullptr;
    if (remote) {
        io.url = path;
        io.ua = m_ua;
        io.size = m_size;
        io.stop = &m_stop;
        const int bs = 64 * 1024;
        avio = avio_alloc_context((unsigned char *)av_malloc(bs), bs, 0, &io, httpRead, nullptr, httpSeek);
        fmt = avformat_alloc_context();
        fmt->pb = avio;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    auto freeIo = [&] { if (avio) { av_freep(&avio->buffer); avio_context_free(&avio); } };
    // "sdmc:/..." would be read as an unknown "sdmc" protocol: force the file protocol.
    std::string url = remote ? std::string() : "file:" + path;
    if (avformat_open_input(&fmt, remote ? nullptr : url.c_str(), nullptr, nullptr) < 0) { freeIo(); fail("cannot open video"); return; }
    if (avformat_find_stream_info(fmt, nullptr) < 0) { avformat_close_input(&fmt); freeIo(); fail("no stream info"); return; }
    const AVCodec *codec = nullptr;
    int vs = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (vs < 0 || !codec) { avformat_close_input(&fmt); freeIo(); fail("no supported video stream"); return; }
    AVCodecContext *cc = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(cc, fmt->streams[vs]->codecpar);
    cc->thread_count = 3;
    if (avcodec_open2(cc, codec, nullptr) < 0) { avcodec_free_context(&cc); avformat_close_input(&fmt); freeIo(); fail("cannot open decoder"); return; }

    // Output size: fit into 960x540 (it is shown behind dimmed / blurred
    // panels), which keeps scaling and the texture upload cheap.
    int ow = cc->width, oh = cc->height;
    if (ow > 960 || oh > 540) {
        float k = std::min(960.0f / ow, 540.0f / oh);
        ow = std::max(2, (int)(ow * k) & ~1);
        oh = std::max(2, (int)(oh * k) & ~1);
    }
    SwsContext *sws = nullptr;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frm = av_frame_alloc();
    std::vector<uint8_t> rgba((size_t)ow * oh * 4);
    AVRational tb = fmt->streams[vs]->time_base;
    u64 clockStart = msNow();
    int64_t firstPts = AV_NOPTS_VALUE;
    if (m_startMs > 1000) {   // music video: join at the song's position
        int64_t ts = (int64_t)(m_startMs / 1000.0 / av_q2d(tb));
        if (av_seek_frame(fmt, vs, ts, AVSEEK_FLAG_BACKWARD) >= 0) avcodec_flush_buffers(cc);
        clockStart -= m_startMs;
        firstPts = 0;
    }

    m_lastDraw = msNow();
    while (!m_stop && m_gen == gen) {
        // Not drawn for a while (covered by the full-screen player, etc.):
        // stop decoding instead of burning CPU, keep the clock in step.
        if (msNow() - m_lastDraw > 400) {
            u64 t0 = msNow();
            while (!m_stop && m_gen == gen && msNow() - m_lastDraw > 400) svcSleepThread(50000000ULL);
            clockStart += msNow() - t0;
            continue;
        }
        int rc = av_read_frame(fmt, pkt);
        if (rc < 0) {   // end: loop
            av_seek_frame(fmt, vs, 0, AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(cc);
            clockStart = msNow();
            firstPts = AV_NOPTS_VALUE;
            continue;
        }
        if (pkt->stream_index != vs) { av_packet_unref(pkt); continue; }
        avcodec_send_packet(cc, pkt);
        av_packet_unref(pkt);
        while (!m_stop && m_gen == gen && avcodec_receive_frame(cc, frm) == 0) {
            sws = sws_getCachedContext(sws, frm->width, frm->height, (AVPixelFormat)frm->format, ow, oh, AV_PIX_FMT_RGBA,
                                       SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
            if (!sws) break;
            uint8_t *dst[1] = {rgba.data()};
            int stride[1] = {ow * 4};
            sws_scale(sws, frm->data, frm->linesize, 0, frm->height, dst, stride);
            int64_t pts = frm->best_effort_timestamp;
            if (pts != AV_NOPTS_VALUE) {
                if (firstPts == AV_NOPTS_VALUE) firstPts = pts;
                u64 due = clockStart + (u64)((pts - firstPts) * av_q2d(tb) * 1000.0);
                u64 now = msNow();
                if (due > now) {
                    u64 wait = std::min<u64>(due - now, 250);
                    svcSleepThread(wait * 1000000ULL);
                } else if (now - due > 500) {
                    clockStart += now - due;   // fell behind: resync instead of racing
                }
            }
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_gen != gen) break;
            m_w = ow;
            m_h = oh;
            m_videoFrame = rgba;
            m_videoNew = true;
        }
    }
    sws_freeContext(sws);
    av_frame_free(&frm);
    av_packet_free(&pkt);
    avcodec_free_context(&cc);
    avformat_close_input(&fmt);
    freeIo();
#else
    (void)gen;
    std::lock_guard<std::mutex> lk(m_mtx);
    m_error = "video backgrounds need an ffmpeg build";
    ytm::logf("background: %s: video not supported in this build", path.c_str());
#endif
}

bool Background::draw(SDL_Renderer *r, int w, int h) {
    if (!m_active) return false;
    m_lastDraw = msNow();
    SDL_Texture *tex = nullptr;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        if (m_ready) {
            freeTextures();
            for (auto &f : m_frames) {
                SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, m_w, m_h);
                if (!t) break;
                SDL_UpdateTexture(t, nullptr, f.data(), m_w * 4);
                SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
                m_tex.push_back(t);
            }
            if (m_tex.size() <= 1) { m_frames.clear(); }   // still image: pixels no longer needed
            else m_frames.clear();                          // GIF frames now live in textures
            m_ready = false;
            m_cur = 0;
            m_frameStart = msNow();
        }
        if (m_videoNew) {
            if (!m_videoTex) {
                m_videoTex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, m_w, m_h);
                if (m_videoTex) SDL_SetTextureScaleMode(m_videoTex, SDL_ScaleModeLinear);
            }
            if (m_videoTex) SDL_UpdateTexture(m_videoTex, nullptr, m_videoFrame.data(), m_w * 4);
            m_videoNew = false;
        }
    }
    if (m_kind == Video) tex = m_videoTex;
    else if (!m_tex.empty()) {
        if (m_tex.size() > 1) {
            u64 now = msNow();
            while (now - m_frameStart >= (u64)m_delays[m_cur % m_delays.size()]) {
                m_frameStart += m_delays[m_cur % m_delays.size()];
                m_cur = (m_cur + 1) % m_tex.size();
                if (now - m_frameStart > 2000) m_frameStart = now;
            }
        }
        tex = m_tex[m_cur];
    }
    if (!tex) return false;
    // cover fit
    float k = std::max((float)w / m_w, (float)h / m_h);
    int dw = (int)(m_w * k), dh = (int)(m_h * k);
    SDL_Rect dst{(w - dw) / 2, (h - dh) / 2, dw, dh};
    SDL_RenderCopy(r, tex, nullptr, &dst);
    return true;
}
