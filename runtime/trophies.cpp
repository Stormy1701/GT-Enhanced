// Built-in trophies: unlocked from what the runtime can read of the game,
// shown as a toast, kept in saves/trophies.ini (id = unlock time), listed in
// the Trophies page of the Options screen (options_pages.cpp).
//
// Sources:
//   - the player's car while driving (gt_controls.cpp): speed in mph as the HUD shows it
//   - the Arcade clear flags (GTOS 0x80081778 + 4 * course, one byte per
//     difficulty; an Arcade course clears when it is won), read while GTOS runs
//   - events: a race being driven, Restart from the pause menu, GTMENU
//     (Simulation mode) starting
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include "rt.h"
#include "gameplay.h"
#include "gt_controls.h"
#include "trophies.h"

namespace {

const std::vector<Trophy> kTrophies = {
    {"lights_out", "Lights Out", "Drive your first race."},
    {"ton_up", "Ton Up", "Reach 100 mph."},
    {"flat_out", "Flat Out", "Reach 150 mph."},
    {"double_ton", "Double Ton", "Reach 200 mph."},
    {"take_two", "Take Two", "Restart from the pause menu."},
    {"sim_mode", "The Real Driving Simulator", "Start Simulation mode."},
    {"first_win", "Top Step", "Win an Arcade race (clear a course)."},
    {"arcade_easy", "Arcade Champion I", "Clear all eight Arcade courses on the first difficulty."},
    {"arcade_normal", "Arcade Champion II", "Clear all eight Arcade courses on the second difficulty."},
    {"arcade_hard", "Arcade Champion III", "Clear all eight Arcade courses on the hardest difficulty."},
    {"arcade_all", "Arcade Legend", "Clear every Arcade course at every difficulty."},
    {"platinum", "Gran Turismo", "Unlock every other trophy."},
};

std::map<std::string, long long> got;   // id -> unlock time
bool loaded;

std::string path() { return g_cfg.save_dir + "/trophies.ini"; }

void load() {
    if (loaded) return;
    loaded = true;
    std::ifstream in(path());
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (line.empty() || line[0] == ';' || eq == std::string::npos) continue;
        got[line.substr(0, eq)] = atoll(line.c_str() + eq + 1);
    }
}

void save() {
    std::ofstream out(path(), std::ios::trunc);
    out << "; Gran Turismo Enhanced trophies (id = unlock time, seconds since 1970)\n";
    for (auto& [id, t] : got) out << id << "=" << t << "\n";
}

const Trophy* find(const std::string& id) {
    for (const Trophy& t : kTrophies) if (id == t.id) return &t;
    return nullptr;
}

const char* module_now() {
    const char* name = nullptr;
    dispatch_lookup(0x80010000u, &name);
    return name ? name : "";
}

}  // namespace

const std::vector<Trophy>& trophy_list() { return kTrophies; }

bool trophy_unlocked(const char* id) {
    load();
    return got.count(id) != 0;
}

int trophy_count() {
    load();
    int n = 0;
    for (const Trophy& t : kTrophies) n += got.count(t.id) ? 1 : 0;
    return n;
}

void trophy_unlock(const char* id) {
    load();
    if (got.count(id) || !find(id)) return;
    got[id] = (long long)time(nullptr);
    save();
    // (no toast or chime while recording footage, GT_RECORD in render_d3d11.cpp)
    static const bool quiet = getenv("GT_RECORD") != nullptr;
    if (!quiet) {
        gameplay_notify(std::string("Trophy unlocked: ") + find(id)->name);
        host_audio_chime();
    }
    rt_log(0, "trophy: %s", id);
    if (std::string(id) != "platinum") {
        bool all = true;
        for (const Trophy& t : kTrophies)
            if (std::string(t.id) != "platinum" && !got.count(t.id)) all = false;
        if (all) trophy_unlock("platinum");
    }
}

// Once per frame (headless_frame, which the windowed host also runs).
void trophies_tick() {
    load();
    std::string mod = module_now();
    if (mod == "gtmenu") trophy_unlock("sim_mode");
    CarTelemetry t = gt_car_telemetry();
    if (t.driving) {
        trophy_unlock("lights_out");
        if (t.speed >= 100) trophy_unlock("ton_up");
        if (t.speed >= 150) trophy_unlock("flat_out");
        if (t.speed >= 200) trophy_unlock("double_ton");
    }
    // Arcade clear flags, while the Arcade menus (GTOS) run
    static unsigned tick;
    if (mod == "gtos" && tick++ % 30 == 0) {
        int any = 0, per[3] = {0, 0, 0};
        for (int course = 0; course < 8; course++)
            for (int d = 0; d < 3; d++)
                if (mem_r8(0x80081778u + 4 * course + d)) { any++; per[d]++; }
        if (any) trophy_unlock("first_win");
        if (per[0] == 8) trophy_unlock("arcade_easy");
        if (per[1] == 8) trophy_unlock("arcade_normal");
        if (per[2] == 8) trophy_unlock("arcade_hard");
        if (per[0] == 8 && per[1] == 8 && per[2] == 8) trophy_unlock("arcade_all");
    }
}
