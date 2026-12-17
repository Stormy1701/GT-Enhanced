// Entry point: mount the disc, load the boot executable into RAM from the
// user's own disc image, initialise devices and run the recompiled code.
#include "rt.h"
#include "render.h"
#include "pgxp.h"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#ifndef GT_HEADLESS_ONLY
#include <atomic>
#include <memory>
#include <thread>
#include "updater.h"
#endif

HostConfig g_cfg;
void config_load(const std::string& path);
extern int g_screenshot_frame;
extern std::string g_screenshot_path;
bool iso_read_file(const std::string& name, std::vector<uint8_t>& out);
void headless_set_script(const std::string& s);
extern int g_dump_every;
extern std::string g_record_wav;
extern DisplayInfo g_last_display;

static void usage() {
    fprintf(stderr,
            "usage: gtrecomp --disc <game.cue|game.chd> [options]\n"
#ifdef GT_DEV_TOOLS
            "  --headless            no window (software renderer)\n"
            "  --frames N            exit after N frames\n"
            "  --dump-every N        headless: write frame/VRAM BMPs every N frames\n"
            "  --press LIST          headless: scripted input, e.g. start@300,cross@420+10\n"
            "  --log MASK            log channels (hex): 1 bios 2 cd 4 dma 8 irq 10 gpu 20 spu 40 mem 80 dispatch\n"
            "  --unlock-tracks       every Arcade course selectable (testing; the save is not changed)\n"
#endif
            "  --prepare             check the disc image and set up the data folder, then exit (RecompLauncher)\n"
            "  --launcher / --no-launcher   show / skip the startup window (disc image, updates)\n"
            "  --data DIR            keep settings, saves, screenshots and the log in DIR\n"
            "  --preservation        Preservation Mode: every enhancement off (also --original-game)\n"
            "  --preservation-plus   Preservation+: the original game; races keep 16:9, the whole track, PGXP\n"
            "  --original-ai / --original-handling   the game's own opponents / player-car handling\n"
            "  --no-widescreen --no-pgxp --no-filter\n");
}

// Look for a .cue or .chd next to the exe, in the working directory, and up to two
// folders above the exe (the build/bin layout), each including its subfolders.
std::string find_disc() {
    namespace fs = std::filesystem;
    std::vector<fs::path> roots{fs::current_path()};
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    if (GetModuleFileNameW(nullptr, buf, MAX_PATH)) {
        fs::path d = fs::path(buf).parent_path();
        roots.push_back(d);
        roots.push_back(d.parent_path());
        roots.push_back(d.parent_path().parent_path());
    }
#endif
    // Only an image that really is Gran Turismo: other games' .cue / .chd files
    // beside it (a Desktop of them) are passed over. Names with "Gran Turismo" first.
    std::vector<std::string> named, others;
    for (const fs::path& r : roots) {
        std::error_code ec;
        std::vector<fs::path> dirs{r};
        for (fs::directory_iterator it(r, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_directory(ec)) dirs.push_back(it->path());
        for (const fs::path& d : dirs) {
            std::error_code ec2;
            for (fs::directory_iterator it(d, ec2), end; !ec2 && it != end; it.increment(ec2)) {
                fs::path p = it->path();
                std::string ext = p.extension().string();
                for (char& ch : ext) ch = (char)tolower((unsigned char)ch);
                if (ext != ".cue" && ext != ".chd") continue;
                std::string name = p.filename().string();
                for (char& ch : name) ch = (char)tolower((unsigned char)ch);
                bool gt = name.find("gran turismo") != std::string::npos || name.find("gran_turismo") != std::string::npos ||
                          name.find("granturismo") != std::string::npos || name.find("scus-94194") != std::string::npos;
                std::string s = p.string();
                auto& list = gt ? named : others;
                if (std::find(list.begin(), list.end(), s) == list.end()) list.push_back(s);
            }
        }
    }
    for (auto* list : {&named, &others})
        for (const std::string& s : *list)
            if (disc_is_gran_turismo(s)) return s;
    return {};
}

#ifndef GT_HEADLESS_ONLY
// At startup: is a newer release out (and not skipped)? Asks GitHub from a
// thread and waits at most 2.5 s for the answer, so a slow or missing
// connection only costs that once. Not for copies RecompLauncher updates.
static bool startup_update_check(UpdateInfo& out) {
    int config_int(const char* key, int def);
    std::string config_str(const char* key, const char* def);
    if (!config_int("update.check", 1) || managed_by_recomplauncher()) return false;
    struct Shared { std::atomic<bool> done{false}; UpdateInfo u; };
    auto sh = std::make_shared<Shared>();
    std::string repo = update_repo();
    std::thread([sh, repo] {
        sh->u = update_check(repo);
        sh->done = true;
    }).detach();
    for (int i = 0; i < 125 && !sh->done; i++) Sleep(20);
    if (!sh->done) { rt_log(0, "update check: no answer in time"); return false; }
    const UpdateInfo& u = sh->u;
    if (!u.ok) { rt_log(0, "update check: %s", u.error.c_str()); return false; }
    rt_log(0, "update check: latest %s, this %s", u.version.c_str(), app_version());
    if (!u.newer || u.version == config_str("update.skip", "")) return false;
    out = u;
    return true;
}
#endif

// The wrong disc: say so and exit with code 3 (RecompLauncher explains that code).
[[noreturn]] static void wrong_disc(const char* why) {
    rt_log(0, "wrong disc: %s", why);
#ifndef GT_HEADLESS_ONLY
    void launcher_disc_rejected(const std::string& path);
    if (!g_cfg.headless) launcher_disc_rejected(g_cfg.disc_path);   // the window asks for another next time
#endif
    host_error_box("That disc image isn't Gran Turismo (USA), SCUS-94194, the only release this "
                   "recompilation runs. Pick that disc's .cue or .chd file.");
    exit(3);
}

const char* load_boot_exe(uint32_t& entry, uint32_t& gp, uint32_t& size, const char*& module) {
    std::vector<uint8_t> exe;
    if (!iso_read_file("SCUS_941.94", exe) || exe.size() < 0x800 || memcmp(exe.data(), "PS-X EXE", 8) != 0)
        return "SCUS_941.94 not found";
    uint32_t pc, taddr, tsize;
    memcpy(&pc, &exe[0x10], 4); memcpy(&gp, &exe[0x14], 4);
    memcpy(&taddr, &exe[0x18], 4); memcpy(&tsize, &exe[0x1C], 4);
    memcpy(g_ram + (taddr & 0x1FFFFF), exe.data() + 0x800, std::min<size_t>(tsize, exe.size() - 0x800));
    // The boot executable is PSLZ-packed like the others: unpack in place.
    size = 0;
    entry = pslz_unpack(pc, &size);
    if (!entry) return "SCUS_941.94 is not the packed executable this build expects";
    module = nullptr;
    if (!dispatch_lookup(entry, &module)) return "executable differs from the recompiled build (wrong region or revision?)";
    return nullptr;
}

int run_prepare(const std::string& disc);   // prepare.cpp

#ifdef _WIN32
void crash_handler_install();   // crash_win32.cpp
#endif

int main(int argc, char** argv) {
    // One folder for everything the game writes (settings, saves, screenshots, the log),
    // which are all relative to the working directory: --data DIR, or the folder
    // RecompLauncher passes in RECOMPLAUNCHER_DATA. Without either, nothing changes.
    {
        std::string data;
        if (const char* e = getenv("RECOMPLAUNCHER_DATA")) data = e;
        for (int i = 1; i + 1 < argc; i++)
            if (std::string(argv[i]) == "--data") data = argv[i + 1];
        if (!data.empty()) {
            std::error_code ec;
            // a relative --disc is from where we were started, not the data folder
            static std::vector<std::string> abs_args;
            abs_args.reserve(argc);
            for (int i = 1; i + 1 < argc; i++)
                if (std::string(argv[i]) == "--disc" && argv[i + 1][0]) {
                    abs_args.push_back(std::filesystem::absolute(argv[i + 1], ec).string());
                    if (!ec) argv[i + 1] = abs_args.back().data();
                }
            std::filesystem::create_directories(data, ec);
            std::filesystem::current_path(data, ec);
            if (ec) fprintf(stderr, "cannot use data folder %s: %s\n", data.c_str(), ec.message().c_str());
        }
    }
#ifdef _WIN32
    crash_handler_install();   // after the data folder: the report goes next to gtrecomp.log
#endif
    // RecompLauncher's setup step: check the disc image, set up the data folder, exit.
    for (int i = 1; i < argc; i++)
        if (std::string(argv[i]) == "--prepare") {
            std::string disc;
            for (int k = 1; k + 1 < argc; k++)
                if (std::string(argv[k]) == "--disc") disc = argv[k + 1];
            return run_prepare(disc);
        }
#ifndef GT_HEADLESS_ONLY
    update_cleanup();   // the old exe and unpack folder an update left behind
    config_load("gtrecomp.ini");
    // Settings launcher, unless the command line already says what to run.
    {
        bool force = false, skip = false;
        for (int i = 1; i < argc; i++) {
            std::string a = argv[i];
            if (a == "--launcher") force = true;
            else if (a == "--no-launcher" || a == "--disc" || a == "--build-car-table") skip = true;
#ifdef GT_DEV_TOOLS
            else if (a == "--headless" || a == "--press" || a == "--shots" || a == "--test-func" ||
                     a == "--mc-selftest" || a == "--mc-selftest-keep" || a == "--frames")
                skip = true;
#endif
        }
        // The window comes up only when it is needed: no usable disc image yet (the
        // first run), a newer release out, or --launcher. Everything else is on the
        // game's Options screen.
        bool launcher_disc_ready();
        bool run_launcher(const std::string& ini_path, const UpdateInfo* update);
        if (!skip) {
            bool disc_ok = launcher_disc_ready();
            UpdateInfo upd;
            bool offer = startup_update_check(upd);
            if (force || !disc_ok || offer) {
                if (!run_launcher("gtrecomp.ini", offer ? &upd : nullptr)) return 0;
                config_load("gtrecomp.ini");
            }
        }
    }
#endif
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { usage(); exit(2); } return argv[++i]; };
        if (a == "--disc") g_cfg.disc_path = next();
        else if (a == "--no-widescreen") g_cfg.widescreen = false;
        else if (a == "--launcher" || a == "--no-launcher") {}
        else if (a == "--data") next();  // used above
        else if (a == "--build-car-table") {
            // hidden, started by the game itself (custom_race_table_startup): run headless
            // until the attract demo loads the car data, write Custom Race's car table, quit
            void custom_race_build_mode(const std::string& out);
            custom_race_build_mode(next());
            g_cfg.headless = true;
            g_cfg.max_frames = 40000;
        }
        else if (a == "--no-full-track") g_cfg.full_track = false;
        else if (a == "--no-full-detail-cars") g_cfg.full_detail_cars = false;
        else if (a == "--preservation" || a == "--original-game" || a == "--preservation-plus") {
            // every enhancement off (Preservation Mode); Preservation+ keeps the race picture's
            int mode = a == "--preservation-plus" ? 2 : 1;
#ifndef GT_HEADLESS_ONLY
            void config_original_game(int);
            config_original_game(mode);
#else
            g_cfg.original_game = true;
            g_cfg.preservation_plus = mode == 2;
            g_original_game = mode;
#endif
        }
        else if (a == "--original-ai") g_cfg.smart_ai = false;
        else if (a == "--original-handling") g_cfg.stable_braking = false;
        else if (a == "--no-extra-courses") g_cfg.arcade_extra = false;
        else if (a == "--no-pgxp") g_cfg.pgxp = false;
        else if (a == "--no-filter") g_cfg.texture_filter = false;
        else if (a == "--play-fmv") g_cfg.skip_fmv = false;
        else if (a == "--skip-fmv") g_cfg.skip_fmv = true;
#ifdef GT_DEV_TOOLS
        // test switches: scripted and headless runs, logging, function tests
        else if (a == "--headless") g_cfg.headless = true;
        else if (a == "--frames") g_cfg.max_frames = std::stoi(next());
        else if (a == "--dump-every") g_dump_every = std::stoi(next());
        else if (a == "--press") headless_set_script(next());
        else if (a == "--log") g_log_mask = (uint32_t)std::stoul(next(), nullptr, 16);
        else if (a == "--unlock-tracks") g_cfg.unlock_all_tracks = true;
        else if (a == "--unthrottled") g_cfg.unthrottled = true;
        else if (a == "--record-wav") g_record_wav = next();
        else if (a == "--test-func") {
            // --test-func ADDR ram.bin regs.txt : run one recompiled function on a snapshot
            uint32_t addr = (uint32_t)std::stoul(next(), nullptr, 16);
            FILE* f = fopen(next().c_str(), "rb");
            if (!f || fread(g_ram, 1, sizeof g_ram, f) != sizeof g_ram) { usage(); return 2; }
            fclose(f);
            std::vector<uint8_t> before(g_ram, g_ram + sizeof g_ram);
            FILE* rf = fopen(next().c_str(), "r");
            for (int k = 0; rf && k < 32; k++) { unsigned v = 0; if (fscanf(rf, "%x", &v) == 1) g_cpu.r[k] = v; }
            if (rf) fclose(rf);
            g_cpu.next_event = ~0ull;
            RecompFunc fn = dispatch_lookup(addr, nullptr);
            if (!fn) { rt_log(0, "no function at %08x", addr); return 1; }
            fn(&g_cpu);
            size_t changed = 0;
            for (size_t k = 0; k < sizeof g_ram; k++) changed += g_ram[k] != before[k];
            rt_log(0, "returned: v0=%08x a1=%08x changed bytes=%zu", g_cpu.r[2], g_cpu.r[5], changed);
            FILE* o = fopen("ram_after.bin", "wb"); fwrite(g_ram, 1, sizeof g_ram, o); fclose(o);
            return 0;
        }
        else if (a == "--mc-selftest" || a == "--mc-selftest-keep") {
            int mc_selftest(bool keep);
            void mc_init(const std::string& p);
            mc_init(g_cfg.save_dir + "/card1.mcd");
            int f = mc_selftest(a == "--mc-selftest-keep");
            rt_log(0, "memory card self-test: %s", f ? "FAILED" : "passed");
            return f ? 1 : 0;
        }
#ifndef GT_HEADLESS_ONLY
        else if (a == "--shots") {
            // --shots 1000,1200,... : windowed screenshots (shot_NNNNN.bmp) at those frames
            extern std::vector<int> g_shot_frames;
            std::string l = next();
            for (size_t p = 0; p < l.size();) {
                size_t e = l.find(',', p);
                g_shot_frames.push_back(std::stoi(l.substr(p, e - p)));
                if (e == std::string::npos) break;
                p = e + 1;
            }
        }
        else if (a == "--screenshot-at") { g_screenshot_frame = std::stoi(next()); g_screenshot_path = next(); }
#endif
#endif  // GT_DEV_TOOLS
        else { usage(); return 2; }
    }
    if (g_cfg.disc_path.empty()) g_cfg.disc_path = find_disc();
    if (g_cfg.disc_path.empty()) {
        usage();
        host_error_box("No disc image found.\n\nSet disc= under [game] in gtrecomp.ini to the path of your "
                       "Gran Turismo (USA) .cue or .chd file, or put the disc folder next to gtrecomp.exe.");
        return 2;
    }
    rt_log(0, "disc: %s", g_cfg.disc_path.c_str());
    if (!g_disc.open(g_cfg.disc_path)) {
        // exit code 2: RecompLauncher asks for the disc image again
        rt_log(0, "cannot open disc image %s", g_cfg.disc_path.c_str());
        host_error_box(("The disc image can't be read:\n" + g_cfg.disc_path +
                        "\n\nPick your Gran Turismo (USA) .cue file again (with its .bin beside it), or its .chd.").c_str());
        return 2;
    }

    uint32_t entry = 0, gp = 0, boot_size = 0;
    const char* boot_mod = nullptr;
    if (const char* why = load_boot_exe(entry, gp, boot_size, boot_mod)) wrong_disc(why);
    rt_log(0, "boot: %s, entry %08x (%x bytes)", boot_mod, entry, boot_size);
    void jukebox_load_discs();
    jukebox_load_discs();   // the extra music discs (Europe, Japan) for the Jukebox
#ifndef GT_HEADLESS_ONLY
    void custom_race_table_startup();
    custom_race_table_startup();   // no Custom Race car table yet: read it in the background
#endif

    host_init(0);
    gpu_init();
    spu_init();
    cdrom_init();
    mdec_init();
    timers_init();
    bios_init();
    pgxp_set_ws_scale(g_cfg.widescreen ? 0.75 : 1.0);

    CPU* c = &g_cpu;
    c->sr = 0x401;
    sched_at(EV_VBLANK, CYCLES_PER_FRAME);
    // SYSTEM.CNF: STACK = 801fff00
    g_exec = {entry, gp, 0x801FFF00u, 1, 0};
    // Each executable runs from here on a fresh host stack: switching to the
    // next one (hooks.cpp exec_trampoline) longjmps back to this point.
    setjmp(g_exec_jmp);
    g_exec_armed = true;
    for (int i = 0; i < 32; i++) c->r[i] = 0;
    c->in_irq = 0;
    c->r[28] = g_exec.gp;
    c->r[29] = c->r[30] = g_exec.sp;
    c->r[4] = g_exec.a0;
    c->r[5] = g_exec.a1;
    void bios_on_exec();
    bios_on_exec();
    rt_log(0, "starting %08x", g_exec.entry);
    rt_call(c, g_exec.entry);
    rt_log(0, "main returned");
    return 0;
}
