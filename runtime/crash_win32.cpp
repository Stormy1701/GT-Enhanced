// Crash report: when the game dies on an unhandled exception (an access
// violation in the runtime or in recompiled code), write what it was doing to
// gtrecomp.log and a small minidump (gtrecomp_crash.dmp) next to it, then tell
// the player which files to send. A recompiler error (rt_fatal) already logs
// itself; this covers the crashes that left nothing behind.
//
// The log section: version, exception, the executable on the PS1 side
// (GTOS / GTMENU / GTMAIN / GTEND), the frame, the guest registers (ra, sp:
// the recompiled code keeps them in g_cpu as it runs) and the host call stack
// as module+offset, each address inside the recompiled code also named by the
// nearest guest function (gtmain_80022da4 ...), so a report is readable
// without the matching build's symbols.
#ifdef _WIN32
#include "rt.h"
#include "gtversion.h"
#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <cstdio>
#include <vector>

void host_error_box(const char* msg);

namespace {

struct GuestFn { uintptr_t host; uint32_t addr; const char* mod; };
std::vector<GuestFn> g_fns;   // every recompiled function by host address (built at start, no allocation in the handler)
uintptr_t g_fn_lo = ~(uintptr_t)0, g_fn_hi = 0;

void build_fn_table() {
    for (int i = 0; i < g_module_count; i++) {
        const ModuleDesc& m = g_modules[i];
        for (uint32_t k = 0; k < m.nfuncs; k++) {
            uintptr_t h = (uintptr_t)m.funcs[k].fn;
            g_fns.push_back({h, m.funcs[k].addr, m.name});
            g_fn_lo = std::min(g_fn_lo, h);
            g_fn_hi = std::max(g_fn_hi, h);
        }
    }
    std::sort(g_fns.begin(), g_fns.end(), [](const GuestFn& a, const GuestFn& b) { return a.host < b.host; });
}

// "gtmain_80022da4+0x1c4" for an address in the recompiled code, else "".
void guest_name(uintptr_t pc, char* out, size_t n) {
    out[0] = 0;
    if (g_fns.empty() || pc < g_fn_lo || pc > g_fn_hi + 0x40000) return;
    auto it = std::upper_bound(g_fns.begin(), g_fns.end(), pc, [](uintptr_t v, const GuestFn& f) { return v < f.host; });
    if (it == g_fns.begin()) return;
    --it;
    snprintf(out, n, "  (near %s_%08x+0x%llx)", it->mod, it->addr, (unsigned long long)(pc - it->host));
}

void module_of(uintptr_t pc, char* out, size_t n) {
    HMODULE mod = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)pc, &mod) && mod) {
        GetModuleFileNameA(mod, path, sizeof path);
        const char* base = strrchr(path, '\\');
        snprintf(out, n, "%s+0x%llx", base ? base + 1 : path, (unsigned long long)(pc - (uintptr_t)mod));
    } else {
        snprintf(out, n, "0x%llx", (unsigned long long)pc);
    }
}

const char* code_name(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    case 0xC0000409: return "stack buffer overrun / fail-fast";
    default: return "exception";
    }
}

void write_dump(EXCEPTION_POINTERS* ep) {
    HANDLE f = CreateFileA("gtrecomp_crash.dmp", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    MINIDUMP_EXCEPTION_INFORMATION mei{GetCurrentThreadId(), ep, FALSE};
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithIndirectlyReferencedMemory), &mei, nullptr, nullptr);
    CloseHandle(f);
}

volatile LONG g_in_handler = 0;

LONG WINAPI on_crash(EXCEPTION_POINTERS* ep) {
    if (InterlockedExchange(&g_in_handler, 1)) return EXCEPTION_CONTINUE_SEARCH;   // a crash while reporting one
    const EXCEPTION_RECORD* er = ep->ExceptionRecord;
    char where[MAX_PATH + 32], gname[96];
    uintptr_t pc = (uintptr_t)er->ExceptionAddress;
    module_of(pc, where, sizeof where);
    guest_name(pc, gname, sizeof gname);

    rt_log(0, "==== CRASH ====  GT Enhanced %s", GT_VERSION);
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        rt_log(0, "%s (%08lx): %s of address 0x%llx at %s%s", code_name(er->ExceptionCode), er->ExceptionCode,
               er->ExceptionInformation[0] == 0 ? "read" : er->ExceptionInformation[0] == 1 ? "write" : "execute",
               (unsigned long long)er->ExceptionInformation[1], where, gname);
    else
        rt_log(0, "%s (%08lx) at %s%s", code_name(er->ExceptionCode), er->ExceptionCode, where, gname);

    const char* mod = nullptr;
    dispatch_lookup(0x80010000u, &mod);   // the PS1 executable in memory
    rt_log(0, "running %s, frame %llu, mode %d", mod ? mod : "?", (unsigned long long)(g_cpu.cycles / CYCLES_PER_FRAME),
           g_original_game);
    rt_log(0, "guest registers (pc is only the last traced entry):");
    rt_dump_state(&g_cpu);

#if defined(_M_X64) || defined(__x86_64__)
    // host call stack: unwind the faulting context with the .pdata tables
    CONTEXT ctx = *ep->ContextRecord;
    rt_log(0, "host stack:");
    for (int i = 0; i < 32 && ctx.Rip; i++) {
        char w[MAX_PATH + 32], g[96];
        module_of((uintptr_t)ctx.Rip, w, sizeof w);
        guest_name((uintptr_t)ctx.Rip, g, sizeof g);
        rt_log(0, "  #%02d %s%s", i, w, g);
        DWORD64 image = 0;
        PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(ctx.Rip, &image, nullptr);
        if (!fe) {   // a leaf function: the return address is on top of the stack
            if (IsBadReadPtr((void*)ctx.Rsp, 8)) break;
            ctx.Rip = *(DWORD64*)ctx.Rsp;
            ctx.Rsp += 8;
            continue;
        }
        PVOID hd = nullptr;
        DWORD64 est = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, ctx.Rip, fe, &ctx, &hd, &est, nullptr);
    }
#endif
    write_dump(ep);
    if (FILE* f = fopen("ram_dump.bin", "wb")) { fwrite(g_ram, 1, sizeof g_ram, f); fclose(f); }
    rt_log(0, "wrote gtrecomp_crash.dmp and ram_dump.bin");

    char msg[512];
    snprintf(msg, sizeof msg,
             "GT Enhanced has crashed (%s at %s).\n\n"
             "Please send gtrecomp.log and gtrecomp_crash.dmp from the game's folder with your report, "
             "and say what you were doing when it happened.",
             code_name(er->ExceptionCode), where);
    host_error_box(msg);
    return EXCEPTION_EXECUTE_HANDLER;   // end the process
}

}  // namespace

void crash_handler_install() {
    build_fn_table();
    SetUnhandledExceptionFilter(on_crash);
}

// GT_CRASHTEST=frame (dev builds): crash on purpose at that frame, from the
// scheduler (called from inside the recompiled code), to see the report.
void crash_test_maybe(uint64_t frame) {
#ifdef GT_DEV_TOOLS
    static const char* e = getenv("GT_CRASHTEST");
    static uint64_t at = e ? strtoull(e, nullptr, 10) : 0;
    if (at && frame >= at) {
        at = 0;
        rt_log(0, "GT_CRASHTEST: crashing on purpose at frame %llu", (unsigned long long)frame);
        *(volatile int*)(uintptr_t)0x10 = 1;
    }
#else
    (void)frame;
#endif
}
#endif
