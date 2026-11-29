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
- Streams from YouTube Music, no account needed. Signing in adds your library, likes and mixes.
- Plays your own music from `sdmc:/music` (MP3, FLAC, WAV, Opus, WebM), by song, folder, artist or album.
- Downloads songs and playlists for offline listening.
- Crossfade, gapless playback, speed control, 10-band equalizer, volume normalization and smart shuffle.
- Sound effects such as lo-fi, reverb, 8D audio, vaporwave and karaoke.
- Queue editing, sleep timer and a parental mode.

**Library**

<p align="center">
  <img src="docs/images/playlist.jpg" alt="A playlist on the console with its cover collage and edit button" width="800">
</p>

- Your YouTube Music playlists, albums and artists.
- Your Spotify playlists and liked songs, played from YouTube Music.
- Your own playlists on the SD card, with M3U import/export and an editor for name, description, cover and order.
- **Favorites** with the ♥ button, and song sharing with a QR code.

**Interface**

<p align="center">
  <img src="docs/images/nowplaying.jpg" alt="Full-screen player with synced lyrics" width="800">
</p>

<p align="center">
  <img src="docs/images/settings.jpg" alt="Settings with a video background" width="800">
</p>

- Synced lyrics from [LRCLIB](https://lrclib.net) and YouTube Music.
- Full-screen player with audio visualizers.
- Fully customizable look: themes, accent colours, image and video backgrounds, blur, dimming and interface size.
- Theme presets: save your look and switch between presets in **Settings → Appearance**.
- English, Turkish, German and Spanish.
- Touch screen and controller support.

**Overlay**

<p align="center">
  <img src="docs/images/overlay.jpg" alt="NXMusic overlay over a game" width="800">
</p>

- Now playing, seek bar, playback controls and Favorites.
- Your playlists and the queue.
- Volume, shuffle, repeat, equalizer, sound effects, speed and sleep timer.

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
NXMusic checks for updates when it starts and offers to install them. You can also use **Settings → System → Check for updates**. Your settings, playlists and music are kept.

Set **Settings → System → Update channel** to **Nightly** to also get pre-releases from the `nightly` branch.

### Manually
1. Download the latest `nxmusic.zip` from the [Releases](../../releases) page.
2. Extract it to the root of your SD card and overwrite the existing files.
3. Restart the console.

## Controls

The bottom line of the screen always shows the buttons you can use right now.

**Moving around**

| Button | What it does |
|---|---|
| D-pad / left stick | Move the focus. |
| Right stick ← ↑ → ↓ | Jump straight to the sidebar, the top bar, the content or the player bar. |
| **A** | Open or select. |
| **B** | Go back. |
| **Y** | Options for the focused item. |
| **X** | Refresh the page. |
| **L** / **R** | Switch tabs. |
| **ZR** | Open search on pages that have it. |
| Touch screen | Tap and drag to scroll. |

**Playback (from any screen)**

| Button | What it does |
|---|---|
| **ZL** / **ZR** | Previous / next song. |
| Click the right stick (**RS**) | Play / pause. |
| **+** | Open or close the full-screen player. |
| **−** | Turn the screen off. |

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

In the queue (**Y** in the player), press **A** on a song to play it now, play it next, move it or remove it.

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

Algorithmic playlists such as Discover Weekly are not available.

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

This builds everything into `dist/` and `nxmusic.zip`.

Single parts: `make app`, `make sysmodule`, `make overlay`.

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
