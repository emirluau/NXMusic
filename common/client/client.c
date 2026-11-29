#include "ytm/client.h"
#include <string.h>

static Service g_srv;
static bool    g_active;

// Atmosphere sm extension: AtmosphereHasService (cmd 65100). Lets us check for
// the service without blocking on an unregistered name.
static bool ytmcServiceRegistered(void) {
    u8 out = 0;
    SmServiceName name = smEncodeName(YTM_SERVICE_NAME);
    Result rc;
    // HOS 12+ sm only speaks TIPC; a CMIF request always fails there.
    if (hosversionAtLeast(12, 0, 0)) rc = tipcDispatchInOut(smGetServiceSessionTipc(), 65100, name, out);
    else rc = serviceDispatchInOut(smGetServiceSession(), 65100, name, out);
    return R_SUCCEEDED(rc) && out != 0;
}

Result ytmcInitialize(void) {
    if (g_active) return 0;
    if (!ytmcServiceRegistered()) return MAKERESULT(Module_Libnx, LibnxError_NotFound);

    Result rc = smGetService(&g_srv, YTM_SERVICE_NAME);
    if (R_SUCCEEDED(rc)) g_active = true;
    return rc;
}

void ytmcExit(void) {
    if (!g_active) return;
    serviceClose(&g_srv);
    g_active = false;
}

bool ytmcIsActive(void) { return g_active; }

Result ytmcLaunchSysmodule(void) {
    Result rc = pmshellInitialize();
    if (R_FAILED(rc)) return rc;
    NcmProgramLocation loc = { .program_id = YTM_SYSMODULE_TID, .storageID = NcmStorageId_None };
    u64 pid = 0;
    rc = pmshellLaunchProgram(0, &loc, &pid);
    pmshellExit();
    return rc;
}

#define CHECK() if (!g_active) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized)

static Result cmd0(u32 id) { CHECK(); return serviceDispatch(&g_srv, id); }
static Result cmdU32(u32 id, u32 v) { CHECK(); return serviceDispatchIn(&g_srv, id, v); }

Result ytmcGetVersion(u32 *out) { CHECK(); return serviceDispatchOut(&g_srv, YtmCmd_GetVersion, *out); }

Result ytmcGetStatus(YtmStatus *out) {
    CHECK();
    return serviceDispatch(&g_srv, YtmCmd_GetStatus,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { out, sizeof(*out) } });
}

Result ytmcSetQueue(const YtmTrack *tracks, u32 count, u32 start_index) {
    CHECK();
    return serviceDispatchIn(&g_srv, YtmCmd_SetQueue, start_index,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { tracks, count * sizeof(YtmTrack) } });
}

Result ytmcAppendQueue(const YtmTrack *tracks, u32 count) {
    CHECK();
    return serviceDispatch(&g_srv, YtmCmd_AppendQueue,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { tracks, count * sizeof(YtmTrack) } });
}

Result ytmcGetQueue(u32 offset, YtmTrack *out, u32 max, u32 *out_count) {
    CHECK();
    return serviceDispatchInOut(&g_srv, YtmCmd_GetQueue, offset, *out_count,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { out, max * sizeof(YtmTrack) } });
}

Result ytmcClearQueue(void)  { return cmd0(YtmCmd_ClearQueue); }

Result ytmcPlayPlaylist(const char *playlist_id) {
    CHECK();
    return serviceDispatch(&g_srv, YtmCmd_PlayPlaylist,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { playlist_id, strlen(playlist_id) } });
}
Result ytmcPlay(void)        { return cmd0(YtmCmd_Play); }
Result ytmcPause(void)       { return cmd0(YtmCmd_Pause); }
Result ytmcTogglePause(void) { return cmd0(YtmCmd_TogglePause); }
Result ytmcStop(void)        { return cmd0(YtmCmd_Stop); }
Result ytmcNext(void)        { return cmd0(YtmCmd_Next); }
Result ytmcPrev(void)        { return cmd0(YtmCmd_Prev); }
Result ytmcSeek(u32 ms)      { return cmdU32(YtmCmd_Seek, ms); }
Result ytmcJumpTo(u32 index) { return cmdU32(YtmCmd_JumpTo, index); }
Result ytmcSetShuffle(bool on) { return cmdU32(YtmCmd_SetShuffle, on ? 1 : 0); }
Result ytmcSetRepeat(u32 mode) { return cmdU32(YtmCmd_SetRepeat, mode); }
Result ytmcSetSleepTimer(u32 minutes) { return cmdU32(YtmCmd_SetSleepTimer, minutes); }
Result ytmcSetEffect(u32 index) { return cmdU32(YtmCmd_SetEffect, index); }
Result ytmcSetLiked(bool liked) { return cmdU32(YtmCmd_SetLiked, liked ? 1 : 0); }
Result ytmcSetSpeed(float speed) { CHECK(); return serviceDispatchIn(&g_srv, YtmCmd_SetSpeed, speed); }
Result ytmcRemoveFromQueue(u32 index) { CHECK(); YtmQueueEdit e = {0, index, 0}; return serviceDispatchIn(&g_srv, YtmCmd_EditQueue, e); }
Result ytmcMoveInQueue(u32 from, u32 to) { CHECK(); YtmQueueEdit e = {1, from, to}; return serviceDispatchIn(&g_srv, YtmCmd_EditQueue, e); }
Result ytmcReloadConfig(void) { return cmd0(YtmCmd_ReloadConfig); }
Result ytmcShutdown(void)    { return cmd0(YtmCmd_Shutdown); }

Result ytmcSetVolume(float volume) { CHECK(); return serviceDispatchIn(&g_srv, YtmCmd_SetVolume, volume); }
Result ytmcSetEq(const YtmEqConfig *eq) { CHECK(); return serviceDispatchIn(&g_srv, YtmCmd_SetEq, *eq); }
Result ytmcGetEq(YtmEqConfig *eq) { CHECK(); return serviceDispatchOut(&g_srv, YtmCmd_GetEq, *eq); }
Result ytmcGetSpectrum(YtmSpectrum *out) { CHECK(); return serviceDispatchOut(&g_srv, YtmCmd_GetSpectrum, *out); }
