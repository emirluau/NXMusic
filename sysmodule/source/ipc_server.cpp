// Minimal CMIF server on top of libnx's HIPC helpers.
#include "ipc_server.hpp"
#include "ytm/config.hpp"
#include <cstring>
#include <vector>

namespace {

constexpr int kMaxSessions = 8;

struct Request {
    u32 cmd;
    const u8 *in;
    size_t inSize;
    void *sendBuf; size_t sendSize;
    void *recvBuf; size_t recvSize;
};

template <typename T>
bool getIn(const Request &r, T &out) {
    if (r.inSize < sizeof(T)) return false;
    memcpy(&out, r.in, sizeof(T));
    return true;
}

void writeResponse(Result rc, const void *out, size_t outSize) {
    void *base = armGetTls();
    // Data words: alignment padding (up to 16 bytes) + header + payload.
    u32 words = (u32)((16 + sizeof(CmifOutHeader) + outSize + 3) / 4);
    HipcRequest hipc = hipcMakeRequestInline(base, .type = CmifCommandType_Invalid, .num_data_words = words);
    CmifOutHeader *hdr = (CmifOutHeader *)cmifGetAlignedDataStart(hipc.data_words, base);
    hdr->magic = CMIF_OUT_HEADER_MAGIC;
    hdr->version = 0;
    hdr->result = rc;
    hdr->token = 0;
    if (outSize) memcpy((u8 *)hdr + sizeof(CmifOutHeader), out, outSize);
}

Result dispatch(Player &p, const Request &r, std::vector<u8> &out, bool &quit) {
    switch (r.cmd) {
    case YtmCmd_GetVersion: {
        u32 v = YTM_IPC_VERSION;
        out.assign((u8 *)&v, (u8 *)&v + 4);
        return 0;
    }
    case YtmCmd_GetStatus: {
        if (!r.recvBuf || r.recvSize < sizeof(YtmStatus)) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        YtmStatus s;
        p.getStatus(s);
        p.touchApp();
        memcpy(r.recvBuf, &s, sizeof(s));
        return 0;
    }
    case YtmCmd_SetQueue: {
        u32 start = 0;
        getIn(r, start);
        if (!r.sendBuf && r.sendSize) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        p.setQueue((const YtmTrack *)r.sendBuf, (u32)(r.sendSize / sizeof(YtmTrack)), start);
        return 0;
    }
    case YtmCmd_AppendQueue:
        if (r.sendBuf) p.appendQueue((const YtmTrack *)r.sendBuf, (u32)(r.sendSize / sizeof(YtmTrack)));
        return 0;
    case YtmCmd_GetQueue: {
        u32 offset = 0;
        getIn(r, offset);
        u32 n = r.recvBuf ? p.getQueue(offset, (YtmTrack *)r.recvBuf, (u32)(r.recvSize / sizeof(YtmTrack))) : 0;
        out.assign((u8 *)&n, (u8 *)&n + 4);
        return 0;
    }
    case YtmCmd_ClearQueue: p.clearQueue(); return 0;
    case YtmCmd_PlayPlaylist: {
        if (!r.sendBuf || !r.sendSize || r.sendSize > 256) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        p.playPlaylist(std::string((const char *)r.sendBuf, r.sendSize));
        return 0;
    }
    case YtmCmd_Play: p.play(); return 0;
    case YtmCmd_Pause: p.pause(); return 0;
    case YtmCmd_TogglePause: p.togglePause(); return 0;
    case YtmCmd_Stop: p.stop(); return 0;
    case YtmCmd_Next: p.next(); return 0;
    case YtmCmd_Prev: p.prev(); return 0;
    case YtmCmd_Seek: { u32 ms = 0; getIn(r, ms); p.seek(ms); return 0; }
    case YtmCmd_SetSleepTimer: { u32 m = 0; getIn(r, m); p.setSleepTimer(m); return 0; }
    case YtmCmd_SetSpeed: { float v = 1; getIn(r, v); p.setSpeed(v); return 0; }
    case YtmCmd_SetEffect: { u32 v = 0; getIn(r, v); p.setEffect(v); return 0; }
    case YtmCmd_SetLiked: { u32 v = 0; getIn(r, v); p.setLiked(v != 0); return 0; }
    case YtmCmd_EditQueue: { YtmQueueEdit e{}; if (!getIn(r, e)) return MAKERESULT(Module_Libnx, LibnxError_BadInput); return p.editQueue(e.op, e.from, e.to) ? 0 : MAKERESULT(Module_Libnx, LibnxError_BadInput); }
    case YtmCmd_JumpTo: { u32 i = 0; getIn(r, i); p.jumpTo(i); return 0; }
    case YtmCmd_SetVolume: { float v = 1; getIn(r, v); p.setVolume(v); return 0; }
    case YtmCmd_SetEq: { YtmEqConfig e{}; if (!getIn(r, e)) return MAKERESULT(Module_Libnx, LibnxError_BadInput); p.setEq(e); return 0; }
    case YtmCmd_GetSpectrum: { YtmSpectrum s = p.getSpectrum(); out.assign((u8 *)&s, (u8 *)&s + sizeof(s)); return 0; }
    case YtmCmd_GetEq: { YtmEqConfig e = p.getEq(); out.assign((u8 *)&e, (u8 *)&e + sizeof(e)); return 0; }
    case YtmCmd_SetShuffle: { u32 v = 0; getIn(r, v); p.setShuffle(v != 0); return 0; }
    case YtmCmd_SetRepeat: { u32 v = 0; getIn(r, v); p.setRepeat(v); return 0; }
    case YtmCmd_ReloadConfig: p.reloadConfig(); return 0;
    case YtmCmd_Shutdown: quit = true; return 0;
    default: return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    }
}

} // namespace

void runIpcServer(Player &player) {
    Handle server;
    Result rc = smRegisterService(&server, smEncodeName(YTM_SERVICE_NAME), false, kMaxSessions);
    if (R_FAILED(rc)) { ytm::logf("smRegisterService failed: 0x%x", rc); return; }

    std::vector<Handle> handles{server};
    Handle replyTarget = INVALID_HANDLE;
    bool quit = false;

    while (!quit) {
        s32 idx = -1;
        rc = svcReplyAndReceive(&idx, handles.data(), (s32)handles.size(), replyTarget, UINT64_MAX);
        replyTarget = INVALID_HANDLE;

        if (R_FAILED(rc)) {
            // 0xf601 = session closed by the client.
            if (idx > 0 && idx < (s32)handles.size()) {
                svcCloseHandle(handles[idx]);
                handles.erase(handles.begin() + idx);
            }
            continue;
        }

        if (idx == 0) {
            Handle session;
            if (R_SUCCEEDED(svcAcceptSession(&session, server))) {
                if ((int)handles.size() < kMaxSessions + 1) handles.push_back(session);
                else svcCloseHandle(session);
            }
            continue;
        }

        void *base = armGetTls();
        HipcParsedRequest req = hipcParseRequest(base);

        if (req.meta.type == CmifCommandType_Close) {
            svcCloseHandle(handles[idx]);
            handles.erase(handles.begin() + idx);
            continue;
        }

        if (req.meta.type != CmifCommandType_Request && req.meta.type != CmifCommandType_RequestWithContext) {
            writeResponse(MAKERESULT(Module_Libnx, LibnxError_NotFound), nullptr, 0);
            replyTarget = handles[idx];
            continue;
        }

        CmifInHeader *hdr = (CmifInHeader *)cmifGetAlignedDataStart(req.data.data_words, base);
        Request r{};
        r.cmd = hdr->command_id;
        r.in = (const u8 *)hdr + sizeof(CmifInHeader);
        size_t dataBytes = req.meta.num_data_words * 4;
        size_t used = (size_t)((u8 *)r.in - (u8 *)req.data.data_words);
        r.inSize = dataBytes > used ? dataBytes - used : 0;
        if (req.meta.num_send_buffers > 0) {
            r.sendBuf = hipcGetBufferAddress(&req.data.send_buffers[0]);
            r.sendSize = hipcGetBufferSize(&req.data.send_buffers[0]);
        }
        if (req.meta.num_recv_buffers > 0) {
            r.recvBuf = hipcGetBufferAddress(&req.data.recv_buffers[0]);
            r.recvSize = hipcGetBufferSize(&req.data.recv_buffers[0]);
        }

        // Copy the raw input out of TLS before handlers run (responses overwrite TLS).
        u8 inCopy[sizeof(YtmEqConfig) + 16];
        size_t copyLen = std::min(r.inSize, sizeof(inCopy));
        memcpy(inCopy, r.in, copyLen);
        r.in = inCopy;
        r.inSize = copyLen;

        std::vector<u8> out;
        Result res = dispatch(player, r, out, quit);
        writeResponse(res, out.data(), out.size());
        replyTarget = handles[idx];
    }

    // Send the last reply (for Shutdown) then tear down.
    if (replyTarget != INVALID_HANDLE) {
        s32 idx;
        svcReplyAndReceive(&idx, &replyTarget, 0, replyTarget, 0);
    }
    for (size_t i = 1; i < handles.size(); i++) svcCloseHandle(handles[i]);
    svcCloseHandle(server);
    smUnregisterService(smEncodeName(YTM_SERVICE_NAME));
}
