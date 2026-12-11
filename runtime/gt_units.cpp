// Metric units (Options > Display > Units, ini game.units = metric): speed in
// km/h, weight in kg, sizes in cm (torque in kgm, displacement in cc), in
// Enhanced Mode only. The US game prints mph, lb, in, lb.ft and cu.in.
//
// The game has both sets of units, chosen by a byte per executable:
//   GTMAIN 0x800CB793: 0 km/h, else mph (race HUD speed 0x8002C2E0, "Max"
//     speed 0x80023524). Only the label: the speed it prints is still the
//     game's mph (car +76; the best of a run at 0x800BDB70, kept by
//     0x8002E268), so the number is converted for the call and put back.
//   GTMENU 0x8009B8ED: 0 US units (0x8001F868..0x8001F9BC convert the car
//     data: mm -> in, kg -> lb, kgm -> lb.ft, cc -> cu.in), else the car data
//     as it is (mm, kg, kgm, cc). The car specification page builder
//     0x8001EB08 runs with it set. The same byte also picks resource files
//     and US car names elsewhere in GTMENU, so it is set only for that call.
// The screens redrawn by the runtime print their weights through fe_weight.
#include "rt.h"
#include "recomp.h"
#include "front_end.h"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
constexpr uint32_t MAIN_IMPERIAL = 0x800CB793u;   // GTMAIN: != 0 mph
constexpr uint32_t MAIN_BEST_SPEED = 0x800BDB70u; // GTMAIN: s16 best speed of the run (mph)
constexpr uint32_t MENU_METRIC = 0x8009B8EDu;     // GTMENU: != 0 metric car data
constexpr double LB_PER_KG = 2.20462;

std::string grouped(long v) {
    bool neg = v < 0;
    std::string d = std::to_string(neg ? -v : v), o;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += ',';
        o += d[i];
    }
    return neg ? "-" + o : o;
}
bool ram_ptr(uint32_t a) { return a >= 0x80010000u && a < 0x80200000u; }
int16_t kmh_of(int16_t mph) { return (int16_t)std::lround(mph * 1.609344); }
}  // namespace

bool units_metric() { return g_cfg.metric_units && !g_cfg.original_game; }

std::string fe_weight(int kg) {
    if (units_metric()) return grouped(kg) + " kg";
    return grouped((long)std::floor(kg * LB_PER_KG)) + " lb";
}

std::string fe_weight_lb(const std::string& lb) {
    std::string d;
    for (char ch : lb)
        if (std::isdigit((unsigned char)ch)) d += ch;
    if (d.empty()) return "";
    long v = std::strtol(d.c_str(), nullptr, 10);
    if (units_metric()) return grouped(std::lround(v / LB_PER_KG)) + " kg";
    return grouped(v) + " lb";
}

// A value the specification page printed with the car data's own units
// (the page builder runs metric when chosen): millimetres as centimetres.
std::string fe_spec_value(const std::string& s) {
    if (!units_metric()) return s;
    size_t k = s.find("mm");
    if (k == std::string::npos || k == 0) return s;
    size_t b = k;
    while (b > 0 && (std::isdigit((unsigned char)s[b - 1]) || s[b - 1] == ',' || s[b - 1] == ' ')) b--;
    std::string d;
    for (size_t i = b; i < k; i++)
        if (std::isdigit((unsigned char)s[i])) d += s[i];
    if (d.empty()) return s;
    long mm = std::strtol(d.c_str(), nullptr, 10);
    char buf[32];
    if (mm % 10) snprintf(buf, sizeof buf, "%ld.%ld cm", mm / 10, mm % 10);
    else snprintf(buf, sizeof buf, "%ld cm", mm / 10);
    return s.substr(0, b) + buf + s.substr(k + 2);
}

// GTMAIN tachometer (from gt_hud.cpp's hook): km/h and its label for the call.
void units_tach_begin(uint32_t car, uint16_t& speed, uint8_t& flag, bool& on) {
    on = units_metric() && ram_ptr(car + 76);
    if (!on) return;
    speed = mem_r16(car + 76);
    flag = mem_r8(MAIN_IMPERIAL);
    mem_w16(car + 76, (uint16_t)kmh_of((int16_t)speed));
    mem_w8(MAIN_IMPERIAL, 0);
}
void units_tach_end(uint32_t car, uint16_t speed, uint8_t flag, bool on) {
    if (!on) return;
    mem_w16(car + 76, speed);
    mem_w8(MAIN_IMPERIAL, flag);
}

// GTMAIN 0x80023524: "Max nnn mph" (time trial / Hi-Fi read-outs).
extern "C" void hook_units_max_speed(CPU* c, RecompFunc orig) {
    if (!units_metric()) { orig(c); return; }
    uint16_t best = mem_r16(MAIN_BEST_SPEED);
    uint8_t flag = mem_r8(MAIN_IMPERIAL);
    mem_w16(MAIN_BEST_SPEED, (uint16_t)kmh_of((int16_t)best));
    mem_w8(MAIN_IMPERIAL, 0);
    orig(c);
    mem_w16(MAIN_BEST_SPEED, best);
    mem_w8(MAIN_IMPERIAL, flag);
}

// GTMENU 0x8001EB08: the car specification page's text, from the car data as it is.
extern "C" void hook_units_car_spec(CPU* c, RecompFunc orig) {
    if (!units_metric()) { orig(c); return; }
    uint8_t flag = mem_r8(MENU_METRIC);
    mem_w8(MENU_METRIC, 1);
    orig(c);
    mem_w8(MENU_METRIC, flag);
}
