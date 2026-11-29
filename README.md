<p align="center">
  <img src="docs/images/banner.png" alt="NXMusic — A Nintendo Switch Music Player">
</p>

NXMusic is a homebrew music player for the Nintendo Switch. It streams from **YouTube Music**, plays your **Spotify** playlists, and plays the songs on your SD card. Music keeps playing in the background while you play games or browse the HOME menu, and you control it from a **Tesla/Ultrahand overlay** without leaving your game.

<p align="center">
  <img src="docs/images/home.jpg" alt="NXMusic home screen" width="800">
</p>

## How it works

NXMusic has three parts that work together:

| Part | File | What it does |
|---|---|---|
| **App** | `switch/nxmusic/nxmusic.nro` | The full-screen player: browse, search, library, lyrics, settings. Launched from the Homebrew Menu. |
| **Background service** | `atmosphere/contents/420000000000594D/exefs.nsp` | An Atmosphère sysmodule that does the actual streaming, decoding and audio output. It starts at boot and keeps playing after you close the app. |
| **Overlay** | `switch/.overlays/nxmusic.ovl` | A Tesla/Ultrahand overlay to control playback from inside any game. |

The app and the overlay are remotes: they send commands to the service over IPC.

## Features

**Playback**
- Streams from YouTube Music without an account. Signing in unlocks your library, likes and personal mixes.
- Plays local files from `sdmc:/music` (MP3, FLAC, WAV, Opus, WebM) with their tags and embedded cover art. Browse them by song, or open **SD card → Browse** for folders, artists and albums.
- Downloads songs and whole playlists for offline listening, in high quality or data-saver quality. When the connection drops, an **Offline** badge appears and it skips to songs that play offline.
- Crossfade between songs (1–12 s) and gapless playback.
- Playback speed from 0.5× to 2.0× that keeps the pitch the same, which is handy for podcasts.
- 10-band equalizer with presets, repeat, auto-radio when the queue ends.
- Smart shuffle that avoids playing the same artist twice in a row.
- Volume normalization: loud songs are turned down so every song plays at a similar volume.
- Sound effects: lo-fi, reverb, delay, pitch, chorus, deep voice, chipmunk, robot, auto-tune, 8D audio, vaporwave, telephone, underwater and karaoke (vocal remover), with adjustable strength.
- Edit the queue: play a song next, move it up or down, or remove it.
- Sleep timer, and the music pauses when headphones are unplugged.
- Parental mode hides songs marked explicit, videos and podcasts, with an optional PIN to turn it off.

**Library**

<p align="center">
  <img src="docs/images/playlist.jpg" alt="A playlist on the console with its cover collage and edit button" width="800">
</p>

- Your YouTube Music playlists, albums and artists.
- Your Spotify playlists and liked songs. They play from YouTube Music, and every match is remembered, so a song is only looked up once.
- Your own playlists, saved on the SD card. They also appear under **Library → Playlists**. Import and export them as M3U files (`sdmc:/music/playlists`).
- Edit a playlist with the ✎ button on its page: name, description, cover and song order.
- Share a song: a QR code opens it in YouTube Music on your phone.
- Playlists on the SD card get a cover made from their first four songs.
- A ♥ button that adds the current song to **Favorites**. When you are signed in to YouTube Music it also likes the song there.

**Interface**

<p align="center">
  <img src="docs/images/nowplaying.jpg" alt="Full-screen player with synced lyrics" width="800">
</p>

<p align="center">
  <img src="docs/images/settings.jpg" alt="Settings with a video background" width="800">
</p>

- Synced lyrics from [LRCLIB](https://lrclib.net), falling back to YouTube Music's own lyrics, with an adjustable offset.
- Full-screen player with audio visualizers.
- Dark, light and OLED themes, accent colours (or one taken from the cover of the playing song), image and video backgrounds, adjustable UI scale (also in the full-screen player).
- English, Turkish, German and Spanish.
- Touch screen and controller support.
- "Now playing" toasts through Ultrahand.
- In-app updates from GitHub releases.
- **Settings → System → Report a bug** saves a report (version, settings, log without sign-in details) and shows a QR code that opens a new GitHub issue.
- If the app crashes, the next start offers to make a bug report with the crash details.

**Overlay**

<p align="center">
  <img src="docs/images/overlay.jpg" alt="NXMusic overlay over a game" width="800">
</p>

- Cover, title, artist, and a seek bar you can drag.
- Play/pause, next, previous, add to Favorites.
- Your playlists (local, Spotify, YouTube Music) and the queue.
- Volume, shuffle, repeat, equalizer preset, sound effect, speed, sleep timer.
- Shortcuts: **ZR** next, **ZL** previous, **Y** play/pause.

## Requirements

- A Nintendo Switch running **custom firmware (Atmosphère)**.
- The **Homebrew Menu** (hbmenu), to launch the app.
- **Tesla Menu** or **Ultrahand Overlay** (with nx-ovlloader), to use the overlay. This is optional.
- An internet connection, for streaming.
- Optional: a YouTube Music account and/or a Spotify account.

> The Spotify sign-in uses the Switch web browser. That only works when the Homebrew Menu runs in **full application mode** (hold **R** while starting a game, then open the Homebrew Menu). This is only needed once, when you sign in.

## Installation

1. Download `nxmusic.zip` from the [Releases](../../releases) page.
2. Extract it to the **root** of your SD card, merging it with the folders already there.
3. Restart the console. The background service starts at boot.
4. Open **NXMusic** from the Homebrew Menu. A short setup wizard walks you through language, theme, YouTube Music and Spotify. You can skip every account step.

NXMusic looks for new versions each time it starts and asks before installing one. See [Updating](#updating).

Optionally, put curl's [`cacert.pem`](https://curl.se/docs/caextract.html) at `sdmc:/config/nxmusic/cacert.pem` to turn on HTTPS certificate checks.

### SD card layout

```
SD:/
├── atmosphere/contents/420000000000594D/   background service (exefs.nsp, flags/boot2.flag)
├── switch/nxmusic/nxmusic.nro              the app
├── switch/.overlays/nxmusic.ovl            the overlay
├── config/nxmusic/                         settings, sign-in files, playlists, logs
└── music/                                  your own music files
```

## Updating

### From the app
1. NXMusic checks for updates by itself each time it starts and shows a box when a new version is available (you can turn this off under **Settings → System**). You can also check by hand with **Settings → System → Check for updates**.
2. Choose **See what's new** to read the release notes, then **Download and install**.
3. The app downloads the release, updates the app, the background service and the overlay, and then closes itself. Open it again from the Homebrew Menu to use the new version.

Your settings, sign-in files, playlists and music are kept. By default the app checks this repository; you can change it under **Settings → System → Update source**.

**Update channel** (Settings → System): **Stable** only offers regular releases. **Nightly** also offers pre-releases built from the `nightly` branch, with the newest fixes and features before they reach a stable release.

### Manually
1. Download the latest `nxmusic.zip` from the [Releases](../../releases) page.
2. Extract it to the root of your SD card and overwrite the existing files. Your `config/nxmusic/` folder and `music/` folder are not touched.
3. Restart the console so the new background service is loaded.

## Controls

The screen has four areas: the **sidebar** on the left, the **top bar** (back, search, player, settings, account), the **content** in the middle and the **player bar** at the bottom. The bottom line of the screen always shows the buttons you can use right now.

**Moving around**

| Button | What it does |
|---|---|
| D-pad / left stick | Move the focus. Pressing past the edge of the content moves to the sidebar, the top bar or the player bar. |
| Right stick ← ↑ → ↓ | Jump straight to the sidebar, the top bar, the content or the player bar. |
| **A** | Open or select. |
| **B** | Go back. On the first page it moves to the sidebar; in the sidebar it asks to exit. |
| **Y** | Options for the focused song, album or playlist (play next, add to queue, add to playlist, download...). |
| **X** | Refresh the page. |
| **L** / **R** | Switch tabs (chips) on a page, or the library tabs in the sidebar. |
| **ZR** | Open search on pages that have it. |
| Touch screen | Tap anything, including the button hints at the bottom of the screen. Drag to scroll pages, lists, lyrics and the queue; swipe a row of cards sideways. |

**Playback (from any screen)**

| Button | What it does |
|---|---|
| **ZL** / **ZR** | Previous / next song. |
| Click the right stick (**RS**) | Play / pause. |
| **+** | Open or close the full-screen player. |
| **−** | Turn the screen off (music keeps playing). Press any button to turn it back on. |

**Full-screen player**

| Button | What it does |
|---|---|
| **A** | Play / pause. |
| **Y** | Switch between lyrics and the queue. |
| **L** / **R** | Seek 10 seconds back / forward. |
| D-pad ← / → | Previous / next song. |
| D-pad ↑ / ↓ | Scroll the lyrics. |
| **X** | Shuffle on / off. |
| Right stick ← / → | Change the visualizer. |
| Tap a lyric line | Jump to that part of the song. |

**Queue (press Y in the player)**

Press **A** on a song to play it now, play it next, move it, or remove it. When moving a song, use ↑ / ↓ to carry it and **A** to drop it.

**Settings**

Settings are split into tabs (Appearance, Playback, Lyrics & visuals, Downloads & files, Accounts, System); switch tabs with **L** / **R**. Use ↑ / ↓ to choose a setting, ← / → to change its value, and **A** to open it or flip a switch. In the equalizer, ← / → picks a band, ↑ / ↓ changes it, **L** / **R** switches presets, **X** resets it and **Y** turns it on or off.

The overlay has its own shortcuts, listed under [Features](#features).

## Accounts

Signing in is optional. Search and playback work without an account.

<p align="center">
  <img src="docs/images/setup-signin.jpg" alt="YouTube Music sign-in step of the setup wizard" width="800">
</p>

### YouTube Music

NXMusic signs in with the cookies of a browser session. You can add them from the setup wizard or later from **Settings → Accounts → YouTube Music → Set up sign-in**.

**1. Export your cookies**
1. On a PC, open a private/incognito window and sign in at <https://music.youtube.com>.
2. Install the free **Get cookies.txt LOCALLY** extension (Chrome, Edge or Firefox).
3. With music.youtube.com open, click the extension and **Export** in Netscape format.
4. Close the private window **without signing out**. Signing out invalidates the cookies.

**2. Get the file onto the console.** Use one of these:
- **Send cookies from your phone or PC:** the console shows a QR code. Scan it with a device on the same Wi-Fi and upload `cookies.txt`, or paste its contents. The upload page only works while that screen is open.
- **Copy cookies.txt to the SD card:** save the file as `SD:/config/nxmusic/cookies.txt`.

To sign out, use **Settings → Accounts → YouTube Music → Sign out**. This deletes the cookies.

> ⚠️ `cookies.txt` gives full access to your Google account. Never share it. If you lose your SD card, sign out of all sessions in your Google account.

### Spotify

<p align="center">
  <img src="docs/images/setup-spotify.jpg" alt="Spotify step of the setup wizard" width="800">
</p>

Spotify does not allow its audio to be played on the Switch. NXMusic **reads your playlists and liked songs from Spotify** and plays each song from YouTube Music, matched by title, artist and length.

1. Go to the [Spotify Developer Dashboard](https://developer.spotify.com/dashboard) and choose **Create app**.
   - Under *Which API/SDKs are you planning to use*, tick only **Web API**.
   - Set the **Redirect URI** to `http://127.0.0.1:8888/callback`.
2. Under **User Management**, add the email of your Spotify account. Apps in development mode need this.
3. In NXMusic, open the Spotify step of the setup wizard or **Settings → Accounts → Spotify**, choose **Set Spotify Client ID**, and enter the app's Client ID. No client secret is needed, because NXMusic uses PKCE.
4. Choose **Sign in on this console** and sign in in the web browser that opens (full application mode is required, see [Requirements](#requirements)).
5. Your playlists appear under the **Spotify** chip in the library, and in the overlay.

Only playlists you created or follow are available. Spotify does not give new developer apps access to its algorithmic playlists, such as Discover Weekly.

## Building

You need [devkitPro](https://devkitpro.org/wiki/Getting_Started) with devkitA64, libnx and these portlibs:

```bash
sudo dkp-pacman -S switch-dev switch-curl switch-mbedtls switch-sdl2 switch-sdl2_ttf switch-sdl2_image switch-libopus switch-opusfile switch-ffmpeg
```

Then build everything:

```bash
export DEVKITPRO=/opt/devkitpro
```
```bash
make
```

This builds the app, the service and the overlay. It then lays them out like an SD card in `dist/` and packs them into `nxmusic.zip`.

You can also build the parts one at a time:

```bash
make app
```
```bash
make sysmodule
```
```bash
make overlay
```

The app links ffmpeg for video backgrounds. If `ffmpeg` is in a different devkitPro install, point `APP_DEVKITPRO` at it.

**Publishing a release that the in-app updater can find:**
1. Raise `APP_VERSION` in `app/Makefile`, for example `0.2.0`.
2. Run `make`.
3. Create a GitHub release tagged `v0.2.0`, and attach `nxmusic.zip`.

## Credits

- [libnx](https://github.com/switchbrew/libnx) and [devkitPro](https://devkitpro.org): Switch homebrew toolchain
- [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere): custom firmware and sysmodule support
- [libtesla](https://github.com/WerWolv/libtesla) and [Ultrahand Overlay](https://github.com/ppkantorski/Ultrahand-Overlay): overlay framework
- [yt-dlp](https://github.com/yt-dlp/yt-dlp): the stream resolving approach is ported from its research
- [LRCLIB](https://lrclib.net): synced lyrics
- [SDL2](https://www.libsdl.org), SDL2_ttf, SDL2_image: graphics
- [curl](https://curl.se) and [Mbed TLS](https://github.com/Mbed-TLS/mbedtls): networking
- [Opus](https://opus-codec.org), [dr_libs](https://github.com/mackron/dr_libs) (MP3, FLAC, WAV), [FFmpeg](https://ffmpeg.org): decoding
- [nlohmann/json](https://github.com/nlohmann/json): JSON (MIT)
- [stb](https://github.com/nothings/stb): image and font helpers
- [Lucide](https://lucide.dev): icons (ISC, `third_party/lucide/LICENSE`)
- [QR Code generator](https://github.com/nayuki/QR-Code-generator) by Project Nayuki: QR codes (MIT)

## License

NXMusic is free software, released under the [GNU General Public License v3.0 or later](LICENSE). You can use, change and share it; if you distribute a modified version, you must release its source code under the same license.

The overlay uses libtesla (GPL-2.0-or-later) and the app links FFmpeg built with GPL options, which is why NXMusic uses the GPL. Third-party code keeps its own license, for example Lucide icons under ISC (`third_party/lucide/LICENSE`).

NXMusic is not affiliated with Google, YouTube, Spotify or Nintendo. All trademarks belong to their owners.
