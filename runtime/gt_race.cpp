// GT mode's My Home and race screens redrawn: see front_end.h.
//
// Like the dealers these are GTMENU pages (gt_dealer.cpp fe_gt_page), known
// by name; their buttons are the town map's button table, matched to the
// page's links:
//   HOME            GARAGE.HTM, LOADSAVE.HTM, TRADE.HTM, EXIT (the map) and
//                   the four shortcuts (map, go race, my home, load & save)
//   GARAGE          LIST_GARAGE (the game's car list: its rows are the
//                   strings it prints, list-local, the cursor a wide box)
//   GARAGE-CAR      a car of the garage: the 3D car (CAR_SELECT), CARINFO_
//                   CHANGE (drive it), CARINFO_SPEC, CARINFO_MORE; colour,
//                   drivetrain, power and weight as strings
//   GTF             Go Race: GTF-GT (GT League), GTF-SPECIAL, GTF-TT (time
//                   trial), GTF-SPOT, VS (memory card battle)
//   GTF-GT          the four cups: GTF-GT-S / -C / -G / -W
//   GTF-SPECIAL     seven events (GTF-SPECIAL-FF / FR / 4 / L / JA / JB / BA)
//                   and GTF-SPECIAL2, the next page
//   GTF-SPECIAL2    six more (GTF-SPECIAL-MEGA / 300K / 11 / N / T / 112),
//                   GTF-SPECIAL back and GTF-HIFI (a link the game never
//                   shows: not drawn). The endurance races (300K, 11, 112)
//                   are one race on one course: shown like spot races
//   GTF-SPOT        five courses (GTF-SPOT-HIGH / GRAND / AUTUM / TRIAL / DEEP)
//   GTF-TT          eleven courses (COURSE1..COURSEB: straight into GTMAIN)
//                   and GTF-TT2, the next page
//   GTF-TT2         the ten reverse courses (COURSE1R..COURSEBR, no test
//                   course) and GTF-TT back. It has 16 buttons like the town
//                   map: front_end.cpp tells them apart by the screen id
//   an event        CHAMP_xx / SPOT_xx (ENTRY), EXIT, RACE_INFO (a cup or
//                   a special event); the event's name and description are
//                   pictures: the texts here are this file's
//   RACE-INFO       the event's courses and prize money (strings)
//   LOADSAVE        LOAD, SAVE, EXIT (my home) and the shortcuts
//   SAVE-*, LOAD-*, TRADE-*  the memory card pages (kCardPages): pictures with
//                   their texts baked in, so the texts are this file's
// The licence an event needs is shown by GTMENU's message screen 0x292 (with
// the event's screen as the previous one: cups 0x0E..0x11 in S C G W order,
// special events 0x17..0x1D), redrawn by gt_screens.cpp licence_needed.
#include "rt.h"
#include "front_end.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
constexpr uint32_t GARAGE = 0x8009BA9C, GARAGE_CUR = 0x8009B908, GARAGE_N = 0x8009B90A;

enum Kind { K_NONE, K_HOME, K_GARAGE, K_GCAR, K_GTF, K_LEAGUE, K_SPECIAL, K_SPECIAL2, K_SPOT, K_TT, K_TT2, K_EVENT, K_INFO, K_LOADSAVE, K_CARD };

struct Event {
    const char* page;
    const char* group;   // GT LEAGUE / SPECIAL EVENT / SPOT RACE
    const char* name;
    int races;
    int lic;             // 0 B, 1 A, 2 International A, -1 none
    const char* rule;
    const char* desc;
    const char* course;  // spot races: the course (COURSE.DAT name)
    char icon;           // S C G W (a cup), F R 4 L (a drivetrain), J K B (flags), M speedometer, N T a stock / tuned car, 0 a course
};
const Event kEvents[] = {
    {"GTF-GT-S", "GT LEAGUE", "SUNDAY CUP", 3, 0, "License holders, no restriction on car type",
     "The way into the GT League: an easy-going series to learn racecraft and your car, a good place to improve.", nullptr, 'S'},
    {"GTF-GT-C", "GT LEAGUE", "CLUBMAN CUP", 3, 1, "License holders, no restriction on car type",
     "A step up from Sunday racing: quicker rivals and closer battles for club drivers.", nullptr, 'C'},
    {"GTF-GT-G", "GT LEAGUE", "GRAN TURISMO CUP", 4, 1, "License holders, no restriction on car type",
     "Top-class drivers in hard-tuned cars: a high-calibre championship over four rounds.", nullptr, 'G'},
    {"GTF-GT-W", "GT LEAGUE", "GT WORLD CUP", 5, 2, "License holders, no restriction on car type",
     "The summit of the GT League: the fastest cars and drivers in the world over five rounds.", nullptr, 'W'},
    {"GTF-SPECIAL-FF", "SPECIAL EVENT", "FF CHALLENGE", 3, 0, "Front-engine, front-wheel drive cars only",
     "Front engine, front-wheel drive: a race of precision, carrying speed through the corners.", nullptr, 'F'},
    {"GTF-SPECIAL-FR", "SPECIAL EVENT", "FR CHALLENGE", 3, 0, "Front-engine, rear-wheel drive cars only",
     "The real sports car layout: front engine, rear-wheel drive, power and balance.", nullptr, 'R'},
    {"GTF-SPECIAL-4", "SPECIAL EVENT", "4WD CHALLENGE", 3, 0, "Four-wheel drive cars only",
     "The battle of the four-wheel drive sports cars: traction out of every corner.", nullptr, '4'},
    {"GTF-SPECIAL-L", "SPECIAL EVENT", "LIGHTWEIGHT K CUP", 3, 0, "Lightweight cars only",
     "Light cars, nimble handling: a race won on the brakes and in the corners.", nullptr, 'L'},
    {"GTF-SPECIAL-JA", "SPECIAL EVENT", "US vs JAPAN", 3, 1, "Japanese and American cars only",
     "Japan against America: the islands' technology against big-hearted power.", nullptr, 'J'},
    {"GTF-SPECIAL-JB", "SPECIAL EVENT", "UK vs JAPAN", 3, 1, "Japanese and British cars only",
     "British craft against Japanese engineering, head to head on the circuit.", nullptr, 'K'},
    {"GTF-SPECIAL-BA", "SPECIAL EVENT", "UK vs US", 3, 1, "British and American cars only",
     "The old world against the new: British sports cars take on American muscle.", nullptr, 'B'},
    {"GTF-SPECIAL-MEGA", "SPECIAL EVENT", "MEGASPEED CUP", 3, 1, "License holders, no restriction on car type",
     "Flat out on the fastest courses there are: the ultra-high-speed battle is won on the straights.", nullptr, 'M'},
    {"GTF-SPECIAL-300K", "SPECIAL EVENT", "GRAND VALLEY 300KM", 1, 2, "License holders, no restriction on car type",
     "A 300 km endurance race round Grand Valley Speedway, the most scenic course of all. Tyres and fuel count.", "circuit", 0},
    {"GTF-SPECIAL-11", "SPECIAL EVENT", "ALL-NIGHT ENDURANCE I", 1, 2, "License holders, no restriction on car type",
     "A midsummer night's endurance race on Special Stage Route 11, the city circuit built on the streets.", "outbahn", 0},
    {"GTF-SPECIAL-N", "SPECIAL EVENT", "NORMAL CAR SPEED CONTEST", 5, 1, "Normal cars only: no tuning parts, no race cars",
     "Showroom cars as they left the factory: which production car is the fastest in the world?", nullptr, 'N'},
    {"GTF-SPECIAL-T", "SPECIAL EVENT", "HARD-TUNED CAR SPEED CONTEST", 5, 2, "No racing-modified road cars",
     "Road cars tuned to the limit battle it out for the world's number one spot.", nullptr, 'T'},
    {"GTF-SPECIAL-112", "SPECIAL EVENT", "ALL-NIGHT ENDURANCE II", 1, 2, "No racing-modified road cars",
     "The second all-night race through Special Stage Route 11, this time without racing-modified cars.", "outbahn", 0},
    {"GTF-SPOT-HIGH", "SPOT RACE", "HIGH SPEED RING", 1, -1, "No restrictions on license or car type",
     "A single race on a fast oval-like ring: long sweepers and a flat-out straight. Try it for fun, and to learn.", "testline", 0},
    {"GTF-SPOT-GRAND", "SPOT RACE", "GRAND VALLEY EAST", 1, -1, "No restrictions on license or car type",
     "A race for beginners on the east section of the Grand Valley circuit.", "short", 0},
    {"GTF-SPOT-AUTUM", "SPOT RACE", "AUTUMN RING MINI", 1, -1, "No restrictions on license or car type",
     "A short, tight lap of the Autumn Ring's inner loop: a good place to start.", "mini", 0},
    {"GTF-SPOT-TRIAL", "SPOT RACE", "TRIAL MOUNTAIN", 1, -1, "No restrictions on license or car type",
     "Up into the hills: tunnels, a long downhill and tricky corners through the woods.", "mountain", 0},
    {"GTF-SPOT-DEEP", "SPOT RACE", "DEEP FOREST", 1, -1, "No restrictions on license or car type",
     "Through the forest: blind crests, fast bends and a tunnel under the trees.", "test_in2", 0},
};
// An event page's ENTRY link (GTMENU 0x80021778 checks the car on it).
const char* entry_of(const Event& e) {
    static const struct { const char* page; const char* entry; } kE[] = {
        {"GTF-GT-S", "CHAMP_CS"}, {"GTF-GT-C", "CHAMP_CC"}, {"GTF-GT-G", "CHAMP_CG"}, {"GTF-GT-W", "CHAMP_CW"},
        {"GTF-SPECIAL-FF", "CHAMP_SFF"}, {"GTF-SPECIAL-FR", "CHAMP_SFR"}, {"GTF-SPECIAL-4", "CHAMP_S4"}, {"GTF-SPECIAL-L", "CHAMP_SL"},
        {"GTF-SPECIAL-JA", "SPECIAL_JA"}, {"GTF-SPECIAL-JB", "SPECIAL_JB"}, {"GTF-SPECIAL-BA", "SPECIAL_BA"},
        {"GTF-SPECIAL-MEGA", "SPECIAL_MEGA"}, {"GTF-SPECIAL-300K", "SPECIAL_300K"}, {"GTF-SPECIAL-11", "SPECIAL_11"},
        {"GTF-SPECIAL-N", "CHAMP_SN"}, {"GTF-SPECIAL-T", "CHAMP_ST"}, {"GTF-SPECIAL-112", "SPECIAL_112"},
    };
    for (const auto& k : kE)
        if (!strcmp(k.page, e.page)) return k.entry;
    return "";
}
const Event* event_of(const std::string& page) {
    for (const Event& e : kEvents)
        if (page == e.page) return &e;
    return nullptr;
}

// The time trial's courses, COURSE1..COURSEB.
struct TtCourse { const char* name; const char* file; };
const TtCourse kTt[11] = {
    {"HIGH SPEED RING", "testline"}, {"AUTUMN RING MINI", "mini"}, {"GRAND VALLEY EAST", "short"},
    {"CLUBMAN STAGE R5", "shortway"}, {"TRIAL MOUNTAIN", "mountain"}, {"AUTUMN RING", "autumn"},
    {"DEEP FOREST", "test_in2"}, {"TEST COURSE", "speed"}, {"SPECIAL STAGE R5", "highway"},
    {"GRAND VALLEY", "circuit"}, {"SPECIAL STAGE R11", "outbahn"},
};
int tt_index(const std::string& to) {   // COURSEn, or COURSEnR (reverse)
    if ((to.size() != 7 && !(to.size() == 8 && to[7] == 'R')) || to.compare(0, 6, "COURSE") != 0) return -1;
    char ch = to[6];
    if (ch >= '1' && ch <= '9') return ch - '1';
    if (ch == 'A') return 9;
    if (ch == 'B') return 10;
    return -1;
}

// Load & Save and Trade: the memory card pages, each one picture in the game
// (its texts baked in). The card choice and the Yes / No of the pages without
// links are GTMENU's own cursors (u16): 0x8009ACE0 the card (0 = card 1),
// 0x8009ACE6 Yes / No (0 = Yes). Pages with links (OK / CANCEL) use the
// button table, except on the trade pages: their two choices are a cursor of
// their own, u16 0x80080602 (0 = OK at the left; moved by 0x80014658), the
// table's stays 1. Loading goes LOAD-LOADING -> LOADSAVE (no page of its own).
constexpr uint32_t CARD_CUR = 0x8009ACE0, YESNO_CUR = 0x8009ACE6, TRADE_CUR = 0x80080602;
struct CardPage {
    const char* page;
    char title;          // S save, L load, T trade
    char icon;           // c the cards, k done, b busy, x faulty, u unformatted, n no card, q no data, f full,
                         // t trade (garage <- card 2), g the garage, m money
    char choice;         // C a card (game cursor), Y yes / no (game cursor), L the links, 0 none (a message)
    const char* msg;
    const char* sub;
    const char* ok;      // the labels of the links OK / CANCEL (SAVEDONE_OK: OK)
    const char* cancel;
};
const CardPage kCardPages[] = {
    {"SAVE", 'S', 'c', 'C', "Choose the memory card to save to.", nullptr, nullptr, nullptr},
    {"SAVE-CONFIRM", 'S', 'c', 'Y', "Do you want to save?", "Your garage, credits and licenses are saved to the memory card.", nullptr, nullptr},
    {"SAVE-OVERWRITE", 'S', 'c', 'L', "This will overwrite the existing data.", "Is this OK?", "Overwrite", "Cancel"},
    {"SAVE-SAVING", 'S', 'b', 0, "Saving...", "Please do not remove the memory card.", nullptr, nullptr},
    {"SAVE-COMPLETE", 'S', 'k', 'L', "Save completed successfully.", nullptr, "OK", nullptr},
    {"SAVEDONE", 'S', 'k', 'L', "Save completed successfully.", nullptr, "OK", nullptr},
    {"SAVE-ERROR", 'S', 'x', 'Y', "An error occurred while saving to the memory card.", "Do you want to try again?", nullptr, nullptr},
    {"SAVE-CARDBREAK", 'S', 'x', 'Y', "This memory card is faulty.", "Do you want to try saving on another memory card?", nullptr, nullptr},
    {"SAVE-FORMAT", 'S', 'u', 'L', "The memory card has not been formatted.", "Do you want to format it?", "Format", "Cancel"},
    {"SAVE-FORMATTING", 'S', 'b', 0, "Formatting...", "Please do not remove the memory card.", nullptr, nullptr},
    {"SAVE-FORMATERROR", 'S', 'u', 0, "Format error.", nullptr, nullptr, nullptr},
    {"SAVE-FULL", 'S', 'f', 0, "Not enough space on the memory card.",
     "Please insert another memory card, or use the console's memory card manager to delete data you do not need.", nullptr, nullptr},
    {"SAVE-NOCARD", 'S', 'n', 0, "No memory card detected.", "Please insert a memory card.", nullptr, nullptr},
    {"SAVE-UNFORMAT", 'S', 'u', 0, "Memory card not formatted.", nullptr, nullptr, nullptr},
    {"LOAD", 'L', 'c', 'C', "Choose the memory card to load from.", nullptr, nullptr, nullptr},
    {"LOAD-CONFIRM", 'L', 'c', 'Y', "Do you want to load?", "Anything not saved since your last save will be lost.", nullptr, nullptr},
    {"LOAD-LOADING", 'L', 'b', 0, "Loading...", "Please do not remove the memory card.", nullptr, nullptr},
    {"LOAD-NOTFOUND", 'L', 'q', 0, "No game data was found.", nullptr, nullptr, nullptr},
    {"LOAD-ERROR", 'L', 'x', 'Y', "There has been an error in reading the data.", "Do you want to reload?", nullptr, nullptr},
    {"LOAD-CARDBREAK", 'L', 'x', 'Y', "The data on the memory card is corrupt.", "Load data from another memory card?", nullptr, nullptr},
    {"LOAD-FORMAT", 'L', 'u', 'Y', "The memory card is not formatted.", "Do you want to choose another memory card?", nullptr, nullptr},
    {"LOAD-INCORRECTDATA", 'L', 'x', 'Y', "The game data is incorrect.", "Do you want to load from another memory card?", nullptr, nullptr},
    {"LOAD-NOCARD", 'L', 'n', 0, "No memory card detected.", "Please insert a memory card.", nullptr, nullptr},
    {"TRADE", 'T', 't', 'L', "Please insert the memory card of the garage you are trading with into memory card slot 2.",
     "This trades cars from a memory card.", "Yes", "No"},
    {"TRADE-NOCARD", 'T', 'n', 'L', "No memory card is inserted in memory card slot 2.", nullptr, "Exit", nullptr},
    {"TRADE-LOADING", 'T', 'b', 0, "Reading garage data from memory card 2...", nullptr, nullptr, nullptr},
    {"TRADE-ERROR", 'T', 'x', 'L', "Reading of garage data from memory card 2 failed.", "Do you want to retry?", "Yes", "No"},
    {"TRADE-CARDBREAK", 'T', 'x', 'Y', "Memory card 2: this memory card is faulty.",
     "Do you wish to insert another memory card and try reading again?", nullptr, nullptr},
    {"TRADE-INCORRECTDATA", 'T', 'x', 'L', "The game data on memory card 2 is incorrect.",
     "Do you want to insert another memory card and try reading again?", "Yes", "No"},
    {"TRADE-NODATA", 'T', 'q', 'L', "There is no game data on memory card 2.",
     "Do you want to insert another memory card and try reading again?", "Yes", "No"},
    {"TRADE-NOCAR", 'T', 'g', 'L', "There is no car in the garage on memory card 2.",
     "Do you want to insert another memory card and try reading again?", "Yes", "No"},
    {"TRADE-UNFORMAT", 'T', 'u', 'L', "Memory card 2 has not been formatted.",
     "Do you want to insert another memory card and try reading again?", "Yes", "No"},
    {"TRADE-MONEY", 'T', 'm', 'L', "You don't have enough money.", nullptr, "OK", "Cancel"},
    {"TRADE-FULL", 'T', 'g', 'L', "The garage is full.", nullptr, "OK", nullptr},
    // TRADE-INFO (the cars on card 2), TRADE-BUY-CONF and TRADE-BUY stay the
    // game's: they need a memory card in slot 2, which this build never has.
};
const CardPage* card_page_of(const std::string& page) {
    for (const CardPage& e : kCardPages)
        if (page == e.page) return &e;
    return nullptr;
}

Kind kind_of(const std::string& n) {
    if (n == "HOME") return K_HOME;
    if (n == "LOADSAVE") return K_LOADSAVE;
    if (card_page_of(n)) return K_CARD;
    if (n == "GARAGE") return K_GARAGE;
    if (n == "GARAGE-CAR") return K_GCAR;
    if (n == "GTF") return K_GTF;
    if (n == "GTF-GT") return K_LEAGUE;
    if (n == "GTF-SPECIAL") return K_SPECIAL;
    if (n == "GTF-SPECIAL2") return K_SPECIAL2;
    if (n == "GTF-SPOT") return K_SPOT;
    if (n == "GTF-TT") return K_TT;
    if (n == "GTF-TT2") return K_TT2;
    if (n == "RACE-INFO") return K_INFO;
    if (event_of(n)) return K_EVENT;
    return K_NONE;
}

// What the page needs before it is redrawn: its own buttons all there.
bool page_ok(const FeGtPage& p, Kind k) {
    size_t n = p.btn.size();
    switch (k) {
    case K_HOME: return n == 8;
    case K_GARAGE: return n == 6;
    case K_GCAR: return n >= 4;
    case K_GTF: return n == 10;
    case K_LEAGUE: return n == 9;
    case K_SPECIAL: return n == 13;
    case K_SPECIAL2: return n == 12;   // GTF-HIFI has no button
    case K_SPOT: return n == 10;
    case K_TT: return n == 17;
    case K_TT2: return n == 16;
    case K_EVENT: return n == 2 || n == 3;
    case K_INFO: return n == 5;
    case K_LOADSAVE: return n == 7;
    default: return false;
    }
}

FeGtPage g_page;
Kind g_kind = K_NONE;
uint64_t g_page_at = ~0ull;
const Event* g_last_event = nullptr;   // the last event page (for RACE-INFO and the licence message)

uint64_t vbl() { return g_cpu.cycles / CYCLES_PER_FRAME; }
bool in_gtmenu() {
    const char* m = nullptr;
    dispatch_lookup(0x80010000u, &m);
    return m && strcmp(m, "gtmenu") == 0;
}

void refresh() {
    uint64_t now = vbl();
    if (now == g_page_at) return;
    g_page_at = now;
    g_kind = K_NONE;
    if (!in_gtmenu()) return;
    g_page.name.clear();
    bool ok = fe_gt_page(g_page);
    Kind k = kind_of(g_page.name);
    if (k == K_CARD) {
        // a memory card page: most have no links, so the button table stays the
        // last page's; with links, nothing is selected until the table is theirs
        if (!ok) { g_page.btn.clear(); g_page.sel = -1; }
        g_kind = k;
        return;
    }
    if (!ok || k == K_NONE || !page_ok(g_page, k)) return;
    g_kind = k;
    if (k == K_EVENT) g_last_event = event_of(g_page.name);
}
}  // namespace

bool gt_race_page() {
    refresh();
    return g_kind != K_NONE;
}
bool gt_race_showroom() {
    refresh();
    return g_kind == K_GCAR;
}

int gt_race_licence_needed(uint32_t prev) {
    // special events' screens: page 1's 0x17..0x1D (Megaspeed, page 2, is 0x1A), page 2's normal / tuned
    // car 0x14 / 0x15 and endurance races 0x1E..0x20; the event page seen last says which licence
    static const int kCup[4] = {0, 1, 1, 2}, kSpecial[7] = {0, 0, 0, 0, 1, 1, 1};
    int by_id = prev >= 0x0E && prev <= 0x11   ? kCup[prev - 0x0E]
                : prev >= 0x17 && prev <= 0x1D ? kSpecial[prev - 0x17]
                : prev == 0x14                 ? 1
                : prev == 0x15 || (prev >= 0x1E && prev <= 0x20) ? 2
                                               : -1;
    if (by_id < 0) return -1;
    return g_last_event && g_last_event->lic >= 0 ? g_last_event->lic : by_id;
}


// ---- Load & Save and Trade taken out, the Collection in Trade's place ----------------------
//
// Progress is saved by itself (autosave.cpp), so the Load & Save shortcut (the
// rail's last button on every GTMENU page with shortcuts) and My Home's LOAD &
// SAVE are gone: the game's buttons stay, the pointer is kept off them. Trade
// needs a second memory card this build never has: its button opens the
// Collection instead, a screen of this file's own (every car of the game, by
// country, the ones in the garage shown as they are, the others under a cover).
// While it is up the game gets no buttons (sio_pad.cpp gt_collection_pad).

namespace {
constexpr uint32_t LOC_CUR = 0x800A75FC, SCR_ID = 0x800A7854;

int link_button(const FeGtPage& p, const char* to) {
    for (size_t i = 0; i < p.btn.size(); i++)
        if (p.links[(size_t)p.btn[i]].to == to) return (int)i;
    return -1;
}
int exit_of(const FeGtPage& p) {   // EXIT: the first circle button at the left edge
    for (size_t i = 0; i < p.btn.size(); i++) {
        const FeGtLink& l = p.links[(size_t)p.btn[i]];
        if (l.circle && l.x0 < 30 && l.y0 > 60 && l.y0 < 90) return (int)i;
    }
    return -1;
}

struct CollCar { int id; int country; FeGtCar car; int owned; };
const char* const kCountry[3] = {"JAPAN", "UNITED KINGDOM", "UNITED STATES"};
const char kFlag[3] = {'J', 'K', 'U'};
struct Coll {
    bool open = false, swallow = false;
    int cur = 0, first = 0;          // the car under the cursor, the first line in view
    uint16_t held = 0;
    uint64_t held_since = 0, last_rep = 0;
} g_coll;

// Every car of GTMENU's list (0..177), by country (Japan, UK, USA), then maker, then the game's order.
const std::vector<CollCar>& coll_list() {
    static std::vector<CollCar> list;
    static uint64_t at = ~0ull;
    if (at == vbl()) return list;
    at = vbl();
    std::vector<int> owned(178, 0);
    int n = mem_r16(GARAGE_N);
    for (int i = 0; i < n && i < 100; i++) {
        int id = mem_r16(GARAGE + 96u * (uint32_t)i) & 0xFFF;
        if (id < 178) owned[(size_t)id]++;
    }
    static const char* kOrder = "tnhmaslvcd";
    std::vector<CollCar> v;
    for (int i = 0; i < 178; i++) {
        FeGtCar car = fe_gt_car(i);
        if (!car.ok || car.code.empty()) continue;
        char m = car.code[0];
        int country = m == 'l' || m == 'v' ? 1 : m == 'c' || m == 'd' ? 2 : 0;
        v.push_back({i, country, car, owned[(size_t)i]});
    }
    auto rank = [&](const CollCar& a) {
        const char* q = strchr(kOrder, a.car.code[0]);
        return a.country * 100000 + (q ? (int)(q - kOrder) : 99) * 1000 + a.id;
    };
    std::stable_sort(v.begin(), v.end(), [&](const CollCar& a, const CollCar& b) { return rank(a) < rank(b); });
    list = std::move(v);
    return list;
}

constexpr int COLL_COLS = 4;
// A car's place in the grid: its country's section, row and column.
struct Cell { int sec, row, col; };
Cell cell_of(const std::vector<CollCar>& l, int i) {
    int start = i;
    while (start > 0 && l[(size_t)start - 1].country == l[(size_t)i].country) start--;
    return {l[(size_t)i].country, (i - start) / COLL_COLS, (i - start) % COLL_COLS};
}
int first_of(const std::vector<CollCar>& l, int sec) {
    for (size_t i = 0; i < l.size(); i++)
        if (l[i].country == sec) return (int)i;
    return -1;
}
int count_of(const std::vector<CollCar>& l, int sec) {
    int n = 0;
    for (const CollCar& c : l) n += c.country == sec;
    return n;
}
// The car at (sec, row, col), the column clamped to the row; -1 when there is no such row.
int at_cell(const std::vector<CollCar>& l, int sec, int row, int col) {
    int f = first_of(l, sec), n = count_of(l, sec);
    if (f < 0 || row < 0 || row * COLL_COLS >= n) return -1;
    return f + std::min(row * COLL_COLS + col, n - 1);
}
int next_sec(const std::vector<CollCar>& l, int sec, int d) {
    for (int s = sec + d; s >= 0 && s < 3; s += d)
        if (count_of(l, s)) return s;
    return -1;
}

void coll_move(int dir) {   // 0 up, 1 right, 2 down, 3 left, 4 / 5 the previous / next country
    const std::vector<CollCar>& l = coll_list();
    if (l.empty()) return;
    int i = std::clamp(g_coll.cur, 0, (int)l.size() - 1);
    Cell c = cell_of(l, i);
    int to = i;
    if (dir == 1 && i + 1 < (int)l.size()) to = i + 1;
    if (dir == 3 && i > 0) to = i - 1;
    if (dir == 0) {
        to = at_cell(l, c.sec, c.row - 1, c.col);
        if (to < 0) {
            int s = next_sec(l, c.sec, -1);
            to = s < 0 ? i : at_cell(l, s, (count_of(l, s) - 1) / COLL_COLS, c.col);
        }
    }
    if (dir == 2) {
        to = at_cell(l, c.sec, c.row + 1, c.col);
        if (to < 0) {
            int s = next_sec(l, c.sec, 1);
            to = s < 0 ? i : at_cell(l, s, 0, c.col);
        }
    }
    if (dir == 4 || dir == 5) {
        int s = next_sec(l, c.sec, dir == 4 ? -1 : 1);
        if (s >= 0) to = first_of(l, s);
        else if (dir == 4) to = first_of(l, c.sec);
    }
    if (to != g_coll.cur) gt_menu_se(0);
    g_coll.cur = to;
}
}  // namespace

// My Home's pointer moves are ours: GARAGE and COLLECTION side by side, the rail
// (EXIT, MAP, GO RACE, MY HOME) at the left. dir 0 up, 1 right, 2 down, 3 left.
int gt_race_nav(int dir) {
    refresh();
    if (g_kind != K_HOME) return -1;
    const FeGtPage& p = g_page;
    int g = link_button(p, "GARAGE.HTM"), t = link_button(p, "TRADE.HTM"), e = exit_of(p);
    if (g < 0 || t < 0 || e < 0 || e + 3 >= (int)p.btn.size()) return -1;
    static int last_tile = -1, last_rail = -1;
    if (last_tile != g && last_tile != t) last_tile = g;
    if (last_rail < e || last_rail > e + 3) last_rail = e;
    int cur = (int)mem_r32(LOC_CUR);
    if (cur >= e && cur <= e + 3) {
        last_rail = cur;
        if (dir == 0) return std::max(e, cur - 1);
        if (dir == 2) return std::min(e + 3, cur + 1);
        if (dir == 1) return last_tile;
        return cur;
    }
    if (cur == g) {
        last_tile = g;
        return dir == 1 ? t : dir == 3 ? last_rail : cur;
    }
    if (cur == t) {
        last_tile = t;
        return dir == 3 ? g : cur;
    }
    return g;
}

// A button that is taken out: Load & Save (the rail's last shortcut, My Home's
// tile) and Go Race's memory card battle (VS).
bool gt_save_button(int i) {
    static FeGtPage p;
    static uint64_t at = ~0ull;
    static bool ok = false;
    if (at != vbl()) {
        at = vbl();
        p.name.clear();
        ok = in_gtmenu() && fe_gt_page(p);
    }
    if (ok) {
        if (i < 0 || i >= (int)p.btn.size()) return false;
        const std::string& to = p.links[(size_t)p.btn[(size_t)i]].to;
        return to.compare(0, 8, "LOADSAVE") == 0 || to == "VS";
    }
    uint32_t id = mem_r32(SCR_ID) & 0xFFFF;   // the licence classes and machine test: button 7
    return (id == 8 || id == 0x28) && i == 7;
}

// Per frame (GTMENU's page set-up): the pointer off Load & Save (a page opens with
// it on the button nearest the middle: My Home's LOAD & SAVE).
// The GT League opens on the cup used last (the Sunday Cup the first time), not
// on the game's pick (the button nearest the middle: the Gran Turismo Cup).
void gt_race_frame() {
    int cur = (int)mem_r32(LOC_CUR);
    {
        static std::string league_last = "GTF-GT-S";
        static uint64_t league_at = ~0ull;
        refresh();
        if (g_kind == K_LEAGUE) {
            uint64_t now = vbl();
            bool entry = league_at == ~0ull || now - league_at > 2;
            league_at = now;
            if (entry) {
                auto cup = [](const std::string& pg) {   // the button of a cup page (its link "GTF-GT-S.HTM")
                    for (size_t i = 0; i < g_page.btn.size(); i++) {
                        const std::string& t = g_page.links[(size_t)g_page.btn[i]].to;
                        if (t.substr(0, t.find('.')) == pg) return (int)i;
                    }
                    return -1;
                };
                int to = cup(league_last);
                if (to < 0) to = cup("GTF-GT-S");
                if (to >= 0 && to != cur) {
                    gt_put_pointer(to);
                    cur = to;
                    g_page_at = ~0ull;   // read the page again: its selection is the new one
                }
            } else if (cur >= 0 && cur < (int)g_page.btn.size()) {
                const std::string& to = g_page.links[(size_t)g_page.btn[(size_t)cur]].to;
                if (to.compare(0, 7, "GTF-GT-") == 0) league_last = to.substr(0, to.find('.'));
            }
        }
    }
    if (!gt_save_button(cur)) return;
    refresh();
    int to = g_kind == K_HOME ? link_button(g_page, "GARAGE.HTM") : 0;
    if (to >= 0 && to != cur) gt_put_pointer(to);
}

bool gt_collection_open() { return g_coll.open; }

// The pad as the game is about to read it (active-low bytes): the Collection
// opens on My Home's TRADE button (Cross) and takes every button while it is up.
bool gt_collection_pad(uint8_t& lo, uint8_t& hi) {
    uint16_t down = (uint16_t)~(lo | (uint16_t)hi << 8);
    static uint16_t prev = 0;
    uint16_t edge = down & (uint16_t)~prev;
    prev = down;
    if (!in_gtmenu()) {
        g_coll.open = g_coll.swallow = false;
        return false;
    }
    auto mask = [&] { lo = hi = 0xFF; return true; };
    if (g_coll.swallow) {   // the button that opened / closed it, until let go
        if (!down) g_coll.swallow = false;
        else return mask();
    }
    if (!g_coll.open) {
        if (!(edge & 0x4000)) return false;
        refresh();
        if (g_kind != K_HOME || g_page.sel < 0 || g_page.sel >= (int)g_page.links.size() ||
            g_page.links[(size_t)g_page.sel].to != "TRADE.HTM")
            return false;
        g_coll.open = true;
        g_coll.swallow = true;
        g_coll.cur = 0;
        g_coll.first = 0;
        g_coll.held = 0;
        return mask();
    }
    if (edge & 0x3000) {   // Triangle / Circle: back to My Home
        g_coll.open = false;
        g_coll.swallow = true;
        return mask();
    }
    uint64_t now = vbl();
    uint16_t dirs = down & 0xF0;
    bool press = false;
    if (dirs != g_coll.held) {
        g_coll.held = dirs;
        g_coll.held_since = now;
        press = dirs != 0;
    } else if (dirs && now - g_coll.held_since >= 20 && now != g_coll.last_rep && (now - g_coll.held_since) % 4 == 0) {
        press = true;
    }
    if (press) {
        g_coll.last_rep = now;
        coll_move(dirs & 0x10 ? 0 : dirs & 0x20 ? 1 : dirs & 0x40 ? 2 : 3);
    }
    if (edge & 0x0400) coll_move(4);   // L1
    if (edge & 0x0800) coll_move(5);   // R1
    return mask();
}

#ifdef GT_HEADLESS_ONLY
bool gt_race_build(FeCanvas&) { return false; }
#else
using namespace fe;

namespace {

const uint32_t INK = rgba(16, 18, 24), RACE = rgba(226, 36, 40), RACE_D = rgba(140, 16, 20), HOME_C = rgba(40, 110, 255),
               HOME_D = rgba(20, 60, 170);

const FeGtLink* link(const FeGtPage& p, int k) { return k >= 0 && k < (int)p.links.size() ? &p.links[(size_t)k] : nullptr; }
// The button of the link to `to`, -1 if none.
int button_of(const FeGtPage& p, const std::string& to) {
    for (size_t i = 0; i < p.btn.size(); i++)
        if (p.links[(size_t)p.btn[i]].to == to) return (int)i;
    return -1;
}
bool selected(const FeGtPage& p, const std::string& to) {
    const FeGtLink* l = link(p, p.sel);
    return l && l->to == to;
}
// EXIT: the first circle button at the left edge (x < 30); with the four shortcuts after it.
int exit_button(const FeGtPage& p) {
    for (size_t i = 0; i < p.btn.size(); i++) {
        const FeGtLink& l = p.links[(size_t)p.btn[i]];
        if (l.circle && l.x0 < 30 && l.y0 > 60 && l.y0 < 90) return (int)i;
    }
    return -1;
}
void rail(FeCanvas& c, const FeGtPage& p) {
    int e = exit_button(p);
    if (e >= 0) gt_rail(c, e, (int)p.btn.size() - e >= 5);
}

std::string strip(const std::string& s) {   // "1 5 0 0" -> "1500"
    std::string o;
    for (char ch : s)
        if (ch != ' ') o += ch;
    return o;
}
std::string thousands(const std::string& digits) {
    std::string d;
    for (char ch : digits)
        if (isdigit((unsigned char)ch)) d += ch;
    std::string o;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += ',';
        o += d[i];
    }
    return o;
}
std::string squash(const std::string& s) {   // upper case letters and digits only
    std::string o;
    for (char ch : s)
        if (isalnum((unsigned char)ch)) o += (char)toupper((unsigned char)ch);
    return o;
}

// The strings the game prints, joined per row (fragments on one line), sorted by y.
struct Row { float y, x0, x1; std::string s; };
std::vector<Row> rows(float ymax) {
    std::vector<FeString> v;
    for (const FeString& s : fe_strings())
        if (s.y1 <= ymax) v.push_back(s);
    // lines (centres within 4 px of the line's first), each left to right
    std::sort(v.begin(), v.end(), [](const FeString& a, const FeString& b) { return a.y0 + a.y1 < b.y0 + b.y1; });
    for (size_t i = 0, j; i < v.size(); i = j) {
        for (j = i + 1; j < v.size() && (float)(v[j].y0 + v[j].y1 - v[i].y0 - v[i].y1) * 0.5f <= 4; j++) {}
        std::stable_sort(v.begin() + (long)i, v.begin() + (long)j, [](const FeString& a, const FeString& b) { return a.x0 < b.x0; });
    }
    std::vector<Row> out;
    for (const FeString& s : v) {
        float my = (s.y0 + s.y1) * 0.5f;
        if (!out.empty() && std::fabs(out.back().y - my) <= 4 && s.x0 - out.back().x1 < 40) {
            if (s.s == "." || s.s == ",") {
                if (s.x0 >= out.back().x1 - 2) out.back().s += s.s;   // inside the row (a number's comma, "1."): left out
            } else {
                out.back().s += (s.x0 - out.back().x1 > 3 ? " " : "") + s.s;
            }
            out.back().x1 = std::max(out.back().x1, (float)s.x1);
        } else {
            out.push_back({my, (float)s.x0, (float)s.x1, s.s});
        }
    }
    return out;
}

// ---- drawings ------------------------------------------------------------------------

// The licence screens' polished trophy in the cup's metal (Sunday red, Clubman
// bronze, Gran Turismo silver, World gold), the cup's letter engraved on the bowl.
void trophy(FeCanvas& c, char letter, float cx, float cy, float s, bool dim) {
    int metal = letter == 'S' ? 4 : letter == 'C' ? 1 : letter == 'G' ? 2 : 3;
    int a = dim ? 150 : 255;
    float h = s * 0.86f;   // the trophy's height
    gt_hd_trophy(c, metal, cx, cy, h, a);
    c.layer();
    // the bowl's front runs from cy - 0.365 h (under the lip) to cy + 0.035 h; the letter in its upper middle
    static const uint32_t kEngrave[5] = {0, rgba(96, 42, 14), rgba(78, 84, 100), rgba(120, 66, 4), rgba(104, 12, 10)};
    uint32_t ink = (kEngrave[metal] & 0x00FFFFFFu) | ((uint32_t)a << 24), lit = rgba(255, 255, 255, a * 110 / 255);
    char t[2] = {letter, 0};
    float ly = cy - 0.20f * h, cap = 0.20f * h;
    c.text(t, cx + 0.008f * h, ly + 0.008f * h, cap, lit, lit, 0, 0);   // the cut's lit lower edge
    c.text(t, cx, ly, cap, ink, ink, 0, 0);
}

// A car seen from above with the driven wheels lit: F front, R rear, 4 all four; L a light car;
// N a stock car (no wheel lit), T a tuned one (wider, stripes and a rear wing).
void drivetrain(FeCanvas& c, char k, float cx, float cy, float s, bool sel) {
    float w = s * 0.34f, h = s * 0.74f;
    if (k == 'T') w *= 1.1f;
    uint32_t body = sel ? rgba(236, 240, 248) : rgba(200, 206, 220), dark = rgba(20, 22, 28), hot = ACCENT;
    if (k == 'L') { w *= 0.84f; h *= 0.82f; }
    float ww = s * (k == 'T' ? 0.11f : 0.09f), wh = s * 0.17f;
    for (int i = 0; i < 4; i++) {
        bool front = i < 2;
        float wx = cx + (i % 2 ? 1 : -1) * (w * 0.5f + ww * 0.25f), wy = cy + (front ? -1 : 1) * h * 0.3f;
        bool driven = k == '4' || (k == 'F' && front) || (k == 'R' && !front);
        uint32_t col = driven ? hot : rgba(60, 64, 76);
        c.rrect(wx - ww * 0.5f, wy - wh * 0.5f, wx + ww * 0.5f, wy + wh * 0.5f, ww * 0.3f, col, col);
    }
    c.rrect(cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f, w * 0.38f, body, rgba(150, 156, 172));
    c.rrect(cx - w * 0.36f, cy - h * 0.16f, cx + w * 0.36f, cy + h * 0.2f, w * 0.2f, dark, dark);   // cabin
    c.rect(cx - w * 0.3f, cy - h * 0.12f, cx + w * 0.3f, cy - h * 0.06f, rgba(90, 120, 170), rgba(90, 120, 170));
    // the engine at the front (F, R, 4)
    if (k != 'L') c.rrect(cx - w * 0.22f, cy - h * 0.44f, cx + w * 0.22f, cy - h * 0.26f, w * 0.06f, rgba(120, 126, 140), rgba(90, 96, 110));
    // the driveshaft from the engine to the driven axle
    uint32_t sh = rgba(255, 150, 80);
    if (k == 'R' || k == '4') c.line(cx, cy - h * 0.26f, cx, cy + h * 0.3f, s * 0.025f, sh);
    if (k == 'F' || k == '4') c.line(cx - w * 0.5f, cy - h * 0.3f, cx + w * 0.5f, cy - h * 0.3f, s * 0.025f, sh);
    if (k == 'R' || k == '4') c.line(cx - w * 0.5f, cy + h * 0.3f, cx + w * 0.5f, cy + h * 0.3f, s * 0.025f, sh);
    if (k == 'T') {   // racing stripes and a rear wing
        c.layer();
        c.rect(cx - w * 0.14f, cy - h * 0.48f, cx - w * 0.05f, cy - h * 0.17f, hot, hot);
        c.rect(cx + w * 0.05f, cy - h * 0.48f, cx + w * 0.14f, cy - h * 0.17f, hot, hot);
        c.rect(cx - w * 0.14f, cy + h * 0.21f, cx - w * 0.05f, cy + h * 0.46f, hot, hot);
        c.rect(cx + w * 0.05f, cy + h * 0.21f, cx + w * 0.14f, cy + h * 0.46f, hot, hot);
        c.rrect(cx - w * 0.62f, cy + h * 0.46f, cx + w * 0.62f, cy + h * 0.56f, s * 0.012f, rgba(40, 44, 56), dark);
        c.rect(cx - w * 0.3f, cy + h * 0.4f, cx - w * 0.22f, cy + h * 0.47f, rgba(40, 44, 56), rgba(40, 44, 56));
        c.rect(cx + w * 0.22f, cy + h * 0.4f, cx + w * 0.3f, cy + h * 0.47f, rgba(40, 44, 56), rgba(40, 44, 56));
    }
    if (k == 'L') {   // a feather of weight: "kg" with a down arrow
        c.layer();
        c.text("kg", cx, cy + h * 0.33f, s * 0.12f, INK, INK, 0, 1);
    }
}

// A flag in a box: J Japan, U U.S.A., K U.K.
void flag(FeCanvas& c, char k, float x0, float y0, float x1, float y1) {
    float w = x1 - x0, h = y1 - y0;
    uint32_t white = rgba(244, 244, 246), red = rgba(206, 26, 40), blue = rgba(20, 40, 110);
    c.rect(x0 - 2, y0 - 2, x1 + 2, y1 + 2, rgba(0, 0, 0, 120), rgba(0, 0, 0, 120));
    if (k == 'J') {
        c.rect(x0, y0, x1, y1, white, rgba(214, 216, 222));
        c.disc(x0 + w * 0.5f, y0 + h * 0.5f, h * 0.3f, red, rgba(170, 14, 30));
    } else if (k == 'U') {
        for (int i = 0; i < 7; i++) {
            uint32_t col = i % 2 ? white : red;
            c.rect(x0, y0 + h * i / 7, x1, y0 + h * (i + 1) / 7, col, col);
        }
        c.rect(x0, y0, x0 + w * 0.42f, y0 + h * 4 / 7, blue, blue);
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 4; i++)
                c.disc(x0 + w * (0.06f + 0.1f * i), y0 + h * (0.09f + 0.17f * j), h * 0.03f, white, white);
    } else {
        c.rect(x0, y0, x1, y1, blue, blue);
        float t = h * 0.2f;
        c.line(x0, y0, x1, y1, t, white);
        c.line(x0, y1, x1, y0, t, white);
        c.line(x0, y0, x1, y1, t * 0.4f, red);
        c.line(x0, y1, x1, y0, t * 0.4f, red);
        c.rect(x0, y0 + h * 0.36f, x1, y0 + h * 0.64f, white, white);
        c.rect(x0 + w * 0.42f, y0, x0 + w * 0.58f, y1, white, white);
        c.rect(x0, y0 + h * 0.42f, x1, y0 + h * 0.58f, red, red);
        c.rect(x0 + w * 0.46f, y0, x0 + w * 0.54f, y1, red, red);
    }
}
void vs_flags(FeCanvas& c, char k, float cx, float cy, float s) {
    char a = k == 'J' ? 'U' : 'K', b = k == 'B' ? 'U' : 'J';
    float fw = s * 0.42f, fh = fw * 0.62f;
    flag(c, a, cx - s * 0.48f, cy - fh * 0.9f, cx - s * 0.48f + fw, cy + fh * 0.1f);
    flag(c, b, cx + s * 0.06f, cy - fh * 0.1f, cx + s * 0.06f + fw, cy + fh * 0.9f);
    c.layer();
    c.text("VS", cx, cy, s * 0.2f, WHITE, SOFT, 0, 0, 2.5f * c.u);
}

// A speedometer, the needle pinned near the top of the scale (Megaspeed).
void speedometer(FeCanvas& c, float cx, float cy, float r, bool sel) {
    uint32_t rim = sel ? rgba(236, 240, 248) : rgba(200, 206, 220);
    c.disc(cx, cy, r, rim, rgba(150, 156, 172));
    c.disc(cx, cy, r * 0.88f, rgba(20, 22, 30), rgba(10, 11, 15));
    c.layer();
    const float a0 = 2.356f, span = 4.712f;   // from lower left round to lower right
    for (int i = 0; i <= 12; i++) {
        float an = a0 + span * (float)i / 12.0f;
        uint32_t col = i >= 10 ? rgba(255, 70, 50) : rim;
        float r0 = i % 2 ? 0.66f : 0.58f;
        c.line(cx + std::cos(an) * r * r0, cy + std::sin(an) * r * r0, cx + std::cos(an) * r * 0.78f, cy + std::sin(an) * r * 0.78f,
               r * (i % 2 ? 0.035f : 0.06f), col);
    }
    c.layer();
    float an = a0 + span * 0.94f;
    c.line(cx, cy, cx + std::cos(an) * r * 0.72f, cy + std::sin(an) * r * 0.72f, r * 0.07f, ACCENT);
    c.disc(cx, cy, r * 0.1f, rim, rim);
    c.layer();
    c.text("MEGA", cx, cy + r * 0.48f, r * 0.24f, WHITE, SOFT, 0, 1);
}

// A stopwatch (time trial).
void stopwatch(FeCanvas& c, float cx, float cy, float r, uint32_t col, double t) {
    c.rect(cx - r * 0.14f, cy - r * 1.32f, cx + r * 0.14f, cy - r * 1.02f, col, col);
    c.rect(cx - r * 0.3f, cy - r * 1.42f, cx + r * 0.3f, cy - r * 1.28f, col, col);
    c.disc(cx, cy, r, col, col);
    c.disc(cx, cy, r * 0.82f, rgba(20, 22, 30), rgba(10, 11, 15));
    for (int i = 0; i < 12; i++) {
        float an = i * 3.14159f / 6;
        c.line(cx + std::cos(an) * r * 0.62f, cy + std::sin(an) * r * 0.62f, cx + std::cos(an) * r * 0.74f, cy + std::sin(an) * r * 0.74f,
               r * 0.05f, col);
    }
    float an = (float)std::fmod(t * 1.5, 6.2832) - 1.5708f;
    c.line(cx, cy, cx + std::cos(an) * r * 0.66f, cy + std::sin(an) * r * 0.66f, r * 0.07f, ACCENT);
    c.disc(cx, cy, r * 0.09f, col, col);
}

// The icon of an event.
void event_icon(FeCanvas& c, const Event& e, float cx, float cy, float s, bool sel) {
    if (e.icon == 'S' || e.icon == 'C' || e.icon == 'G' || e.icon == 'W') trophy(c, e.icon, cx, cy, s, false);
    else if (e.icon == 'F' || e.icon == 'R' || e.icon == '4' || e.icon == 'L') drivetrain(c, e.icon, cx, cy, s, sel);
    else if (e.icon == 'J' || e.icon == 'K' || e.icon == 'B') vs_flags(c, e.icon, cx, cy, s);
    else if (e.icon == 'N' || e.icon == 'T') drivetrain(c, e.icon, cx, cy, s, sel);
    else if (e.icon == 'M') speedometer(c, cx, cy, s * 0.42f, sel);
}

// A tile: selected (white, lifted), or a dark panel; an accent bar along the top.
void tile(FeCanvas& c, float x0, float y0, float x1, float y1, bool sel, uint32_t accent, uint32_t accent_d) {
    float u = c.u;
    if (sel) {
        float p = 0.5f + 0.5f * (float)std::sin((double)c.t / 60.0 * 4.0);
        c.rrect(x0 - 10 * u, y0 - 10 * u, x1 + 10 * u, y1 + 10 * u, 22 * u, rgba(255, 112, 28, (int)(50 + 40 * p)), rgba(255, 112, 28, 16));
        c.rrect(x0 - 3 * u, y0 - 3 * u, x1 + 3 * u, y1 + 3 * u, 17 * u, ACCENT, ACCENT_D);
    }
    c.rrect(x0, y0, x1, y1, 14 * u, sel ? rgba(26, 29, 38, 248) : PANEL, sel ? rgba(10, 11, 16, 250) : PANEL_D);
    c.rrect(x0, y0, x1, y0 + 8 * u, 4 * u, accent, accent_d);
}

// The page's own buttons (before EXIT) laid out as the game has them: in
// rows (link centres within 40 px of each other), each row left to right,
// spread evenly over the area; tiles at most tw x th.
struct Placed { int k; float x0, y0, x1, y1; };
std::vector<Placed> place(const FeGtPage& p, float ax0, float ay0, float ax1, float ay1, float tw, float th) {
    int e = exit_button(p);
    int n = e >= 0 ? e : (int)p.btn.size();
    struct It { int k; float x, y; };
    std::vector<It> its;
    for (int i = 0; i < n; i++) {
        const FeGtLink& l = p.links[(size_t)p.btn[(size_t)i]];
        its.push_back({p.btn[(size_t)i], (l.x0 + l.x1) * 0.5f, (l.y0 + l.y1) * 0.5f});
    }
    std::sort(its.begin(), its.end(), [](const It& a, const It& b) { return a.y < b.y; });
    std::vector<std::vector<It>> rws;
    for (const It& it : its) {
        if (rws.empty() || it.y - rws.back().front().y > 40) rws.push_back({});
        rws.back().push_back(it);
    }
    size_t cols = 1;
    for (auto& r : rws) {
        std::sort(r.begin(), r.end(), [](const It& a, const It& b) { return a.x < b.x; });
        cols = std::max(cols, r.size());
    }
    float gap = 28 * (ay1 - ay0) / 664.0f;
    tw = std::min(tw, (ax1 - ax0 - gap * (float)(cols - 1)) / (float)cols);
    th = std::min(th, (ay1 - ay0 - gap * (float)(rws.size() - 1)) / (float)std::max<size_t>(1, rws.size()));
    float total_h = th * (float)rws.size() + gap * (float)(rws.size() - 1), y = ay0 + (ay1 - ay0 - total_h) * 0.5f;
    std::vector<Placed> out;
    for (const auto& r : rws) {
        float row_w = tw * (float)r.size() + gap * (float)(r.size() - 1), x = ax0 + (ax1 - ax0 - row_w) * 0.5f;
        for (const It& it : r) {
            out.push_back({it.k, x, y, x + tw, y + th});
            x += tw + gap;
        }
        y += th + gap;
    }
    return out;
}

// The left panel describing what is selected: kicker, title, lines of text.
void side_panel(FeCanvas& c, float x0, float y0, float x1, float y1, uint32_t accent, uint32_t accent_d) {
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * c.u);
    c.rect(x0, y0, x1, y0 + 6 * c.u, accent, accent_d);
}
float title_text(FeCanvas& c, const std::string& s, float x, float y, float cap, float room) {
    float w = c.text_w(s, cap, 0);
    if (w > room) cap *= room / w;
    c.text(s, x, y, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 2.5f * c.u);
    return cap;
}
float para(FeCanvas& c, const std::string& s, float x, float y, float cap, float room, uint32_t col, float lead = 1.62f) {
    for (const std::string& l : fe_wrap(s, cap, room)) {
        c.text(l, x, y, cap, col, col, -1, 1);
        y += cap * lead;
    }
    return y;
}
// "B LICENSE" chip with the badge.
void lic_line(FeCanvas& c, int lic, float x, float y, float s, float room = 0) {
    if (lic < 0) {
        c.text("NO LICENSE NEEDED", x, y, s * 0.42f, rgba(70, 210, 140), rgba(70, 210, 140), -1, 1);
        return;
    }
    gt_lic_badge(c, lic, x + s * 0.5f, y, s);
    c.layer();
    const char* t = lic == 0 ? "B-CLASS LICENSE" : lic == 1 ? "A-CLASS LICENSE" : "INTERNATIONAL A-CLASS LICENSE";
    float cap = s * 0.36f, w = c.text_w(t, cap, 1);
    if (room > 0 && w > room - s * 1.25f) cap *= (room - s * 1.25f) / w;   // fits the panel
    c.text(t, x + s * 1.25f, y, cap, SOFT, SOFT, -1, 1);
}

const char* kCrumbRace = "SIMULATION MODE  /  GO RACE";

// ---- My Home ---------------------------------------------------------------------------

// The car in use, a wide panel.
void car_banner(FeCanvas& c, float x0, float y0, float x1, float y1) {
    float u = c.u;
    FeGtCar car = fe_gt_current_car();
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x0 + 8 * u, y1, HOME_C, HOME_D);
    c.text("CAR IN USE", x0 + 44 * u, y0 + 40 * u, 17 * u, DIM, DIM, -1, 1);
    if (car.count > 0) {
        char b[32];
        snprintf(b, sizeof b, car.count == 1 ? "%d CAR IN GARAGE" : "%d CARS IN GARAGE", car.count);
        c.text(b, x1 - 40 * u, y0 + 40 * u, 17 * u, DIM, DIM, 1, 1);
    }
    float my = (y0 + y1) * 0.5f + 14 * u, tx = x0 + 44 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, tx + 50 * u, my, 82 * u);
        tx += 130 * u;
    }
    c.layer();
    if (car.ok) {
        float cap = title_text(c, car.name, tx, my - 14 * u, 42 * u, x1 - 420 * u - tx);
        (void)cap;
        c.text(car.grade, tx + 2 * u, my + 30 * u, 21 * u, SOFT, SOFT, -1, 1);
        char lb[32];
        snprintf(lb, sizeof lb, "%d lb", (int)std::floor(car.kg * 2.20462));
        c.stat(x1 - 360 * u, x1 - 40 * u, my + 6 * u, "WEIGHT", lb, 24 * u);
    } else {
        c.text("No car yet", tx, my - 14 * u, 42 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2.5f * u);
        c.text("Buy one at a dealer: the races need a car.", tx + 2 * u, my + 30 * u, 21 * u, SOFT, SOFT, -1, 1);
    }
}

// A garage door with a car's nose under it.
void garage_icon(FeCanvas& c, float cx, float cy, float s, uint32_t col) {
    float w = s * 0.5f, h = s * 0.42f;
    c.quad(cx - w * 1.12f, cy - h * 0.62f, cx, cy - h * 1.25f, cx + w * 1.12f, cy - h * 0.62f, cx, cy - h * 1.25f, col, col);
    c.rect(cx - w, cy - h * 0.66f, cx + w, cy + h, col, col);
    uint32_t d = rgba(20, 22, 30);
    c.rect(cx - w * 0.8f, cy - h * 0.4f, cx + w * 0.8f, cy + h, d, d);
    for (int i = 0; i < 3; i++) c.rect(cx - w * 0.8f, cy - h * 0.4f + i * h * 0.16f, cx + w * 0.8f, cy - h * 0.34f + i * h * 0.16f, col, col);
    c.rrect(cx - w * 0.62f, cy + h * 0.28f, cx + w * 0.62f, cy + h * 0.82f, h * 0.12f, col, col);
    c.disc(cx - w * 0.4f, cy + h * 0.55f, h * 0.09f, d, d);
    c.disc(cx + w * 0.4f, cy + h * 0.55f, h * 0.09f, d, d);
}
void collection_icon(FeCanvas& c, float cx, float cy, float s, uint32_t col);

void home(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_home", 0.35f, "SIMULATION MODE  /  MY HOME", "MY HOME");
    rail(c, p);
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u;
    car_banner(c, x0, 236 * u, x1, 410 * u);
    struct Item { const char* to; const char* name; const char* desc; int icon; };
    // Load & Save is gone (progress saves itself); TRADE's button opens the Collection
    static const Item kItems[2] = {
        {"GARAGE.HTM", "GARAGE", "The cars you own: choose the one you drive, look over its specifications.", 0},
        {"TRADE.HTM", "COLLECTION", "Every car in the game by country: see how many you own on the way to all of them.", 2},
    };
    float gap = 40 * u, cw = (x1 - x0 - gap) / 2, y0 = 450 * u, y1 = 900 * u;
    for (int i = 0; i < 2; i++) {
        const Item& it = kItems[i];
        if (button_of(p, it.to) < 0) continue;
        bool sel = selected(p, it.to);
        float a = x0 + i * (cw + gap), lift = sel ? 12 * u : 0, ty0 = y0 - lift, ty1 = y1 - lift;
        tile(c, a, ty0, a + cw, ty1, sel, HOME_C, HOME_D);
        float cx = a + cw * 0.5f, cy = ty0 + 150 * u;
        c.disc(cx, cy, 96 * u, sel ? rgba(40, 110, 255, 70) : rgba(255, 255, 255, 16), rgba(255, 255, 255, 0));
        uint32_t ic = sel ? WHITE : SOFT;
        if (it.icon == 0) garage_icon(c, cx, cy, 150 * u, ic);
        else collection_icon(c, cx, cy, 150 * u, ic);
        c.layer();
        c.text(it.name, a + 36 * u, ty0 + 300 * u, 34 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        para(c, it.desc, a + 36 * u, ty0 + 352 * u, 20 * u, cw - 72 * u, sel ? SOFT : DIM);
    }
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// ---- Garage ------------------------------------------------------------------------------

void garage(FeCanvas& c, const FeGtPage& p) {
    gt_frame(c, "fe_home", 0.55f, "SIMULATION MODE  /  MY HOME", "GARAGE");
    rail(c, p);
    gt_garage_build(c, selected(p, "LIST_GARAGE"));   // the cars, sorted (gt_garage.cpp)
}

// A garage car: the game's 3D car, its facts and the three choices.
void garage_car(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_home", 0.15f, "SIMULATION MODE  /  MY HOME  /  GARAGE", "GARAGE");
    rail(c, p);
    // the car: CAR_SELECT (186, 55)-(607, 297) of 640 x 480, the game's 3D layer at half that
    float sx0 = 93, sy0 = 27, sx1 = 304, sy1 = 149;
    float k = std::min(1060 * u / (sx1 - sx0), 560 * u / (sy1 - sy0));
    float dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, cx = c.X0 + 830 * u, dy0 = 250 * u;
    c.disc(cx, dy0 + dh * 0.78f, dw * 0.42f, rgba(255, 255, 255, 30), rgba(255, 255, 255, 0));
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();
    int gi = gt_garage_car_index();
    FeGtCar car = gi >= 0 ? fe_gt_car(mem_r16(GARAGE + 96u * (uint32_t)gi) & 0xFFF) : FeGtCar();
    bool using_it = car.ok && gi == (int16_t)mem_r16(GARAGE_CUR);
    // the strings: the colour (top), DRIVETRAIN xx, nnnHP, nnnnlb
    std::string colour, drive, hp, lb;
    for (const Row& r : rows(400)) {
        if (r.s.compare(0, 10, "DRIVETRAIN") == 0) drive = strip(r.s.substr(10));
        else if (r.s.size() > 2 && r.s.compare(r.s.size() - 2, 2, "HP") == 0) hp = strip(r.s.substr(0, r.s.size() - 2)) + " HP";
        else if (r.s.size() > 2 && r.s.compare(r.s.size() - 2, 2, "lb") == 0) lb = strip(r.s.substr(0, r.s.size() - 2)) + " lb";
        else if (r.y < 150 && colour.empty()) colour = r.s;
    }
    float px0 = c.X1 - 96 * u - 520 * u, px1 = c.X1 - 96 * u, py0 = 236 * u, py1 = 900 * u;
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, HOME_C, HOME_D);
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u, ty = py0 + 60 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, px1 - 80 * u, py0 + 76 * u, 72 * u);
        c.layer();
    }
    c.text(using_it ? "CAR IN USE" : "IN YOUR GARAGE", tx, ty, 17 * u, using_it ? rgba(120, 170, 255) : DIM,
           using_it ? rgba(120, 170, 255) : DIM, -1, 1);
    ty += 54 * u;
    std::string nm = car.ok ? car.name : std::string();
    for (const std::string& l : fe_wrap(nm, 32 * u, w - 110 * u)) {
        c.text(l, tx, ty, 32 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        ty += 44 * u;
    }
    if (car.ok) c.text(car.grade, tx, ty, 21 * u, SOFT, SOFT, -1, 1);
    float sy = std::max(py0 + 214 * u, ty + 46 * u);
    if (!colour.empty()) { c.stat(tx, px1 - 40 * u, sy, "COLOR", fe_upper(colour), 20 * u); sy += 52 * u; }
    if (!drive.empty()) { c.stat(tx, px1 - 40 * u, sy, "DRIVETRAIN", drive, 22 * u); sy += 52 * u; }
    if (!hp.empty()) { c.stat(tx, px1 - 40 * u, sy, "POWER", hp, 22 * u); sy += 52 * u; }
    if (!lb.empty()) { c.stat(tx, px1 - 40 * u, sy, "WEIGHT", lb, 22 * u); sy += 52 * u; }
    // the choices: drive this car, specifications, about the car
    struct Ch { const char* to; const char* name; };
    static const Ch kCh[3] = {{"CARINFO_CHANGE", "DRIVE THIS CAR"}, {"CARINFO_SPEC", "SPECIFICATIONS"}, {"CARINFO_MORE", "ABOUT THE CAR"}};
    float by = py1 - 3 * 70 * u - 30 * u;
    for (const Ch& ch : kCh) {
        if (button_of(p, ch.to) < 0) continue;
        bool sel = selected(p, ch.to);
        c.card(tx + (sel ? 12 * u : 0), by, px1 - 40 * u, by + 58 * u, sel, false, ch.to[8] == 'C' ? HOME_C : ACCENT);
        uint32_t tc = sel ? INK : WHITE;
        c.text(ch.name, tx + 56 * u + (sel ? 12 * u : 0), by + 29 * u, 22 * u, tc, tc, -1, 1);
        by += 70 * u;
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// ---- Go Race -------------------------------------------------------------------------------

void gtf(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_race", 0.35f, kCrumbRace, "GO RACE");
    c.text("Gran Turismo Foundation: the races of GT mode", c.X0 + 96 * u, 176 * u, 22 * u, SOFT, SOFT, -1, 1);
    rail(c, p);
    struct Item { const char* to; const char* kick; const char* name; const char* desc; };
    static const Item kItems[5] = {
        {"GTF-GT.HTM", "GTF RECOGNIZED CHAMPIONSHIPS", "GT LEAGUE", "Four championships from the Sunday Cup to the GT World Cup. Licenses decide which you can enter."},
        {"GTF-SPECIAL.HTM", "ONE-MAKE AND THEME SERIES", "SPECIAL EVENTS", "Series for one kind of car: front, rear or four-wheel drive, lightweights, countries against each other."},
        {"GTF-TT.HTM", "BEAT THE RECORD", "TIME TRIAL", "Alone on the course of your choice, against the clock."},
        {"GTF-SPOT.HTM", "NO LICENSE REQUIRED", "SPOT RACE", "A single race on one of five courses: for fun, and to learn."},
        {"VS", "TWO PLAYERS", "MEMORY CARD BATTLE", "Race a friend's car from their memory card."},
    };
    float ax0 = c.X0 + 860 * u, ax1 = c.X1 - 96 * u, ay0 = 236 * u, ay1 = 900 * u;
    FeGtPage q = p;   // the memory card battle is taken out (gt_save_button keeps the pointer off it)
    q.btn.clear();
    for (int b : p.btn)
        if (p.links[(size_t)b].to != "VS") q.btn.push_back(b);
    std::vector<Placed> pl = place(q, ax0, ay0, ax1, ay1, 440 * u, 290 * u);
    const Item* cur = nullptr;
    for (const Placed& t : pl) {
        const FeGtLink& l = p.links[(size_t)t.k];
        const Item* it = nullptr;
        int idx = 0;
        for (int i = 0; i < 5; i++)
            if (l.to == kItems[i].to) { it = &kItems[i]; idx = i; }
        if (!it || idx == 4) continue;
        bool sel = t.k == p.sel;
        if (sel) cur = it;
        tile(c, t.x0, t.y0, t.x1, t.y1, sel, RACE, RACE_D);
        float ix = t.x0 + 90 * u, iy = (t.y0 + t.y1) * 0.5f + 6 * u;
        uint32_t ic = sel ? WHITE : SOFT;
        switch (idx) {
        case 0: gt_fe_trophy(c, sel ? 3 : 2, ix, iy - 4 * u, 130 * u); break;
        case 1: drivetrain(c, 'R', ix, iy, 140 * u, sel); break;
        case 2: stopwatch(c, ix, iy + 8 * u, 46 * u, ic, (double)c.t / 60.0); break;
        case 3: fe_course_map(c, "short", ix - 70 * u, iy - 60 * u, ix + 70 * u, iy + 60 * u); break;
        }
        c.layer();
        // the kicker over as many lines as it needs, the name under it: the block centred in the tile
        float tx = t.x0 + 180 * u, room = t.x1 - tx - 24 * u;
        std::vector<std::string> kl = fe_wrap(it->kick, 15 * u, room);
        float kh = 22 * u, bh = kh * (float)kl.size() + 46 * u;
        float ky = (t.y0 + t.y1) * 0.5f + 4 * u - bh * 0.5f + kh * 0.5f;
        for (const std::string& l : kl) {
            c.text(l, tx, ky, 15 * u, ACCENT, rgba(255, 150, 80), -1, 1);
            ky += kh;
        }
        title_text(c, it->name, tx, ky + 24 * u, 30 * u, room);
    }
    // the selected item, at the left
    float lx0 = c.X0 + 300 * u, lx1 = ax0 - 40 * u;
    side_panel(c, lx0, ay0, lx1, ay1, RACE, RACE_D);
    if (cur) {
        c.text(cur->kick, lx0 + 40 * u, ay0 + 60 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
        float y = ay0 + 120 * u;
        for (const std::string& l : fe_wrap(cur->name, 42 * u, lx1 - lx0 - 80 * u)) {
            c.text(l, lx0 + 40 * u, y, 42 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
            y += 54 * u;
        }
        para(c, cur->desc, lx0 + 40 * u, y + 20 * u, 22 * u, lx1 - lx0 - 80 * u, SOFT);
    } else {
        para(c, "Choose a kind of race.", lx0 + 40 * u, ay0 + 80 * u, 22 * u, lx1 - lx0 - 80 * u, SOFT);
    }
    FeGtCar car = fe_gt_current_car();
    if (car.ok) {
        c.text("YOUR CAR", lx0 + 40 * u, ay1 - 110 * u, 16 * u, DIM, DIM, -1, 1);
        title_text(c, car.name, lx0 + 40 * u, ay1 - 64 * u, 28 * u, lx1 - lx0 - 80 * u);
    }
    c.footer({{3, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// The left panel for an event: its group, name, races, licence, rule, text.
void event_panel(FeCanvas& c, const Event& e, float x0, float y0, float x1, float y1, bool big) {
    float u = c.u, tx = x0 + 40 * u, room = x1 - x0 - 80 * u;
    side_panel(c, x0, y0, x1, y1, RACE, RACE_D);
    c.text(e.group, tx, y0 + 56 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    float y = y0 + (big ? 124 : 112) * u, cap = big ? 54 * u : 40 * u;
    for (const std::string& l : fe_wrap(e.name, cap, room)) {
        c.text(l, tx, y, cap, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
        y += cap * 1.25f;
    }
    if (e.races > 1) {
        char b[24];
        snprintf(b, sizeof b, "%d RACES", e.races);
        c.text(b, tx, y + 2 * u, 22 * u, SOFT, SOFT, -1, 1);
        y += 50 * u;
    } else {
        c.text("ONE RACE", tx, y + 2 * u, 22 * u, SOFT, SOFT, -1, 1);
        y += 50 * u;
    }
    lic_line(c, e.lic, tx, y + 28 * u, 62 * u, room);
    y += 86 * u;
    y = para(c, e.rule, tx, y, 20 * u, room, rgba(255, 196, 90), 1.45f);   // wrapped to the panel
    y += 22 * u;
    para(c, e.desc, tx, y, big ? 23 * u : 21 * u, room, SOFT);
}

void league(FeCanvas& c, const FeGtPage& p, Kind k) {
    float u = c.u;
    const char* title = k == K_LEAGUE ? "GT LEAGUE" : "SPECIAL EVENTS";
    gt_frame(c, "fe_race", 0.4f, kCrumbRace, title);
    c.text(k == K_LEAGUE ? "GTF recognized championships" : k == K_SPECIAL2 ? "Speed contests and endurance races" : "Series for one kind of car",
           c.X0 + 96 * u, 176 * u, 22 * u, SOFT, SOFT, -1, 1);
    rail(c, p);
    float ax0 = c.X0 + 860 * u, ax1 = c.X1 - 96 * u, ay0 = 236 * u, ay1 = 900 * u;
    float tw = k == K_LEAGUE ? 440 * u : 236 * u, th = k == K_LEAGUE ? 316 * u : 250 * u;
    std::vector<Placed> pl;
    if (k == K_SPECIAL2) {   // the tabs at the top right are not tiles: the six events get the whole area
        FeGtPage q = p;
        q.btn.clear();
        for (int b : p.btn) {
            const std::string& to = p.links[(size_t)b].to;
            if (to != "GTF-SPECIAL.HTM" && to != "GTF-HIFI.HTM") q.btn.push_back(b);
        }
        pl = place(q, ax0, ay0 + 60 * u, ax1, ay1, 300 * u, 290 * u);
        for (int b : p.btn)
            if (p.links[(size_t)b].to == "GTF-SPECIAL.HTM") pl.push_back({b, 0, 0, 0, 0});
    } else {
        pl = place(p, ax0, ay0 + (k == K_SPECIAL ? 56 * u : 0), ax1, ay1, tw, th);
    }
    const Event* cur = nullptr;
    for (const Placed& t : pl) {
        const FeGtLink& l = p.links[(size_t)t.k];
        bool sel = t.k == p.sel;
        std::string pg = l.to.substr(0, l.to.find('.'));
        if (pg == "GTF-HIFI") continue;   // never shown by the game either
        if (pg == "GTF-SPECIAL2" || pg == "GTF-SPECIAL") {   // the next / previous page: a small tab at the top right
            float bx1 = ax1, bx0 = bx1 - (pg == "GTF-SPECIAL" ? 250 : 200) * u, by0 = ay0 - 4 * u, by1 = by0 + 46 * u;
            c.card(bx0, by0, bx1, by1, sel, false, ACCENT);
            c.text(pg == "GTF-SPECIAL" ? "PREVIOUS PAGE" : "NEXT PAGE", bx0 + 48 * u, (by0 + by1) * 0.5f, 18 * u, sel ? INK : WHITE,
                   sel ? INK : WHITE, -1, 1);
            continue;
        }
        const Event* e = event_of(pg);
        if (!e) continue;
        if (sel) cur = e;
        tile(c, t.x0, t.y0, t.x1, t.y1, sel, RACE, RACE_D);
        float cx = (t.x0 + t.x1) * 0.5f, cy = t.y0 + (t.y1 - t.y0) * 0.42f;
        if (e->course) fe_course_map(c, e->course, t.x0 + 30 * u, t.y0 + 30 * u, t.x1 - 30 * u, t.y1 - 70 * u, !sel);   // an endurance race
        else event_icon(c, *e, cx, cy, (k == K_LEAGUE ? 200 : k == K_SPECIAL2 ? 170 : 150) * u, sel);
        c.layer();
        float cap = k == K_LEAGUE ? 26 * u : 19 * u, w = c.text_w(e->name, cap, 0);
        if (w > t.x1 - t.x0 - 40 * u) cap *= (t.x1 - t.x0 - 40 * u) / w;
        c.text(e->name, cx, t.y1 - 40 * u, cap, WHITE, rgba(210, 218, 234), 0, 0, 0, 2 * u);
        if (e->lic >= 0) {
            gt_lic_badge(c, e->lic, t.x1 - 40 * u, t.y0 + 44 * u, 50 * u);
            c.layer();
        }
        if (!gt_entry_rule(entry_of(*e)).empty() && (int16_t)mem_r16(GARAGE_CUR) >= 0) {   // the car in use: a tick or a cross
            bool ok = gt_entry_ok(entry_of(*e), (int16_t)mem_r16(GARAGE_CUR));
            float bx = t.x0 + 34 * u, by = t.y0 + 44 * u, r = 17 * u;
            c.disc(bx, by, r, ok ? rgba(80, 210, 120) : rgba(255, 90, 80), ok ? rgba(40, 150, 80) : rgba(190, 40, 34));
            c.layer();
            if (ok) {
                c.line(bx - 7 * u, by, bx - 2 * u, by + 5 * u, 3 * u, WHITE);
                c.line(bx - 2 * u, by + 5 * u, bx + 7 * u, by - 6 * u, 3 * u, WHITE);
            } else {
                c.line(bx - 6 * u, by - 6 * u, bx + 6 * u, by + 6 * u, 3 * u, WHITE);
                c.line(bx - 6 * u, by + 6 * u, bx + 6 * u, by - 6 * u, 3 * u, WHITE);
            }
            c.layer();
        }
    }
    float lx0 = c.X0 + 300 * u, lx1 = ax0 - 40 * u;
    if (cur) event_panel(c, *cur, lx0, ay0, lx1, ay1, false);
    else side_panel(c, lx0, ay0, lx1, ay1, RACE, RACE_D);
    c.footer({{3, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// Spot race and time trial: courses as tiles with their maps.
void courses(FeCanvas& c, const FeGtPage& p, Kind k) {
    float u = c.u;
    bool tt = k == K_TT || k == K_TT2, rev = k == K_TT2;
    gt_frame(c, "fe_race", 0.4f, kCrumbRace, rev ? "TIME TRIAL  REVERSE" : tt ? "TIME TRIAL" : "SPOT RACE");
    c.text(rev  ? "The same courses the other way round: beat the record, against the clock"
           : tt ? "Beat the record: alone on the course, against the clock"
                : "No license required: try out these races for fun, and to learn",
           c.X0 + 96 * u, 176 * u, 22 * u, SOFT, SOFT, -1, 1);
    rail(c, p);
    float ax0 = c.X0 + 760 * u, ax1 = c.X1 - 96 * u, ay0 = 236 * u, ay1 = 900 * u;
    float tw = tt ? 250 * u : 330 * u, th = tt ? 186 * u : 250 * u;
    std::vector<Placed> pl = place(p, ax0, ay0 + (tt ? 56 * u : 0), ax1, ay1, tw, th);
    std::string cur_name, cur_file;
    const Event* cur_ev = nullptr;
    for (const Placed& t : pl) {
        const FeGtLink& l = p.links[(size_t)t.k];
        bool sel = t.k == p.sel;
        std::string name, file;
        if (tt) {
            if (l.to.compare(0, 6, "GTF-TT") == 0) {   // the other page: reverse courses / back to the normal ones
                const char* lab = rev ? "NORMAL COURSES" : "REVERSE COURSES";
                float bx1 = ax1, bx0 = bx1 - 70 * u - c.text_w(lab, 18 * u, 1), by0 = ay0 - 4 * u, by1 = by0 + 46 * u;
                c.card(bx0, by0, bx1, by1, sel, false, ACCENT);
                c.text(lab, bx0 + 48 * u, (by0 + by1) * 0.5f, 18 * u, sel ? INK : WHITE, sel ? INK : WHITE, -1, 1);
                continue;
            }
            int i = tt_index(l.to);
            if (i < 0) continue;
            name = kTt[i].name;
            file = kTt[i].file;
        } else {
            const Event* e = event_of(l.to.substr(0, l.to.find('.')));
            if (!e) continue;
            name = e->name;
            file = e->course;
            if (sel) cur_ev = e;
        }
        if (sel) { cur_name = name; cur_file = file; }
        tile(c, t.x0, t.y0, t.x1, t.y1, sel, RACE, RACE_D);
        if (!tt) fe_course_map(c, file, t.x0 + 14 * u, t.y0 + 14 * u, t.x1 - 14 * u, t.y1 - 52 * u, !sel);   // time trial: too small, the panel shows it
        c.layer();
        if (tt) {   // the name over two lines, centred
            std::vector<std::string> ls = fe_wrap(name, 22 * u, t.x1 - t.x0 - 40 * u);
            float ly = (t.y0 + t.y1) * 0.5f + 4 * u - (float)(ls.size() - 1) * 16 * u;
            for (const std::string& l : ls) {
                c.text(l, (t.x0 + t.x1) * 0.5f, ly, 22 * u, sel ? WHITE : SOFT, sel ? WHITE : SOFT, 0, 1);
                ly += 32 * u;
            }
            continue;
        }
        float cap = 20 * u, w = c.text_w(name, cap, 1);
        if (w > t.x1 - t.x0 - 30 * u) cap *= (t.x1 - t.x0 - 30 * u) / w;
        c.text(name, (t.x0 + t.x1) * 0.5f, t.y1 - 30 * u, cap, sel ? WHITE : SOFT, sel ? WHITE : SOFT, 0, 1);
    }
    float lx0 = c.X0 + 300 * u, lx1 = ax0 - 40 * u;
    side_panel(c, lx0, ay0, lx1, ay1, RACE, RACE_D);
    if (!cur_name.empty()) {
        c.text(rev ? "TIME TRIAL  /  REVERSE" : tt ? "TIME TRIAL" : "SPOT RACE", lx0 + 40 * u, ay0 + 56 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
        float y = ay0 + 110 * u;
        for (const std::string& l : fe_wrap(cur_name, 36 * u, lx1 - lx0 - 80 * u)) {
            c.text(l, lx0 + 40 * u, y, 36 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2.5f * u);
            y += 46 * u;
        }
        fe_course_map(c, cur_file, lx0 + 30 * u, y, lx1 - 30 * u, y + 300 * u);
        c.layer();
        y += 330 * u;
        if (cur_ev) para(c, cur_ev->desc, lx0 + 40 * u, y, 20 * u, lx1 - lx0 - 80 * u, SOFT);
        else para(c, "Set the best lap you can: the record is kept on your memory card.", lx0 + 40 * u, y, 20 * u, lx1 - lx0 - 80 * u, SOFT);
    }
    c.footer({{3, "Move"}, {0, tt ? "Start" : "Enter"}, {1, "Back"}});
}

// An event's entry page: the event at the left, ENTRY (and INFO) at the right.
void event_page(FeCanvas& c, const FeGtPage& p, const Event& e) {
    float u = c.u;
    gt_frame(c, "fe_race", 0.3f, std::string(kCrumbRace) + "  /  " + e.group, e.name);
    rail(c, p);
    bool spot = e.course != nullptr;
    float x0 = c.X0 + 300 * u, x1 = x0 + 1020 * u, y0 = 236 * u, y1 = 900 * u;
    // ENTRY (the link the game checks the car on)
    int entry = -1, info = button_of(p, "RACE_INFO");
    std::string entry_to;
    for (size_t i = 0; i < p.btn.size(); i++) {
        const std::string& to = p.links[(size_t)p.btn[i]].to;
        if (to.compare(0, 6, "CHAMP_") == 0 || to.compare(0, 5, "SPOT_") == 0 || to.compare(0, 8, "SPECIAL_") == 0) {
            entry = (int)i;
            entry_to = to;
        }
    }
    int use = (int16_t)mem_r16(GARAGE_CUR);
    bool can = use < 0 || entry_to.empty() || gt_entry_ok(entry_to, use);
    float cy0 = y1 - 150 * u;   // the car in use, under the event
    if (spot) {
        event_panel(c, e, x0, y0, x0 + 520 * u, y1, true);
        fe_course_map(c, e.course, x0 + 540 * u, y0 + 20 * u, x1, cy0 - 20 * u);
        c.layer();
        gt_event_car(c, entry_to, x0 + 560 * u, cy0, x1, y1);
    } else {
        event_panel(c, e, x0, y0, x0 + 600 * u, y1, true);
        event_icon(c, e, x0 + 820 * u, (y0 + cy0) * 0.5f - 10 * u, 270 * u, true);
        c.layer();
        gt_event_car(c, entry_to, x0 + 640 * u, cy0, x1, y1);
    }
    c.layer();
    int cur = gt_cursor();
    float bx0 = x1 + 48 * u, bx1 = c.X1 - 96 * u, by0 = y0, by1 = info >= 0 ? y1 - 140 * u : y1;
    bool sel = cur == entry;
    double t = (double)c.t / 60.0;
    if (sel) {
        float pl = 0.5f + 0.5f * (float)std::sin(t * 4.0);
        c.rrect(bx0 - 10 * u, by0 - 10 * u, bx1 + 10 * u, by1 + 10 * u, 28 * u, rgba(255, 112, 28, (int)(50 + 40 * pl)), rgba(255, 112, 28, 20));
    }
    c.rrect(bx0, by0, bx1, by1, 20 * u, sel ? ACCENT : PANEL, sel ? ACCENT_D : PANEL_D);
    float cx = (bx0 + bx1) * 0.5f, cy = (by0 + by1) * 0.5f - 50 * u;
    c.disc(cx, cy, 104 * u, sel ? rgba(255, 255, 255, 60) : rgba(255, 255, 255, 24), sel ? rgba(255, 255, 255, 20) : rgba(255, 255, 255, 8));
    {   // a chequered flag
        float s = 26 * u, fx = cx - 2 * s, fy = cy - 1.5f * s;
        uint32_t w = sel ? WHITE : SOFT, d = sel ? rgba(130, 40, 8) : rgba(20, 22, 30);
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 4; i++) c.rect(fx + i * s, fy + j * s, fx + (i + 1) * s, fy + (j + 1) * s, (i + j) % 2 ? d : w, (i + j) % 2 ? d : w);
        c.line(fx - 4 * u, fy - 6 * u, fx - 4 * u, fy + 5 * s, 5 * u, w);
    }
    c.layer();
    c.text("ENTRY", cx, cy + 170 * u, 46 * u, sel ? WHITE : SOFT, sel ? rgba(255, 230, 210) : DIM, 0, 0, 0, 3 * u);
    c.text(!can ? "Choose a car that can enter" : spot ? "Start the race" : "Enter the series", cx, cy + 222 * u, 20 * u,
           sel ? rgba(255, 236, 220) : DIM, sel ? rgba(255, 236, 220) : DIM, 0, 1);
    if (info >= 0) {
        bool isel = cur == info;
        float iy0 = y1 - 110 * u;
        c.card(bx0, iy0, bx1, y1, isel, false, RACE);
        c.text("RACE INFO", bx0 + 64 * u, (iy0 + y1) * 0.5f - 12 * u, 26 * u, isel ? INK : WHITE, isel ? INK : WHITE, -1, 0);
        c.text("Courses and prizes", bx0 + 66 * u, (iy0 + y1) * 0.5f + 22 * u, 16 * u, isel ? rgba(60, 64, 76) : DIM, isel ? rgba(60, 64, 76) : DIM, -1, 1);
    }
    if (gt_event_pick_open()) gt_event_pick_draw(c);   // the garage of the cars that can enter (gt_garage.cpp)
    else if (use >= 0) c.footer({{3, "Move"}, {0, "Select"}, {5, "Change car"}, {1, "Back"}});
    else c.footer({{3, "Move"}, {0, "Select"}, {1, "Back"}});
}

// A course name as the info page prints it ("AutumnRing Mini") -> COURSE.DAT name.
const char* course_file(const std::string& s) {
    std::string k = squash(s);
    struct M { const char* key; const char* file; };
    static const M kM[] = {
        {"AUTUMNRINGMINI", "mini"}, {"AUTUMNMINI", "mini"}, {"AUTUMNRING", "autumn"}, {"HIGHSPEEDRING", "testline"},
        {"GRANDVALLEYEAST", "short"}, {"GRANDVALLEY", "circuit"}, {"DEEPFOREST", "test_in2"}, {"TRIALMOUNTAIN", "mountain"},
        {"CLUBMANSTAGE", "shortway"}, {"CLUBMAN", "shortway"}, {"SPECIALSTAGER11", "outbahn"}, {"SPECIALSTAGEROUTE11", "outbahn"},
        {"SPECIALSTAGER5", "highway"}, {"SPECIALSTAGEROUTE5", "highway"}, {"SSR11", "outbahn"}, {"SSR5", "highway"}, {"TESTCOURSE", "speed"},
    };
    for (const M& m : kM)
        if (k.compare(0, strlen(m.key), m.key) == 0) return m.file;
    return nullptr;
}

std::string course_name(const std::string& printed) {
    static const struct { const char* file; const char* name; } kN[] = {
        {"mini", "AUTUMN RING MINI"}, {"autumn", "AUTUMN RING"}, {"testline", "HIGH SPEED RING"}, {"short", "GRAND VALLEY EAST"},
        {"circuit", "GRAND VALLEY SPEEDWAY"}, {"test_in2", "DEEP FOREST RACEWAY"}, {"mountain", "TRIAL MOUNTAIN"},
        {"shortway", "CLUBMAN STAGE ROUTE 5"}, {"outbahn", "SPECIAL STAGE ROUTE 11"}, {"highway", "SPECIAL STAGE ROUTE 5"},
        {"speed", "TEST COURSE"},
    };
    if (const char* f = course_file(printed))
        for (const auto& n : kN)
            if (!strcmp(n.file, f)) return n.name;
    return fe_upper(printed);
}

}  // namespace
const char* fe_gt_course_file(const std::string& name) {
    const char* f = course_file(name);
    if (!f) return nullptr;
    std::string k = squash(name);
    static std::string rev;
    if (k.size() > 2 && k.compare(k.size() - 2, 2, "II") == 0) { rev = std::string("rev_") + f; return rev.c_str(); }
    return f;
}
namespace {

// The event's courses and prize money (from what the game prints).
void race_info(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    const Event* e = g_last_event;
    gt_frame(c, "fe_race", 0.5f, std::string(kCrumbRace) + "  /  RACE INFO", e ? e->name : "RACE INFO");
    rail(c, p);
    std::vector<std::string> crs;
    std::string pp, champ;
    std::vector<std::pair<std::string, std::string>> prize;
    int section = 0;   // 1 P.P., 2 champion, 3 race
    const std::vector<Row> all = rows(400);
    for (const Row& r : all) {
        if (r.y < 120) continue;
        if (r.x0 < 320) {   // the courses: "1 AutumnRing Mini"
            if (!r.s.empty() && isdigit((unsigned char)r.s[0])) {
                size_t sp = r.s.find(' ');
                if (sp != std::string::npos) crs.push_back(r.s.substr(sp + 1));
            }
            continue;
        }
        std::string sq = squash(r.s);
        if (sq.find("PPB") == 0 || sq.find("PPBONUS") != std::string::npos) { section = 1; continue; }
        if (sq.find("CHAMPION") == 0) { section = 2; continue; }
        if (sq.find("RACEBONUS") == 0) { section = 3; continue; }
        // the value at the right of a row, the label (1st..) at its left
        std::string label, value;
        const std::string& s = r.s;
        if (section == 3 && s.size() > 2 && isdigit((unsigned char)s[0]) && isalpha((unsigned char)s[1])) {
            label = s.substr(0, s.find_first_of(" ."));
            for (const Row& o : all)   // its value: the row at the right on the same line
                if (&o != &r && std::fabs(o.y - r.y) <= 4 && o.x0 > r.x1 + 20) value = o.s;
            if (value.empty()) continue;
        } else if (section == 3 && r.x0 > 480) {
            continue;   // a race prize's value, taken with its label
        } else {
            value = s;
        }
        std::string v = thousands(value);
        if (v.empty()) continue;
        if (section == 1 && pp.empty()) pp = v;
        else if (section == 2 && champ.empty()) champ = v;
        else if (section == 3 && !label.empty()) prize.push_back({label, v});
    }
    float x0 = c.X0 + 300 * u, xm = c.X0 + 1100 * u, x1 = c.X1 - 96 * u, y0 = 236 * u, y1 = 900 * u;
    side_panel(c, x0, y0, xm, y1, RACE, RACE_D);
    c.text("COURSES", x0 + 40 * u, y0 + 50 * u, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    float rh = std::min(150.0f * u, (y1 - y0 - 100 * u) / std::max<size_t>(1, crs.size()));
    float ry = y0 + 84 * u;
    for (size_t i = 0; i < crs.size() && i < 8; i++, ry += rh) {
        char n[8];
        snprintf(n, sizeof n, "%d", (int)i + 1);
        c.disc(x0 + 70 * u, ry + rh * 0.5f, 26 * u, RACE, RACE_D);
        c.layer();
        c.text(n, x0 + 70 * u, ry + rh * 0.5f, 26 * u, WHITE, WHITE, 0, 0);
        const char* f = fe_gt_course_file(crs[i]);   // "rev_..." for a reverse course ("High Speed Ring II")
        bool rev = f && !strncmp(f, "rev_", 4);
        float ncap = 26 * u, room = xm - 40 * u - rh * 1.6f - 20 * u - (x0 + 120 * u);
        std::string nm = course_name(crs[i]) + (rev ? " REVERSE" : "");
        if (c.text_w(nm, ncap, 1) > room) ncap *= room / c.text_w(nm, ncap, 1);
        c.text(nm, x0 + 120 * u, ry + rh * 0.5f, ncap, WHITE, SOFT, -1, 1);
        if (f) fe_course_map(c, f, xm - 40 * u - rh * 1.6f, ry + 4 * u, xm - 40 * u, ry + rh - 4 * u);
        c.layer();
        if (i + 1 < crs.size()) c.rect(x0 + 40 * u, ry + rh - 1 * u, xm - 40 * u, ry + rh, rgba(255, 255, 255, 24), rgba(255, 255, 255, 24));
    }
    if (crs.empty()) c.text("-", x0 + 40 * u, y0 + 120 * u, 26 * u, SOFT, SOFT, -1, 1);
    // the prizes
    float px0 = xm + 40 * u;
    side_panel(c, px0, y0, x1, y1, ACCENT, ACCENT_D);
    float tx = px0 + 40 * u, tx1 = x1 - 40 * u, y = y0 + 50 * u;
    c.text("PRIZE MONEY", tx, y, 17 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    y += 60 * u;
    if (!pp.empty()) { c.stat(tx, tx1, y, "P.P. BONUS", pp + " Cr.", 26 * u); y += 60 * u; }
    if (!champ.empty()) { c.stat(tx, tx1, y, "CHAMPION BONUS", champ + " Cr.", 26 * u); y += 60 * u; }
    if (!prize.empty()) {
        y += 20 * u;
        c.text("EACH RACE", tx, y, 17 * u, DIM, DIM, -1, 1);
        y += 44 * u;
        for (const auto& pr : prize) {
            c.stat(tx, tx1, y, fe_upper(pr.first), pr.second + " Cr.", 24 * u);
            y += 48 * u;
        }
    }
    if (e) {
        c.text(e->rule, tx, y1 - 50 * u, 18 * u, rgba(255, 196, 90), rgba(255, 196, 90), -1, 1);
    }
    c.footer({{1, "Back"}});
}

// ---- Load & Save, Trade ---------------------------------------------------------------------

uint32_t with_alpha(uint32_t col, int a) { return (col & 0x00FFFFFFu) | ((uint32_t)a << 24); }

// An arrow from (x0, y) to (x1, y), the head at x1.
void arrow(FeCanvas& c, float x0, float x1, float y, float w, uint32_t col) {
    float d = x1 > x0 ? 1.0f : -1.0f, hl = w * 2.2f;
    c.line(x0, y, x1 - d * hl * 0.8f, y, w, col);
    c.quad(x1, y, x1 - d * hl, y - w * 1.5f, x1 - d * hl, y + w * 1.5f, x1, y, col, col);
}

// A memory card h tall: its digit in the label window, and a state:
// 0 fine, x faulty, u unformatted, n not there ("NO"), q no data ("?"), k saved, f full.
void mem_card(FeCanvas& c, float cx, float cy, float h, char digit, char state, bool lit, bool dim) {
    float w = h * 0.78f;
    int a = dim ? 80 : 255;
    uint32_t body = with_alpha(lit ? rgba(240, 243, 250) : rgba(176, 182, 196), a),
             body_d = with_alpha(lit ? rgba(196, 204, 222) : rgba(120, 126, 142), a), dark = with_alpha(rgba(18, 20, 28), a);
    if (lit) c.disc(cx, cy, h * 0.78f, rgba(40, 110, 255, 60), rgba(40, 110, 255, 0));
    c.rrect(cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f, h * 0.07f, body, body_d);
    c.quad(cx - w * 0.13f, cy - h * 0.37f, cx + w * 0.13f, cy - h * 0.37f, cx, cy - h * 0.45f, cx, cy - h * 0.45f, dark, dark);
    c.rrect(cx - w * 0.36f, cy - h * 0.31f, cx + w * 0.36f, cy + h * 0.12f, h * 0.03f, dark, dark);
    for (int i = 0; i < 5; i++) {
        float x = cx - w * 0.34f + i * w * 0.15f;
        c.rect(x, cy + h * 0.24f, x + w * 0.08f, cy + h * 0.41f, dark, dark);
    }
    c.layer();
    float wy = cy - h * 0.095f;
    if (state == 'n') c.text("NO", cx, wy, h * 0.17f, with_alpha(rgba(255, 96, 80), a), with_alpha(rgba(255, 96, 80), a), 0, 0);
    else if (state == 'q') c.text("?", cx, wy, h * 0.24f, with_alpha(ACCENT, a), with_alpha(ACCENT, a), 0, 0);
    else if (state == 'f') {
        for (int i = 0; i < 4; i++) {
            float y = cy - h * 0.27f + i * h * 0.095f;
            c.rect(cx - w * 0.3f, y, cx + w * 0.3f, y + h * 0.06f, with_alpha(rgba(255, 96, 80), a), with_alpha(rgba(200, 50, 40), a));
        }
    } else if (digit) {
        char d[2] = {digit, 0};
        c.text(d, cx, wy, h * 0.2f, with_alpha(rgba(120, 170, 255), a), with_alpha(rgba(70, 120, 230), a), 0, 0);
    }
    if (state == 'x') {
        uint32_t x = rgba(255, 96, 80);
        c.line(cx - w * 0.62f, cy - h * 0.52f, cx + w * 0.62f, cy + h * 0.52f, h * 0.05f, x);
        c.line(cx - w * 0.62f, cy + h * 0.52f, cx + w * 0.62f, cy - h * 0.52f, h * 0.05f, x);
    } else if (state == 'u') {   // a bolt over the card, struck through
        uint32_t y = rgba(255, 206, 70);
        float bx = cx + w * 0.38f, by = cy - h * 0.34f, s = h * 0.5f;
        c.quad(bx - s * 0.1f, by - s * 0.3f, bx + s * 0.32f, by - s * 0.3f, bx + s * 0.06f, by + s * 0.02f, bx - s * 0.24f, by + s * 0.02f, y, y);
        c.quad(bx - s * 0.02f, by - s * 0.02f, bx + s * 0.28f, by - s * 0.02f, bx - s * 0.3f, by + s * 0.46f, bx - s * 0.02f, by - s * 0.02f, y, y);
        c.line(cx - w * 0.6f, cy + h * 0.5f, cx + w * 0.6f, cy - h * 0.5f, h * 0.045f, rgba(255, 70, 60));
    } else if (state == 'k') {   // rays round a saved card
        for (int i = 0; i < 8; i++) {
            float an = i * 3.14159f / 4;
            float r0 = h * 0.72f, r1 = h * 0.88f;
            c.line(cx + std::cos(an) * r0, cy + std::sin(an) * r0, cx + std::cos(an) * r1, cy + std::sin(an) * r1, h * 0.04f, ACCENT);
        }
    }
}

// Twelve dots round (cx, cy), the bright one going round.
void spinner(FeCanvas& c, float cx, float cy, float r, float dot) {
    int head = (int)(c.t / 5) % 12;
    for (int i = 0; i < 12; i++) {
        float an = i * 3.14159f / 6 - 1.5708f;
        int k = (head - i + 12) % 12;
        int a = std::max(40, 255 - k * 28);
        c.disc(cx + std::cos(an) * r, cy + std::sin(an) * r, dot, rgba(255, 140, 60, a), rgba(255, 112, 28, a));
    }
}

// A row of choice buttons centred on cx; sel = the lit one (-1 none).
void choice_row(FeCanvas& c, const std::vector<std::string>& labels, int sel, float cx, float y0, float y1) {
    float u = c.u, bw = 280 * u, gap = 40 * u, n = (float)labels.size(), x = cx - (bw * n + gap * (n - 1)) * 0.5f;
    for (size_t i = 0; i < labels.size(); i++, x += bw + gap) {
        bool on = (int)i == sel;
        c.card(x, y0, x + bw, y1, on, false, on ? ACCENT : rgba(255, 255, 255, 60));
        uint32_t tc = on ? INK : WHITE;
        c.layer();
        c.text(fe_upper(labels[i]), x + bw * 0.5f + 8 * u, (y0 + y1) * 0.5f, 26 * u, tc, tc, 0, 1);
    }
}

const char* kCrumbHome = "SIMULATION MODE  /  MY HOME";

void load_save(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_home", 0.45f, kCrumbHome, "LOAD & SAVE");
    rail(c, p);
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u;
    car_banner(c, x0, 236 * u, x1, 410 * u);
    struct Item { const char* to; const char* name; const char* desc; bool save; };
    static const Item kItems[2] = {
        {"LOAD", "LOAD", "Load a saved game from a memory card: your garage, credits and licenses as you saved them.", false},
        {"SAVE", "SAVE", "Save your progress to the memory card in slot 1 to carry on later.", true},
    };
    float gap = 40 * u, cw = (x1 - x0 - gap) / 2, y0 = 450 * u, y1 = 900 * u;
    for (int i = 0; i < 2; i++) {
        const Item& it = kItems[i];
        if (button_of(p, it.to) < 0) continue;
        bool sel = selected(p, it.to);
        float a = x0 + i * (cw + gap), lift = sel ? 12 * u : 0, ty0 = y0 - lift, ty1 = y1 - lift;
        tile(c, a, ty0, a + cw, ty1, sel, HOME_C, HOME_D);
        float cx = a + cw * 0.5f, cy = ty0 + 160 * u;
        c.disc(cx, cy, 120 * u, sel ? rgba(40, 110, 255, 70) : rgba(255, 255, 255, 16), rgba(255, 255, 255, 0));
        uint32_t ic = sel ? WHITE : SOFT;
        // load: the card's data out to the garage; save: the garage into the card
        float gx = cx - 130 * u, mx = cx + 130 * u;
        garage_icon(c, gx, cy + 10 * u, 130 * u, ic);
        mem_card(c, mx, cy, 150 * u, '1', 0, sel, false);
        if (it.save) arrow(c, gx + 62 * u, mx - 72 * u, cy, 12 * u, ACCENT);
        else arrow(c, mx - 72 * u, gx + 62 * u, cy, 12 * u, ACCENT);
        c.layer();
        c.text(it.name, a + 36 * u, ty0 + 320 * u, 34 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        para(c, it.desc, a + 36 * u, ty0 + 372 * u, 20 * u, cw - 72 * u, sel ? SOFT : DIM);
    }
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// A memory card page: the cards (or the page's picture), its message and its choices.
void card_page(FeCanvas& c, const FeGtPage& p, const CardPage& e) {
    float u = c.u;
    bool trade = e.title == 'T';
    const char* title = trade ? "TRADE" : e.title == 'S' ? "SAVE" : "LOAD";
    gt_frame(c, "fe_home", 0.6f, std::string(kCrumbHome) + (trade ? "  /  TRADE" : "  /  LOAD & SAVE"), title);
    float px0 = c.X0 + 360 * u, px1 = c.X1 - 360 * u, py0 = 236 * u, py1 = 900 * u, cx = (px0 + px1) * 0.5f;
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, HOME_C, HOME_D);
    int card = mem_r16(CARD_CUR) == 1 ? 1 : 0;   // the card chosen (or under the cursor)
    float iy = py0 + 170 * u, ih = 180 * u;
    char ic = e.icon;
    if (ic == 't') {   // the garage <- memory card 2
        garage_icon(c, cx - 170 * u, iy + 12 * u, 170 * u, SOFT);
        arrow(c, cx + 80 * u, cx - 70 * u, iy, 14 * u, ACCENT);
        mem_card(c, cx + 170 * u, iy, ih, '2', 0, true, false);
    } else if (ic == 'g') {
        garage_icon(c, cx, iy + 12 * u, 200 * u, SOFT);
    } else if (ic == 'm') {
        c.disc(cx, iy, 96 * u, rgba(255, 200, 60), rgba(200, 130, 10));
        c.disc(cx, iy, 78 * u, rgba(236, 170, 30), rgba(255, 210, 90));
        c.layer();
        c.text("Cr.", cx, iy, 58 * u, rgba(120, 70, 0), rgba(90, 50, 0), 0, 0);
    } else if (trade) {   // card 2 alone
        if (ic == 'b') spinner(c, cx, iy, ih * 0.78f, 9 * u);
        mem_card(c, cx, iy, ih, '2', ic == 'b' ? 0 : ic, true, false);
    } else if (ic == 'c' || ic == 'u' || ic == 'n') {   // the two cards
        for (int i = 0; i < 2; i++) {
            float x = cx + (i ? 170 : -170) * u;
            // this build has no memory card in slot 2 (the game shows it dark too)
            bool absent = i == 1 && ic != 'n';
            char st = ic == 'n' ? 'n' : ic == 'u' ? 'u' : 0;
            bool lit = i == card && !absent && ic != 'n';
            if (i == card && e.choice == 'C') {   // the card under the cursor (card 2 too, though it is not there)
                float pulse = 0.5f + 0.5f * (float)std::sin((double)c.t / 60.0 * 4.0);
                c.rrect(x - ih * 0.5f, iy - ih * 0.62f, x + ih * 0.5f, iy + ih * 0.62f + 60 * u, 18 * u, rgba(255, 112, 28, (int)(40 + 50 * pulse)),
                        rgba(255, 112, 28, 10));
            }
            mem_card(c, x, iy, ih, (char)('1' + i), absent ? 0 : st, lit, absent || (e.choice != 'C' && i != card && ic == 'c'));
            c.layer();
            char nm[16];
            snprintf(nm, sizeof nm, "MEMORY CARD %d", i + 1);
            uint32_t tc = absent ? DIM : lit ? WHITE : SOFT;
            c.text(nm, x, iy + ih * 0.5f + 34 * u, 18 * u, tc, tc, 0, 1);
            if (absent) c.text("NO CARD", x, iy + ih * 0.5f + 62 * u, 15 * u, DIM, DIM, 0, 1);
        }
    } else {   // the chosen card alone, in a state (busy: with a spinner round it)
        if (ic == 'b') spinner(c, cx, iy, ih * 0.78f, 9 * u);
        mem_card(c, cx, iy, ih, (char)('1' + card), ic == 'b' ? 0 : ic, true, false);
    }
    c.layer();
    // the message
    float my = py0 + 390 * u, room = px1 - px0 - 200 * u;
    for (const std::string& l : fe_wrap(e.msg, 34 * u, room)) {
        c.text(l, cx, my, 34 * u, WHITE, rgba(210, 218, 234), 0, 0, 0, 2 * u);
        my += 48 * u;
    }
    if (e.sub) {
        my += 6 * u;
        for (const std::string& l : fe_wrap(e.sub, 22 * u, room)) {
            c.text(l, cx, my, 22 * u, SOFT, SOFT, 0, 1);
            my += 34 * u;
        }
    }
    // the choices
    float by0 = py1 - 120 * u, by1 = py1 - 50 * u;
    if (e.choice == 'Y') {
        choice_row(c, {"Yes", "No"}, mem_r16(YESNO_CUR) == 1 ? 1 : 0, cx, by0, by1);
        c.footer({{2, "Choose"}, {0, "OK"}});
    } else if (e.choice == 'L') {
        std::vector<std::string> labels;
        int sel = -1;
        for (const char* to : {"OK", "CANCEL"}) {
            const FeGtLink* l = nullptr;
            for (const FeGtLink& k : p.links)
                if (k.to == to || (to[0] == 'O' && k.to == "SAVEDONE_OK")) l = &k;
            if (!l) continue;
            const char* lab = to[0] == 'O' ? e.ok : e.cancel;
            if (!lab) lab = to[0] == 'O' ? "OK" : "Cancel";
            if (p.sel >= 0 && &p.links[(size_t)p.sel] == l) sel = (int)labels.size();
            labels.push_back(lab);
        }
        if (labels.size() == 1) sel = 0;
        else if (trade && labels.size() == 2) sel = mem_r16(TRADE_CUR) == 1 ? 1 : 0;
        choice_row(c, labels, sel, cx, by0, by1);
        if (labels.size() > 1) c.footer({{2, "Choose"}, {0, "OK"}});
        else c.footer({{0, "OK"}});
    } else if (e.choice == 'C') {
        c.footer({{2, "Choose"}, {0, "OK"}, {1, "Back"}});
    } else if (ic != 'b') {
        c.footer({{0, "OK"}});
    } else {
        c.footer({});
    }
}


// ---- Collection -------------------------------------------------------------------------

// A shelf of cars on My Home: the COLLECTION tile's picture.
void collection_icon(FeCanvas& c, float cx, float cy, float s, uint32_t col) {
    float w = s * 0.5f, h = s * 0.42f;
    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 2; k++) {
            float x0 = cx - w + k * w * 1.04f, y0 = cy - h + r * h * 1.04f, x1 = x0 + w * 0.96f, y1 = y0 + h * 0.96f;
            c.rrect(x0, y0, x1, y1, s * 0.04f, col, col);
            uint32_t d = rgba(20, 22, 30);
            float mx = (x0 + x1) * 0.5f, my = (y0 + y1) * 0.5f + h * 0.08f, bw = w * 0.36f;
            // a small car in profile
            c.rrect(mx - bw, my - h * 0.1f, mx + bw, my + h * 0.12f, h * 0.06f, d, d);
            c.rrect(mx - bw * 0.5f, my - h * 0.26f, mx + bw * 0.4f, my - h * 0.06f, h * 0.08f, d, d);
            c.disc(mx - bw * 0.6f, my + h * 0.13f, h * 0.08f, d, d);
            c.disc(mx + bw * 0.6f, my + h * 0.13f, h * 0.08f, d, d);
        }
}

// A car's picture (tools/hd_cars.py: 560 x 264, the same angle for every car), or the
// covered car when it is not in the garage, over a soft floor.
void car_picture(FeCanvas& c, const CollCar& cc, float x0, float y0, float x1, float y1) {
    float w = x1 - x0, h = y1 - y0, pw = w, ph = w * 264.0f / 560.0f;
    if (ph > h) { ph = h; pw = h * 560.0f / 264.0f; }
    float px = (x0 + x1 - pw) * 0.5f, py = y1 - ph;
    c.disc((x0 + x1) * 0.5f, y1 - ph * 0.1f, pw * 0.42f, rgba(255, 255, 255, cc.owned ? 22 : 10), rgba(255, 255, 255, 0));
    c.layer();
    if (cc.owned) c.image("car_" + cc.car.code, px, py, px + pw, py + ph);
    else c.image("car_covered", px, py, px + pw, py + ph, rgba(255, 255, 255, 235));
}

float fit_cap(FeCanvas& c, const std::string& s, float cap, float room, int font) {
    float w = c.text_w(s, cap, font);
    return w > room ? cap * room / w : cap;
}

void collection(FeCanvas& c) {
    float u = c.u;
    const std::vector<CollCar>& l = coll_list();
    gt_frame(c, "fe_home", 0.6f, "SIMULATION MODE  /  MY HOME", "COLLECTION");
    if (l.empty()) return;
    int cur = std::clamp(g_coll.cur, 0, (int)l.size() - 1);
    const CollCar& sel = l[(size_t)cur];
    int have = 0, have_c[3] = {0, 0, 0}, all_c[3] = {0, 0, 0};
    for (const CollCar& cc : l) {
        all_c[cc.country]++;
        if (cc.owned) { have++; have_c[cc.country]++; }
    }
    // ---- the summary and the car under the cursor, at the left
    float lx0 = c.X0 + 96 * u, lx1 = c.X0 + 540 * u, ly0 = 236 * u, ly1 = 900 * u, tx = lx0 + 34 * u, tw = lx1 - lx0 - 68 * u;
    c.slant(lx0, ly0, lx1, ly1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(lx0, ly0, lx1, ly0 + 6 * u, HOME_C, HOME_D);
    c.text("CARS COLLECTED", tx, ly0 + 40 * u, 16 * u, DIM, DIM, -1, 1);
    char b[48];
    snprintf(b, sizeof b, "%d", have);
    float nw = c.text(b, tx, ly0 + 92 * u, 54 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2.5f * u);
    snprintf(b, sizeof b, "/ %d", (int)l.size());
    c.text(b, tx + nw + 14 * u, ly0 + 100 * u, 26 * u, SOFT, SOFT, -1, 1);
    int pct = (int)std::floor(100.0 * have / (double)l.size());
    snprintf(b, sizeof b, "%d%%", pct);
    c.text(b, lx1 - 34 * u, ly0 + 92 * u, 40 * u, have == (int)l.size() ? rgba(255, 206, 90) : ACCENT, ACCENT_D, 1, 0);
    float bx1 = lx1 - 34 * u, fx = tx + (bx1 - tx) * (float)have / (float)l.size();
    c.rrect(tx, ly0 + 130 * u, bx1, ly0 + 142 * u, 6 * u, rgba(255, 255, 255, 34), rgba(255, 255, 255, 24));
    if (have) c.rrect(tx, ly0 + 130 * u, std::max(fx, tx + 12 * u), ly0 + 142 * u, 6 * u, HOME_C, HOME_D);
    c.layer();
    float cy = ly0 + 196 * u;
    for (int s = 0; s < 3; s++, cy += 52 * u) {
        if (!all_c[s]) continue;
        bool on = sel.country == s;
        if (on) c.rrect(lx0 + 14 * u, cy - 24 * u, lx1 - 14 * u, cy + 24 * u, 8 * u, rgba(40, 110, 255, 60), rgba(40, 110, 255, 30));
        flag(c, kFlag[s], tx, cy - 13 * u, tx + 40 * u, cy + 13 * u);
        c.layer();
        c.text(kCountry[s], tx + 56 * u, cy, 18 * u, on ? WHITE : SOFT, on ? WHITE : SOFT, -1, 1);
        snprintf(b, sizeof b, "%d / %d", have_c[s], all_c[s]);
        c.text(b, lx1 - 34 * u, cy, 18 * u, on ? WHITE : DIM, on ? WHITE : DIM, 1, 1);
    }
    // the car under the cursor
    float dy = ly0 + 372 * u;
    c.rect(tx, dy - 14 * u, lx1 - 34 * u, dy - 12 * u, rgba(255, 255, 255, 30), rgba(255, 255, 255, 30));
    car_picture(c, sel, tx, dy, lx1 - 34 * u, dy + 186 * u);
    c.layer();
    float ny = dy + 220 * u;
    if (sel.car.logo) {
        c.layer();
        c.logo(sel.car.logo, lx1 - 58 * u, ny + 10 * u, 40 * u);
        c.layer();
    }
    c.text(sel.car.name, tx, ny, fit_cap(c, sel.car.name, 30 * u, tw - 70 * u, 0), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text(sel.car.grade, tx, ny + 36 * u, fit_cap(c, sel.car.grade, 18 * u, tw - 70 * u, 1), SOFT, SOFT, -1, 1);
    const uint32_t GOT = rgba(80, 210, 120);
    if (sel.owned) {
        snprintf(b, sizeof b, sel.owned > 1 ? "IN YOUR GARAGE  x%d" : "IN YOUR GARAGE", sel.owned);
        c.text(b, tx, ny + 76 * u, 17 * u, GOT, GOT, -1, 1);
    } else {
        c.text("NOT YET OWNED", tx, ny + 76 * u, 17 * u, DIM, DIM, -1, 1);
    }
    snprintf(b, sizeof b, "%d HP", (int)std::floor(sel.car.ps * 0.98632));
    std::string spec = b;
    snprintf(b, sizeof b, "%d lb", (int)std::floor(sel.car.kg * 2.20462));
    c.text(spec + "   " + b, lx1 - 34 * u, ny + 76 * u, 17 * u, SOFT, SOFT, 1, 1);

    // ---- the grid: a header per country, then its cars in rows of COLL_COLS
    float gx0 = c.X0 + 580 * u, gx1 = c.X1 - 96 * u, gy0 = 236 * u, gy1 = 900 * u, gap = 20 * u;
    float cw = (gx1 - gx0 - gap * (COLL_COLS - 1)) / COLL_COLS, ch = cw * 0.6f, hh = 62 * u;
    struct Line { int sec, row; float h; };   // row -1: the header
    std::vector<Line> lines;
    int cur_line = 0;
    Cell cc0 = cell_of(l, cur);
    for (int s = 0; s < 3; s++) {
        int n = count_of(l, s);
        if (!n) continue;
        lines.push_back({s, -1, hh});
        for (int r = 0; r * COLL_COLS < n; r++) {
            if (s == cc0.sec && r == cc0.row) cur_line = (int)lines.size();
            lines.push_back({s, r, ch + gap});
        }
    }
    // keep the cursor's row in view (with its header, on a country's first row)
    int& first = g_coll.first;
    first = std::clamp(first, 0, (int)lines.size() - 1);
    int want_top = cur_line > 0 && lines[(size_t)cur_line - 1].row < 0 ? cur_line - 1 : cur_line;
    if (want_top < first) first = want_top;
    for (;;) {
        float h = 0;
        for (int k = first; k <= cur_line; k++) h += lines[(size_t)k].h;
        if (h <= gy1 - gy0 || first >= want_top) break;
        first++;
    }
    float y = gy0;
    int last = first;
    for (int k = first; k < (int)lines.size(); k++) {
        const Line& L = lines[(size_t)k];
        if (y + L.h - (L.row >= 0 ? gap : 0) > gy1) break;
        last = k;
        if (L.row < 0) {
            flag(c, kFlag[L.sec], gx0 + 4 * u, y + 14 * u, gx0 + 52 * u, y + 46 * u);
            c.layer();
            c.text(kCountry[L.sec], gx0 + 70 * u, y + 30 * u, 24 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 1.5f * u);
            snprintf(b, sizeof b, "%d / %d", have_c[L.sec], all_c[L.sec]);
            c.text(b, gx1, y + 30 * u, 18 * u, DIM, DIM, 1, 1);
            c.rect(gx0, y + hh - 8 * u, gx1, y + hh - 6 * u, rgba(255, 255, 255, 40), rgba(255, 255, 255, 40));
        } else {
            for (int col = 0; col < COLL_COLS; col++) {
                int i = first_of(l, L.sec) + L.row * COLL_COLS + col;
                if (i >= (int)l.size() || l[(size_t)i].country != L.sec) break;
                const CollCar& car = l[(size_t)i];
                bool on = i == cur;
                float x0 = gx0 + col * (cw + gap), x1 = x0 + cw, y1 = y + ch;
                tile(c, x0, y, x1, y1, on, car.owned ? HOME_C : rgba(70, 76, 92), car.owned ? HOME_D : rgba(40, 44, 56));
                car_picture(c, car, x0 + 30 * u, y + 10 * u, x1 - 30 * u, y + 10 * u + (cw - 60 * u) * 264.0f / 560.0f);
                c.layer();
                float ty = y1 - 48 * u;
                uint32_t tc = car.owned ? WHITE : DIM;
                c.text(car.car.name, x0 + 18 * u, ty, fit_cap(c, car.car.name, 20 * u, cw - 36 * u, 0), tc, tc, -1, 0);
                c.text(car.car.grade, x0 + 18 * u, ty + 27 * u, fit_cap(c, car.car.grade, 14 * u, cw - 80 * u, 1),
                       car.owned ? SOFT : FAINT, car.owned ? SOFT : FAINT, -1, 1);
                if (car.owned) {   // a tick in a disc
                    float bx = x1 - 30 * u, by = ty + 20 * u;
                    c.disc(bx, by, 13 * u, GOT, rgba(40, 150, 80));
                    c.line(bx - 6 * u, by, bx - 1 * u, by + 5 * u, 3 * u, WHITE);
                    c.line(bx - 1 * u, by + 5 * u, bx + 7 * u, by - 5 * u, 3 * u, WHITE);
                    if (car.owned > 1) {
                        c.layer();
                        snprintf(b, sizeof b, "x%d", car.owned);
                        c.text(b, bx - 20 * u, by, 14 * u, GOT, GOT, 1, 1);
                    }
                }
            }
        }
        y += L.h;
    }
    // more above / below
    auto chevron = [&](float cx, float yy, int d) {
        c.quad(cx - 16 * u, yy, cx, yy + d * 12 * u, cx + 16 * u, yy, cx, yy + d * 6 * u, SOFT, SOFT);
    };
    float mx = (gx0 + gx1) * 0.5f;
    if (first > 0) chevron(mx, gy0 - 14 * u, -1);
    if (last + 1 < (int)lines.size()) chevron(mx, gy1 + 10 * u, 1);
    c.footer({{2, "Move"}, {1, "Back"}});
}
}  // namespace

bool gt_race_build(FeCanvas& c) {
    refresh();
    switch (g_kind) {
    case K_HOME: if (g_coll.open) collection(c); else home(c, g_page); return true;
    case K_GARAGE: garage(c, g_page); return true;
    case K_GCAR: garage_car(c, g_page); return true;
    case K_GTF: gtf(c, g_page); return true;
    case K_LEAGUE: case K_SPECIAL: case K_SPECIAL2: league(c, g_page, g_kind); return true;
    case K_SPOT: case K_TT: case K_TT2: courses(c, g_page, g_kind); return true;
    case K_EVENT: if (const Event* e = event_of(g_page.name)) { event_page(c, g_page, *e); return true; } return false;
    case K_INFO: race_info(c, g_page); return true;
    case K_LOADSAVE: load_save(c, g_page); return true;
    case K_CARD: if (const CardPage* e = card_page_of(g_page.name)) { card_page(c, g_page, *e); return true; } return false;
    default: return false;
    }
}
#endif
