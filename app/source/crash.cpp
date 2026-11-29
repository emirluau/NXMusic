// Crash catcher: CPU exceptions (libnx exception handler) and uncaught C++
// exceptions write sdmc:/config/nxmusic/crash.txt. The next start offers to
// make a bug report with it (see App::update).
#include <switch.h>
#include <cstdio>
#include <ctime>
#include <exception>
#include "crash.hpp"
#include "ytm/config.hpp"

extern "C" {
alignas(16) u8 __nx_exception_stack[0x4000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
}

namespace {

const char *describe(u32 e) {
    switch (e) {
        case ThreadExceptionDesc_InstructionAbort: return "instruction abort";
        case ThreadExceptionDesc_MisalignedPC: return "misaligned PC";
        case ThreadExceptionDesc_MisalignedSP: return "misaligned SP";
        case ThreadExceptionDesc_SError: return "SError";
        case ThreadExceptionDesc_BadSVC: return "bad SVC";
        case ThreadExceptionDesc_Trap: return "trap";
        case ThreadExceptionDesc_Other: return "data abort / other";
        default: return "unknown";
    }
}

void writeHeader(FILE *f) {
    time_t t = time(nullptr);
    char when[32];
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&t));
    fprintf(f, "NXMusic v%s crashed at %s\n", APP_VERSION_STR, when);
}

void onTerminate() {
    if (FILE *f = fopen(crash::kFile, "w")) {
        writeHeader(f);
        const char *what = "unknown";
        try { if (auto e = std::current_exception()) std::rethrow_exception(e); }
        catch (const std::exception &ex) { what = ex.what(); }
        catch (...) {}
        fprintf(f, "Uncaught C++ exception: %s\n", what);
        fclose(f);
    }
    abort();
}

} // namespace

extern "C" void __libnx_exception_handler(ThreadExceptionDump *ctx) {
    if (FILE *f = fopen(crash::kFile, "w")) {
        writeHeader(f);
        u64 pc = ctx->pc.x, lr = ctx->lr.x;
        MemoryInfo mi{};
        u32 pi = 0;
        u64 base = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, pc))) base = mi.addr;
        fprintf(f, "Exception: %s (0x%x)\n", describe(ctx->error_desc), ctx->error_desc);
        fprintf(f, "PC: 0x%016lx (module +0x%lx)\nLR: 0x%016lx (+0x%lx)\nSP: 0x%016lx  FAR: 0x%016lx\n",
                pc, base ? pc - base : 0, lr, base && lr > base ? lr - base : 0, ctx->sp.x, ctx->far.x);
        for (int i = 0; i < 29; i++) fprintf(f, "X%-2d: 0x%016lx%s", i, ctx->cpu_gprs[i].x, i % 2 ? "\n" : "  ");
        fprintf(f, "\n");
        fclose(f);
    }
    // Returning lets the system handle the crash as usual.
}

namespace crash {

void install() { std::set_terminate(onTerminate); }

bool pending(std::string &text) {
    FILE *f = fopen(kFile, "r");
    if (!f) return false;
    char buf[512];
    text.clear();
    while (fgets(buf, sizeof(buf), f) && text.size() < 4000) text += buf;
    fclose(f);
    return true;
}

void archive() {
    remove(kLastFile);
    rename(kFile, kLastFile);
}

} // namespace crash
