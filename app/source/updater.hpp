// In-app updates from GitHub releases. The release must carry the zip that
// `make` builds (nxmusic.zip, laid out like the root of the SD card).
#pragma once
#include <string>

namespace updater {

struct Release {
    bool prerelease = false;
    std::string tag, version, zipUrl, error;
    std::string notes;          // release description (Markdown)
    bool newer = false;
};

void setNroPath(const char *argv0);            // from main()
int  compareVersions(const std::string &a, const std::string &b);   // <0, 0, >0
// GitHub "owner/repo" (also accepts a github.com URL). Network.
// nightly: also consider pre-releases (the newest version wins).
Release checkLatest(const std::string &repo, const std::string &current, bool nightly = false);
// Downloads and installs the zip. The app's own .nro is written next to it
// as .nro.new and swapped in by applyPending() when the app exits.
bool install(const Release &r, std::string &err, int *filesWritten = nullptr);
void applyPending();                           // after romfsExit()
// At startup: if a downloaded .nro is waiting, swap it in and ask hbloader to
// start it instead. Returns true when the caller should exit right away.
bool applyPendingAndRelaunch();

} // namespace updater
