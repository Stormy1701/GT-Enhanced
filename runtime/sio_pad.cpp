// SIO0 (controller ports): a DualShock pad on port 1, and on port 2 when a
// second controller is plugged in (player 2 of the 2 Player Battle).
//
// Gran Turismo uses PsyQ's direct libpad: it drives the serial port itself
// from interrupt callbacks instead of the BIOS pad driver. Each byte the game
// writes to TX is exchanged with the selected device; after the transfer the
// reply is in RX and, if the device wants more, it pulses /ACK, which raises
// IRQ7 when the game enabled ACK interrupts.
//
// The pad answers the standard DualShock command set: 0x42 poll (with motor
// bytes), 0x43 config mode, 0x44 analog/digital, 0x45-0x4C status queries and
// 0x4D motor mapping. Buttons and sticks come from host_pad_read().
#include "rt.h"
#include "gt_controls.h"
#include <cstdlib>
#include <algorithm>

void input_pad_motors(uint8_t small, uint8_t large);
void input_pad2_motors(uint8_t small, uint8_t large);   // port 2's
bool custom_race_pad(uint16_t& pressed);              // custom_race.cpp
bool fe_circle_is_back();                             // front_end.cpp
bool gt_collection_pad(uint8_t& lo, uint8_t& hi);     // gt_race.cpp
bool options_pages_pad(uint8_t& lo, uint8_t& hi);     // options_pages.cpp
bool fe_title_pad(uint8_t& lo, uint8_t& hi);          // front_end.cpp: the title's Quit Game
bool gt_garage_pad(uint8_t& lo, uint8_t& hi);         // gt_garage.cpp   // host rumble (input.cpp / host_headless.cpp)

namespace {

// ---- registers
uint16_t ctrl, mode, baud;
uint8_t rx_fifo[8];
int rx_count;
bool tx_busy;          // transfer in flight (EV_SIO pending)
bool ack_level;        // /ACK input currently asserted
bool irq_flag;         // SIO_STAT bit 9
uint8_t tx_pending;

// ---- DualShock device
struct Pad {
    int pos = -1;              // byte index in the current packet (-1 = not selected / idle)
    uint8_t cmd = 0;
    bool analog = false;       // analog mode (ID 0x73)
    bool config = false;       // config mode (ID 0xF3)
    bool locked = false;
    bool mode_set = false;     // the game chose analog/digital itself (0x44)
    uint8_t motor_map[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    uint8_t motor_small = 0, motor_large = 0;
    uint8_t reply[9]{};
    int len = 0;               // packet length (including the 0x01 address byte)
    uint8_t arg[9]{};          // bytes received from the host
} pads[2];

uint8_t pad_id(const Pad& pad) {
    if (pad.config) return 0xF3;
    return pad.analog ? 0x73 : 0x41;
}

// Fill pad.reply[3..] for the command now known (pad.cmd).
void pad_begin_command(Pad& pad, int port) {
    uint8_t host[16]{};
    int n = 0;
    host_pad_read(port, host, (int)sizeof host, &n);
    uint8_t lo = n >= 4 ? host[2] : 0xFF, hi = n >= 4 ? host[3] : 0xFF;
    // the runtime's own screens and menus take player 1's pad only
    if (port != 0) {
    } else if (uint16_t pr = 0; !g_cfg.original_game && custom_race_pad(pr)) {
        lo = (uint8_t)~pr;
        hi = (uint8_t)(~pr >> 8);
        n = 4;
    } else if (n >= 4 && fe_title_pad(lo, hi)) {
        // Quit Game is chosen on the title, or was just picked (front_end.cpp)
    } else if (n >= 4 && options_pages_pad(lo, hi)) {
        // one of the runtime's Options pages is up (options_pages.cpp); a game page may get a press hidden
    } else if (n >= 4 && !g_cfg.original_game && gt_garage_pad(lo, hi)) {
        // the garage for an event / the test drive's course choice has the pad (gt_garage.cpp)
    } else if (n >= 4 && !g_cfg.original_game && gt_collection_pad(lo, hi)) {
        // the Collection screen has the pad (gt_race.cpp)
    } else if (n >= 4 && !(hi & 0x20) && fe_circle_is_back()) {
        hi = (uint8_t)((hi | 0x20) & ~0x10);   // Circle -> Triangle (Back) on the redrawn menus
    }
#ifdef GT_DEV_TOOLS
    // Debug: GT_AUTOSHIFT=rpm presses R2 (shift up) whenever the player's car revs past rpm
    // (with GT_AUTOPILOT a manual car is driven like an automatic, to test gearboxes)
    static const int autoshift = [] { const char* e = getenv("GT_AUTOSHIFT"); return e ? atoi(e) : 0; }();
    if (autoshift > 0 && port == 0) {
        static uint64_t last;
        uint64_t now = g_cpu.cycles / CYCLES_PER_FRAME;
        CarTelemetry t = gt_car_telemetry();
        if (t.driving && t.rpm >= autoshift && now - last > 20) last = now;
        if (now - last < 6) { hi = (uint8_t)(hi & ~0x02); n = n < 4 ? 4 : n; }
    }
#endif
    // sticks: host reports 0x73 + rx, ry, lx, ly when it has them
    uint8_t rx = 0x80, ry = 0x80, lx = 0x80, ly = 0x80;
    if (n >= 8 && host[1] == 0x73) { rx = host[4]; ry = host[5]; lx = host[6]; ly = host[7]; }
    // Until the game picks a mode, the pad sits in the mode the player chose
    // (like pressing the DualShock's ANALOG button).
    if (!pad.mode_set && !pad.config && n >= 2) pad.analog = host[1] == 0x73;
    uint8_t* r = pad.reply;
    std::fill(r, r + 9, 0x00);
    r[0] = 0xFF;
    r[1] = pad_id(pad);
    r[2] = 0x5A;
    bool wide = pad.analog || pad.config;
    pad.len = wide ? 9 : 5;
    switch (pad.cmd) {
    case 0x42:   // poll
    case 0x43:   // enter/exit config: answers like a poll outside config mode
        if (pad.config && pad.cmd == 0x43) break;   // zeros in config mode
        if (pad.config) { r[3] = lo; r[4] = hi; break; }
        r[3] = lo; r[4] = hi;
        if (pad.analog) { r[5] = rx; r[6] = ry; r[7] = lx; r[8] = ly; }
        break;
    case 0x44: case 0x4F: break;                                      // set mode / set poll format
    case 0x45: { uint8_t s[6] = {0x01, 0x02, (uint8_t)(pad.analog ? 1 : 0), 0x02, 0x01, 0x00}; std::copy(s, s + 6, r + 3); break; }
    case 0x46: case 0x47: case 0x4C: break;                           // filled once the index byte arrives
    case 0x4D: std::copy(pad.motor_map, pad.motor_map + 6, r + 3); break;
    default: pad.len = wide ? 9 : 5; break;
    }
    if (!pad.config && pad.cmd != 0x42 && pad.cmd != 0x43) {
        // only 0x42 / 0x43 are valid outside config mode
        if (pad.cmd < 0x42 || pad.cmd > 0x4F) pad.len = 3;
    }
}

// A controller is plugged into port 2 (the host has a second pad).
bool port2_connected() {
    uint8_t host[16]{};
    int n = 0;
    host_pad_read(1, host, (int)sizeof host, &n);
    return n >= 4;
}

// Exchange one byte with the pad on `port`. Returns the reply; *ack = device wants more.
uint8_t pad_exchange(int port, uint8_t in, bool* ack) {
    Pad& pad = pads[port];
    *ack = false;
    int p = pad.pos;
    if (p < 0) return 0xFF;
    uint8_t out = 0xFF;
    if (p == 0) {                       // address
        if (in != 0x01 || (port == 1 && !port2_connected())) { pad.pos = -1; return 0xFF; }
        out = 0xFF;
        pad.len = 3;
    } else if (p == 1) {                // command
        pad.cmd = in;
        pad_begin_command(pad, port);
        out = pad.reply[1];
    } else {
        pad.arg[std::min(p, 8)] = in;
        if (p == 3) {
            // argument-dependent replies
            uint8_t* r = pad.reply;
            switch (pad.cmd) {
            case 0x46: if (in == 0) { uint8_t s[6] = {0, 0, 1, 2, 0, 0x0A}; std::copy(s, s + 6, r + 3); }
                       else { uint8_t s[6] = {0, 0, 1, 1, 1, 0x14}; std::copy(s, s + 6, r + 3); } break;
            case 0x47: { uint8_t s[6] = {0, 0, 2, 0, 1, 0}; std::copy(s, s + 6, r + 3); break; }
            case 0x4C: { uint8_t s[6] = {0, 0, 0, (uint8_t)(in == 0 ? 4 : 7), 0, 0}; std::copy(s, s + 6, r + 3); break; }
            default: break;
            }
        }
        out = pad.reply[std::min(p, 8)];
    }
    pad.pos = p + 1;
    if (pad.pos >= pad.len) {
        // packet complete: apply its effect
        switch (pad.cmd) {
        case 0x42: {
            // motor bytes per the 0x4D mapping (0x00 = small motor on/off, 0x01 = large motor)
            uint8_t sm = 0, lg = 0;
            for (int k = 0; k < 6; k++) {
                uint8_t v = pad.arg[3 + k];
                if (pad.motor_map[k] == 0x00) sm = (v & 1) ? 0xFF : 0;
                else if (pad.motor_map[k] == 0x01) lg = v;
            }
            if (pad.analog || pad.config) {
                if (sm != pad.motor_small || lg != pad.motor_large) (port ? input_pad2_motors : input_pad_motors)(sm, lg);
                pad.motor_small = sm; pad.motor_large = lg;
            }
            break;
        }
        case 0x43: pad.config = pad.arg[3] == 0x01; break;
        case 0x44: if (pad.config) { pad.analog = pad.arg[3] == 0x01; pad.locked = pad.arg[4] == 0x03; pad.mode_set = true; } break;
        case 0x4D: if (pad.config) for (int k = 0; k < 6; k++) pad.motor_map[k] = pad.arg[3 + k]; break;
        default: break;
        }
        pad.pos = -1;
        return out;
    }
    *ack = true;
    return out;
}

// The port /JOY selects: 0 (port 1), 1 (port 2), -1 none.
int selected_port() { return (ctrl & 0x0002) ? ((ctrl & 0x2000) ? 1 : 0) : -1; }

uint64_t byte_cycles() {
    // baud reload * multiplier (mode bits 0-1: 1, 16, 64) * 8 bits; libpad uses ~250 kHz
    static const int mul[4] = {1, 1, 16, 64};
    uint64_t b = baud ? baud : 0x88;
    return std::max<uint64_t>(64, b * mul[mode & 3] * 8 / 2);
}

bool ack_this;

}  // namespace

void sio_event() {
    if (tx_busy) {
        tx_busy = false;
        bool ack = false;
        uint8_t r = 0xFF;
        if (int port = selected_port(); port >= 0) r = pad_exchange(port, tx_pending, &ack);
        if (rx_count < 8) rx_fifo[rx_count++] = r;
        if (ack) {
            ack_this = true;
            sched_in(EV_SIO, 100);   // /ACK pulse shortly after the byte
        }
        return;
    }
    if (ack_this) {
        ack_this = false;
        ack_level = true;
        if (ctrl & 0x1000) {
            irq_flag = true;
            irq_raise(IRQ_PAD);
        }
    }
}

uint32_t sio_read(uint32_t off, int) {
    switch (off) {
    case 0x0: {
        uint8_t v = 0xFF;
        if (rx_count) {
            v = rx_fifo[0];
            for (int i = 1; i < rx_count; i++) rx_fifo[i - 1] = rx_fifo[i];
            rx_count--;
        }
        return v;
    }
    case 0x4: {
        uint32_t s = 0;
        if (!tx_busy) s |= 0x1 | 0x4;         // TX ready, TX finished
        if (rx_count) s |= 0x2;
        if (ack_level) s |= 0x80;
        if (irq_flag) s |= 0x200;
        return s;
    }
    case 0x8: return mode;
    case 0xA: return ctrl;
    case 0xE: return baud;
    }
    return 0;
}

void sio_write(uint32_t off, uint32_t v, int) {
    switch (off) {
    case 0x0:
        LOG(LOG_PAD, "sio tx %02x ctrl=%04x pos=%d/%d", v & 0xFF, ctrl, pads[0].pos, pads[1].pos);
        tx_pending = (uint8_t)v;
        tx_busy = true;
        ack_level = false;
        if (int port = selected_port(); port >= 0 && pads[port].pos < 0 && v == 0x01) pads[port].pos = 0;
        sched_in(EV_SIO, byte_cycles());
        break;
    case 0x8: mode = (uint16_t)v; break;
    case 0xA: {
        LOG(LOG_PAD, "sio ctrl %04x", v);
        int was_sel = selected_port();
        if (v & 0x40) {   // reset
            ctrl = 0; mode = 0; baud = 0; rx_count = 0; irq_flag = false; ack_level = false; tx_busy = false;
            pads[0].pos = pads[1].pos = -1;
            return;
        }
        if (v & 0x10) { irq_flag = false; }   // acknowledge
        ctrl = (uint16_t)(v & ~0x50u);
        if (!(ctrl & 0x0002)) { pads[0].pos = pads[1].pos = -1; ack_level = false; }   // /JOY released: packet aborted
        else if (was_sel != selected_port()) pads[selected_port()].pos = -1;
        if (!(ctrl & 0x0004)) {}   // RX enable ignored
        break;
    }
    case 0xE: baud = (uint16_t)v; break;
    }
}
