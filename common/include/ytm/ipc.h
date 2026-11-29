// Shared IPC protocol between the NRO app, the Tesla overlay and the
// background sysmodule ("nxmsvc"). Plain C so every component can use it.
#pragma once
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define YTM_SERVICE_NAME   "nxmsvc"
#define YTM_SYSMODULE_TID  0x420000000000594DULL
#define YTM_IPC_VERSION    1
#define YTM_EQ_BANDS       10
#define YTM_QUEUE_MAX      500

typedef enum {
    YtmCmd_GetVersion   = 0,
    YtmCmd_GetStatus    = 1,   // out buffer: YtmStatus
    YtmCmd_SetQueue     = 2,   // in buffer: YtmTrack[], in raw: u32 start_index
    YtmCmd_AppendQueue  = 3,   // in buffer: YtmTrack[]
    YtmCmd_Play         = 4,
    YtmCmd_Pause        = 5,
    YtmCmd_TogglePause  = 6,
    YtmCmd_Stop         = 7,
    YtmCmd_Next         = 8,
    YtmCmd_Prev         = 9,
    YtmCmd_Seek         = 10,  // in raw: u32 ms
    YtmCmd_SetVolume    = 11,  // in raw: float 0..1 (1 = 100%)
    YtmCmd_SetEq        = 12,  // in raw: YtmEqConfig
    YtmCmd_SetShuffle   = 13,  // in raw: u32
    YtmCmd_SetRepeat    = 14,  // in raw: u32 (YtmRepeat)
    YtmCmd_JumpTo       = 15,  // in raw: u32 queue index
    YtmCmd_GetQueue     = 16,  // in raw: u32 offset; out buffer: YtmTrack[]; out raw: u32 count
    YtmCmd_ReloadConfig = 17,
    YtmCmd_ClearQueue   = 18,
    YtmCmd_GetEq        = 19,  // out raw: YtmEqConfig
    YtmCmd_PlayPlaylist = 20,  // in buffer: playlist id (UTF-8, no terminator needed)
    YtmCmd_GetSpectrum  = 21,  // out raw: YtmSpectrum
    YtmCmd_SetSleepTimer= 22,  // in raw: u32 minutes (0 = off)
    YtmCmd_SetSpeed     = 23,  // in raw: float 0.5..2.0
    YtmCmd_SetLiked     = 24,  // in raw: u32 (1 = like current song, 0 = unlike)
    YtmCmd_EditQueue    = 25,  // in raw: YtmQueueEdit
    YtmCmd_SetEffect    = 26,  // in raw: u32 index into ytm::kEffects
    YtmCmd_Shutdown     = 99,
} YtmCmd;

typedef enum {
    YtmState_Stopped   = 0,
    YtmState_Loading   = 1,
    YtmState_Playing   = 2,
    YtmState_Paused    = 3,
    YtmState_Error     = 4,
} YtmState;

typedef enum {
    YtmRepeat_Off = 0,
    YtmRepeat_All = 1,
    YtmRepeat_One = 2,
} YtmRepeat;

typedef enum {
    YtmSource_Stream = 0,   // id = YouTube videoId, resolved by the service
    YtmSource_Local  = 1,   // path = sdmc file (mp3/flac/wav/ogg/opus/webm)
} YtmSource;

typedef struct {
    char  id[16];        // videoId (stream) or empty
    char  title[112];
    char  artist[80];
    char  album[80];
    char  thumb[320];    // thumbnail URL or local jpg path
    char  path[256];     // local file path for YtmSource_Local
    u32   duration_ms;
    u8    source;        // YtmSource
    u8    reserved[3];
} YtmTrack;             // 872 bytes

typedef struct {
    u32 op;      // 0 = remove `from`, 1 = move `from` to `to`
    u32 from;
    u32 to;
} YtmQueueEdit;

typedef struct {
    u8    enabled;
    u8    reserved[3];
    float preamp_db;
    float gains_db[YTM_EQ_BANDS];   // 31,62,125,250,500,1k,2k,4k,8k,16k Hz
} YtmEqConfig;

#define YTM_SPECTRUM_BANDS 64
// Live spectrum of what is playing (log-spaced bands, 40 Hz .. 16 kHz).
typedef struct {
    u32 seq;                          // increments on every update
    u8  level;                        // overall loudness 0..255
    u8  reserved[3];
    u8  bands[YTM_SPECTRUM_BANDS];    // 0..255 (-60 dB .. 0 dB)
} YtmSpectrum;

typedef struct {
    u32      ipc_version;
    u32      state;          // YtmState
    u32      position_ms;
    u32      duration_ms;
    float    volume;
    u32      shuffle;
    u32      repeat;         // YtmRepeat
    s32      queue_index;
    u32      queue_length;
    u32      buffered_pct;   // network buffer fill 0..100
    u32      queue_revision; // increments whenever the queue changes
    YtmTrack track;          // current track
    char     error[128];
    u32      sleep_left_s;   // sleep timer: seconds until playback stops (0 = off)
    float    speed;          // playback speed (1 = normal)
    u32      liked;          // current song is in Favorites
    u32      effect;         // sound effect: index into ytm::kEffects (0 = off)
} YtmStatus;

#ifdef __cplusplus
}
#endif
