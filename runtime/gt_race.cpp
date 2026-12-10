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

void gt1_league_emblem(FeCanvas& c, float x0, float y0, float w);
void gt1_cup_crest(FeCanvas& c, char letter, float cx, float cy, float s, bool sel);

// Hollow GT1 amber circle button (matching dealer_original.jpg / gtf-gt-s.slt).
void gt1_race_circle(FeCanvas& c, float cx, float cy, float r, const char* l1, const char* l2, bool sel, bool dim = false) {
    float u = c.u;
    uint32_t ring_c = dim ? rgba(120, 84, 24, 130) : (sel ? GT_AMBER_HI : GT_AMBER);
    if (sel && !dim) {
        c.disc(cx, cy, r + 4 * u, rgba(255, 186, 32, 34), rgba(224, 146, 0, 8));
        c.disc(cx, cy, r - 3 * u, rgba(96, 44, 6, 175), rgba(40, 18, 2, 185));
        c.ring(cx, cy, r, 4.4f * u, GT_AMBER_HI);
        c.ring(cx, cy, r - 6 * u, 1.3f * u, rgba(255, 214, 102, 180));
    } else {
        c.disc(cx, cy, r - 2 * u, dim ? rgba(18, 12, 6, 160) : GT_BLACK, GT_BLACK);
        c.ring(cx, cy, r, 3.4f * u, ring_c);
    }
    c.layer();
    uint32_t tc = dim ? rgba(140, 130, 115, 140) : (sel ? WHITE : GT_RULE);
    float cap = r * (l2 ? 0.27f : 0.32f);
    if (l2) {
        c.text(l1, cx, cy - cap * 0.56f, cap, tc, tc, 0, 1);
        c.text(l2, cx, cy + cap * 0.56f, cap, tc, tc, 0, 1);
    } else {
        c.text(l1, cx, cy, cap, tc, tc, 0, 1);
    }
}

// Sculpted two-faceted metallic victory laurel crown (gtf-special.slt / gtf-gt.slt).
void gt1_laurel_crown(FeCanvas& c, float cx, float cy, float r, uint32_t col) {
    int cr = col & 255, cg = (col >> 8) & 255, cb = (col >> 16) & 255, ca_a = (col >> 24) & 255;
    uint32_t c_hi = rgba(std::min(255, cr + 28), std::min(255, cg + 28), std::min(255, cb + 30), ca_a);
    uint32_t c_lo = rgba(cr * 66 / 100, cg * 66 / 100, cb * 70 / 100, ca_a);
    auto leaf = [&](float bx, float by, float ang, float len, float wid, int side) {
        float ca = std::cos(ang), sa = std::sin(ang), nx = -sa, ny = ca;
        auto P = [&](float t, float w, float& px, float& py) {
            px = bx + ca * (t * len) + nx * (w * wid);
            py = by + sa * (t * len) + ny * (w * wid);
        };
        float x0, y0, x1, y1, x2, y2, x3, y3, x4, y4, x5, y5, xm1, ym1, xm2, ym2;
        P(0.0f, 0.0f, x0, y0);
        P(0.35f, 0.54f, x1, y1);
        P(0.72f, 0.40f, x2, y2);
        P(1.0f, 0.0f, x3, y3);
        P(0.72f, -0.40f, x4, y4);
        P(0.35f, -0.54f, x5, y5);
        P(0.36f, 0.0f, xm1, ym1);
        P(0.72f, 0.0f, xm2, ym2);
        uint32_t ca1 = side < 0 ? c_lo : c_hi, ca2 = side < 0 ? c_hi : c_lo;
        c.quad(x0, y0, x1, y1, x2, y2, xm1, ym1, ca1, ca1, 0.55f * c.u);
        c.quad(xm1, ym1, x2, y2, x3, y3, xm2, ym2, ca1, ca1, 0.55f * c.u);
        c.quad(x0, y0, xm1, ym1, xm2, ym2, x5, y5, ca2, ca2, 0.55f * c.u);
        c.quad(x5, y5, xm2, ym2, x3, y3, x4, y4, ca2, ca2, 0.55f * c.u);
    };
    for (int side : {-1, 1}) {
        std::vector<float> stem;
        for (int i = 0; i <= 8; i++) {
            float a = 1.5708f + side * (0.46f + (float)i / 8.0f * 1.88f);
            stem.push_back(cx + std::cos(a) * r * 1.10f);
            stem.push_back(cy + std::sin(a) * r * 0.90f);
        }
        c.stroke(stem, false, std::max(1.0f * c.u, r * 0.065f), c_lo, 0.7f);
        for (int i = 0; i < 5; i++) {
            float t = (float)i / 4.0f;
            float a = 1.5708f + side * (0.50f + t * 1.85f);
            float lx = cx + std::cos(a) * r * 1.12f, ly = cy + std::sin(a) * r * 0.92f;
            leaf(lx, ly, a + side * 1.35f, r * (0.54f - 0.07f * t), r * 0.24f, side);
        }
    }
}

void trophy(FeCanvas& c, char letter, float cx, float cy, float s, bool sel) {
    gt1_cup_crest(c, letter, cx, cy, s * 1.05f, sel);
}

// Authentic GT1 Special Event drivetrain/class emblem (gtf-special.slt):
// silver laurel crown above an amber-outlined rounded square containing bold header
// ("FF", "FR", "4WD", "LIGHT WEIGHT", "NORMAL", "TUNED") and side-profile / front-view coupe
// with crimson-red driven wheel(s).
void drivetrain(FeCanvas& c, char k, float cx, float cy, float s, bool sel) {
    float u = c.u;
    uint32_t crown = sel ? WHITE : GT_RULE;
    uint32_t frame = sel ? GT_AMBER_HI : GT_AMBER;
    uint32_t body = sel ? WHITE : GT_RULE;
    uint32_t wheel_idle = rgba(132, 134, 140), wheel_hot = rgba(206, 40, 28);

    // Upper silver laurel crown
    gt1_laurel_crown(c, cx, cy - s * 0.39f, s * 0.13f, crown);

    // Amber rounded-square badge
    float bs = s * 0.66f, bx0 = cx - bs * 0.5f, by0 = cy - bs * 0.38f, bx1 = cx + bs * 0.5f, by1 = by0 + bs;
    c.rrect(bx0, by0, bx1, by1, bs * 0.12f, GT_BLACK, GT_BLACK);
    c.rrect_line(bx0, by0, bx1, by1, bs * 0.12f, 3.0f * u, frame);
    c.layer();

    if (k == 'L') {
        // "LIGHT / WEIGHT" + front-view compact coupe silhouette (gtf-special.slt)
        c.text("LIGHT", cx, by0 + bs * 0.17f, bs * 0.165f, body, body, 0, 1);
        c.text("WEIGHT", cx, by0 + bs * 0.33f, bs * 0.155f, body, body, 0, 1);
        float fy1 = by1 - bs * 0.10f, fw = bs * 0.56f;
        // Roof & greenhouse
        c.quad(cx - fw * 0.34f, by0 + bs * 0.46f, cx + fw * 0.34f, by0 + bs * 0.46f,
               cx + fw * 0.46f, by0 + bs * 0.63f, cx - fw * 0.46f, by0 + bs * 0.63f, body, body);
        // Body & tires
        c.rrect(cx - fw * 0.50f, by0 + bs * 0.61f, cx + fw * 0.50f, fy1 - bs * 0.08f, bs * 0.05f, body, body);
        c.rect(cx - fw * 0.46f, fy1 - bs * 0.10f, cx - fw * 0.30f, fy1, body, body);
        c.rect(cx + fw * 0.30f, fy1 - bs * 0.10f, cx + fw * 0.46f, fy1, body, body);
        c.layer();
        // Windshield & headlights cutout
        c.quad(cx - fw * 0.28f, by0 + bs * 0.50f, cx + fw * 0.28f, by0 + bs * 0.50f,
               cx + fw * 0.37f, by0 + bs * 0.61f, cx - fw * 0.37f, by0 + bs * 0.61f, GT_BLACK, GT_BLACK);
        c.disc(cx - fw * 0.34f, by0 + bs * 0.70f, bs * 0.036f, GT_BLACK, GT_BLACK);
        c.disc(cx + fw * 0.34f, by0 + bs * 0.70f, bs * 0.036f, GT_BLACK, GT_BLACK);
        c.rect(cx - fw * 0.18f, by0 + bs * 0.75f, cx + fw * 0.18f, by0 + bs * 0.785f, GT_BLACK, GT_BLACK);
        return;
    }

    // Header label inside top of rounded square
    const char* hdr = k == 'F' ? "FF" : k == 'R' ? "FR" : k == '4' ? "4WD" : k == 'N' ? "NORMAL" : "TUNED";
    float hcap = (k == 'F' || k == 'R') ? bs * 0.30f : (k == '4' ? bs * 0.25f : bs * 0.17f);
    c.tracked_text(hdr, cx, by0 + bs * 0.23f, hcap, (k == 'F' || k == 'R') ? 4 * u : 1.5f * u, body, body, 0, 1);

    // Side-profile coupe facing left (front axle on left, rear axle on right — matching gtf-special.slt!)
    float py1 = by1 - bs * 0.15f, cw = bs * 0.78f, xL = cx - cw * 0.5f, xR = cx + cw * 0.5f;
    // Lower chassis body
    c.rrect(xL, py1 - bs * 0.20f, xR, py1 - bs * 0.03f, bs * 0.04f, body, body);
    // Cabin greenhouse
    c.quad(xL + cw * 0.28f, py1 - bs * 0.36f, xL + cw * 0.72f, py1 - bs * 0.36f,
           xL + cw * 0.84f, py1 - bs * 0.19f, xL + cw * 0.18f, py1 - bs * 0.19f, body, body);
    if (k == 'T') {
        // Rear GT wing for Hard-Tuned contest
        c.rect(xR - cw * 0.10f, py1 - bs * 0.32f, xR - cw * 0.05f, py1 - bs * 0.19f, frame, frame);
        c.rect(xR - cw * 0.15f, py1 - bs * 0.35f, xR + cw * 0.02f, py1 - bs * 0.31f, frame, frame);
    }
    c.layer();
    // Side windows cutout + wheel arches
    c.quad(xL + cw * 0.31f, py1 - bs * 0.32f, xL + cw * 0.50f, py1 - bs * 0.32f,
           xL + cw * 0.50f, py1 - bs * 0.21f, xL + cw * 0.23f, py1 - bs * 0.21f, GT_BLACK, GT_BLACK);
    c.quad(xL + cw * 0.54f, py1 - bs * 0.32f, xL + cw * 0.69f, py1 - bs * 0.32f,
           xL + cw * 0.78f, py1 - bs * 0.21f, xL + cw * 0.54f, py1 - bs * 0.21f, GT_BLACK, GT_BLACK);
    float fx = xL + cw * 0.22f, rx = xL + cw * 0.78f, wy = py1 - bs * 0.03f, wr = bs * 0.105f;
    c.disc(fx, wy, wr * 1.16f, GT_BLACK, GT_BLACK);
    c.disc(rx, wy, wr * 1.16f, GT_BLACK, GT_BLACK);
    c.layer();
    bool f_hot = (k == 'F' || k == '4'), r_hot = (k == 'R' || k == '4' || k == 'T');
    c.disc(fx, wy, wr, f_hot ? wheel_hot : wheel_idle, f_hot ? wheel_hot : wheel_idle);
    c.disc(rx, wy, wr, r_hot ? wheel_hot : wheel_idle, r_hot ? wheel_hot : wheel_idle);
}

// A flag in a box: J Japan, U U.S.A., K U.K.
void flag(FeCanvas& c, char k, float x0, float y0, float x1, float y1) {
    float w = x1 - x0, h = y1 - y0;
    uint32_t white = rgba(238, 238, 242), red = rgba(206, 26, 36), blue = rgba(22, 44, 128);
    c.rect(x0 - 2, y0 - 2, x1 + 2, y1 + 2, GT_BLACK, GT_BLACK);
    if (k == 'J') {
        c.rect(x0, y0, x1, y1, white, rgba(214, 216, 222));
        c.disc(x0 + w * 0.5f, y0 + h * 0.5f, h * 0.30f, red, red);
    } else if (k == 'U') {
        for (int i = 0; i < 7; i++) {
            uint32_t col = i % 2 ? white : red;
            c.rect(x0, y0 + h * i / 7, x1, y0 + h * (i + 1) / 7, col, col);
        }
        c.rect(x0, y0, x0 + w * 0.44f, y0 + h * 4 / 7, blue, blue);
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 4; i++)
                c.disc(x0 + w * (0.06f + 0.1f * i), y0 + h * (0.09f + 0.17f * j), h * 0.028f, white, white);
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
    c.box_line(x0, y0, x1, y1, 1.4f * c.u, rgba(255, 255, 255, 110));
}

// International showdown emblem (gtf-special.slt): silver laurel crown + overlapping national flags.
void vs_flags(FeCanvas& c, char k, float cx, float cy, float s) {
    // In gtf-special.slt: US vs Japan = Japan behind, US front; UK vs Japan = Japan behind, UK front; UK vs US = US behind, UK front.
    char back_f = k == 'B' ? 'U' : 'J';
    char front_f = k == 'J' ? 'U' : 'K';
    gt1_laurel_crown(c, cx, cy - s * 0.38f, s * 0.13f, GT_RULE);
    float fw = s * 0.48f, fh = fw * 0.63f;
    flag(c, back_f, cx - s * 0.36f, cy - fh * 0.58f, cx - s * 0.36f + fw, cy + fh * 0.42f);
    c.layer();
    flag(c, front_f, cx - s * 0.10f, cy - fh * 0.12f, cx - s * 0.10f + fw, cy + fh * 0.88f);
}

// Megaspeed Cup tachometer badge: amber rounded square + redline gauge + laurel crown.
void speedometer(FeCanvas& c, float cx, float cy, float r, bool sel) {
    float u = c.u, s = r / 0.42f;
    gt1_laurel_crown(c, cx, cy - s * 0.39f, s * 0.13f, sel ? WHITE : GT_RULE);
    float bs = s * 0.66f, bx0 = cx - bs * 0.5f, by0 = cy - bs * 0.38f, bx1 = cx + bs * 0.5f, by1 = by0 + bs;
    c.rrect(bx0, by0, bx1, by1, bs * 0.12f, GT_BLACK, GT_BLACK);
    c.rrect_line(bx0, by0, bx1, by1, bs * 0.12f, 3.0f * u, sel ? GT_AMBER_HI : GT_AMBER);
    float gcy = by0 + bs * 0.54f, gr = bs * 0.34f;
    c.ring(cx, gcy, gr, 2.2f * u, sel ? WHITE : GT_RULE);
    c.layer();
    const float a0 = 2.356f, span = 4.712f;
    for (int i = 0; i <= 10; i++) {
        float an = a0 + span * (float)i / 10.0f;
        uint32_t col = i >= 8 ? rgba(214, 44, 32) : (sel ? WHITE : GT_RULE);
        float r0 = i % 2 ? 0.72f : 0.60f;
        c.line(cx + std::cos(an) * gr * r0, gcy + std::sin(an) * gr * r0,
               cx + std::cos(an) * gr * 0.88f, gcy + std::sin(an) * gr * 0.88f, gr * 0.06f, col);
    }
    float an = a0 + span * 0.92f;
    c.line(cx, gcy, cx + std::cos(an) * gr * 0.76f, gcy + std::sin(an) * gr * 0.76f, gr * 0.08f, rgba(214, 44, 32));
    c.disc(cx, gcy, gr * 0.11f, GT_AMBER_HI, GT_AMBER_HI);
    c.layer();
    c.tracked_text("MEGA", cx, by0 + bs * 0.16f, bs * 0.15f, 1.5f * u, sel ? WHITE : GT_RULE, sel ? WHITE : GT_RULE, 0, 1);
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
    if (e.icon == 'S' || e.icon == 'C' || e.icon == 'G' || e.icon == 'W') trophy(c, e.icon, cx, cy, s, sel);
    else if (e.icon == 'F' || e.icon == 'R' || e.icon == '4' || e.icon == 'L') drivetrain(c, e.icon, cx, cy, s, sel);
    else if (e.icon == 'J' || e.icon == 'K' || e.icon == 'B') vs_flags(c, e.icon, cx, cy, s);
    else if (e.icon == 'N' || e.icon == 'T') drivetrain(c, e.icon, cx, cy, s, sel);
    else if (e.icon == 'M') speedometer(c, cx, cy, s * 0.42f, sel);
}

// Purist GT1 vector tile: crisp amber wireframe on pure pitch-black.
void tile(FeCanvas& c, float x0, float y0, float x1, float y1, bool sel, uint32_t /*accent*/, uint32_t /*accent_d*/) {
    float u = c.u;
    if (sel) {
        c.rect(x0, y0, x1, y1, GT_AMBER_BG, rgba(16, 9, 0, 225));
        c.box_line(x0, y0, x1, y1, 4.0f * u, GT_AMBER_HI);
        c.box_line(x0 + 7 * u, y0 + 7 * u, x1 - 7 * u, y1 - 7 * u, 1.0f * u, rgba(255, 186, 32, 110));
    } else {
        c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
        c.box_line(x0, y0, x1, y1, 1.8f * u, rgba(224, 146, 0, 95));
    }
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

// The left panel describing what is selected: purist GT1 amber wireframe block.
void side_panel(FeCanvas& c, float x0, float y0, float x1, float y1, uint32_t /*accent*/, uint32_t /*accent_d*/) {
    float u = c.u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
}
float title_text(FeCanvas& c, const std::string& s, float x, float y, float cap, float room) {
    float w = c.text_w(s, cap, 1);
    if (w > room) cap *= room / w;
    c.text(s, x, y, cap, WHITE, GT_RULE, -1, 1);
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

const char* kCrumbRace = "GO RACE";

// ---- My Home ---------------------------------------------------------------------------

// Current car summary panel: pure pitch-black with GT1 amber wireframe.
void car_banner(FeCanvas& c, float x0, float y0, float x1, float y1) {
    float u = c.u;
    FeGtCar car = fe_gt_current_car();
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
    c.tracked_text("CURRENT MACHINE", x0 + 34 * u, y0 + 32 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    if (car.count > 0) {
        char b[32];
        snprintf(b, sizeof b, car.count == 1 ? "%d CAR IN GARAGE" : "%d CARS IN GARAGE", car.count);
        c.text(b, x1 - 34 * u, y0 + 32 * u, 15 * u, GT_SILVER, GT_SILVER, 1, 1);
    }
    float my = (y0 + y1) * 0.5f + 16 * u, tx = x0 + 34 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, tx + 34 * u, my, 60 * u);
        tx += 92 * u;
    }
    c.layer();
    if (car.ok) {
        float croom = x1 - 380 * u - tx;
        title_text(c, car.name, tx, my - 12 * u, 32 * u, croom);
        float gcap = 18 * u, gw = c.text_w(car.grade, gcap, 1);
        if (gw > croom && gw > 0.0f) gcap *= croom / gw;
        c.text(car.grade, tx + 2 * u, my + 24 * u, gcap, GT_SILVER, GT_SILVER, -1, 1);
        char spec[64];
        int hp = (int)std::floor(car.ps * 0.98632), lb = (int)std::floor(car.kg * 2.20462);
        snprintf(spec, sizeof spec, "%d HP   /   %d lb", hp, lb);
        c.text(spec, x1 - 34 * u, my + 6 * u, 21 * u, GT_AMBER_HI, GT_AMBER_HI, 1, 1);
    } else {
        c.text("No Car Selected", tx, my - 12 * u, 32 * u, WHITE, WHITE, -1, 1);
        c.text("Purchase a car from any manufacturer dealer to begin racing.", tx + 2 * u, my + 24 * u, 18 * u, GT_SILVER, GT_SILVER, -1, 1);
    }
}

// Authentic GT1 rounded-square GARAGE pictogram (home.slt): rolling shutter over front car silhouette.
void garage_icon(FeCanvas& c, float cx, float cy, float s, uint32_t col) {
    float u = c.u, r = s * 0.15f, x0 = cx - s * 0.5f, y0 = cy - s * 0.5f;
    c.rrect(x0, y0, x0 + s, y0 + s, r, GT_BLACK, GT_BLACK);
    c.rrect_line(x0, y0, x0 + s, y0 + s, r, 3.6f * u, col);
    float px0 = x0 + s * 0.13f, px1 = x0 + s * 0.87f, py0 = y0 + s * 0.14f, py1 = y0 + s * 0.86f;
    // Outer portal walls & lintel
    c.rect(px0, py0, px1, py0 + s * 0.11f, col, col);
    c.rect(px0, py0, px0 + s * 0.09f, py1, col, col);
    c.rect(px1 - s * 0.09f, py0, px1, py1, col, col);
    // 4 horizontal shutter slats
    float sx0 = px0 + s * 0.12f, sx1 = px1 - s * 0.12f;
    for (int i = 0; i < 4; i++) {
        float sy = py0 + s * (0.14f + i * 0.068f);
        c.rect(sx0, sy, sx1, sy + s * 0.046f, col, col);
    }
    // Front car silhouette under shutter
    c.quad(cx - s * 0.17f, py0 + s * 0.44f, cx + s * 0.17f, py0 + s * 0.44f,
           cx + s * 0.24f, py0 + s * 0.56f, cx - s * 0.24f, py0 + s * 0.56f, col, col);
    c.rrect(cx - s * 0.26f, py0 + s * 0.54f, cx + s * 0.26f, py1 - s * 0.07f, s * 0.04f, col, col);
    c.rect(cx - s * 0.24f, py1 - s * 0.09f, cx - s * 0.15f, py1, col, col);
    c.rect(cx + s * 0.15f, py1 - s * 0.09f, cx + s * 0.24f, py1, col, col);
    c.layer();
    c.quad(cx - s * 0.14f, py0 + s * 0.47f, cx + s * 0.14f, py0 + s * 0.47f,
           cx + s * 0.19f, py0 + s * 0.54f, cx - s * 0.19f, py0 + s * 0.54f, GT_BLACK, GT_BLACK);
    c.disc(cx - s * 0.17f, py0 + s * 0.61f, s * 0.032f, GT_BLACK, GT_BLACK);
    c.disc(cx + s * 0.17f, py0 + s * 0.61f, s * 0.032f, GT_BLACK, GT_BLACK);
    c.layer();
}
void collection_icon(FeCanvas& c, float cx, float cy, float s, uint32_t col);

void home(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_home", 0.35f, "MY HOME", "MAIN");
    rail(c, p);

    // Authentic GT1 staggered geometric "My / Home" + rounded-square house mark (home.slt)
    float lx0 = c.X0 + 270 * u, lx1 = c.X0 + 730 * u;
    c.text("My", lx0 + 18 * u, 204 * u, 88 * u, GT_RULE, GT_RULE, -1, 1);
    c.text("Home", lx0 + 52 * u, 308 * u, 88 * u, GT_RULE, GT_RULE, -1, 1);
    // Silver rounded-square house mark beside "My"
    float hx = lx0 + 286 * u, hy = 174 * u, hs = 58 * u;
    c.rrect(hx, hy, hx + hs, hy + hs, 10 * u, GT_RULE, GT_RULE);
    c.layer();
    float hcx = hx + hs * 0.5f, hcy = hy + hs * 0.5f;
    c.quad(hcx, hcy - 18 * u, hcx + 19 * u, hcy - 1 * u, hcx - 19 * u, hcy - 1 * u, hcx, hcy - 18 * u, GT_BLACK, GT_BLACK);
    c.rect(hcx - 12 * u, hcy - 2 * u, hcx + 12 * u, hcy + 18 * u, GT_BLACK, GT_BLACK);
    c.layer();
    c.rect(hcx - 4 * u, hcy + 4 * u, hcx + 4 * u, hcy + 18 * u, GT_RULE, GT_RULE);

    struct Item { const char* to; const char* kick; const char* name; const char* desc; int icon; };
    static const Item kItems[2] = {
        {"GARAGE.HTM", "VEHICLE MANAGEMENT", "GARAGE", "Inspect the machines you own, switch your active car, and review performance specifications.", 0},
        {"TRADE.HTM", "ENCYCLOPEDIA", "COLLECTION", "Browse every vehicle in Gran Turismo by nation and track your complete garage progress.", 2},
    };

    // Right: two large GT1 amber rounded-square pictogram tiles (home.slt)
    float rx0 = c.X0 + 800 * u, rx1 = c.X1 - 96 * u, gap = 52 * u, cw = (rx1 - rx0 - gap) * 0.5f;
    float ty0 = 196 * u, ty1 = 684 * u;
    const Item* cur_it = &kItems[0];
    for (int i = 0; i < 2; i++) {
        const Item& it = kItems[i];
        if (button_of(p, it.to) < 0) continue;
        bool sel = selected(p, it.to);
        if (sel) cur_it = &it;
        float a = rx0 + i * (cw + gap);
        tile(c, a, ty0, a + cw, ty1, sel, GT_AMBER, GT_AMBER_DIM);
        float cx = a + cw * 0.5f, cy = ty0 + 210 * u;
        uint32_t ic = sel ? GT_AMBER_HI : GT_AMBER;
        if (it.icon == 0) garage_icon(c, cx, cy, 240 * u, ic);
        else collection_icon(c, cx, cy, 240 * u, ic);
        c.layer();
        c.tracked_text(it.name, cx, ty1 - 72 * u, 32 * u, 2.0f * u, sel ? GT_AMBER_HI : GT_RULE, sel ? GT_AMBER_HI : GT_RULE, 0, 1);
        c.text(it.kick, cx, ty1 - 34 * u, 14 * u, GT_SILVER, GT_SILVER, 0, 1);
    }

    // Left briefing box under "My Home"
    side_panel(c, lx0, 396 * u, lx1, 684 * u, GT_AMBER, GT_AMBER_DIM);
    c.tracked_text(cur_it->kick, lx0 + 32 * u, 438 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.text(cur_it->name, lx0 + 32 * u, 484 * u, 34 * u, WHITE, WHITE, -1, 1);
    c.rect(lx0 + 32 * u, 512 * u, lx1 - 32 * u, 513.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
    para(c, cur_it->desc, lx0 + 32 * u, 548 * u, 19 * u, lx1 - lx0 - 64 * u, GT_SILVER, 1.52f);

    // Bottom full-width current car telemetry strip
    car_banner(c, lx0, 728 * u, rx1, 896 * u);
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// ---- Garage ------------------------------------------------------------------------------

void garage(FeCanvas& c, const FeGtPage& p) {
    gt_frame(c, "fe_home", 0.55f, "MY HOME", "GARAGE");
    rail(c, p);
    gt_garage_build(c, selected(p, "LIST_GARAGE"));
}

// A garage car: pure pitch-black 3D showroom turntable + GT1 hollow amber circles (matching car_info).
void garage_car(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_home", 0.15f, "MY HOME", "GARAGE");
    rail(c, p);
    // Pure #000000 3D car turntable (no gray floor glow disc!)
    float sx0 = 93, sy0 = 27, sx1 = 304, sy1 = 149;
    float k = std::min(980 * u / (sx1 - sx0), 520 * u / (sy1 - sy0));
    float dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, cx = c.X0 + 960 * u, dy0 = 248 * u;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();

    int gi = gt_garage_car_index();
    FeGtCar car = gi >= 0 ? fe_gt_car(mem_r16(GARAGE + 96u * (uint32_t)gi) & 0xFFF) : FeGtCar();
    bool using_it = car.ok && gi == (int16_t)mem_r16(GARAGE_CUR);
    std::string colour, drive, hp, lb;
    for (const Row& r : rows(400)) {
        if (r.s.compare(0, 10, "DRIVETRAIN") == 0) drive = strip(r.s.substr(10));
        else if (r.s.size() > 2 && r.s.compare(r.s.size() - 2, 2, "HP") == 0) hp = strip(r.s.substr(0, r.s.size() - 2)) + "HP";
        else if (r.s.size() > 2 && r.s.compare(r.s.size() - 2, 2, "lb") == 0) lb = strip(r.s.substr(0, r.s.size() - 2)) + "lb";
        else if (r.y < 150 && colour.empty()) colour = r.s;
    }

    float lx = c.X0 + 280 * u, rx = c.X1 - 96 * u;
    // Top-left status badge + paint color
    if (using_it) {
        c.rrect(lx, 152 * u, lx + 116 * u, 184 * u, 4 * u, GT_AMBER, GT_AMBER);
        c.layer();
        c.text("My Car", lx + 58 * u, 168 * u, 17 * u, GT_BLACK, GT_BLACK, 0, 2);
        if (!colour.empty()) c.text(colour, lx + 134 * u, 168 * u, 21 * u, GT_RULE, GT_RULE, -1, 1);
    } else if (!colour.empty()) {
        c.text(colour, lx, 168 * u, 21 * u, GT_RULE, GT_RULE, -1, 1);
    }

    // Top-right car name, grade, and maker emblem
    if (car.ok) {
        float trx = rx;
        if (car.logo) {
            c.logo(car.logo, rx - 32 * u, 178 * u, 56 * u);
            c.layer();
            trx -= 78 * u;
        }
        float ncap = 36 * u;
        if (c.text_w(car.name, ncap, 1) > 740 * u) ncap *= (740 * u) / c.text_w(car.name, ncap, 1);
        c.text(car.name, trx, 166 * u, ncap, WHITE, WHITE, 1, 1);
        if (!car.grade.empty()) {
            float gcap = 21 * u, gw = c.text_w(car.grade, gcap, 1);
            if (gw > 740 * u && gw > 0.0f) gcap *= (740 * u) / gw;
            c.text(car.grade, trx, 204 * u, gcap, GT_AMBER_HI, GT_AMBER_HI, 1, 1);
        }
    }

    // Bottom-left GT1 showroom telemetry
    float sy = 696 * u;
    if (!drive.empty()) { c.text("DRIVETRAIN  " + drive, lx, sy, 27 * u, GT_RULE, GT_RULE, -1, 1); sy += 42 * u; }
    if (!hp.empty()) { c.text(hp, lx, sy, 27 * u, GT_RULE, GT_RULE, -1, 1); sy += 42 * u; }
    if (!lb.empty()) { c.text(lb, lx, sy, 27 * u, GT_RULE, GT_RULE, -1, 1); }

    // Bottom-right hollow GT1 amber circles: SPEC, INFO, and large DRIVE
    float by = 804 * u, drive_r = 90 * u, sub_r = 62 * u;
    float drive_cx = rx - drive_r, cur_x = drive_cx - drive_r - 24 * u - sub_r;
    if (button_of(p, "CARINFO_MORE") >= 0) {
        gt1_race_circle(c, cur_x, by + 16 * u, sub_r, "INFO", nullptr, selected(p, "CARINFO_MORE"));
        cur_x -= sub_r * 2.0f + 22 * u;
    }
    if (button_of(p, "CARINFO_SPEC") >= 0) {
        gt1_race_circle(c, cur_x, by + 16 * u, sub_r, "SPEC", nullptr, selected(p, "CARINFO_SPEC"));
    }
    if (button_of(p, "CARINFO_CHANGE") >= 0) {
        gt1_race_circle(c, drive_cx, by, drive_r, using_it ? "IN USE" : "GET IN", nullptr, selected(p, "CARINFO_CHANGE"));
    }
    c.footer({{3, "Choose"}, {0, "Select"}, {1, "Back"}});
}

// ---- Go Race -------------------------------------------------------------------------------

// Redrawn vector emblems for the 4 official GTF entry categories (gtf.slt).
void gtf_special_emblem(FeCanvas& c, float cx, float cy, float w, bool sel) {
    float u = c.u;
    uint32_t leaf_c = sel ? rgba(44, 172, 54) : rgba(28, 136, 38);
    auto leaf = [&](float bx, float by, float ang, float len, float wid) {
        float ca = std::cos(ang), sa = std::sin(ang), nx = -sa, ny = ca;
        auto P = [&](float t, float ww, float& px, float& py) {
            px = bx + ca * (t * len) + nx * (ww * wid);
            py = by + sa * (t * len) + ny * (ww * wid);
        };
        float x0, y0, x1, y1, x2, y2, x3, y3, x4, y4, x5, y5;
        P(0.0f, 0.0f, x0, y0); P(0.35f, 0.54f, x1, y1); P(0.72f, 0.42f, x2, y2);
        P(1.0f, 0.0f, x3, y3); P(0.72f, -0.42f, x4, y4); P(0.35f, -0.54f, x5, y5);
        c.quad(x0, y0, x1, y1, x2, y2, x5, y5, leaf_c, leaf_c, 0.6f * u);
        c.quad(x5, y5, x2, y2, x3, y3, x4, y4, leaf_c, leaf_c, 0.6f * u);
    };
    float wr = w * 0.28f;
    for (int side : {-1, 1}) {
        for (int i = 0; i < 6; i++) {
            float t = (float)i / 5.0f;
            float a = 1.5708f + side * (0.36f + t * 1.95f);
            leaf(cx + std::cos(a) * wr * 1.12f, cy + std::sin(a) * wr * 0.96f, a + side * 1.32f, w * 0.115f, w * 0.048f);
        }
    }
    c.layer();
    uint32_t ev_c = sel ? WHITE : GT_RULE, sp_c = rgba(226, 40, 26);
    // Oblique crimson "Special" cleanly above upright bold silver "EVENT" (font 0 = oblique, font 1 = upright)
    c.text("Special", cx - 4 * u, cy - w * 0.085f, w * 0.165f, sp_c, sp_c, 0, 0, 2.5f * u);
    c.tracked_text("EVENT", cx, cy + w * 0.085f, w * 0.145f, 3.5f * u, ev_c, ev_c, 0, 1);
}

void gtf_tt_emblem(FeCanvas& c, float cx, float cy, float w, bool sel) {
    uint32_t red = sel ? rgba(232, 46, 34) : rgba(196, 36, 26);
    uint32_t sil = sel ? WHITE : GT_RULE;
    // Giant staggered oblique crimson "T T" + oblique silver "TIME / TRIAL" cleanly separated at lower-right
    auto draw_T = [&](float ox, float oy, float s) {
        float sk = s * 0.24f;
        c.quad(ox + sk, oy, ox + s + sk, oy, ox + s + sk * 0.68f, oy + s * 0.25f, ox + sk * 0.68f, oy + s * 0.25f, red, red);
        c.quad(ox + s * 0.34f + sk * 0.72f, oy + s * 0.22f, ox + s * 0.68f + sk * 0.72f, oy + s * 0.22f,
               ox + s * 0.68f, oy + s * 0.96f, ox + s * 0.34f, oy + s * 0.96f, red, red);
    };
    float s = w * 0.32f;
    draw_T(cx - w * 0.45f, cy - s * 0.56f, s);
    draw_T(cx - w * 0.22f, cy - s * 0.22f, s);
    c.layer();
    c.text("TIME", cx + w * 0.14f, cy + s * 0.16f, w * 0.088f, sil, sil, -1, 0);
    c.text("TRIAL", cx + w * 0.11f, cy + s * 0.44f, w * 0.088f, sil, sil, -1, 0);
}

void gtf_spot_emblem(FeCanvas& c, float cx, float cy, float w, bool sel) {
    float u = c.u;
    // Clean orange circuit contour loop behind steel-blue "SPOT / RACE" (no start/finish flag clutter, matching gtf.slt!)
    static const float kLoop[][2] = {
        {-0.42f,  0.14f}, {-0.45f,  0.04f}, {-0.38f, -0.06f}, {-0.40f, -0.17f}, {-0.28f, -0.22f},
        {-0.08f, -0.18f}, { 0.14f, -0.22f}, { 0.38f, -0.27f}, { 0.44f, -0.22f}, { 0.36f, -0.08f},
        { 0.24f, -0.02f}, { 0.18f,  0.12f}, { 0.14f,  0.25f}, { 0.06f,  0.22f}, { 0.05f,  0.06f},
        {-0.06f,  0.04f}, {-0.14f,  0.16f}, {-0.32f,  0.22f},
    };
    std::vector<float> pts;
    for (const auto& p : kLoop) {
        pts.push_back(cx + p[0] * w);
        pts.push_back(cy + p[1] * w);
    }
    c.stroke(pts, true, 3.0f * u, sel ? rgba(238, 112, 24) : rgba(196, 86, 16), 0.8f);
    c.layer();
    uint32_t blue = sel ? rgba(102, 182, 246) : rgba(72, 148, 214);
    float cap = w * 0.142f;
    c.tracked_text("SPOT", cx + 2.5f * u, cy - cap * 0.56f + 2.5f * u, cap, 4.5f * u, GT_BLACK, GT_BLACK, 0, 1);
    c.tracked_text("RACE", cx + 2.5f * u, cy + cap * 0.68f + 2.5f * u, cap, 4.5f * u, GT_BLACK, GT_BLACK, 0, 1);
    c.tracked_text("SPOT", cx, cy - cap * 0.56f, cap, 4.5f * u, blue, blue, 0, 1);
    c.tracked_text("RACE", cx, cy + cap * 0.68f, cap, 4.5f * u, blue, blue, 0, 1);
}

void gtf(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_race", 0.35f, kCrumbRace, "GRAN TURISMO FOUNDATION");
    rail(c, p);
    struct Item { const char* to; const char* kick; const char* name; const char* desc; };
    static const Item kItems[5] = {
        {"GTF-GT.HTM", "GTF RECOGNIZED CHAMPIONSHIPS", "GT LEAGUE", "Four official championships from the Sunday Cup to the GT World Cup. Driver licenses determine entry eligibility."},
        {"GTF-SPECIAL.HTM", "ONE-MAKE & DRIVETRAIN SERIES", "SPECIAL EVENTS", "Specialized competitions by drivetrain, weight class, national rivalry, speed contest, and long-distance endurance."},
        {"GTF-TT.HTM", "SOLO RECORD CHALLENGE", "TIME TRIAL", "Attack any circuit alone against the stopwatch to set your fastest lap and total course records."},
        {"GTF-SPOT.HTM", "NO LICENSE REQUIRED", "SPOT RACE", "Single-race entries across five circuits with zero license restrictions. Ideal for practice and prize money."},
        {"VS", "TWO PLAYERS", "MEMORY CARD BATTLE", "Race a friend's car from their memory card."},
    };

    float lx0 = c.X0 + 256 * u, lx1 = c.X0 + 756 * u;
    float ax0 = c.X0 + 804 * u, ax1 = c.X1 - 88 * u, ay0 = 156 * u, ay1 = 904 * u;

    // Left top: authentic GT1 "GTF / GRAN TURISMO FOUNDATION" vector lockup (gtf.slt; font 0 = oblique)
    c.text("GTF", lx0, 212 * u, 112 * u, GT_RULE, GT_RULE, -1, 0);
    c.tracked_text("GRAN", lx0 + 4 * u, 294 * u, 42 * u, 6.0f * u, GT_RULE, GT_RULE, -1, 1);
    c.tracked_text("TURISMO", lx0 + 4 * u, 336 * u, 31 * u, 3.2f * u, GT_RULE, GT_RULE, -1, 1);
    c.tracked_text("FOUNDATION", lx0 + 4 * u, 372 * u, 25 * u, 2.2f * u, GT_RULE, GT_RULE, -1, 1);

    FeGtPage q = p;
    q.btn.clear();
    for (int b : p.btn)
        if (p.links[(size_t)b].to != "VS") q.btn.push_back(b);
    std::vector<Placed> pl = place(q, ax0, ay0, ax1, ay1, 492 * u, 356 * u);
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
        tile(c, t.x0, t.y0, t.x1, t.y1, sel, GT_AMBER, GT_AMBER_DIM);

        float cx = (t.x0 + t.x1) * 0.5f, cy = t.y0 + (t.y1 - t.y0) * 0.43f, ew = (t.x1 - t.x0) * 0.72f;
        switch (idx) {
        case 0: gt1_league_emblem(c, cx - ew * 0.46f, cy - ew * 0.16f, ew * 0.92f); break;
        case 1: gtf_special_emblem(c, cx, cy, ew, sel); break;
        case 2: gtf_tt_emblem(c, cx, cy, ew, sel); break;
        case 3: gtf_spot_emblem(c, cx, cy, ew, sel); break;
        }
        c.layer();
        uint32_t tc = sel ? GT_AMBER_HI : WHITE;
        c.text(it->name, cx, t.y1 - 36 * u, 23 * u, tc, tc, 0, 1);
    }

    // Left bottom: briefing panel for selected race category
    float py0 = 420 * u;
    side_panel(c, lx0, py0, lx1, ay1, GT_AMBER, GT_AMBER_DIM);
    if (cur) {
        c.tracked_text(cur->kick, lx0 + 34 * u, py0 + 44 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        c.text(cur->name, lx0 + 34 * u, py0 + 92 * u, 36 * u, WHITE, WHITE, -1, 1);
        c.rect(lx0 + 34 * u, py0 + 122 * u, lx1 - 34 * u, py0 + 123.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
        para(c, cur->desc, lx0 + 34 * u, py0 + 158 * u, 20 * u, lx1 - lx0 - 68 * u, GT_SILVER, 1.52f);
    }
    FeGtCar car = fe_gt_current_car();
    if (car.ok) {
        c.rect(lx0 + 34 * u, ay1 - 116 * u, lx1 - 34 * u, ay1 - 114.5f * u, rgba(224, 146, 0, 75), rgba(224, 146, 0, 75));
        c.tracked_text("CURRENT MACHINE", lx0 + 34 * u, ay1 - 86 * u, 14 * u, 1.5f * u, GT_AMBER, GT_AMBER, -1, 1);
        title_text(c, car.name, lx0 + 34 * u, ay1 - 46 * u, 25 * u, lx1 - lx0 - 68 * u);
    }
    c.footer({{3, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// High-res SVG-style vector redraw of GT1's metallic "GT LEAGUE" emblem (gtf-gt.slt).
void gt1_league_emblem(FeCanvas& c, float x0, float y0, float w) {
    float u = c.u, h = w * 0.305f, x1 = x0 + w, y1 = y0 + h;
    // Brushed metallic plate + double architectural bevel
    c.rect(x0, y0, x1, y1, rgba(168, 164, 166), rgba(142, 138, 140));
    c.box_line(x0, y0, x1, y1, 3.0f * u, rgba(236, 236, 240));
    c.box_line(x0 + 7 * u, y0 + 7 * u, x1 - 7 * u, y1 - 7 * u, 1.4f * u, rgba(82, 82, 86));

    const uint32_t g_blue = rgba(26, 22, 206), t_red = rgba(196, 36, 22),
                   sh = rgba(52, 50, 54, 170), plate_mid = rgba(154, 150, 152);
    float pad_x = w * 0.055f, pad_y = h * 0.145f;
    float gy0 = y0 + pad_y, gy1 = y1 - pad_y, gh = gy1 - gy0;

    // Left: ultra-wide geometric 'G' block on brushed silver plate (subtle dark bevel shadow like gtf-gt.slt)
    float gx0 = x0 + pad_x, gx1 = x0 + w * 0.49f, gw = gx1 - gx0, gr = gh * 0.28f;
    c.rrect(gx0 + 2.2f * u, gy0 + 2.2f * u, gx1 + 2.2f * u, gy1 + 2.2f * u, gr, sh, sh);
    c.rrect(gx0, gy0, gx1, gy1, gr, g_blue, g_blue);
    float bar = gh * 0.27f, col_w = gw * 0.28f;
    c.rrect(gx0 + col_w, gy0 + bar, gx1 - col_w, gy1 - bar, gr * 0.30f, plate_mid, plate_mid);
    c.rect(gx0 + gw * 0.54f, gy0 + bar, gx1 + 3 * u, gy0 + gh * 0.47f, plate_mid, plate_mid);
    c.rect(gx0 + gw * 0.52f, gy0 + gh * 0.47f, gx1, gy0 + gh * 0.73f, g_blue, g_blue);

    // Right: ultra-wide geometric 'T' block
    float tx0 = x0 + w * 0.525f, tx1 = x1 - pad_x, tw = tx1 - tx0;
    float stem_w = tw * 0.36f, sx0 = (tx0 + tx1 - stem_w) * 0.5f, sx1 = sx0 + stem_w;
    c.rect(tx0 + 2.2f * u, gy0 + 2.2f * u, tx1 + 2.2f * u, gy0 + bar + 2.2f * u, sh, sh);
    c.rect(sx0 + 2.2f * u, gy0 + bar, sx1 + 2.2f * u, gy1 + 2.2f * u, sh, sh);
    c.rect(tx0, gy0, tx1, gy0 + bar, t_red, t_red);
    c.rect(sx0, gy0 + bar - 2 * u, sx1, gy1, t_red, t_red);
    c.layer();

    // Extended block "L E A G U E" spanning the full width of the plate (scaled proportionally to w)
    float cap = w * 0.062f, raw_w = 0;
    const char* lg = "LEAGUE";
    for (int i = 0; i < 6; i++) raw_w += c.text_w(std::string(1, lg[i]), cap, 1);
    float trk = std::max(2 * u, (w - raw_w) / 5.0f);
    c.tracked_text("LEAGUE", x0, y1 + w * 0.058f, cap, trk, GT_RULE, GT_RULE, -1, 1);
}

// Classical engraved Roman serif championship monogram ('S', 'C', 'G', 'W')
// matching gtf-gt.slt's tall thick-and-thin serif capitals, shaded with metallic sheen.
void gt1_roman_monogram(FeCanvas& c, char letter, float cx, float cy, float h, uint32_t c_hi, uint32_t c_mid, uint32_t c_lo) {
    float top = cy - h * 0.5f, bot = cy + h * 0.5f, fth = 0.65f * c.u;
    auto vcol = [&](float y) -> uint32_t {
        float t = std::clamp((y - top) / std::max(1.0f, h), 0.0f, 1.0f);
        auto ch = [&](int sh) {
            int a = (c_hi >> sh) & 255, m = (c_mid >> sh) & 255, b = (c_lo >> sh) & 255;
            float v = t < 0.5f ? a + (m - a) * (t * 2.0f) : m + (b - m) * ((t - 0.5f) * 2.0f);
            return (int)std::clamp(v, 0.0f, 255.0f);
        };
        return rgba(ch(0), ch(8), ch(16), (c_hi >> 24) & 255);
    };
    auto band_quad = [&](float ax, float ay, float bx, float by, float dx, float dy, float ex, float ey) {
        c.quad(ax, ay, bx, by, dx, dy, ex, ey, vcol((ay + by) * 0.5f), vcol((dy + ey) * 0.5f), fth);
    };

    if (letter == 'W') {
        float w = h * 0.96f, tk = h * 0.105f, tn = h * 0.038f, sh = h * 0.042f;
        float xL = cx - w * 0.48f, xB1 = cx - w * 0.21f, xM = cx + w * 0.01f, xB2 = cx + w * 0.22f, xR = cx + w * 0.47f;
        float yM = top + h * 0.16f;
        // 1st thick down-stroke
        band_quad(xL - tk * 0.5f, top, xL + tk * 0.5f, top, xB1 + tk * 0.36f, bot, xB1 - tk * 0.38f, bot);
        // 2nd thin up-stroke
        band_quad(xM - tn * 0.55f, yM, xM + tn * 0.55f, yM, xB1 + tk * 0.36f, bot, xB1 - tn * 0.25f, bot);
        // 3rd thick down-stroke
        band_quad(xM - tk * 0.46f, yM, xM + tk * 0.52f, yM, xB2 + tk * 0.36f, bot, xB2 - tk * 0.38f, bot);
        // 4th thin up-stroke
        band_quad(xR - tn * 0.52f, top, xR + tn * 0.52f, top, xB2 + tk * 0.36f, bot, xB2 - tn * 0.25f, bot);
        // Crisp Roman top serifs
        band_quad(xL - tk * 1.05f, top, xL + tk * 0.95f, top, xL + tk * 0.95f, top + sh, xL - tk * 1.05f, top + sh);
        band_quad(xR - tk * 0.85f, top, xR + tk * 0.92f, top, xR + tk * 0.92f, top + sh, xR - tk * 0.85f, top + sh);
        return;
    }

    if (letter == 'C' || letter == 'G') {
        const int N = 28;
        float rx = h * 0.40f, ry = h * 0.48f;
        float a0 = -0.58f, a1 = letter == 'G' ? 3.86f : 3.74f;   // radians around crescent: -33 deg (upper right) counter-clockwise?
        // In screen coords (y down): top is -pi/2, left is pi, bottom is +pi/2.
        // Traverse from upper-right (-0.42 rad) counter-clockwise through top (-pi/2), left (-pi), bottom (-3*pi/2) to lower-right (-5.78 rad)
        float s0 = -0.44f, s1 = letter == 'G' ? -5.96f : -5.80f;
        float ox_p = 0, oy_p = 0, ix_p = 0, iy_p = 0;
        for (int i = 0; i <= N; i++) {
            float t = (float)i / N, a = s0 + (s1 - s0) * t;
            float ca = std::cos(a), sa = std::sin(a);
            // Roman stress: thick on left spine (ca == -1), thin at top/bottom poles (ca == 0)
            float stress = std::pow(std::max(0.0f, -ca), 1.35f);
            float th = h * (0.036f + 0.086f * stress);
            if (letter == 'G' && t > 0.86f) th = h * 0.040f;
            float ox = cx + rx * 0.06f + ca * (rx + th * 0.5f), oy = cy + sa * (ry + th * 0.18f);
            float ix = cx + rx * 0.06f + ca * (rx - th * 0.5f), iy = cy + sa * (ry - th * 0.18f);
            if (i > 0) band_quad(ox_p, oy_p, ox, oy, ix, iy, ix_p, iy_p);
            ox_p = ox; oy_p = oy; ix_p = ix; iy_p = iy;
        }
        // Upper-right Roman vertical barb serif
        float sx = cx + rx * 0.06f + std::cos(s0) * rx, sy = cy + std::sin(s0) * ry;
        band_quad(sx - h * 0.018f, top + h * 0.02f, sx + h * 0.026f, top + h * 0.02f,
                  sx + h * 0.026f, sy + h * 0.05f, sx - h * 0.032f, sy + h * 0.02f);
        if (letter == 'G') {
            // Thick vertical lower-right pillar + crisp Roman T-crossbar serif
            float gx = cx + rx * 0.96f, gy0 = cy + h * 0.05f, gy1 = bot - h * 0.04f, gth = h * 0.096f;
            band_quad(gx - gth * 0.5f, gy0, gx + gth * 0.5f, gy0, gx + gth * 0.5f, gy1, gx - gth * 0.5f, gy1);
            band_quad(gx - gth * 1.35f, gy0, gx + gth * 0.92f, gy0, gx + gth * 0.92f, gy0 + h * 0.040f, gx - gth * 1.35f, gy0 + h * 0.040f);
        } else {
            // Lower-right crisp tapered terminal barb on 'C'
            float bx = cx + rx * 0.06f + std::cos(s1) * rx, by = cy + std::sin(s1) * ry;
            band_quad(bx - h * 0.026f, by - h * 0.04f, bx + h * 0.026f, by - h * 0.03f,
                      bx + h * 0.014f, bot - h * 0.02f, bx - h * 0.022f, bot - h * 0.03f);
        }
        return;
    }

    // Classical Roman 'S' spline with thick central diagonal spine, thin top/bottom bowls, and top-right / bottom-left barb serifs
    const float sc[9][3] = {
        {cx + h * 0.24f, top + h * 0.15f, h * 0.038f},
        {cx + h * 0.04f, top + h * 0.02f, h * 0.036f},
        {cx - h * 0.21f, top + h * 0.11f, h * 0.078f},
        {cx - h * 0.20f, top + h * 0.30f, h * 0.098f},
        {cx + h * 0.01f, cy - h * 0.01f,  h * 0.108f},
        {cx + h * 0.23f, cy + h * 0.19f,  h * 0.102f},
        {cx + h * 0.22f, bot - h * 0.12f, h * 0.082f},
        {cx - h * 0.03f, bot - h * 0.02f, h * 0.038f},
        {cx - h * 0.26f, bot - h * 0.16f, h * 0.040f},
    };
    struct SPt { float x, y, w; };
    std::vector<SPt> sp;
    for (int i = 0; i < 8; i++) {
        auto G = [&](int k) -> SPt { k = std::clamp(k, 0, 8); return {sc[k][0], sc[k][1], sc[k][2]}; };
        SPt p0 = G(i - 1), p1 = G(i), p2 = G(i + 1), p3 = G(i + 2);
        int st = i == 7 ? 6 : 5;
        for (int j = 0; j <= st; j++) {
            float t = (float)j / 6.0f, t2 = t * t, t3 = t2 * t;
            auto cr = [&](float a, float b, float d, float e) {
                return 0.5f * ((2 * b) + (-a + d) * t + (2 * a - 5 * b + 4 * d - e) * t2 + (-a + 3 * b - 3 * d + e) * t3);
            };
            sp.push_back({cr(p0.x, p1.x, p2.x, p3.x), cr(p0.y, p1.y, p2.y, p3.y), cr(p0.w, p1.w, p2.w, p3.w)});
        }
    }
    int n = (int)sp.size() - 1;
    std::vector<float> nx(n + 1), ny(n + 1);
    for (int i = 0; i <= n; i++) {
        int i0 = std::max(0, i - 1), i1 = std::min(n, i + 1);
        float dx = sp[i1].x - sp[i0].x, dy = sp[i1].y - sp[i0].y, l = std::sqrt(dx * dx + dy * dy);
        nx[i] = l > 0 ? -dy / l : 0;
        ny[i] = l > 0 ? dx / l : 0;
    }
    for (int i = 0; i < n; i++) {
        band_quad(sp[i].x + nx[i] * sp[i].w * 0.5f, sp[i].y + ny[i] * sp[i].w * 0.5f,
                  sp[i + 1].x + nx[i + 1] * sp[i + 1].w * 0.5f, sp[i + 1].y + ny[i + 1] * sp[i + 1].w * 0.5f,
                  sp[i + 1].x - nx[i + 1] * sp[i + 1].w * 0.5f, sp[i + 1].y - ny[i + 1] * sp[i + 1].w * 0.5f,
                  sp[i].x - nx[i] * sp[i].w * 0.5f, sp[i].y - ny[i] * sp[i].w * 0.5f);
    }
    // Roman barb serifs on upper-right & lower-left terminals
    band_quad(cx + h * 0.225f, top + h * 0.02f, cx + h * 0.265f, top + h * 0.02f,
              cx + h * 0.265f, top + h * 0.22f, cx + h * 0.215f, top + h * 0.18f);
    band_quad(cx - h * 0.280f, bot - h * 0.24f, cx - h * 0.235f, bot - h * 0.20f,
              cx - h * 0.240f, bot - h * 0.02f, cx - h * 0.280f, bot - h * 0.02f);
}

// High-res sculpted metallic heraldic championship crest (gtf-gt.slt):
// upper faceted silver victory wreath + classical engraved Roman serif monogram (S/C/G/W) +
// twin faceted metallic laurel branches cradling the sculpted 3D-shaded GT1 championship cup.
void gt1_cup_crest(FeCanvas& c, char letter, float cx, float cy, float s, bool sel) {
    int metal = letter == 'S' ? 4 : letter == 'C' ? 1 : letter == 'G' ? 2 : 3;
    uint32_t c_hi = letter == 'S' ? rgba(255, 134, 96) : letter == 'C' ? rgba(252, 184, 124)
                  : letter == 'G' ? rgba(248, 250, 255) : rgba(255, 236, 132);
    uint32_t c_mid = letter == 'S' ? rgba(224, 54, 30) : letter == 'C' ? rgba(206, 116, 56)
                   : letter == 'G' ? rgba(188, 194, 206) : rgba(226, 174, 32);
    uint32_t c_lo = letter == 'S' ? rgba(132, 20, 14) : letter == 'C' ? rgba(122, 56, 22)
                  : letter == 'G' ? rgba(108, 114, 126) : rgba(138, 90, 10);
    uint32_t crown_col = sel ? rgba(232, 236, 244) : rgba(196, 200, 210);

    // 1. Upper faceted silver victory laurel crown poised cleanly above the monogram
    gt1_laurel_crown(c, cx, cy - 0.372f * s, 0.130f * s, crown_col);

    // 2. Lower sculpted two-faceted twin laurel wreath cradling the metallic trophy
    auto faceted_leaf = [&](float bx, float by, float ang, float len, float wid, int side) {
        float ca = std::cos(ang), sa = std::sin(ang), nx = -sa, ny = ca;
        auto P = [&](float t, float w, float& px, float& py) {
            px = bx + ca * (t * len) + nx * (w * wid);
            py = by + sa * (t * len) + ny * (w * wid);
        };
        float x0, y0, x1, y1, x2, y2, x3, y3, x4, y4, x5, y5, xm1, ym1, xm2, ym2;
        P(0.0f, 0.0f, x0, y0);
        P(0.34f, 0.54f, x1, y1);
        P(0.72f, 0.40f, x2, y2);
        P(1.0f, 0.0f, x3, y3);
        P(0.72f, -0.40f, x4, y4);
        P(0.34f, -0.54f, x5, y5);
        P(0.35f, 0.0f, xm1, ym1);
        P(0.72f, 0.0f, xm2, ym2);
        uint32_t f1 = side < 0 ? c_lo : c_hi, f1b = side < 0 ? c_mid : c_mid;
        uint32_t f2 = side < 0 ? c_hi : c_lo, f2b = side < 0 ? c_mid : c_lo;
        c.quad(x0, y0, x1, y1, x2, y2, xm1, ym1, f1, f1b, 0.55f * c.u);
        c.quad(xm1, ym1, x2, y2, x3, y3, xm2, ym2, f1b, f1, 0.55f * c.u);
        c.quad(x0, y0, xm1, ym1, xm2, ym2, x5, y5, f2, f2b, 0.55f * c.u);
        c.quad(x5, y5, xm2, ym2, x3, y3, x4, y4, f2b, f2, 0.55f * c.u);
    };

    float lcy = cy + 0.165f * s, lr = 0.305f * s;
    for (int side : {-1, 1}) {
        std::vector<float> stem;
        for (int i = 0; i <= 10; i++) {
            float a = 1.5708f + side * (0.36f + (float)i / 10.0f * 1.78f);
            stem.push_back(cx + std::cos(a) * lr * 0.95f);
            stem.push_back(lcy + std::sin(a) * lr * 0.90f);
        }
        c.stroke(stem, false, s * 0.011f, c_mid, 0.8f);
        for (int i = 0; i < 6; i++) {
            float t = (float)i / 5.0f;
            float a = 1.5708f + side * (0.42f + t * 1.72f);
            float lx = cx + std::cos(a) * lr * 0.97f, ly = lcy + std::sin(a) * lr * 0.92f;
            faceted_leaf(lx, ly, a + side * 1.30f, s * (0.120f - 0.014f * t), s * 0.050f, side);
        }
    }
    c.layer();

    // 3. Sculpted 3D-shaded heavy metallic trophy cup in the championship's precious metal
    gt_hd_trophy(c, metal, cx, cy + 0.232f * s, 0.352f * s, sel ? 255 : 238);
    c.layer();

    // 4. Tall engraved Classical Roman Serif monogram ('S', 'C', 'G', 'W') poised with clear breathing space above the cup
    gt1_roman_monogram(c, letter, cx, cy - 0.118f * s, 0.212f * s, c_hi, c_mid, c_lo);
}

// The left panel for an event: purist GT1 amber wireframe technical briefing block.
void event_panel(FeCanvas& c, const Event& e, float x0, float y0, float x1, float y1, bool big) {
    float u = c.u, tx = x0 + 34 * u, room = x1 - x0 - 68 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);

    // Header row: group kicker + race count pill
    c.tracked_text(e.group, tx, y0 + 40 * u, 16 * u, 2.0f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    char rc[24];
    if (e.races > 1) snprintf(rc, sizeof rc, "%d RACES", e.races);
    else snprintf(rc, sizeof rc, "1 RACE");
    float rw = c.text_w(rc, 16 * u, 1) + 24 * u;
    c.rrect(x1 - 30 * u - rw, y0 + 23 * u, x1 - 30 * u, y0 + 55 * u, 4 * u, GT_AMBER, GT_AMBER);
    c.layer();
    c.text(rc, x1 - 30 * u - rw * 0.5f, y0 + 39 * u, 16 * u, GT_BLACK, GT_BLACK, 0, 1);

    float y = y0 + (big ? 104 : 92) * u, cap = big ? 44 * u : 32 * u;
    for (const std::string& l : fe_wrap(e.name, cap, room)) {
        c.text(l, tx, y, cap, WHITE, WHITE, -1, 1);
        y += cap * 1.24f;
    }
    c.rect(tx, y - 4 * u, x1 - 30 * u, y - 2.5f * u, rgba(224, 146, 0, 95), rgba(224, 146, 0, 95));
    y += 30 * u;

    lic_line(c, e.lic, tx, y + 18 * u, 54 * u, room);
    y += 66 * u;
    y = para(c, e.rule, tx, y, 19 * u, room, GT_AMBER_HI, 1.44f);
    y += 16 * u;
    para(c, e.desc, tx, y, big ? 21 * u : 19 * u, room, GT_SILVER, 1.52f);
}

void league(FeCanvas& c, const FeGtPage& p, Kind k) {
    float u = c.u;
    const char* title = k == K_LEAGUE ? "GT LEAGUE" : (k == K_SPECIAL2 ? "SPECIAL / 02" : "SPECIAL / 01");
    gt_frame(c, "fe_race", 0.4f, kCrumbRace, title);
    rail(c, p);

    float lx0 = c.X0 + 252 * u, lx1 = c.X0 + 764 * u;
    float ax0 = c.X0 + 808 * u, ax1 = c.X1 - 88 * u, ay0 = 156 * u, ay1 = 904 * u;

    if (k == K_LEAGUE) {
        // Left top: authentic redrawn GT LEAGUE metallic emblem + subtitle, top-aligned with the 2x2 grid
        gt1_league_emblem(c, lx0, 156 * u, 420 * u);
        c.text("GTF Recognized Championships", lx0, 354 * u, 23 * u, GT_SILVER, GT_SILVER, -1, 1);
    } else {
        c.tracked_text(k == K_SPECIAL2 ? "SPECIAL EVENT  /  02" : "SPECIAL EVENT  /  01", lx0, 174 * u, 30 * u, 3.0f * u, WHITE, WHITE, -1, 1);
        c.text(k == K_SPECIAL2 ? "Speed contests and endurance races" : "One-make and drivetrain championships",
               lx0, 218 * u, 21 * u, GT_SILVER, GT_SILVER, -1, 1);
        c.rect(lx0, 248 * u, lx1, 250 * u, GT_AMBER, GT_AMBER);
    }

    float tw = k == K_LEAGUE ? 492 * u : 242 * u, th = k == K_LEAGUE ? 360 * u : 254 * u;
    std::vector<Placed> pl;
    if (k == K_SPECIAL2) {
        FeGtPage q = p;
        q.btn.clear();
        for (int b : p.btn) {
            const std::string& to = p.links[(size_t)b].to;
            if (to != "GTF-SPECIAL.HTM" && to != "GTF-HIFI.HTM") q.btn.push_back(b);
        }
        pl = place(q, ax0, ay0 + 58 * u, ax1, ay1, 310 * u, 296 * u);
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
        if (pg == "GTF-HIFI") continue;
        if (pg == "GTF-SPECIAL2" || pg == "GTF-SPECIAL") {   // GT1's amber-framed "Next ->" / "<- Prev" tab
            float bx1 = ax1, bx0 = bx1 - 196 * u, by0 = ay0, by1 = by0 + 44 * u;
            c.rrect(bx0, by0, bx1, by1, 5 * u, sel ? GT_AMBER_HI : GT_BLACK, sel ? GT_AMBER_HI : GT_BLACK);
            if (!sel) c.rrect_line(bx0, by0, bx1, by1, 5 * u, 2.2f * u, GT_AMBER);
            uint32_t tc = sel ? GT_BLACK : GT_AMBER_HI;
            c.text(pg == "GTF-SPECIAL" ? "<  Prev" : "Next  >", (bx0 + bx1) * 0.5f, (by0 + by1) * 0.5f, 20 * u, tc, tc, 0, 0);
            continue;
        }
        const Event* e = event_of(pg);
        if (!e) continue;
        if (sel) cur = e;

        // Purist GT1 vector grid frame on pure black
        if (sel) {
            c.rect(t.x0, t.y0, t.x1, t.y1, GT_AMBER_BG, rgba(16, 9, 0, 220));
            c.box_line(t.x0, t.y0, t.x1, t.y1, 4.0f * u, GT_AMBER_HI);
            c.box_line(t.x0 + 7 * u, t.y0 + 7 * u, t.x1 - 7 * u, t.y1 - 7 * u, 1.0f * u, rgba(255, 186, 32, 110));
        } else {
            c.rect(t.x0, t.y0, t.x1, t.y1, GT_BLACK, GT_BLACK);
            c.box_line(t.x0, t.y0, t.x1, t.y1, 1.6f * u, rgba(224, 146, 0, 90));
        }

        float cx = (t.x0 + t.x1) * 0.5f, cy = t.y0 + (t.y1 - t.y0) * 0.43f;
        if (k == K_LEAGUE && (e->icon == 'S' || e->icon == 'C' || e->icon == 'G' || e->icon == 'W')) {
            gt1_cup_crest(c, e->icon, cx - 14 * u, cy, 246 * u, sel);
        } else if (e->course) {
            fe_course_map(c, e->course, t.x0 + 30 * u, t.y0 + 28 * u, t.x1 - 30 * u, t.y1 - 68 * u, !sel);
        } else {
            event_icon(c, *e, cx, cy, (k == K_SPECIAL2 ? 168 : 148) * u, sel);
        }
        c.layer();

        // Upright bold Helvetica cup/event title along the bottom of the vector cell
        float cap = k == K_LEAGUE ? 25 * u : 19 * u, w = c.text_w(e->name, cap, 1);
        if (w > t.x1 - t.x0 - 36 * u) cap *= (t.x1 - t.x0 - 36 * u) / w;
        uint32_t tc = sel ? GT_AMBER_HI : WHITE;
        c.text(e->name, cx, t.y1 - 34 * u, cap, tc, tc, 0, 1);

        // Authentic wide GT1 license badge positioned beside the laurel base (gtf-gt.slt)
        if (e->lic >= 0) {
            float bx = k == K_LEAGUE ? cx + 148 * u : t.x1 - 42 * u;
            float by = k == K_LEAGUE ? cy + 78 * u : t.y0 + 38 * u;
            gt_lic_badge(c, e->lic, bx, by, (k == K_LEAGUE ? 54 : 44) * u);
            c.layer();
        }
        if (!gt_entry_rule(entry_of(*e)).empty() && (int16_t)mem_r16(GARAGE_CUR) >= 0) {
            bool ok = gt_entry_ok(entry_of(*e), (int16_t)mem_r16(GARAGE_CUR));
            float bx = t.x0 + 30 * u, by = t.y0 + 30 * u, r = 13 * u;
            c.ring(bx, by, r, 2.0f * u, ok ? GT_AMBER : rgba(210, 62, 48));
            c.layer();
            if (ok) {
                c.line(bx - 6 * u, by, bx - 1.5f * u, by + 4.5f * u, 2.4f * u, GT_AMBER_HI);
                c.line(bx - 1.5f * u, by + 4.5f * u, bx + 6.5f * u, by - 5 * u, 2.4f * u, GT_AMBER_HI);
            } else {
                c.line(bx - 5 * u, by - 5 * u, bx + 5 * u, by + 5 * u, 2.4f * u, rgba(210, 62, 48));
                c.line(bx - 5 * u, by + 5 * u, bx + 5 * u, by - 5 * u, 2.4f * u, rgba(210, 62, 48));
            }
            c.layer();
        }
    }

    float py0 = k == K_LEAGUE ? 404 * u : 276 * u;
    if (cur) event_panel(c, *cur, lx0, py0, lx1, ay1, false);
    c.footer({{3, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// Spot race and time trial: courses as tiles with crisp yellow-gold GT1 circuit traces.
void courses(FeCanvas& c, const FeGtPage& p, Kind k) {
    float u = c.u;
    bool tt = k == K_TT || k == K_TT2, rev = k == K_TT2;
    gt_frame(c, "fe_race", 0.4f, kCrumbRace, rev ? "TIME TRIAL / REVERSE" : tt ? "TIME TRIAL" : "SPOT RACE");
    rail(c, p);

    float lx0 = c.X0 + 256 * u, lx1 = c.X0 + 726 * u;
    float ax0 = c.X0 + 768 * u, ax1 = c.X1 - 88 * u, ay0 = 156 * u, ay1 = 904 * u;
    float tw = tt ? 250 * u : 334 * u, th = tt ? 196 * u : 340 * u;
    std::vector<Placed> pl = place(p, ax0, ay0 + (tt ? 56 * u : 0), ax1, ay1, tw, th);
    std::string cur_name, cur_file;
    const Event* cur_ev = nullptr;
    for (const Placed& t : pl) {
        const FeGtLink& l = p.links[(size_t)t.k];
        bool sel = t.k == p.sel;
        std::string name, file;
        if (tt) {
            if (l.to.compare(0, 6, "GTF-TT") == 0) {
                const char* lab = rev ? "<  Normal Courses" : "Reverse Courses  >";
                float bx1 = ax1, bx0 = bx1 - 246 * u, by0 = ay0, by1 = by0 + 44 * u;
                c.rrect(bx0, by0, bx1, by1, 5 * u, sel ? GT_AMBER_HI : GT_BLACK, sel ? GT_AMBER_HI : GT_BLACK);
                if (!sel) c.rrect_line(bx0, by0, bx1, by1, 5 * u, 2.2f * u, GT_AMBER);
                uint32_t tc = sel ? GT_BLACK : GT_AMBER_HI;
                c.text(lab, (bx0 + bx1) * 0.5f, (by0 + by1) * 0.5f, 19 * u, tc, tc, 0, 1);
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
        tile(c, t.x0, t.y0, t.x1, t.y1, sel, GT_AMBER, GT_AMBER_DIM);
        fe_course_map(c, file, t.x0 + 18 * u, t.y0 + 14 * u, t.x1 - 18 * u, t.y1 - 48 * u, !sel);
        c.layer();
        float cap = tt ? 17 * u : 20 * u, w = c.text_w(name, cap, 1);
        if (w > t.x1 - t.x0 - 24 * u) cap *= (t.x1 - t.x0 - 24 * u) / w;
        uint32_t tc = sel ? GT_AMBER_HI : WHITE;
        c.text(name, (t.x0 + t.x1) * 0.5f, t.y1 - 26 * u, cap, tc, tc, 0, 1);
    }

    // Left column header + circuit briefing box
    c.tracked_text(rev ? "TIME TRIAL  /  REVERSE" : tt ? "TIME TRIAL" : "SPOT RACE", lx0, 174 * u, 30 * u, 2.5f * u, WHITE, WHITE, -1, 1);
    c.text(rev  ? "Reverse direction solo record attack"
           : tt ? "Solo course record attack against the clock"
                : "No license required: single-race circuit entry",
           lx0, 216 * u, 19 * u, GT_SILVER, GT_SILVER, -1, 1);
    c.rect(lx0, 246 * u, lx1, 248 * u, GT_AMBER, GT_AMBER);

    side_panel(c, lx0, 274 * u, lx1, ay1, GT_AMBER, GT_AMBER_DIM);
    if (!cur_name.empty()) {
        c.tracked_text("SELECTED CIRCUIT", lx0 + 34 * u, 314 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        float y = 360 * u;
        for (const std::string& l : fe_wrap(cur_name, 32 * u, lx1 - lx0 - 68 * u)) {
            c.text(l, lx0 + 34 * u, y, 32 * u, WHITE, WHITE, -1, 1);
            y += 42 * u;
        }
        fe_course_map(c, cur_file, lx0 + 30 * u, y + 6 * u, lx1 - 30 * u, y + 276 * u);
        c.layer();
        y += 304 * u;
        if (cur_ev) para(c, cur_ev->desc, lx0 + 34 * u, y, 19 * u, lx1 - lx0 - 68 * u, GT_SILVER, 1.50f);
        else para(c, "Attack the circuit solo against the clock. Fastest lap and total course records are saved automatically.", lx0 + 34 * u, y, 19 * u, lx1 - lx0 - 68 * u, GT_SILVER, 1.50f);
    }
    c.footer({{3, "Move"}, {0, tt ? "Start" : "Enter"}, {1, "Back"}});
}

// An event's entry page: briefing at left, crest/map + car eligibility at center, GT1 hollow amber ENTRY/INFO circles at right.
void event_page(FeCanvas& c, const FeGtPage& p, const Event& e) {
    float u = c.u;
    gt_frame(c, "fe_race", 0.3f, e.group, e.name);
    rail(c, p);
    bool spot = e.course != nullptr;
    float x0 = c.X0 + 256 * u, x1 = c.X0 + 1396 * u, y0 = 168 * u, y1 = 896 * u;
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
    float cy0 = y1 - 156 * u;

    // Left: technical event regulations panel
    float px1 = x0 + 540 * u;
    event_panel(c, e, x0, y0, px1, y1, true);

    // Center: framed showcase box above current machine eligibility card
    float mx0 = px1 + 32 * u;
    c.rect(mx0, y0, x1, cy0 - 24 * u, GT_BLACK, GT_BLACK);
    c.box_line(mx0, y0, x1, cy0 - 24 * u, 1.8f * u, GT_AMBER_DIM);
    if (spot) {
        fe_course_map(c, e.course, mx0 + 36 * u, y0 + 32 * u, x1 - 36 * u, cy0 - 56 * u);
    } else {
        event_icon(c, e, (mx0 + x1) * 0.5f, (y0 + cy0 - 24 * u) * 0.5f, 300 * u, true);
    }
    c.layer();
    gt_event_car(c, entry_to, mx0, cy0, x1, y1);
    c.layer();

    // Right action column: authentic GT1 hollow amber ENTRY & INFO circles (gtf-gt-s.slt)
    int cur = gt_cursor();
    float act_cx = (x1 + 32 * u + c.X1 - 88 * u) * 0.5f;
    bool sel = cur == entry;
    float ey = info >= 0 ? y0 + 236 * u : (y0 + y1) * 0.5f - 20 * u;
    gt1_race_circle(c, act_cx, ey, 114 * u, "ENTRY", nullptr, sel);
    c.text(!can ? "SELECT ELIGIBLE CAR" : spot ? "START RACE" : "ENTER SERIES", act_cx, ey + 146 * u, 16 * u,
           sel ? GT_AMBER_HI : GT_SILVER, sel ? GT_AMBER_HI : GT_SILVER, 0, 1);

    if (info >= 0) {
        bool isel = cur == info;
        float iy = y1 - 152 * u;
        gt1_race_circle(c, act_cx, iy, 74 * u, "INFO", nullptr, isel);
        c.text("COURSES & PRIZES", act_cx, iy + 98 * u, 14 * u, isel ? GT_AMBER_HI : GT_SILVER, isel ? GT_AMBER_HI : GT_SILVER, 0, 1);
    }

    if (gt_event_pick_open()) gt_event_pick_draw(c);
    else if (use >= 0) c.footer({{3, "Move"}, {0, "Select"}, {5, "Change Car"}, {1, "Back"}});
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
    gt_frame(c, "fe_race", 0.5f, e ? e->group : kCrumbRace, e ? std::string(e->name) + " / INFO" : "RACE INFO");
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
    float x0 = c.X0 + 256 * u, xm = c.X0 + 1096 * u, x1 = c.X1 - 88 * u, y0 = 168 * u, y1 = 896 * u;
    side_panel(c, x0, y0, xm, y1, GT_AMBER, GT_AMBER_DIM);
    c.tracked_text("CHAMPIONSHIP ROUNDS", x0 + 36 * u, y0 + 44 * u, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    float rh = std::min(136.0f * u, (y1 - y0 - 96 * u) / std::max<size_t>(1, crs.size()));
    float ry = y0 + 78 * u;
    for (size_t i = 0; i < crs.size() && i < 8; i++, ry += rh) {
        char n[8];
        snprintf(n, sizeof n, "%d", (int)i + 1);
        float bx = x0 + 40 * u, by = ry + rh * 0.5f - 22 * u;
        c.box_line(bx, by, bx + 44 * u, by + 44 * u, 2.0f * u, GT_AMBER);
        c.layer();
        c.text(n, bx + 22 * u, by + 22 * u, 23 * u, GT_AMBER_HI, GT_AMBER_HI, 0, 1);
        const char* f = fe_gt_course_file(crs[i]);
        bool rev = f && !strncmp(f, "rev_", 4);
        float ncap = 24 * u, room = xm - 36 * u - rh * 1.55f - 20 * u - (x0 + 108 * u);
        std::string nm = course_name(crs[i]) + (rev ? " REVERSE" : "");
        if (c.text_w(nm, ncap, 1) > room) ncap *= room / c.text_w(nm, ncap, 1);
        c.text(nm, x0 + 108 * u, ry + rh * 0.5f, ncap, WHITE, WHITE, -1, 1);
        if (f) fe_course_map(c, f, xm - 36 * u - rh * 1.55f, ry + 6 * u, xm - 36 * u, ry + rh - 6 * u);
        c.layer();
        if (i + 1 < crs.size()) c.rect(x0 + 36 * u, ry + rh - 1 * u, xm - 36 * u, ry + rh, rgba(224, 146, 0, 60), rgba(224, 146, 0, 60));
    }
    if (crs.empty()) c.text("-", x0 + 36 * u, y0 + 120 * u, 24 * u, GT_SILVER, GT_SILVER, -1, 1);

    float px0 = xm + 32 * u;
    side_panel(c, px0, y0, x1, y1, GT_AMBER, GT_AMBER_DIM);
    float tx = px0 + 36 * u, tx1 = x1 - 36 * u, y = y0 + 44 * u;
    c.tracked_text("PRIZE PURSE", tx, y, 15 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    y += 56 * u;
    if (!pp.empty()) { c.stat(tx, tx1, y, "POLE POSITION BONUS", pp + " Cr.", 23 * u); y += 56 * u; }
    if (!champ.empty()) { c.stat(tx, tx1, y, "CHAMPION BONUS", champ + " Cr.", 23 * u); y += 56 * u; }
    if (!prize.empty()) {
        y += 18 * u;
        c.tracked_text("PER-RACE AWARDS", tx, y, 14 * u, 1.5f * u, GT_AMBER, GT_AMBER, -1, 1);
        y += 42 * u;
        for (const auto& pr : prize) {
            c.stat(tx, tx1, y, fe_upper(pr.first), pr.second + " Cr.", 22 * u);
            y += 46 * u;
        }
    }
    if (e) {
        para(c, e->rule, tx, y1 - 68 * u, 17 * u, tx1 - tx, GT_AMBER_HI, 1.38f);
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
    float u = c.u, bw = 260 * u, gap = 36 * u, n = (float)labels.size(), x = cx - (bw * n + gap * (n - 1)) * 0.5f;
    for (size_t i = 0; i < labels.size(); i++, x += bw + gap) {
        bool on = (int)i == sel;
        c.card(x, y0, x + bw, y1, on, false, on ? GT_AMBER_HI : GT_AMBER_DIM);
        uint32_t tc = on ? GT_AMBER_HI : WHITE;
        c.layer();
        c.text(fe_upper(labels[i]), x + bw * 0.5f + 8 * u, (y0 + y1) * 0.5f, 24 * u, tc, tc, 0, 1);
    }
}

const char* kCrumbHome = "MY HOME";

void load_save(FeCanvas& c, const FeGtPage& p) {
    float u = c.u;
    gt_frame(c, "fe_home", 0.45f, kCrumbHome, "LOAD & SAVE");
    rail(c, p);
    float x0 = c.X0 + 270 * u, x1 = c.X1 - 96 * u;
    car_banner(c, x0, 180 * u, x1, 344 * u);
    struct Item { const char* to; const char* name; const char* desc; bool save; };
    static const Item kItems[2] = {
        {"LOAD", "LOAD", "Load a saved game from a memory card: your garage, credits and licenses as you saved them.", false},
        {"SAVE", "SAVE", "Save your progress to the memory card in slot 1 to carry on later.", true},
    };
    float gap = 40 * u, cw = (x1 - x0 - gap) / 2, y0 = 384 * u, y1 = 896 * u;
    for (int i = 0; i < 2; i++) {
        const Item& it = kItems[i];
        if (button_of(p, it.to) < 0) continue;
        bool sel = selected(p, it.to);
        float a = x0 + i * (cw + gap);
        tile(c, a, y0, a + cw, y1, sel, GT_AMBER, GT_AMBER_DIM);
        float cx = a + cw * 0.5f, cy = y0 + 180 * u;
        uint32_t ic = sel ? GT_AMBER_HI : GT_AMBER;
        float gx = cx - 130 * u, mx = cx + 130 * u;
        garage_icon(c, gx, cy, 136 * u, ic);
        mem_card(c, mx, cy, 150 * u, '1', 0, sel, false);
        if (it.save) arrow(c, gx + 76 * u, mx - 76 * u, cy, 10 * u, GT_AMBER_HI);
        else arrow(c, mx - 76 * u, gx + 76 * u, cy, 10 * u, GT_AMBER_HI);
        c.layer();
        c.text(it.name, a + 36 * u, y0 + 344 * u, 32 * u, sel ? GT_AMBER_HI : WHITE, sel ? GT_AMBER_HI : WHITE, -1, 1);
        para(c, it.desc, a + 36 * u, y0 + 392 * u, 19 * u, cw - 72 * u, GT_SILVER);
    }
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// A memory card page: pitch-black GT1 amber modal frame.
void card_page(FeCanvas& c, const FeGtPage& p, const CardPage& e) {
    float u = c.u;
    bool trade = e.title == 'T';
    const char* title = trade ? "TRADE" : e.title == 'S' ? "SAVE" : "LOAD";
    gt_frame(c, "fe_home", 0.6f, kCrumbHome, title);
    float px0 = c.X0 + 340 * u, px1 = c.X1 - 340 * u, py0 = 200 * u, py1 = 896 * u, cx = (px0 + px1) * 0.5f;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 2.4f * u, GT_AMBER);
    c.rect(px0, py0, px1, py0 + 5 * u, GT_AMBER_HI, GT_AMBER_HI);
    int card = mem_r16(CARD_CUR) == 1 ? 1 : 0;
    float iy = py0 + 170 * u, ih = 180 * u;
    char ic = e.icon;
    if (ic == 't') {
        garage_icon(c, cx - 170 * u, iy, 160 * u, GT_AMBER);
        arrow(c, cx + 80 * u, cx - 70 * u, iy, 12 * u, GT_AMBER_HI);
        mem_card(c, cx + 170 * u, iy, ih, '2', 0, true, false);
    } else if (ic == 'g') {
        garage_icon(c, cx, iy, 180 * u, GT_AMBER);
    } else if (ic == 'm') {
        c.disc(cx, iy, 88 * u, GT_AMBER, GT_AMBER);
        c.layer();
        c.text("Cr", cx, iy, 54 * u, GT_BLACK, GT_BLACK, 0, 2);
    } else if (trade) {
        if (ic == 'b') spinner(c, cx, iy, ih * 0.78f, 9 * u);
        mem_card(c, cx, iy, ih, '2', ic == 'b' ? 0 : ic, true, false);
    } else if (ic == 'c' || ic == 'u' || ic == 'n') {
        for (int i = 0; i < 2; i++) {
            float x = cx + (i ? 170 : -170) * u;
            bool absent = i == 1 && ic != 'n';
            char st = ic == 'n' ? 'n' : ic == 'u' ? 'u' : 0;
            bool lit = i == card && !absent && ic != 'n';
            if (i == card && e.choice == 'C') {
                c.box_line(x - ih * 0.52f, iy - ih * 0.62f, x + ih * 0.52f, iy + ih * 0.62f + 60 * u, 2.5f * u, GT_AMBER_HI);
            }
            mem_card(c, x, iy, ih, (char)('1' + i), absent ? 0 : st, lit, absent || (e.choice != 'C' && i != card && ic == 'c'));
            c.layer();
            char nm[16];
            snprintf(nm, sizeof nm, "MEMORY CARD %d", i + 1);
            uint32_t tc = absent ? DIM : lit ? GT_AMBER_HI : GT_RULE;
            c.text(nm, x, iy + ih * 0.5f + 34 * u, 17 * u, tc, tc, 0, 1);
            if (absent) c.text("NO CARD", x, iy + ih * 0.5f + 60 * u, 14 * u, DIM, DIM, 0, 1);
        }
    } else {
        if (ic == 'b') spinner(c, cx, iy, ih * 0.78f, 9 * u);
        mem_card(c, cx, iy, ih, (char)('1' + card), ic == 'b' ? 0 : ic, true, false);
    }
    c.layer();
    float my = py0 + 396 * u, room = px1 - px0 - 160 * u;
    for (const std::string& l : fe_wrap(e.msg, 30 * u, room)) {
        c.text(l, cx, my, 30 * u, WHITE, WHITE, 0, 1);
        my += 44 * u;
    }
    if (e.sub) {
        my += 6 * u;
        for (const std::string& l : fe_wrap(e.sub, 20 * u, room)) {
            c.text(l, cx, my, 20 * u, GT_SILVER, GT_SILVER, 0, 1);
            my += 32 * u;
        }
    }
    float by0 = py1 - 116 * u, by1 = py1 - 48 * u;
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
            const char* lab = to[0] ? (to[0] == 'O' ? e.ok : e.cancel) : nullptr;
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

// Authentic GT1 rounded-square COLLECTION pictogram (home.slt style): 2x2 car catalog inside amber rounded square.
void collection_icon(FeCanvas& c, float cx, float cy, float s, uint32_t col) {
    float u = c.u, r = s * 0.15f, x0 = cx - s * 0.5f, y0 = cy - s * 0.5f;
    c.rrect(x0, y0, x0 + s, y0 + s, r, GT_BLACK, GT_BLACK);
    c.rrect_line(x0, y0, x0 + s, y0 + s, r, 3.6f * u, col);
    float pad = s * 0.14f, gap = s * 0.06f, cw = (s - 2 * pad - gap) * 0.5f;
    for (int rr = 0; rr < 2; rr++) {
        for (int kk = 0; kk < 2; kk++) {
            float bx0 = x0 + pad + kk * (cw + gap), by0 = y0 + pad + rr * (cw + gap);
            c.rrect(bx0, by0, bx0 + cw, by0 + cw, s * 0.04f, col, col);
            c.layer();
            float mx = bx0 + cw * 0.5f, my = by0 + cw * 0.58f, bw = cw * 0.34f;
            c.rrect(mx - bw, my - cw * 0.12f, mx + bw, my + cw * 0.12f, cw * 0.06f, GT_BLACK, GT_BLACK);
            c.quad(mx - bw * 0.54f, my - cw * 0.28f, mx + bw * 0.48f, my - cw * 0.28f,
                   mx + bw * 0.72f, my - cw * 0.10f, mx - bw * 0.72f, my - cw * 0.10f, GT_BLACK, GT_BLACK);
            c.disc(mx - bw * 0.56f, my + cw * 0.13f, cw * 0.085f, GT_BLACK, GT_BLACK);
            c.disc(mx + bw * 0.56f, my + cw * 0.13f, cw * 0.085f, GT_BLACK, GT_BLACK);
            c.layer();
        }
    }
}

void car_picture(FeCanvas& c, const CollCar& cc, float x0, float y0, float x1, float y1) {
    float w = x1 - x0, h = y1 - y0, pw = w, ph = w * 264.0f / 560.0f;
    if (ph > h) { ph = h; pw = h * 560.0f / 264.0f; }
    float px = (x0 + x1 - pw) * 0.5f, py = y1 - ph;
    if (cc.owned) c.image("car_" + cc.car.code, px, py, px + pw, py + ph);
    else c.image("car_covered", px, py, px + pw, py + ph, rgba(160, 160, 165, 210));
}

float fit_cap(FeCanvas& c, const std::string& s, float cap, float room, int font) {
    float w = c.text_w(s, cap, font);
    return w > room ? cap * room / w : cap;
}

void collection(FeCanvas& c) {
    float u = c.u;
    const std::vector<CollCar>& l = coll_list();
    gt_frame(c, "fe_home", 0.6f, "MY HOME", "COLLECTION");
    if (l.empty()) return;
    int cur = std::clamp(g_coll.cur, 0, (int)l.size() - 1);
    const CollCar& sel = l[(size_t)cur];
    int have = 0, have_c[3] = {0, 0, 0}, all_c[3] = {0, 0, 0};
    for (const CollCar& cc : l) {
        all_c[cc.country]++;
        if (cc.owned) { have++; have_c[cc.country]++; }
    }
    // Left summary & inspected car card: pure pitch-black with GT1 amber wireframe
    float lx0 = c.X0 + 88 * u, lx1 = c.X0 + 536 * u, ly0 = 160 * u, ly1 = 900 * u, tx = lx0 + 32 * u, tw = lx1 - lx0 - 64 * u;
    side_panel(c, lx0, ly0, lx1, ly1, GT_AMBER, GT_AMBER_DIM);
    c.tracked_text("CARS COLLECTED", tx, ly0 + 38 * u, 14 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    char b[48];
    snprintf(b, sizeof b, "%d", have);
    float nw = c.text(b, tx, ly0 + 88 * u, 50 * u, WHITE, WHITE, -1, 1);
    snprintf(b, sizeof b, "/ %d", (int)l.size());
    c.text(b, tx + nw + 12 * u, ly0 + 96 * u, 24 * u, GT_SILVER, GT_SILVER, -1, 1);
    int pct = (int)std::floor(100.0 * have / (double)l.size());
    snprintf(b, sizeof b, "%d%%", pct);
    c.text(b, lx1 - 32 * u, ly0 + 88 * u, 36 * u, GT_AMBER_HI, GT_AMBER_HI, 1, 1);

    // Rectangular GT1 amber progress meter
    float bx1 = lx1 - 32 * u, fx = tx + (bx1 - tx) * (float)have / (float)l.size();
    c.rect(tx, ly0 + 124 * u, bx1, ly0 + 136 * u, rgba(48, 34, 8), rgba(48, 34, 8));
    c.box_line(tx, ly0 + 124 * u, bx1, ly0 + 136 * u, 1.2f * u, GT_AMBER_DIM);
    if (have) c.rect(tx, ly0 + 124 * u, std::max(fx, tx + 8 * u), ly0 + 136 * u, GT_AMBER_HI, GT_AMBER_HI);
    c.layer();

    float cy = ly0 + 188 * u;
    for (int s = 0; s < 3; s++, cy += 52 * u) {
        if (!all_c[s]) continue;
        bool on = sel.country == s;
        if (on) {
            c.rect(lx0 + 14 * u, cy - 22 * u, lx1 - 14 * u, cy + 22 * u, GT_AMBER_BG, GT_AMBER_BG);
            c.box_line(lx0 + 14 * u, cy - 22 * u, lx1 - 14 * u, cy + 22 * u, 1.4f * u, GT_AMBER);
        }
        flag(c, kFlag[s], tx, cy - 12 * u, tx + 38 * u, cy + 12 * u);
        c.layer();
        c.text(kCountry[s], tx + 52 * u, cy, 17 * u, on ? GT_AMBER_HI : GT_RULE, on ? GT_AMBER_HI : GT_RULE, -1, 1);
        snprintf(b, sizeof b, "%d / %d", have_c[s], all_c[s]);
        c.text(b, lx1 - 32 * u, cy, 17 * u, on ? WHITE : GT_SILVER, on ? WHITE : GT_SILVER, 1, 1);
    }

    float dy = ly0 + 356 * u;
    c.rect(tx, dy - 14 * u, lx1 - 32 * u, dy - 12.5f * u, GT_AMBER_DIM, GT_AMBER_DIM);
    car_picture(c, sel, tx, dy, lx1 - 32 * u, dy + 186 * u);
    c.layer();
    float ny = dy + 220 * u;
    if (sel.car.logo) {
        c.layer();
        c.logo(sel.car.logo, lx1 - 54 * u, ny + 10 * u, 40 * u);
        c.layer();
    }
    c.text(sel.car.name, tx, ny, fit_cap(c, sel.car.name, 26 * u, tw - 66 * u, 1), WHITE, WHITE, -1, 1);
    c.text(sel.car.grade, tx, ny + 32 * u, fit_cap(c, sel.car.grade, 16 * u, tw - 66 * u, 1), GT_SILVER, GT_SILVER, -1, 1);
    if (sel.owned) {
        snprintf(b, sizeof b, sel.owned > 1 ? "OWNED  x%d" : "IN GARAGE", sel.owned);
        c.text(b, tx, ny + 68 * u, 15 * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    } else {
        c.text("NOT YET ACQUIRED", tx, ny + 68 * u, 15 * u, DIM, DIM, -1, 1);
    }
    snprintf(b, sizeof b, "%d HP", (int)std::floor(sel.car.ps * 0.98632));
    std::string spec = b;
    snprintf(b, sizeof b, "%d lb", (int)std::floor(sel.car.kg * 2.20462));
    c.text(spec + "   /   " + b, tx, ny + 96 * u, 16 * u, GT_RULE, GT_RULE, -1, 1);

    // Right 4-column catalog grid
    float gx0 = c.X0 + 572 * u, gx1 = c.X1 - 88 * u, gy0 = 160 * u, gy1 = 900 * u, gap = 18 * u;
    float cw = (gx1 - gx0 - gap * (COLL_COLS - 1)) / COLL_COLS, ch = cw * 0.62f, hh = 58 * u;
    struct Line { int sec, row; float h; };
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
            flag(c, kFlag[L.sec], gx0 + 2 * u, y + 14 * u, gx0 + 48 * u, y + 44 * u);
            c.layer();
            c.tracked_text(kCountry[L.sec], gx0 + 64 * u, y + 29 * u, 22 * u, 1.5f * u, WHITE, WHITE, -1, 1);
            snprintf(b, sizeof b, "%d / %d", have_c[L.sec], all_c[L.sec]);
            c.text(b, gx1, y + 29 * u, 17 * u, GT_AMBER_HI, GT_AMBER_HI, 1, 1);
            c.rect(gx0, y + hh - 8 * u, gx1, y + hh - 6 * u, GT_AMBER, GT_AMBER);
        } else {
            for (int col = 0; col < COLL_COLS; col++) {
                int i = first_of(l, L.sec) + L.row * COLL_COLS + col;
                if (i >= (int)l.size() || l[(size_t)i].country != L.sec) break;
                const CollCar& car = l[(size_t)i];
                bool on = i == cur;
                float x0 = gx0 + col * (cw + gap), x1 = x0 + cw, y1 = y + ch;
                tile(c, x0, y, x1, y1, on, GT_AMBER, GT_AMBER_DIM);
                car_picture(c, car, x0 + 26 * u, y + 10 * u, x1 - 26 * u, y + 10 * u + (cw - 52 * u) * 264.0f / 560.0f);
                c.layer();
                float ty = y1 - 44 * u;
                uint32_t tc = on ? GT_AMBER_HI : (car.owned ? WHITE : DIM);
                c.text(car.car.name, x0 + 16 * u, ty, fit_cap(c, car.car.name, 18 * u, cw - 32 * u, 1), tc, tc, -1, 1);
                c.text(car.car.grade, x0 + 16 * u, ty + 24 * u, fit_cap(c, car.car.grade, 13 * u, cw - 74 * u, 1),
                       car.owned ? GT_SILVER : FAINT, car.owned ? GT_SILVER : FAINT, -1, 1);
                if (car.owned) {
                    float bx = x1 - 26 * u, by = ty + 20 * u;
                    c.rrect(bx - 11 * u, by - 11 * u, bx + 11 * u, by + 11 * u, 3 * u, GT_AMBER, GT_AMBER);
                    c.layer();
                    c.line(bx - 5 * u, by, bx - 1 * u, by + 4.5f * u, 2.5f * u, GT_BLACK);
                    c.line(bx - 1 * u, by + 4.5f * u, bx + 6 * u, by - 4.5f * u, 2.5f * u, GT_BLACK);
                    if (car.owned > 1) {
                        c.layer();
                        snprintf(b, sizeof b, "x%d", car.owned);
                        c.text(b, bx - 16 * u, by, 13 * u, GT_AMBER_HI, GT_AMBER_HI, 1, 1);
                    }
                }
            }
        }
        y += L.h;
    }
    c.arrows((gx0 + gx1) * 0.5f, gy0 - 12 * u, gy1 + 12 * u, first > 0, last + 1 < (int)lines.size());
    c.footer({{2, "Move"}, {6, "Country"}, {1, "Back"}});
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
