// NXMusic - YouTube Music client for Nintendo Switch homebrew.
#include <switch.h>
#include "app.hpp"
#include "ytm/config.hpp"
#include "updater.hpp"
#include "crash.hpp"

int main(int argc, char **argv) {
    updater::setNroPath(argc > 0 ? argv[0] : nullptr);
    // A downloaded update is waiting (the app was closed from HOME, so the
    // swap at exit never ran): install it and restart into the new version.
    if (updater::applyPendingAndRelaunch()) return 0;
    crash::install();
    romfsInit();
    // Bigger socket buffers than the default: thumbnails + API calls in parallel.
    // Slightly bigger receive buffers than the default. If the bsd service
    // refuses them (applet memory limits, other homebrew holding sessions),
    // fall back to the stock config; without sockets even DNS fails
    // ("Couldn't resolve host name").
    SocketInitConfig sock = *socketGetDefaultInitConfig();
    sock.tcp_rx_buf_size = 0x20000;
    sock.tcp_rx_buf_max_size = 0x80000;
    sock.num_bsd_sessions = 4;
    Result src = socketInitialize(&sock);
    if (R_FAILED(src)) src = socketInitializeDefault();
    ytm::ensureDirs();
    if (R_FAILED(src)) ytm::logf("app: socketInitialize failed: 0x%x", src);
    plInitialize(PlServiceType_User);
    psmInitialize();
    nifmInitialize(NifmServiceType_User);

    {
        App app;
        if (app.init()) app.run();
        app.shutdown();
    }

    nifmExit();
    psmExit();
    plExit();
    socketExit();
    romfsExit();
    updater::applyPending();   // swap in a downloaded nxmusic.nro
    return 0;
}
