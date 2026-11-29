// Thin libnx client for the "nxmsvc" background service.
#pragma once
#include "ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

Result ytmcInitialize(void);
void   ytmcExit(void);
bool   ytmcIsActive(void);

// Launches the sysmodule through pm:shell if it is not running yet.
Result ytmcLaunchSysmodule(void);

Result ytmcGetVersion(u32 *out);
Result ytmcGetStatus(YtmStatus *out);
Result ytmcSetQueue(const YtmTrack *tracks, u32 count, u32 start_index);
Result ytmcAppendQueue(const YtmTrack *tracks, u32 count);
Result ytmcGetQueue(u32 offset, YtmTrack *out, u32 max, u32 *out_count);
Result ytmcClearQueue(void);
// Ask the service to fetch a YouTube Music playlist and play it.
Result ytmcPlayPlaylist(const char *playlist_id);
Result ytmcPlay(void);
Result ytmcPause(void);
Result ytmcTogglePause(void);
Result ytmcStop(void);
Result ytmcNext(void);
Result ytmcPrev(void);
Result ytmcSeek(u32 ms);
Result ytmcJumpTo(u32 index);
Result ytmcSetVolume(float volume);
Result ytmcSetEq(const YtmEqConfig *eq);
Result ytmcGetEq(YtmEqConfig *eq);
Result ytmcGetSpectrum(YtmSpectrum *out);
Result ytmcSetShuffle(bool on);
Result ytmcSetRepeat(u32 mode);
Result ytmcSetSleepTimer(u32 minutes);
Result ytmcSetSpeed(float speed);
Result ytmcSetLiked(bool liked);
Result ytmcRemoveFromQueue(u32 index);
Result ytmcSetEffect(u32 index);
Result ytmcMoveInQueue(u32 from, u32 to);
Result ytmcReloadConfig(void);
Result ytmcShutdown(void);

#ifdef __cplusplus
}
#endif
