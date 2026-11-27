// Gran Turismo specific runtime glue: executable switching and per-frame
// patches.
//
// GT is split into five executables (SCUS_941.94 boot, GTOS, GTMENU, GTMAIN,
// GTEND), all linked at 0x80010000. Each is a small stub plus an in-place,
// backwards LZ stream ("PSLZ", see tools/pslz.py). To switch, the running
// executable reads the next one into a buffer, copies a 256-byte trampoline
// onto the stack and calls it; the trampoline moves the file to its load
// address and calls BIOS Exec, whose stub then decompresses and jumps to
// 0x80010000.
//
// Code on the stack cannot be recompiled, so the dispatcher hands calls to
// that trampoline to exec_trampoline() below, which performs the whole
// sequence natively and unwinds to the top-level loop in main.cpp. Each
// executable then starts on a fresh host stack.
#include "rt.h"
#include <csetjmp>

bool g_in_race;
float g_pad_throttle = 1.0f, g_pad_brake = 1.0f;   // analogue travel from the pad layer (input.cpp)

// ------------------------------------------------------------------ PSLZ

// Decompress a PSLZ executable already copied to its load address. `stub_pc`
// is its header entry point (lui/ori a0 -> PSLZ header). Returns the real
// entry point, or 0 when there is no PSLZ header.
uint32_t pslz_unpack(uint32_t stub_pc, uint32_t* out_size) {
    uint32_t w0 = mem_r32(stub_pc), w1 = mem_r32(stub_pc + 4);
    if ((w0 & 0xFFFF0000u) != 0x3C040000u || (w1 & 0xFFFF0000u) != 0x34840000u) return 0;
    uint32_t hdr = ((w0 & 0xFFFF) << 16) | (w1 & 0xFFFF);
    if (mem_r32(hdr) != 0x5A4C5350u) return 0;   // "PSLZ"
    uint32_t dst_end = mem_r32(hdr + 4), size = mem_r32(hdr + 8), src_end = mem_r32(hdr + 12);
    uint32_t entry = mem_r32(hdr + 24);
    uint8_t* ram = g_ram;
    uint32_t s = src_end & 0x1FFFFF, o = dst_end & 0x1FFFFF;
    for (;;) {
        uint32_t flags = ram[s--];
        for (int k = 0; k < 8 && s < o; k++, flags >>= 1) {
            uint32_t v1 = ram[s--];
            if (!(flags & 1)) { ram[o--] = (uint8_t)v1; continue; }
            uint32_t v0 = ram[s--];
            uint32_t n = v1 + 3;
            if (v0 & 0x80) v0 = ((v0 & 0x7F) << 8) | ram[s--];
            uint32_t p = o + v0 + 1;
            while (n--) ram[o--] = ram[p--];
        }
        if (!(s < o)) break;
    }
    if (out_size) *out_size = size;
    return entry;
}

// ------------------------------------------------------------------ exec

ExecRequest g_exec;
jmp_buf g_exec_jmp;
bool g_exec_armed;

// First words of the relocatable exec trampoline (identical in all five
// executables): addiu sp,-168; sw s0,152(sp); move s0,a0; sw s1,156(sp).
static const uint32_t kTrampoline[4] = {0x27BDFF58u, 0xAFB00098u, 0x00808021u, 0xAFB1009Cu};

bool is_exec_trampoline(uint32_t target) {
    uint32_t p = target & 0x1FFFFFFFu;
    if (p >= 0x200000) return false;
    for (int i = 0; i < 4; i++)
        if (mem_r32(target + 4 * i) != kTrampoline[i]) return false;
    return true;
}

static const char* module_at_entry() {
    const char* name = nullptr;
    dispatch_lookup(0x80010000u, &name);
    return name ? name : "?";
}

// a0 = buffer holding a PS-X EXE file, a1 = initial stack pointer.
[[noreturn]] void exec_trampoline(CPU* c) {
    uint32_t buf = c->r[4], stack = c->r[5];
    if (mem_r32(buf) != 0x582D5350u)   // "PS-X"
        rt_fatal("exec: buffer %08x holds no PS-X EXE", buf);
    uint32_t pc = mem_r32(buf + 0x10), gp = mem_r32(buf + 0x14);
    uint32_t taddr = mem_r32(buf + 0x18), tsize = mem_r32(buf + 0x1C);
    uint32_t bss = mem_r32(buf + 0x28), bss_size = mem_r32(buf + 0x2C);
    memmove(g_ram + (taddr & 0x1FFFFF), g_ram + ((buf + 0x800) & 0x1FFFFF), tsize);
    for (uint32_t i = 0; i < bss_size; i += 4) mem_w32(bss + i, 0);
    uint32_t size = 0;
    uint32_t entry = pslz_unpack(pc, &size);
    if (!entry) entry = pc;   // not compressed
    g_exec = {entry, gp, stack ? stack : 0x801FFF00u, 1, 0};
    rt_log(LOG_BIOS, "exec: %08x+%x stub %08x -> %s entry %08x (%x bytes) gp=%08x sp=%08x", taddr, tsize, pc,
           module_at_entry(), entry, size, gp, g_exec.sp);
    if (!g_exec_armed) rt_fatal("exec outside the top-level loop");
    longjmp(g_exec_jmp, 1);
}

// ------------------------------------------------------------------ per frame

void hooks_vblank() {}
