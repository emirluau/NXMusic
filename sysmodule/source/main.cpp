// nxmsvc - background music service for NXMusic.
// Runs as an Atmosphere sysmodule so playback continues while games or the
// HOME menu are in the foreground.
#include <switch.h>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include "ytm/config.hpp"
#include "ytm/http.hpp"
#include "player.hpp"
#include "notify.hpp"
#include "ytm/embedded_art.hpp"
#include "ipc_server.hpp"
#include <string>
#include <cstdio>

extern "C" {
u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;
Result g_sockRc = 0;

// Sysmodules have no heap by default: provide our own.
#define INNER_HEAP_SIZE 0xA00000   // 10 MiB (curl+mbedTLS, JSON, ring buffer)
size_t nx_inner_heap_size = INNER_HEAP_SIZE;
char   nx_inner_heap[INNER_HEAP_SIZE];

void __libnx_init_time(void);

void __libnx_initheap(void) {
    extern char *fake_heap_start;
    extern char *fake_heap_end;
    fake_heap_start = nx_inner_heap;
    fake_heap_end = nx_inner_heap + nx_inner_heap_size;
}

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    if (hosversionGet() == 0) {
        if (R_SUCCEEDED(setsysInitialize())) {
            SetSysFirmwareVersion fw;
            if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
                hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
            setsysExit();
        }
    }

    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    fsdevMountSdmc();

    timeInitialize();
    __libnx_init_time();

    static const SocketInitConfig sockCfg = {
        .tcp_tx_buf_size = 0x8000,
        .tcp_rx_buf_size = 0x20000,
        .tcp_tx_buf_max_size = 0x20000,
        .tcp_rx_buf_max_size = 0x40000,
        .udp_tx_buf_size = 0x2400,
        .udp_rx_buf_size = 0xA500,
        .sb_efficiency = 4,
        .num_bsd_sessions = 3,
        .bsd_service_type = BsdServiceType_Auto,
    };
    // At boot2 the bsd service may not be ready yet; keep trying (~10 s).
    for (int i = 0; i < 50 && R_FAILED(g_sockRc = socketInitialize(&sockCfg)); i++) svcSleepThread(200'000'000ULL);

    rc = audoutInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
}

void __appExit(void) {
    audoutExit();
    socketExit();
    timeExit();
    fsdevUnmountAll();
    fsExit();
    smExit();
}
}

// Keeps a small JPEG of the current track's cover on the SD card so the Tesla
// overlay (which has no network stack of its own) can show it.
namespace {
Thread g_coverThread;
volatile bool g_coverRun = true;

std::string smallThumb(std::string url) {
    if (url.find("googleusercontent.com") != std::string::npos || url.find("ggpht.com") != std::string::npos) {
        size_t eq = url.rfind('=');
        if (eq != std::string::npos && eq > url.rfind('/')) url = url.substr(0, eq);
        return url + "=w120-h120-l90-rj";
    }
    for (const char *big : {"maxresdefault", "sddefault", "hqdefault", "hq720"}) {
        size_t p = url.find(big);
        if (p != std::string::npos) { url.replace(p, strlen(big), "mqdefault"); break; }
    }
    return url;
}

void coverLoop(void *arg) {
    Player *player = (Player *)arg;
    std::string last;
    std::string jpg = std::string(ytm::kConfigDir) + "/cover.jpg";
    std::string txt = std::string(ytm::kConfigDir) + "/cover.txt";
    std::string lastKey;
    while (g_coverRun) {
        svcSleepThread(700'000'000ULL);
        YtmStatus s{};
        player->getStatus(s);
        // New song started: Ultrahand toast (with the cover once it is here).
        std::string key = std::string(s.track.id) + "|" + s.track.title;
        if (s.queue_index >= 0 && s.track.title[0] && key != lastKey && s.state == YtmState_Playing) {
            lastKey = key;
            if (player->notifyEnabled()) {
                std::string img;
                std::string th = s.track.thumb;
                if (th.rfind("http", 0) == 0) {
                    ytm::http::Request rq;
                    rq.url = smallThumb(th);
                    rq.timeoutSec = 8;
                    auto rs = ytm::http::perform(rq);
                    if (rs.ok() && rs.body.size() < 512 * 1024) img = std::move(rs.body);
                } else if (ytm::isAudioPath(th)) {
                    ytm::readEmbeddedArt(th, img);
                }
                notifyNowPlaying(s.track.title, s.track.artist, img);
            }
        }
        std::string thumb = s.track.thumb;
        if (thumb.empty() || thumb == last) continue;
        if (thumb.rfind("http", 0) != 0) {
            // Local song: embedded picture, or a cover image file next to it.
            last = thumb;
            std::string img;
            if (ytm::isAudioPath(thumb)) ytm::readEmbeddedArt(thumb, img);
            else if (FILE *lf = fopen(thumb.c_str(), "rb")) {
                char b[16384]; size_t n;
                while ((n = fread(b, 1, sizeof(b), lf)) > 0 && img.size() < 2 * 1024 * 1024) img.append(b, n);
                fclose(lf);
            }
            if (img.empty() || img.size() > 2 * 1024 * 1024) continue;
            if (FILE *f = fopen(jpg.c_str(), "wb")) { fwrite(img.data(), 1, img.size(), f); fclose(f); }
            if (FILE *f = fopen(txt.c_str(), "wb")) { fwrite(thumb.data(), 1, thumb.size(), f); fclose(f); }
            continue;
        }
        last = thumb;
        ytm::http::Request req;
        req.url = smallThumb(thumb);
        req.timeoutSec = 10;
        auto resp = ytm::http::perform(req);
        if (!resp.ok() || resp.body.size() > 512 * 1024) continue;
        FILE *f = fopen(jpg.c_str(), "wb");
        if (!f) continue;
        fwrite(resp.body.data(), 1, resp.body.size(), f);
        fclose(f);
        f = fopen(txt.c_str(), "wb");
        if (f) { fwrite(thumb.data(), 1, thumb.size(), f); fclose(f); }
    }
}

} // namespace

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    ytm::ensureDirs();
    ytm::logf("nxmsvc starting (socket rc=0x%x)", g_sockRc);
    srand((unsigned)time(nullptr));
    ytm::http::globalInit();

    Player player;
    if (!player.start()) {
        ytm::logf("player thread failed to start");
        return 1;
    }
    bool cover = R_SUCCEEDED(threadCreate(&g_coverThread, coverLoop, &player, nullptr, 0x10000, 0x3B, -2)) &&
                 R_SUCCEEDED(threadStart(&g_coverThread));
    runIpcServer(player);
    if (cover) {
        g_coverRun = false;
        threadWaitForExit(&g_coverThread);
        threadClose(&g_coverThread);
    }
    player.shutdown();

    ytm::http::globalExit();
    ytm::logf("nxmsvc stopped");
    return 0;
}
