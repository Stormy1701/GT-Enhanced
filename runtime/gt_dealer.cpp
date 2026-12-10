// GT mode's car dealers redrawn: see front_end.h.
//
// GTMENU is a small page browser: each screen is a compiled page
// ("@(#)GTHTML", from MENU_RAW.ARC) decompressed to 0x8009A754 while it is up:
//   +16  0x0D 0x02, a length byte, the page's picture "NISSAN-NEW.slt"
//   then records; a link is 0x05, a shape (1 rect x0 y0 x1 y1 / 2 circle
//   cx cy r), its u16 count of numbers (4 / 3) as u16, the numbers, a length
//   byte and the target: another page ("NISSAN-USED.HTM"), a car ("CCNQ15N":
//   CC + the car's code, nq15n) or an action (CARINFO_BUY, LIST_CAR_NISSAN).
//   "BP_..." links (no area) are what Triangle does; the others are the
//   page's buttons, in the town map's button table (0x800A7600) in order.
// The pages redrawn here, per maker (TOYOTA, NISSAN, HONDA, SUBARU, MAZDA,
// MITSUBISHI, ASTON, CHEVROLET, TVR, CHRYSLER = Dodge):
//   MAKER              NEW CAR / USED CAR / SPECIAL MODEL / the works tuner
//                      (Japanese makers), NEW CAR / TUNE UP / SELL CAR
//   MAKER-NEW, -NEW2   the line-up: eight cars a page and a page button
//   MAKER-NEW-INFO,    a car: the 3D car, BUY, SPEC, INFO (the maker's
//   -USED-INFO,        description, kept as the game's picture), CHANGE
//   -SPECIAL           COLOR, previous / next (used); the car is u16
//                      0x80080792 (& 0xFFF)
//   MAKER-USED         BUY / SELL
//   MAKER-USED-BUY     the used car list (the game's list, its rows read from
//                      the strings it prints)
//   CAR-SPEC, -SPEC2   the car's specifications (the strings it prints)
//   BUY-CONFIRM, BUY   "Will you buy?" Yes / No, then "You have bought"
//   MORE-MONEY         not enough credits for it
//   tune shops         SHOP (8 categories), SHOP-CAT (its parts), SHOP-CAT<id>
//                      (a part, its variants, price and power), then
//                      BUY-CONFIRM / BUY-PARTS-CONF / PUTON (see below)
//   MAKER-USED-SELL,   selling the car in use: the 3D car, the price offered,
//   SELL-CONFIRM, SELL "Do you want to sell?", "has been sold"
//   CI<car>            a car's description (INFO): the game's page is one picture
//                      with the text baked in; its text is read from the disc by
//                      tools/hd_carinfo.py into hd/carinfo.txt (without that file,
//                      or for a page not in it, the game's own page is shown)
// Car data: GTMENU's car table (fe_gt_car), new price +388 / 100.
#include "rt.h"
#include "front_end.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <map>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
constexpr uint32_t PAGE = 0x8009A754u, INFO_CAR = 0x80080792u, USED_CAR = 0x8007DB0Au, LOC_TABLE = 0x800A7600u, LOC_COUNT = 0x800A75F4u,
                   LOC_CUR = 0x800A75FCu, CREDITS = 0x8009B8F4u;

struct Link { bool circle; float x0, y0, x1, y1; std::string to; };
struct Page { std::string name; std::vector<Link> links; };

bool read_page(Page& p) {
    static const char magic[] = "@(#)GTHTML";
    for (int k = 0; k < 10; k++)
        if (mem_r8(PAGE + (uint32_t)k) != (uint8_t)magic[k]) return false;
    if (mem_r8(PAGE + 16) != 0x0D || mem_r8(PAGE + 17) != 0x02) return false;
    int len = mem_r8(PAGE + 18);
    std::string n;
    for (int k = 0; k < len && k < 40; k++) n += (char)mem_r8(PAGE + 19 + (uint32_t)k);
    size_t dot = n.find('.');
    p.name = dot == std::string::npos ? n : n.substr(0, dot);
    p.links.clear();
    for (uint32_t j = 19 + (uint32_t)len; j < 4096;) {
        uint32_t a = PAGE + j;
        uint8_t b = mem_r8(a);
        if (b == 0xAF && mem_r8(a + 1) == 0x8D) break;
        uint8_t shape = mem_r8(a + 1), cnt = mem_r8(a + 2);
        if (b == 0x05 && (shape == 1 || shape == 2) && (cnt == 3 || cnt == 4) && mem_r8(a + 3) == 0) {
            float v[4] = {};
            for (int k = 0; k < cnt; k++) {   // records are not aligned: byte by byte
                uint32_t q = a + 4 + 2 * (uint32_t)k;
                v[k] = (float)(mem_r8(q) | (mem_r8(q + 1) << 8));
            }
            uint32_t s = a + 4 + 2u * cnt;
            int sl = mem_r8(s);
            std::string to;
            for (int k = 0; k < sl; k++) to += (char)mem_r8(s + 1 + (uint32_t)k);
            j += 4 + 2u * cnt + 1 + (uint32_t)sl;
            if (to.compare(0, 3, "BP_") == 0) continue;
            Link l{shape == 2, v[0], v[1], v[2], v[3], to};
            if (shape == 2) l = {true, v[0] - v[2], v[1] - v[2], v[0] + v[2], v[1] + v[2], to};
            p.links.push_back(l);
            if (p.links.size() > 40) break;
            continue;
        }
        j++;
    }
    return !p.name.empty();
}

struct Maker { const char* key; const char* name; const char* country; };
const Maker kMakers[] = {
    {"TOYOTA", "TOYOTA", "Japan"},          {"NISSAN", "NISSAN", "Japan"},     {"HONDA", "HONDA / ACURA", "Japan"},
    {"SUBARU", "SUBARU", "Japan"},          {"MAZDA", "MAZDA", "Japan"},       {"MITSUBISHI", "MITSUBISHI", "Japan"},
    {"ASTON", "ASTON MARTIN", "England"},   {"CHEVROLET", "CHEVROLET", "U.S.A."}, {"TVR", "TVR", "England"},
    {"CHRYSLER", "DODGE", "U.S.A."},
};
// The maker for a car code's first letter (the car table's letters).
const Maker* maker_of_code(char ch) {
    switch (ch) {
    case 't': return &kMakers[0];
    case 'n': return &kMakers[1];
    case 'h': return &kMakers[2];
    case 's': return &kMakers[3];
    case 'a': return &kMakers[4];
    case 'm': return &kMakers[5];
    case 'l': return &kMakers[6];
    case 'c': return &kMakers[7];
    case 'v': return &kMakers[8];
    case 'd': return &kMakers[9];
    }
    return nullptr;
}

enum Kind { K_NONE, K_MAIN, K_NEW, K_INFO, K_USED, K_USEDLIST, K_SPEC, K_CONFIRM, K_BOUGHT, K_POOR,
            K_SHOP, K_CAT, K_PART, K_PARTBUY, K_PARTFIT, K_PUTON, K_PARTPOOR, K_SELL, K_SELLCONF, K_SOLD, K_DESC,
            K_GETIN, K_GOTIN,     // a car bought with one in use: BUY-CAR-CONF "get into it now?", CHANGE
            K_PARTDO, K_PUTON2,   // a part bought and fitted at once: BUY-PARTS-CONF2, PUTON2
            K_PARTNEED };         // NEEDST<n>: the stage under it is needed first
enum InfoKind { I_NEW, I_USED, I_SPECIAL };
struct View {
    Page page;
    Kind kind = K_NONE;
    const Maker* maker = nullptr;
    int sub = 0;   // K_NEW: page 1 / 2; K_INFO: InfoKind; K_SPEC: page 1 / 2; tune shop pages: category
    std::string shop, part;   // tune shop pages: the shop's page prefix ("NISMO", "ASTON"), the part ("ENGINE41")
    std::vector<int> btn;   // button table entry -> link
    int sel = -1;           // the link under the pointer, -1 none
    int rail = 0;           // the EXIT button (table index), then the four shortcuts
};

// The car on the info pages: a new / special car's id is u16 0x80080792, a
// used car's u16 0x8007DB0A; the spec and buy pages follow the last info page.
bool g_used_info = false;
uint32_t g_info_price = 0;   // the price the last info page showed
int info_car() { return mem_r16(g_used_info ? USED_CAR : INFO_CAR) & 0xFFF; }

// The car descriptions (hd/carinfo.txt, tools/hd_carinfo.py): per page
// ("[CINQ15N]"), its title, more title lines (sub=) and paragraphs (p=).
struct CarText { std::string title; std::vector<std::string> sub, paras; };
const CarText* car_text(const std::string& page) {
    static std::map<std::string, CarText> texts;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::string path = "hd/carinfo.txt";
#ifdef _WIN32
        char buf[MAX_PATH];
        if (GetModuleFileNameA(nullptr, buf, MAX_PATH)) {
            path = buf;
            path = path.substr(0, path.find_last_of("\\/") + 1) + "hd\\carinfo.txt";
        }
#endif
        if (FILE* f = fopen(path.c_str(), "rb")) {
            char line[4096];
            CarText* cur = nullptr;
            while (fgets(line, sizeof line, f)) {
                std::string l = line;
                while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
                if (l.size() > 2 && l[0] == '[' && l.back() == ']') cur = &texts[l.substr(1, l.size() - 2)];
                else if (!cur) continue;
                else if (l.compare(0, 6, "title=") == 0) cur->title = l.substr(6);
                else if (l.compare(0, 4, "sub=") == 0) cur->sub.push_back(l.substr(4));
                else if (l.compare(0, 2, "p=") == 0) cur->paras.push_back(l.substr(2));
            }
            fclose(f);
        }
    }
    auto it = texts.find(page);
    return it != texts.end() && !it->second.paras.empty() ? &it->second : nullptr;
}

// ---- the tuning shops ---------------------------------------------------------------
//
// A shop is a works tuner (NISMO, TRD, MUGEN, STI, MAZDASPEED, RALLIART: the
// Japanese makers) or MAKER-TUNEUP (the others); its pages are SHOP-CAT (a
// category's parts) and SHOP-CAT<id> (one part; its variants are linked as
// sibling pages). The part pages' names and descriptions are pictures: the
// texts below are this file's own.
struct Tuner { const char* key; const char* name; int maker; };   // maker: kMakers index
const Tuner kTuners[] = {{"NISMO", "NISMO", 1}, {"TRD", "TRD", 0}, {"MUGEN", "MUGEN", 2}, {"STI", "STi", 3},
                         {"MAZDASPEED", "MAZDASPEED", 4}, {"RALLIART", "RALLIART", 5}};
struct Category { const char* key; const char* name; const char* desc; };
const Category kCats[] = {
    {"MUFFLER", "MUFFLER", "Air filter and exhaust: the engine breathes more freely."},
    {"BRAKE", "BRAKES", "Stronger pads, and the brake balance between front and rear."},
    {"ENGINE", "ENGINE", "Engine computer, porting, balancing, NA tuning and more displacement."},
    {"MISSION", "TRANSMISSION", "Gearbox ratios, clutch, flywheel and drive shaft."},
    {"TURBO", "TURBO", "Intercoolers and turbo kits for more boost."},
    {"SUSPENSION", "SUSPENSION", "Adjustable suspension kits and stiffer stabilizers."},
    {"TYRE", "TIRES", "Semi-racing and racing tires in hard and soft compounds."},
    {"OTHERS", "OTHERS", "Weight reduction, and the full racing modification."},
};
struct Part { const char* id; const char* name; const char* variant; const char* desc; };
const char* const D_MUFF = "A free-flowing air filter and muffler. Power rises at high revs: a good first step for any engine.";
const char* const D_NA = "Higher compression, new cams and freer manifolds for a naturally aspirated engine. Each stage adds more peak power.";
const char* const D_GEAR = "Gear ratios set closer together to keep the engine in its power band. The racing gearbox lets you set every ratio yourself.";
const char* const D_CLUTCH = "A stronger clutch for quicker, more direct shifts. More plates hold more power.";
const char* const D_FLY = "A lighter flywheel lets the engine rev up faster, at some cost in pulling power on climbs.";
const char* const D_IC = "Cools the air the turbo has compressed, so more of it fills each cylinder. Essential once the boost goes up.";
const char* const D_TURBO = "A bigger turbine with the parts to support it. Each stage adds boost and power.";
const char* const D_SUSP = "Dampers, springs, ride height and camber you can set, from a road car's set-up to a full race one.";
const char* const D_STAB = "Stiffer anti-roll bars cut body roll in corners. Front and rear are chosen separately.";
const char* const D_SEMI = "Road tires with far more grip. Soft compound grips more, hard lasts longer.";
const char* const D_SLICK = "Slicks with no tread at all, for the most grip there is. Soft compound grips more, hard lasts longer.";
const char* const D_WEIGHT = "Parts the car does not need come out and lighter materials go in: it accelerates, corners and stops better.";
const Part kParts[] = {
    {"MUFFLER1", "Muffler & Air Filter", "Sports", D_MUFF}, {"MUFFLER2", "Muffler & Air Filter", "Semi-Racing", D_MUFF},
    {"MUFFLER3", "Muffler & Air Filter", "Racing", D_MUFF},
    {"BRAKE1", "Sports Brake Kit", "", "Carbon metallic pads that keep their bite lap after lap and resist fade."},
    {"BRAKE2", "Brake Balance Controller", "", "Sets how braking force is shared. More at the front makes the car understeer, more at the rear makes it turn in, or spin."},
    {"ENGINE1", "Sports ROM", "", "A new engine computer map: ignition and fuel retuned for more power. The simplest tune there is."},
    {"ENGINE2", "Port Polishing", "", "Smooths the inlet and exhaust ports so air flows with less resistance. A small gain, and the base for NA tuning."},
    {"ENGINE3", "Engine Balancing", "", "Weight-matched pistons and a balanced crankshaft: less friction, higher revs, more power."},
    {"ENGINE41", "NA Tune", "Stage 1", D_NA}, {"ENGINE42", "NA Tune", "Stage 2", D_NA}, {"ENGINE43", "NA Tune", "Stage 3", D_NA},
    {"ENGINE5", "Increasing Displacement", "", "A bigger bore and a longer stroke: more torque across the whole rev range."},
    {"MISSION11", "Gearbox", "Sports", D_GEAR}, {"MISSION12", "Gearbox", "Semi-Racing", D_GEAR}, {"MISSION13", "Gearbox", "Racing", D_GEAR},
    {"MISSION21", "Clutch", "Single", D_CLUTCH}, {"MISSION22", "Clutch", "Twin", D_CLUTCH}, {"MISSION23", "Clutch", "Triple", D_CLUTCH},
    {"MISSION31", "Flywheel", "Sports", D_FLY}, {"MISSION32", "Flywheel", "Semi-Racing", D_FLY}, {"MISSION33", "Flywheel", "Racing", D_FLY},
    {"MISSION4", "Carbon Drive Shaft", "", "A carbon composite drive shaft: less weight turning between engine and wheels, quicker acceleration."},
    {"TURBO11", "Intercooler", "Sports", D_IC}, {"TURBO12", "Intercooler", "Racing", D_IC},
    {"TURBO21", "Turbo Kit", "Stage 1", D_TURBO}, {"TURBO22", "Turbo Kit", "Stage 2", D_TURBO},
    {"TURBO23", "Turbo Kit", "Stage 3", D_TURBO}, {"TURBO24", "Turbo Kit", "Stage 4", D_TURBO},
    {"SUSPENSION11", "Suspension Kit", "Sports", D_SUSP}, {"SUSPENSION12", "Suspension Kit", "Semi-Racing", D_SUSP},
    {"SUSPENSION13", "Suspension Kit", "Racing", D_SUSP},
    {"SUSPENSION21", "Stabilizers", "Front Soft", D_STAB}, {"SUSPENSION22", "Stabilizers", "Front Medium", D_STAB},
    {"SUSPENSION23", "Stabilizers", "Front Hard", D_STAB}, {"SUSPENSION24", "Stabilizers", "Rear Soft", D_STAB},
    {"SUSPENSION25", "Stabilizers", "Rear Medium", D_STAB}, {"SUSPENSION26", "Stabilizers", "Rear Hard", D_STAB},
    {"TYRE11", "Semi-Racing Tires", "Hard / Hard", D_SEMI}, {"TYRE12", "Semi-Racing Tires", "Hard / Soft", D_SEMI},
    {"TYRE13", "Semi-Racing Tires", "Soft / Hard", D_SEMI}, {"TYRE14", "Semi-Racing Tires", "Soft / Soft", D_SEMI},
    {"TYRE21", "Racing Tires", "Hard / Hard", D_SLICK}, {"TYRE22", "Racing Tires", "Hard / Soft", D_SLICK},
    {"TYRE23", "Racing Tires", "Soft / Hard", D_SLICK}, {"TYRE24", "Racing Tires", "Soft / Soft", D_SLICK},
    {"OTHERS1", "Racing Modification", "", "The full race conversion: a lighter, stiffer body in racing colours, ready for the track."},
    {"OTHERS21", "Weight Reduction", "Stage 1", D_WEIGHT}, {"OTHERS22", "Weight Reduction", "Stage 2", D_WEIGHT},
    {"OTHERS23", "Weight Reduction", "Stage 3", D_WEIGHT},
};
const Part* part_of(const std::string& id) {
    for (const Part& p : kParts)
        if (id == p.id) return &p;
    return nullptr;
}
// "NISMO-ENGINE41.HTM" -> "ENGINE41" when it is a part of `shop`, else "".
std::string part_target(const std::string& shop, const std::string& to) {
    std::string t = to.substr(0, to.find('.'));
    if (t.compare(0, shop.size() + 1, shop + "-") != 0) return "";
    t = t.substr(shop.size() + 1);
    return part_of(t) ? t : "";
}
int category_of(const std::string& s) {   // "ENGINE41" / "ENGINE" -> kCats index, -1 none
    for (int i = 0; i < 8; i++) {
        size_t kl = strlen(kCats[i].key);
        if (s.compare(0, kl, kCats[i].key) == 0 && (s.size() == kl || std::isdigit((unsigned char)s[kl]))) return i;
    }
    return -1;
}

// The part flow (BUY-CONFIRM is shared with the cars): the last part page seen.
bool g_part_flow = false;
std::string g_part_shop, g_part_id;
uint32_t g_part_price = 0;
// Selling: the car in use while the sell page was up (it is gone once sold).
FeGtCar g_sell_car;
uint32_t g_sell_price = 0;

// A tune shop page: SHOP, SHOP-CAT, SHOP-CAT<id> (shop: a tuner, or MAKER with its hub MAKER-TUNEUP).
bool classify_shop(View& v, const std::string& n) {
    std::string shop;
    const Maker* mk = nullptr;
    for (const Tuner& t : kTuners) {
        size_t kl = strlen(t.key);
        if (n.compare(0, kl, t.key) == 0 && (n.size() == kl || n[kl] == '-')) { shop = t.key; mk = &kMakers[t.maker]; }
    }
    if (shop.empty())
        for (const Maker& m : kMakers)
            if (n.compare(0, strlen(m.key) + 1, std::string(m.key) + "-") == 0) { shop = m.key; mk = &m; }
    if (shop.empty()) return false;
    std::string rest = n.size() > shop.size() ? n.substr(shop.size() + 1) : "";
    bool tuner = shop != mk->key;
    if ((tuner && rest.empty()) || (!tuner && rest == "TUNEUP")) {
        v.kind = K_SHOP;
    } else {
        int cat = category_of(rest);
        if (cat < 0) return false;
        v.sub = cat;
        if (rest == kCats[cat].key) v.kind = K_CAT;
        else if (part_of(rest)) {
            v.kind = K_PART;
            v.part = rest;
            g_part_flow = true;
            g_part_shop = shop;
            g_part_id = rest;
        } else return false;
    }
    v.shop = shop;
    v.maker = mk;
    return true;
}

int link_index(const Page& p, const std::string& to);

bool classify(View& v) {
    if (!read_page(v.page)) return false;
    const std::string& n = v.page.name;
    // Parts that cannot come off again (port polishing, engine balancing, racing modification,
    // weight reduction) are bought and fitted in one go: BUY-PARTS-CONF2 (DO_OK / CANCEL) -> PUTON2 (OK).
    // NEEDST<n>: a later stage picked before the one under it ("Stage 1 weight reduction required").
    bool need = n.compare(0, 6, "NEEDST") == 0 && g_part_flow;
    if (n == "BUY-PARTS-CONF" || n == "PUTON" || n == "BUY-PARTS-CONF2" || n == "PUTON2" || need ||
        ((n == "BUY-CONFIRM" || n == "MORE-MONEY") && g_part_flow)) {
        if (!part_of(g_part_id)) return false;
        v.kind = need ? K_PARTNEED : n == "PUTON" ? K_PUTON : n == "PUTON2" ? K_PUTON2 : n == "BUY-PARTS-CONF" ? K_PARTFIT
               : n == "BUY-PARTS-CONF2" ? K_PARTDO : n == "MORE-MONEY" ? K_PARTPOOR : K_PARTBUY;
        v.shop = g_part_shop;
        v.part = g_part_id;
        v.sub = category_of(g_part_id);
        for (const Tuner& t : kTuners)
            if (v.shop == t.key) v.maker = &kMakers[t.maker];
        for (const Maker& m : kMakers)
            if (v.shop == m.key) v.maker = &m;
        return true;
    }
    if (n == "SELL-CONFIRM" || n == "SELL") {
        if (!g_sell_car.ok) return false;
        v.kind = n == "SELL" ? K_SOLD : K_SELLCONF;
        v.maker = maker_of_code(g_sell_car.code[0]);
        return true;
    }
    if (n.size() > 10 && n.compare(n.size() - 10, 10, "-USED-SELL") == 0) {
        for (const Maker& m : kMakers)
            if (n == std::string(m.key) + "-USED-SELL") v.maker = &m;
        if (!v.maker) return false;
        v.kind = K_SELL;
        g_sell_car = fe_gt_current_car();   // not ok: no car in use (an empty garage, or back here after a sale)
        if (!g_sell_car.ok) g_sell_price = 0;
        return true;
    }
    if (n.size() > 3 && n.compare(0, 2, "CI") == 0 && link_index(v.page, "INFO_BACK") >= 0) {   // a car's description
        if (!car_text(n)) return false;
        FeGtCar car = fe_gt_car(info_car());
        v.kind = K_DESC;
        v.maker = car.ok && !car.code.empty() ? maker_of_code(car.code[0]) : nullptr;
        return true;
    }
    if (classify_shop(v, n)) return true;
    if (n.compare(0, 3, "BUY") != 0 && n != "MORE-MONEY") g_part_flow = false;   // any other page ends a part purchase

    if (n == "CAR-SPEC" || n == "CAR-SPEC2") {
        v.kind = K_SPEC;
        v.sub = n == "CAR-SPEC2" ? 2 : 1;
        FeGtCar car = fe_gt_car(info_car());
        v.maker = car.ok && !car.code.empty() ? maker_of_code(car.code[0]) : nullptr;
        return true;
    }
    if (n == "BUY-CAR-CONF" || n == "CHANGE") {
        FeGtCar car = n == "CHANGE" ? fe_gt_current_car() : fe_gt_car(info_car());
        if (!car.ok) return false;
        v.kind = n == "CHANGE" ? K_GOTIN : K_GETIN;
        v.maker = maker_of_code(car.code[0]);
        return true;
    }
    if (n == "BUY-CONFIRM" || n == "BUY" || n == "MORE-MONEY") {
        FeGtCar car = fe_gt_car(info_car());
        if (!car.ok) return false;
        v.kind = n == "BUY" ? K_BOUGHT : n == "MORE-MONEY" ? K_POOR : K_CONFIRM;
        v.maker = maker_of_code(car.code[0]);
        return true;
    }
    for (const Maker& m : kMakers) {
        size_t kl = strlen(m.key);
        if (n.compare(0, kl, m.key) != 0) continue;
        std::string rest = n.substr(kl);
        v.maker = &m;
        if (rest.empty()) v.kind = K_MAIN;
        else if (rest == "-NEW") { v.kind = K_NEW; v.sub = 1; }
        else if (rest == "-NEW2") { v.kind = K_NEW; v.sub = 2; }
        else if (rest == "-NEW-INFO") { v.kind = K_INFO; v.sub = I_NEW; g_used_info = false; }
        else if (rest == "-USED-INFO") { v.kind = K_INFO; v.sub = I_USED; g_used_info = true; }
        else if (rest == "-SPECIAL") { v.kind = K_INFO; v.sub = I_SPECIAL; g_used_info = false; }
        else if (rest == "-USED") v.kind = K_USED;
        else if (rest == "-USED-BUY") v.kind = K_USEDLIST;
        else return false;
        return true;
    }
    return false;
}

// Every button in the table must be one of the page's links (else: the game's
// own screen). Some links are no pointer target (CAR_SELECT, a spec page's
// page link): the table is matched to the links by place.
bool match_buttons(View& v) {
    uint32_t n = mem_r32(LOC_COUNT), t = mem_r32(LOC_TABLE);
    if (n == 0 || n > 32 || (t >> 24) != 0x80) return false;
    v.btn.assign(n, -1);
    for (uint32_t i = 0; i < n; i++) {
        float x = mem_r16(t + 8 * i), y = mem_r16(t + 8 * i + 2);
        for (size_t k = 0; k < v.page.links.size(); k++)
            if (std::fabs(x - v.page.links[k].x0) <= 2 && std::fabs(y - v.page.links[k].y0) <= 2) { v.btn[i] = (int)k; break; }
        if (v.btn[i] < 0) return false;
    }
    int cur = (int)mem_r32(LOC_CUR);
    v.sel = cur >= 0 && cur < (int)n ? v.btn[cur] : -1;
    v.rail = (int)n - 5;
    return true;
}

int link_index(const Page& p, const std::string& to) {
    for (size_t i = 0; i < p.links.size(); i++)
        if (p.links[i].to == to) return (int)i;
    return -1;
}
// The link to `to` when it is one of the buttons now, else -1.
int button_link(const View& v, const std::string& to) {
    int k = link_index(v.page, to);
    return k >= 0 && std::find(v.btn.begin(), v.btn.end(), k) != v.btn.end() ? k : -1;
}

bool current(View& v) {
    bool ok = classify(v) && match_buttons(v);
    static const bool log = dev_env("GT_DEALERLOG") != nullptr;   // debug: the page as it changes
    static std::string last;
    if (log && v.page.name + (ok ? "+" : "-") != last) {
        last = v.page.name + (ok ? "+" : "-");
        rt_log(0, "dealer page '%s' kind %d links %d buttons %d %s", v.page.name.c_str(), (int)v.kind, (int)v.page.links.size(),
               (int)mem_r32(LOC_COUNT), ok ? "redrawn" : "not redrawn");
        if (dev_env("GT_DEALERLOG")[0] == '2')
            for (const Link& l : v.page.links)
                rt_log(0, "  link %s %.0f %.0f %.0f %.0f -> %s", l.circle ? "circle" : "rect", l.x0, l.y0, l.x1, l.y1, l.to.c_str());
    }
    return ok;
}

// The page's own links: those before EXIT and the four shortcuts.
int own_links(const View& v) { return v.rail >= 0 && v.rail < (int)v.btn.size() ? v.btn[v.rail] : (int)v.page.links.size(); }

std::string thousands(uint32_t v) {
    std::string d = std::to_string(v), o;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += ',';
        o += d[i];
    }
    return o;
}
// as the game prints them (truncated)
int hp_of(int ps) { return (int)(ps * 0.98632); }
int lb_of(int kg) { return (int)(kg * 2.20462); }

// ---- the game's strings, as text rows ------------------------------------------------
//
// The glyph decoder gives each run of letters as a string; small marks (".",
// "/") and the letters after them can come as separate strings over the
// space it left. Rebuilt per row: every letter at its place, spaces where
// the gap is wider than a letter and a half.
struct Ch { float x, slot; char c; };
struct TextRow { float y; std::vector<Ch> ch; };

std::vector<TextRow> text_rows(float x0 = -1e9f, float y0 = -1e9f, float x1 = 1e9f, float y1 = 1e9f) {
    std::vector<TextRow> rows;
    for (const FeString& s : fe_strings()) {
        float my = (s.y0 + s.y1) * 0.5f;
        if (s.s.empty() || s.x0 < x0 || s.x1 > x1 || my < y0 || my > y1) continue;
        // marks sit low: a short string is placed by its bottom line
        float key = s.cap < 7 ? (float)s.y1 - 7.5f : my;
        TextRow* r = nullptr;
        for (TextRow& t : rows)
            if (std::fabs(t.y - key) <= 6) { r = &t; break; }
        if (!r) { rows.push_back({key, {}}); r = &rows.back(); }
        float slot = (float)(s.x1 - s.x0) / (float)s.s.size();
        for (size_t i = 0; i < s.s.size(); i++)
            if (s.s[i] != ' ') r->ch.push_back({s.x0 + (i + 0.5f) * slot, slot, s.s[i]});
    }
    for (TextRow& r : rows) std::sort(r.ch.begin(), r.ch.end(), [](const Ch& a, const Ch& b) { return a.x < b.x; });
    std::sort(rows.begin(), rows.end(), [](const TextRow& a, const TextRow& b) { return a.y < b.y; });
    return rows;
}
// The row's text between x0 and x1.
std::string row_text(const TextRow& r, float x0 = -1e9f, float x1 = 1e9f) {
    std::string o;
    const Ch* prev = nullptr;
    for (const Ch& c : r.ch) {
        if (c.x < x0 || c.x >= x1) continue;
        bool mark = c.c == '.' || c.c == ',' || c.c == '/' || prev && (prev->c == '/' || prev->c == '.');
        if (prev && !mark && c.x - prev->x > 1.5f * std::max(prev->slot, c.slot)) o += ' ';
        o += c.c;
        prev = &c;
    }
    return o;
}
std::string digits(const std::string& s) {
    std::string o;
    for (char c : s)
        if (c >= '0' && c <= '9') o += c;
    return o;
}

}  // namespace

// Cached per frame: the renderer asks for every polygon.
namespace {
uint64_t g_view_frame = ~0ull;
bool g_view_ok = false;
Kind g_view_kind = K_NONE;
void refresh() {
    uint64_t f = g_cpu.cycles / CYCLES_PER_FRAME;
    if (f == g_view_frame) return;
    View v;
    g_view_ok = current(v);
    g_view_kind = v.kind;
    g_view_frame = f;
}
}  // namespace

bool fe_gt_page(FeGtPage& out) {
    Page p;
    if (!read_page(p)) return false;
    out.name = p.name;
    out.links.clear();
    for (const Link& l : p.links) out.links.push_back({l.circle, l.x0, l.y0, l.x1, l.y1, l.to});
    out.btn.clear();
    out.sel = -1;
    uint32_t n = mem_r32(LOC_COUNT), t = mem_r32(LOC_TABLE);
    if (n == 0 || n > 32 || (t >> 24) != 0x80) return false;
    for (uint32_t i = 0; i < n; i++) {
        float x = mem_r16(t + 8 * i), y = mem_r16(t + 8 * i + 2);
        int k = -1;
        for (size_t j = 0; j < p.links.size() && k < 0; j++)
            if (std::fabs(x - p.links[j].x0) <= 2 && std::fabs(y - p.links[j].y0) <= 2) k = (int)j;
        if (k < 0) return false;
        out.btn.push_back(k);
    }
    int cur = (int)mem_r32(LOC_CUR);
    out.sel = cur >= 0 && cur < (int)n ? out.btn[(size_t)cur] : -1;
    return true;
}

bool gt_dealer_page() {
    refresh();
    return g_view_ok;
}
// A car's info page (new, used or special model): the car's u16 (GTMENU car id, colour
// bits above it), -1 on any other page.
int gt_dealer_info_entry() {
    refresh();
    if (!g_view_ok || g_view_kind != K_INFO) return -1;
    return mem_r16(g_used_info ? USED_CAR : INFO_CAR);
}
// Any tune shop page (hub, category, part, buying / fitting a part): autosave waits
// until the shop is left so a round of part buying saves once.
bool gt_dealer_parts_shop() {
    refresh();
    return (g_view_kind >= K_SHOP && g_view_kind <= K_PARTPOOR) || g_view_kind == K_PARTDO || g_view_kind == K_PUTON2 ||
           g_view_kind == K_PARTNEED;
}
bool gt_dealer_showroom() {
    refresh();
    return g_view_ok && (g_view_kind == K_INFO || g_view_kind == K_SELL || g_view_kind == K_PART || g_view_kind == K_DESC);
}

// ---- moving the pointer the new way ---------------------------------------------------
//
// The game moves its pointer to the nearest button in the pressed direction on its own
// layout. A tune shop's part list (two columns there, one list here) and a part page
// (variants under the picture, BUY on the right) are laid out differently, so there the
// move is worked out from the new layout. The rail is the EXIT button and the four
// shortcuts, top to bottom on the left.
namespace {
int table_of(const View& v, int link) {
    for (size_t i = 0; i < v.btn.size(); i++)
        if (v.btn[i] == link) return (int)i;
    return -1;
}
// A part list's items as table indices, in the order drawn (top to bottom).
std::vector<int> cat_items(const View& v) {
    std::vector<int> r;
    for (int i = 0; i < own_links(v); i++)
        if (!part_target(v.shop, v.page.links[i].to).empty()) {
            int t = table_of(v, i);
            if (t >= 0) r.push_back(t);
        }
    return r;
}
// A part page's variant chips (links to its sibling pages), in rows as drawn: tire types,
// then the versions. Versions named "<side> <kind>" on two sides or more (the stabilizers'
// "Front Soft" ... "Rear Hard") get a row per side, labelled with it, the chips with the kind.
struct Chip { int link; std::string label; bool active; };
struct ChipRow { std::string label; std::vector<Chip> chips; };
std::vector<ChipRow> part_chip_rows(const View& v) {
    std::vector<Chip> types, vars;
    std::string group = part_of(v.part) ? part_of(v.part)->name : "";
    bool tyre = v.sub >= 0 && std::string(kCats[v.sub].key) == "TYRE";
    for (int i = 0; i < own_links(v); i++) {
        const Link& L = v.page.links[i];
        std::string id = part_target(v.shop, L.to);
        if (id.empty()) continue;
        const Part* q = part_of(id);
        if (tyre && L.circle) types.push_back({i, q->name, group == q->name});
        else vars.push_back({i, q->variant, id == v.part});
    }
    std::vector<ChipRow> rows;
    if (!types.empty()) rows.push_back({"", types});
    std::vector<std::string> sides;
    bool split = vars.size() > 3;
    for (const Chip& ch : vars) {
        size_t sp = ch.label.find(' ');
        if (sp == std::string::npos) { split = false; break; }
        std::string side = ch.label.substr(0, sp);
        if (std::find(sides.begin(), sides.end(), side) == sides.end()) sides.push_back(side);
    }
    if (split && sides.size() >= 2) {
        for (const std::string& side : sides) {
            ChipRow r{side, {}};
            for (const Chip& ch : vars)
                if (ch.label.compare(0, side.size() + 1, side + " ") == 0) r.chips.push_back({ch.link, ch.label.substr(side.size() + 1), ch.active});
            rows.push_back(r);
        }
    } else if (!vars.empty()) {
        rows.push_back({"", vars});
    }
    return rows;
}
// ... as rows of table indices, for moving between them.
std::vector<std::vector<int>> part_rows(const View& v) {
    std::vector<std::vector<int>> rows;
    for (const ChipRow& r : part_chip_rows(v)) {
        std::vector<int> t;
        for (const Chip& ch : r.chips)
            if (table_of(v, ch.link) >= 0) t.push_back(table_of(v, ch.link));
        if (!t.empty()) rows.push_back(t);
    }
    return rows;
}
int g_nav_last_own = -1;          // the page's own button the pointer was on last (back from the rail)
std::string g_nav_page;           // the page the pointer was placed on as it opened

// A car's info page (new / used / special), laid out anew: the rail, then the car with
// its previous / next arrows and the colour under it, then the panel at the right with
// SPEC and INFO side by side over BUY. Up from BUY goes back to whichever of SPEC / INFO
// the pointer came down from.
int info_nav(const View& v, int cur, int dir, bool rail) {
    auto tb = [&](const char* to) {
        int k = link_index(v.page, to);
        return k >= 0 ? table_of(v, k) : -1;
    };
    int spec = tb("CARINFO_SPEC"), more = tb("CARINFO_MORE"), buy = tb("CARINFO_BUY"), col = tb("CARINFO_COLOR_NEXT"),
        car = tb("CAR_SELECT"), prev = tb("CARINFO_PREV"), next = tb("CARINFO_NEXT");
    static std::string upper_page;   // SPEC or INFO, the one last on, for this page
    static int upper = -1;
    if (upper_page != v.page.name) { upper_page = v.page.name; upper = -1; }
    if (cur >= 0 && (cur == spec || cur == more)) upper = cur;
    int up_btn = upper >= 0 && (upper == spec || upper == more) ? upper : spec >= 0 ? spec : more;
    int panel = up_btn >= 0 ? up_btn : buy;   // the panel's way in from the left
    auto pick = [&](std::initializer_list<int> l) {
        for (int x : l)
            if (x >= 0) return x;
        return cur;
    };
    if (rail) return dir == 1 ? pick({col, prev, car, panel}) : cur;
    if (cur == spec) {
        if (dir == 1) return pick({more});
        if (dir == 2) return pick({buy});
        if (dir == 3) return pick({col, next, v.rail});
        return cur;
    }
    if (cur == more) {
        if (dir == 3) return pick({spec, col, v.rail});
        if (dir == 2) return pick({buy});
        return cur;
    }
    if (cur == buy) {
        if (dir == 0) return pick({up_btn});
        if (dir == 3) return pick({col, next, v.rail});
        return cur;
    }
    if (cur == col) {
        if (dir == 3) return v.rail;
        if (dir == 1) return pick({panel});
        if (dir == 0) return pick({car, next, prev});
        return cur;
    }
    if (cur == car) {
        if (dir == 3) return pick({prev, v.rail});
        if (dir == 1) return pick({next, panel});
        if (dir == 2) return pick({col});
        return cur;
    }
    if (cur == prev) {
        if (dir == 3) return v.rail;
        if (dir == 1) return pick({car, next, panel});
        if (dir == 2) return pick({col});
        return cur;
    }
    if (cur == next) {
        if (dir == 3) return pick({car, prev, v.rail});
        if (dir == 1) return pick({panel});
        if (dir == 2) return pick({col});
        return cur;
    }
    return -1;   // a button not drawn here: the game's own move
}
}  // namespace

int gt_dealer_nav(int dir) {
    View v;
    if (!current(v) || (v.kind != K_CAT && v.kind != K_PART && v.kind != K_INFO)) return -1;
    int n = (int)v.btn.size(), cur = (int)mem_r32(LOC_CUR);
    if (v.rail < 0 || v.rail + 5 > n) return -1;
    if (cur < 0 || cur >= n) cur = v.rail;
    bool rail = cur >= v.rail;
    auto clampi = [](int x, int a, int b) { return x < a ? a : x > b ? b : x; };
    if (rail && (dir == 0 || dir == 2)) return clampi(cur + (dir == 0 ? -1 : 1), v.rail, v.rail + 3);   // no Load & Save
    if (v.kind == K_INFO) return info_nav(v, cur, dir, rail);
    if (v.kind == K_CAT) {
        std::vector<int> items = cat_items(v);
        if (items.empty()) return cur;
        if (rail) {
            if (dir != 1) return cur;
            return std::find(items.begin(), items.end(), g_nav_last_own) != items.end() ? g_nav_last_own : items[0];
        }
        int k = (int)(std::find(items.begin(), items.end(), cur) - items.begin());
        if (k >= (int)items.size()) return items[0];
        if (dir == 3) return v.rail;
        if (dir == 1) return cur;
        return items[(size_t)clampi(k + (dir == 0 ? -1 : 1), 0, (int)items.size() - 1)];
    }
    // a part page
    std::vector<std::vector<int>> rows = part_rows(v);
    int buy = table_of(v, link_index(v.page, "BUY"));
    if (rail) {
        if (dir != 1) return cur;
        if (g_nav_last_own >= 0 && g_nav_last_own < v.rail) return g_nav_last_own;
        return !rows.empty() ? rows.back()[0] : buy >= 0 ? buy : cur;
    }
    if (cur == buy) {
        if (dir == 3) return !rows.empty() ? rows.back().back() : v.rail;
        return cur;
    }
    for (size_t r = 0; r < rows.size(); r++) {
        auto it = std::find(rows[r].begin(), rows[r].end(), cur);
        if (it == rows[r].end()) continue;
        int k = (int)(it - rows[r].begin());
        if (dir == 3) return k > 0 ? rows[r][(size_t)k - 1] : v.rail;
        if (dir == 1) return k + 1 < (int)rows[r].size() ? rows[r][(size_t)k + 1] : buy >= 0 ? buy : cur;
        int r2 = (int)r + (dir == 0 ? -1 : 1);
        if (r2 < 0 || r2 >= (int)rows.size()) return cur;
        return rows[(size_t)r2][(size_t)std::min(k, (int)rows[(size_t)r2].size() - 1)];
    }
    return buy >= 0 ? buy : cur;
}

// Per frame: as a part list or a part page opens the pointer goes on its first item (the
// part just looked at, back from it) or on BUY, not on whatever lay nearest the last
// page's pointer (often a shortcut on the rail).
void gt_dealer_frame() {
    View v;
    bool ok = current(v);
    // The shop hub: the game always opens it on BRAKE. Back from a category the pointer
    // goes on that category instead (the last one entered in this shop).
    static std::string last_shop;   // the shop and category of the last part list open
    static int last_cat = -1;
    if (ok && v.kind == K_CAT) { last_shop = v.shop; last_cat = v.sub; }
    if (ok && v.kind == K_SHOP && v.page.name != g_nav_page) {
        g_nav_page = v.page.name;
        if (v.shop == last_shop && last_cat >= 0)
            for (int i = 0; i < own_links(v); i++) {
                std::string t = v.page.links[(size_t)i].to;
                t = t.substr(0, t.find('.'));
                if (t.compare(0, v.shop.size() + 1, v.shop + "-") != 0 || category_of(t.substr(v.shop.size() + 1)) != last_cat)
                    continue;
                int to = table_of(v, i);
                if (to >= 0 && to != (int)mem_r32(LOC_CUR)) gt_put_pointer(to);
                break;
            }
        return;
    }
    if (!ok || (v.kind != K_CAT && v.kind != K_PART)) {
        if (!v.page.name.empty() && v.page.name != g_nav_page) g_nav_page.clear();
        return;
    }
    int cur = (int)mem_r32(LOC_CUR);
    if (v.page.name == g_nav_page) {   // open: the page's own button the pointer is on
        if (cur >= 0 && cur < v.rail) g_nav_last_own = cur;
        return;
    }
    static std::string prev_part;   // the part page open before, if the last page was one
    bool from_sibling = v.kind == K_PART && !prev_part.empty() && category_of(prev_part) == v.sub && prev_part != v.part;
    prev_part = v.kind == K_PART ? v.part : "";
    g_nav_page = v.page.name;
    g_nav_last_own = -1;
    int to = -1;
    if (from_sibling)   // another version picked: the pointer stays on the versions, on this one
        for (int i = 0; i < own_links(v) && to < 0; i++)
            if (part_target(v.shop, v.page.links[(size_t)i].to) == v.part) to = table_of(v, i);
    if (to >= 0) {
    } else if (v.kind == K_CAT) {
        std::vector<int> items = cat_items(v);
        const Part* last = part_of(g_part_id);
        for (int t : items) {   // back from a part: the item for it (an item links to the part's first version)
            const Part* p = part_of(part_target(v.shop, v.page.links[(size_t)v.btn[(size_t)t]].to));
            if (last && p && category_of(g_part_id) == v.sub && std::string(p->name) == last->name) { to = t; break; }
        }
        if (to < 0 && !items.empty()) to = items[0];
    } else {
        to = table_of(v, link_index(v.page, "BUY"));
        if (to < 0) {
            std::vector<std::vector<int>> rows = part_rows(v);
            if (!rows.empty()) to = rows.back()[0];
        }
    }
    if (to >= 0) {
        g_nav_last_own = to;
        if (to != cur) gt_put_pointer(to);
    }
}

#ifdef GT_HEADLESS_ONLY
bool gt_dealer_build(FeCanvas&) { return false; }
#else
using namespace fe;

namespace {

const uint32_t DEALER = GT_AMBER, DEALER_D = GT_AMBER_DIM, RED_SOFT = rgba(232, 72, 68),
               GREEN = rgba(96, 214, 128);

std::string crumb(const View& v, const char* where = nullptr) {
    std::string s = v.maker ? v.maker->name : "DEALER";
    if (where) s += std::string("  /  ") + where;
    return s;
}

const char* logo_of(const View& v) { return v.maker ? fe_maker_logo(v.maker->name) : nullptr; }

// Fit a string into a width by shrinking its cap height.
float fit(FeCanvas& c, const std::string& s, float cap, float width, int font = 1) {
    float w = c.text_w(s, cap, font);
    return w > width && w > 0 ? cap * width / w : cap;
}

// Authentic GT1 hollow amber vector circle button (NEW CAR, USED CAR, SPEC, INFO, BUY, SELL)
void gt1_circle_btn(FeCanvas& c, float cx, float cy, float r, const std::string& l1, const std::string& l2,
                    bool sel, bool dim = false) {
    float u = c.u;
    uint32_t rim = dim ? rgba(88, 72, 40) : sel ? GT_AMBER_HI : GT_AMBER;
    uint32_t tc = dim ? GT_GREY : sel ? WHITE : GT_RULE;
    c.disc(cx, cy, r, sel ? rgba(62, 24, 6, 235) : GT_BLACK, sel ? rgba(36, 12, 2, 240) : GT_BLACK);
    if (sel) c.ring(cx, cy, r + 6 * u, 2.0f * u, rgba(255, 186, 32, 150));
    c.ring(cx, cy, r, (sel ? 7.5f : 6.2f) * u, rim);
    if (l2.empty()) {
        float cap = fit(c, l1, r * 0.42f, r * 1.56f, 1);
        c.text(l1, cx, cy, cap, tc, tc, 0, 1);
    } else {
        float cap = std::min(fit(c, l1, r * 0.31f, r * 1.56f, 1), fit(c, l2, r * 0.31f, r * 1.56f, 1));
        c.text(l1, cx, cy - cap * 0.66f, cap, tc, tc, 0, 1);
        c.text(l2, cx, cy + cap * 0.66f, cap, tc, tc, 0, 1);
    }
}

// Upright GT1 rectangular dialog/action button (maroon-amber highlight + amber border)
void action(FeCanvas& c, float x0, float y0, float x1, float y1, const char* label, const char* sub, bool sel, bool big) {
    float u = c.u;
    uint32_t bg0 = sel ? rgba(78, 22, 12, 245) : big ? rgba(28, 16, 4, 240) : GT_BLACK;
    uint32_t rim = sel ? GT_AMBER_HI : big ? GT_AMBER : rgba(96, 96, 96);
    c.rect(x0, y0, x1, y1, bg0, bg0);
    c.box_line(x0, y0, x1, y1, (sel ? 2.4f : 1.6f) * u, rim);
    if (sel) c.rect(x0, y0, x0 + 8 * u, y1, GT_AMBER_HI, GT_AMBER_HI);
    uint32_t tc = sel ? GT_AMBER_HI : WHITE, dc = sel ? GT_RULE : GT_SILVER;
    float my = (y0 + y1) * 0.5f;
    if (sub && *sub) {
        c.text(label, x0 + 28 * u, my - 12 * u, (big ? 28 : 22) * u, tc, tc, -1, 1);
        c.text(sub, x0 + 28 * u, my + 20 * u, 16 * u, dc, dc, -1, 1);
    } else {
        c.text(label, (x0 + x1) * 0.5f, my, (big ? 28 : 22) * u, tc, tc, 0, 1);
    }
}

// ---- tuning part pictures -------------------------------------------------------------
//
// HD remakes of the game's own part pictures (tools/hd_parts.py): the hub's flat
// category pictograms (hd/ui_parttile_<name>.png) and each part page's line
// drawing (hd/ui_partpic_<name>.png). Drawn instead of copying the game's page
// areas, which carried its pointer and EXIT button with them.

const char* category_tile(int cat) {
    static const char* const k[8] = {"parttile_muffler", "parttile_brake",      "parttile_engine", "parttile_transmission",
                                     "parttile_turbo",   "parttile_suspension", "parttile_tire",   "parttile_others"};
    return cat >= 0 && cat < 8 ? k[cat] : k[2];
}
const char* part_picture(const std::string& id) {   // nullptr: the racing modification (the 3D car)
    static const struct { const char* prefix; const char* pic; } k[] = {
        {"MUFFLER", "partpic_muffler"},   {"BRAKE", "partpic_brake"},           {"ENGINE1", "partpic_rom"},
        {"ENGINE2", "partpic_ports"},     {"ENGINE3", "partpic_balance"},       {"ENGINE4", "partpic_natune"},
        {"ENGINE5", "partpic_bore"},      {"MISSION1", "partpic_gearbox"},      {"MISSION2", "partpic_clutch"},
        {"MISSION3", "partpic_flywheel"}, {"MISSION4", "partpic_shaft"},        {"TURBO1", "partpic_intercooler"},
        {"TURBO2", "partpic_turbo"},      {"SUSPENSION1", "partpic_suspension"}, {"SUSPENSION2", "partpic_stabilizer"},
        {"TYRE1", "partpic_tyre"},        {"TYRE2", "partpic_slick"},           {"OTHERS2", "partpic_weight"},
    };
    for (const auto& e : k)
        if (id.compare(0, strlen(e.prefix), e.prefix) == 0) return e.pic;
    return nullptr;
}

// ---- maker main page ------------------------------------------------------------------

struct Choice { const char* label; const char* kicker; std::string desc; int icon; };   // icon 0 new 1 used 2 special 3 tune 4 sell
Choice choice_of(const View& v, const std::string& to) {
    std::string t = to.substr(0, to.find('.'));
    std::string mk = v.maker ? v.maker->key : "";
    std::string maker = v.maker ? v.maker->name : "the maker";
    if (t == mk + "-NEW") return {"NEW CAR", "SHOWROOM", "This year's line-up, straight from the factory.", 0};
    if (t == mk + "-USED") return {"USED CAR", "PRE-OWNED", "Buy a used car for less, or sell one of yours.", 1};
    if (t == mk + "-SPECIAL") return {"SPECIAL MODEL", "LIMITED", "A special machine built by the maker itself.", 2};
    if (t == mk + "-TUNEUP") return {"TUNE UP", "PARTS", "Engine, drivetrain, suspension and tyres for your car.", 3};
    if (t == mk + "-USED-SELL") return {"SELL CAR", "TRADE IN", "Sell a car from your garage to the dealer.", 4};
    static const struct { const char* key; const char* name; } kTuners[] = {
        {"NISMO", "NISMO"}, {"TRD", "TRD"}, {"MUGEN", "MUGEN"}, {"STI", "STi"}, {"MAZDASPEED", "MAZDASPEED"}, {"RALLIART", "RALLIART"}};
    for (const auto& k : kTuners)
        if (t == k.key) return {k.name, "TUNING SHOP", std::string("Works tuning parts from ") + k.name + " for your car.", 3};
    return {"", "", "", 0};
}

void split_two_words(const char* s, std::string& l1, std::string& l2) {
    std::string t = s ? s : "";
    size_t sp = t.find(' ');
    if (sp == std::string::npos) { l1 = t; l2.clear(); }
    else { l1 = t.substr(0, sp); l2 = t.substr(sp + 1); }
}

void maker_main(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.0f, v.maker->name, "MAIN");
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);

    // Authentic GT1 Dealer Hub (dealer_original.jpg): 4 (or 3) large hollow amber vector circles across the upper band
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u;
    float R = 122 * u, cy = 332 * u;
    float span = x1 - x0 - 2 * R;
    int shown = -1;
    for (int i = 0; i < nb; i++) {
        Choice ch = choice_of(v, v.page.links[i].to);
        bool sel = cur == i;
        if (sel) shown = i;
        float cx = nb <= 1 ? (x0 + x1) * 0.5f : (x0 + R + (float)i * span / (float)(nb - 1));
        std::string l1, l2;
        split_two_words(ch.label, l1, l2);
        gt1_circle_btn(c, cx, cy, R, l1, l2, sel);
    }

    // Lower band: crisp monochrome/clean maker emblem & wordmark on pure black + GT_AMBER description box
    float by0 = 560 * u, by1 = 876 * u, mid = x0 + 700 * u;
    c.rect(x0, by0, mid - 36 * u, by1, GT_BLACK, GT_BLACK);
    c.box_line(x0, by0, mid - 36 * u, by1, 1.6f * u, rgba(72, 72, 72));
    if (const char* lg = logo_of(v)) {
        c.layer();
        c.logo(lg, x0 + 132 * u, (by0 + by1) * 0.5f, 156 * u);
        c.layer();
    }
    float tx = x0 + 242 * u, mw = (mid - 36 * u) - tx - 32 * u;
    c.tracked_text(std::string("AUTHORIZED DEALER  ·  ") + fe_upper(v.maker->country), tx, by0 + 88 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    c.text(v.maker->name, tx, by0 + 154 * u, fit(c, v.maker->name, 52 * u, mw, 1), WHITE, WHITE, -1, 1);
    c.line(tx, by0 + 194 * u, mid - 72 * u, by0 + 194 * u, 1.5f * u, GT_RULE);
    c.text(nb == 4 ? "Factory Showroom  ·  Used Cars  ·  Special Model  ·  Works Tuner"
                   : "Factory Showroom  ·  Tuning Parts  ·  Trade-In",
           tx, by0 + 232 * u, fit(c, "Factory Showroom  ·  Used Cars  ·  Special Model  ·  Works Tuner", 17 * u, mw, 1), GT_SILVER, GT_SILVER, -1, 1);

    // Right amber-framed info panel for the highlighted circle
    c.rect(mid, by0, x1, by1, GT_BLACK, GT_BLACK);
    c.box_line(mid, by0, x1, by1, 1.8f * u, GT_AMBER);
    c.rect(mid, by0, mid + 6 * u, by1, GT_AMBER, GT_AMBER);
    if (shown >= 0 && shown < nb) {
        Choice ch = choice_of(v, v.page.links[shown].to);
        c.tracked_text(ch.kicker, mid + 36 * u, by0 + 48 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
        c.text(ch.label, mid + 36 * u, by0 + 100 * u, fit(c, ch.label, 36 * u, x1 - mid - 72 * u, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        c.line(mid + 36 * u, by0 + 136 * u, x1 - 36 * u, by0 + 136 * u, 1.4f * u, GT_AMBER_DIM);
        float ly = by0 + 182 * u;
        for (const std::string& l : fe_wrap(ch.desc, 22 * u, x1 - mid - 72 * u)) {
            c.text(l, mid + 36 * u, ly, 22 * u, GT_RULE, GT_RULE, -1, 1);
            ly += 38 * u;
        }
    } else {
        c.tracked_text("DEALER MENU", mid + 36 * u, by0 + 48 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
        c.text("Select a department above, or use the navigation rail on the left.", mid + 36 * u, by0 + 116 * u, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
    }
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// ---- the new car line-up (mazda-new.png) ------------------------------------------

void lineup(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.0f, v.maker->name, "NEW CAR");
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);
    uint32_t credits = mem_r32(CREDITS);
    struct Slot { int link; FeGtCar car; };
    std::vector<Slot> cars;
    int page_link = -1;
    for (int i = 0; i < nb; i++) {
        const std::string& to = v.page.links[i].to;
        if (to.size() == 7 && to.compare(0, 2, "CC") == 0) {
            std::string code = to.substr(2);
            for (char& ch : code) ch = (char)std::tolower((unsigned char)ch);
            cars.push_back({i, fe_gt_car(fe_gt_car_id(code))});
        } else if (to.find("-NEW") != std::string::npos) page_link = i;
    }

    float gx0 = c.X0 + 276 * u, gx1 = c.X0 + 1296 * u, gy0 = 248 * u, gap = 20 * u;
    bool one_col = cars.size() <= 4;
    float cw = one_col ? gx1 - gx0 : (gx1 - gx0 - gap) / 2, ch = 148 * u;

    // Authentic GT1 "LINE UP (1)" header + amber-framed "Next ->" tab (mazda-new.png)
    float lw = c.tracked_text("LINE  UP", gx0 + 140 * u, 182 * u, 48 * u, 4.0f * u, GT_RULE, GT_RULE, -1, 1);
    if (page_link >= 0) {
        float dcx = gx0 + 140 * u + lw + 46 * u, dcy = 182 * u;
        c.disc(dcx, dcy, 24 * u, GT_RULE, GT_RULE);
        c.text(v.sub == 1 ? "1" : "2", dcx, dcy, 28 * u, GT_BLACK, GT_BLACK, 0, 1);

        bool sel = cur == page_link;
        float px1 = gx1, px0 = px1 - 196 * u, py0 = 154 * u, py1 = 210 * u;
        c.rrect(px0, py0, px1, py1, 8 * u, sel ? rgba(78, 22, 12) : GT_BLACK, sel ? rgba(78, 22, 12) : GT_BLACK);
        c.rrect_line(px0, py0, px1, py1, 8 * u, (sel ? 2.6f : 1.8f) * u, sel ? GT_AMBER_HI : GT_AMBER);
        uint32_t tc = sel ? GT_AMBER_HI : GT_AMBER;
        if (v.sub == 1) {
            c.text("Next", px0 + 34 * u, 182 * u, 26 * u, tc, tc, -1, 0);
            float ax = px1 - 36 * u, ay = 182 * u;
            c.rect(ax - 16 * u, ay - 5 * u, ax, ay + 5 * u, tc, tc);
            c.quad(ax + 14 * u, ay, ax - 2 * u, ay - 13 * u, ax - 2 * u, ay + 13 * u, ax + 14 * u, ay, tc, tc);
        } else {
            c.text("Prev", px1 - 34 * u, 182 * u, 26 * u, tc, tc, 1, 0);
            float ax = px0 + 36 * u, ay = 182 * u;
            c.rect(ax, ay - 5 * u, ax + 16 * u, ay + 5 * u, tc, tc);
            c.quad(ax - 14 * u, ay, ax + 2 * u, ay + 13 * u, ax + 2 * u, ay - 13 * u, ax - 14 * u, ay, tc, tc);
        }
    }

    const FeGtCar* shown = nullptr;
    for (size_t k = 0; k < cars.size(); k++) {
        const Slot& s = cars[k];
        int col = (int)k / 4, row = (int)k % 4;
        if (one_col) { col = 0; row = (int)k; }
        float x0 = gx0 + col * (cw + gap), y0 = gy0 + row * (ch + gap), x1 = x0 + cw, y1 = y0 + ch;
        bool sel = cur == s.link;
        if (sel) shown = &s.car;

        // Authentic GT1 warm ochre-gold car plate with dark charcoal thumbnail window & black typography
        uint32_t plate = sel ? rgba(238, 164, 16) : rgba(196, 126, 0);
        c.rect(x0, y0, x1, y1, plate, plate);
        if (sel) {
            c.box_line(x0 - 4 * u, y0 - 4 * u, x1 + 4 * u, y1 + 4 * u, 2.6f * u, WHITE);
        } else {
            c.box_line(x0, y0, x1, y1, 1.4f * u, rgba(120, 76, 0));
        }

        float th = ch - 24 * u, tw = th * 1.48f, tx0 = x0 + 12 * u, ty0 = y0 + 12 * u;
        c.rect(tx0, ty0, tx0 + tw, ty0 + th, rgba(62, 62, 62), rgba(48, 48, 48));
        c.box_line(tx0, ty0, tx0 + tw, ty0 + th, 1.5f * u, GT_BLACK);
        if (s.car.ok && s.car.code.size() == 5) {
            c.layer();
            float pw = tw - 10 * u, ph = pw * 264.0f / 560.0f, px = tx0 + 5 * u, py = ty0 + (th - ph) * 0.5f + 4 * u;
            c.image("car_" + s.car.code, px, py, px + pw, py + ph);
        } else {
            const Link& L = v.page.links[s.link];
            const float skip[4] = {-1e4f, -1e4f, 1e4f, 1e4f};
            c.sprite((L.x0 + 5) * 0.5f, (L.y0 + 5) * 0.5f, (L.x0 + 63) * 0.5f, (L.y1 - 5) * 0.5f, tx0, ty0, tx0 + tw, ty0 + th, -1, true, skip);
        }
        c.layer();
        float tx = tx0 + tw + 18 * u, room = x1 - tx - 16 * u;
        if (s.car.ok) {
            std::vector<std::string> nlines = !one_col && c.text_w(s.car.name, 22 * u, 1) > room
                                                  ? fe_wrap(s.car.name, 21 * u, room)
                                                  : std::vector<std::string>{s.car.name};
            if (nlines.size() <= 1) {
                c.text(s.car.name, tx, y0 + 34 * u, fit(c, s.car.name, 26 * u, room, 1), GT_BLACK, GT_BLACK, -1, 1);
                c.text(s.car.grade, tx, y0 + 72 * u, fit(c, s.car.grade, 19 * u, room, 1), GT_BLACK, GT_BLACK, -1, 1);
            } else {
                if (nlines.size() > 2) {
                    for (size_t m = 2; m < nlines.size(); m++) nlines[1] += " " + nlines[m];
                    nlines.resize(2);
                }
                c.text(nlines[0], tx, y0 + 28 * u, fit(c, nlines[0], 21 * u, room, 1), GT_BLACK, GT_BLACK, -1, 1);
                c.text(nlines[1], tx, y0 + 52 * u, fit(c, nlines[1], 21 * u, room, 1), GT_BLACK, GT_BLACK, -1, 1);
                if (!s.car.grade.empty())
                    c.text(s.car.grade, tx, y0 + 80 * u, fit(c, s.car.grade, 16 * u, room, 1), GT_BLACK, GT_BLACK, -1, 1);
            }
            // Black 'Cr' coin disc + black tabular price (matching mazda-new.png!)
            float crx = tx + 15 * u, cry = y0 + 116 * u;
            c.disc(crx, cry, 15 * u, GT_BLACK, GT_BLACK);
            c.text("Cr", crx, cry, 15 * u, plate, plate, 0, 0);
            bool can = credits >= s.car.price;
            uint32_t pc = can ? GT_BLACK : rgba(128, 8, 8);
            std::string pstr = thousands(s.car.price);
            c.text(pstr, crx + 22 * u, cry, fit(c, pstr, 24 * u, std::max(60.0f * u, x1 - (crx + 22 * u) - 12 * u), 1), pc, pc, -1, 1);
        }
    }

    // Right column: pure #000000 GT_AMBER-framed technical spec panel
    float px0 = gx1 + 36 * u, px1 = c.X1 - 88 * u, py0 = 248 * u, py1 = 900 * u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER);
    float tx = px0 + 32 * u, w = px1 - px0 - 64 * u;
    if (const char* lg = logo_of(v)) {
        c.layer();
        c.logo(lg, px1 - 66 * u, py0 + 68 * u, 68 * u);
    }
    c.layer();
    c.tracked_text(v.maker->name, tx, py0 + 48 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    c.text(std::to_string(cars.size()) + (cars.size() == 1 ? " MODEL" : " MODELS"), tx, py0 + 82 * u, 16 * u, GT_SILVER, GT_SILVER, -1, 1);
    c.line(tx, py0 + 116 * u, px1 - 32 * u, py0 + 116 * u, 1.4f * u, GT_AMBER_DIM);
    if (shown && shown->ok) {
        static const char* kDrv[4] = {"FR", "FF", "4WD", "MR"};
        float y = py0 + 168 * u;
        for (const std::string& l : fe_wrap(shown->name, 32 * u, w)) {
            c.text(l, tx, y, 32 * u, WHITE, WHITE, -1, 1);
            y += 42 * u;
        }
        c.text(shown->grade, tx, y + 4 * u, fit(c, shown->grade, 21 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        float sy = py1 - 320 * u;
        c.stat(tx, px1 - 32 * u, sy, "PRICE", thousands(shown->price) + " Cr.", 24 * u);
        c.stat(tx, px1 - 32 * u, sy + 56 * u, "DRIVETRAIN", (shown->drive >= 0 && shown->drive < 4) ? kDrv[shown->drive] : "-", 22 * u);
        c.stat(tx, px1 - 32 * u, sy + 112 * u, "POWER", std::to_string(hp_of(shown->ps)) + " HP", 22 * u);
        c.stat(tx, px1 - 32 * u, sy + 168 * u, "WEIGHT", thousands((uint32_t)lb_of(shown->kg)) + " lb", 22 * u);
        bool can = credits >= shown->price;
        c.text(can ? "AVAILABLE FOR PURCHASE" : "INSUFFICIENT CREDITS", tx, sy + 236 * u, 17 * u,
               can ? GREEN : RED_SOFT, can ? GREEN : RED_SOFT, -1, 1);
    } else {
        float y = py0 + 176 * u;
        for (const std::string& l : fe_wrap("Select a vehicle plate to inspect specifications, paint colors, and showroom notes.", 20 * u, w)) {
            c.text(l, tx, y, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
            y += 34 * u;
        }
    }
    c.footer({{2, "Move"}, {0, "Showroom"}, {1, "Back"}});
}

// ---- a car: new, used or the special model (used_car_original.jpg) -----------------

struct InfoStrings { std::string colour, price, drive, hp, lb; };
InfoStrings info_strings() {
    InfoStrings r;
    for (const TextRow& t : text_rows(90, 80, 640, 400)) {
        std::string s = row_text(t);
        if (s.empty()) continue;
        if (t.y < 130) r.colour = s;
        else if (s.compare(0, 6, "PRICE:") == 0) r.price = digits(s.substr(6));
        else if (s.compare(0, 10, "DRIVETRAIN") == 0) { r.drive = s.substr(10); r.drive.erase(0, r.drive.find_first_not_of(' ')); }
        else if (s.size() > 2 && s.substr(s.size() - 2) == "HP") r.hp = digits(s);
        else if (s.size() > 2 && s.substr(s.size() - 2) == "lb") r.lb = digits(s);
    }
    return r;
}

void car_info(FeCanvas& c, const View& v) {
    float u = c.u;
    static const char* kTitle[3] = {"NEW / INFORMATION", "USED / INFORMATION", "SPECIAL MODEL"};
    gt_frame(c, "fe_garage", 0.0f, v.maker ? v.maker->name : "DEALER", kTitle[v.sub]);
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    FeGtCar car = fe_gt_car(info_car());
    InfoStrings is = info_strings();
    uint32_t credits = mem_r32(CREDITS);

    // Top showroom bar: paint color name + solid GT1 amber CHANGE COLOR button (mazda-new-info.png / used_car_original.jpg)
    int i_col = link_index(v.page, "CARINFO_COLOR_NEXT");
    float lx = c.X0 + 286 * u;
    if (!is.colour.empty()) {
        c.tracked_text(fe_upper(is.colour), lx, 178 * u, 24 * u, 1.8f * u, GT_RULE, GT_RULE, -1, 1);
    }
    if (i_col >= 0) {
        bool csel = cur == i_col;
        float bx0 = lx, by0 = 208 * u, bx1 = bx0 + 236 * u, by1 = by0 + 44 * u;
        c.rrect(bx0, by0, bx1, by1, 5 * u, csel ? GT_AMBER_HI : GT_AMBER, csel ? GT_AMBER_HI : GT_AMBER);
        if (csel) c.rrect_line(bx0 - 4 * u, by0 - 4 * u, bx1 + 4 * u, by1 + 4 * u, 7 * u, 2.2f * u, WHITE);
        c.tracked_text("CHANGE COLOR", (bx0 + bx1) * 0.5f, (by0 + by1) * 0.5f, 17 * u, 1.4f * u, GT_BLACK, GT_BLACK, 0, 1);
    }

    // Car model header on top-right of showroom
    if (car.ok) {
        float rx = c.X1 - 96 * u;
        if (car.logo) {
            c.layer();
            c.logo(car.logo, rx - 34 * u, 186 * u, 64 * u);
            c.layer();
            rx -= 84 * u;
        }
        c.text(car.name, rx, 172 * u, fit(c, car.name, 40 * u, 720 * u, 1), WHITE, WHITE, 1, 1);
        if (!car.grade.empty()) c.text(car.grade, rx, 214 * u, fit(c, car.grade, 22 * u, 720 * u, 1), GT_AMBER_HI, GT_AMBER_HI, 1, 1);
    }

    // Pure #000000 3D showroom turntable
    float sx0 = 96, sy0 = 34, sx1 = 300, sy1 = 132, k = 4.3f * u;
    float cx = c.X0 + 980 * u, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, dy0 = 262 * u;
    int i_sel = link_index(v.page, "CAR_SELECT");
    if (i_sel >= 0 && cur == i_sel) {
        c.ring(cx, dy0 + dh * 0.78f, dw * 0.36f, 2.0f * u, GT_AMBER_HI);
    }
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();

    // Previous / Next orange GT1 vector triangles (used cars)
    int i_prev = link_index(v.page, "CARINFO_PREV"), i_next = link_index(v.page, "CARINFO_NEXT");
    auto tri_btn = [&](float ax, float ay, int dir, bool sel) {
        float r = 34 * u;
        c.disc(ax, ay, r, sel ? rgba(78, 22, 12) : GT_BLACK, sel ? rgba(78, 22, 12) : GT_BLACK);
        c.ring(ax, ay, r, (sel ? 3.2f : 2.2f) * u, sel ? GT_AMBER_HI : GT_AMBER);
        uint32_t col = sel ? GT_AMBER_HI : rgba(232, 108, 12);
        c.quad(ax + dir * 13 * u, ay, ax - dir * 8 * u, ay - 15 * u, ax - dir * 8 * u, ay + 15 * u, ax + dir * 13 * u, ay, col, col);
    };
    if (i_prev >= 0) tri_btn(cx - dw * 0.5f - 28 * u, dy0 + dh * 0.52f, -1, cur == i_prev);
    if (i_next >= 0) tri_btn(cx + dw * 0.5f + 28 * u, dy0 + dh * 0.52f, 1, cur == i_next);

    // Bottom-left GT1 showroom telemetry block (used_car_original.jpg: yellow-gold PRICE + bold silver DRIVETRAIN / HP / lb)
    uint32_t price = !is.price.empty() ? (uint32_t)std::strtoul(is.price.c_str(), nullptr, 10) : car.price;
    g_info_price = price;
    std::string hp = !is.hp.empty() ? is.hp : car.ok ? std::to_string(hp_of(car.ps)) : "";
    std::string lb = !is.lb.empty() ? thousands((uint32_t)std::strtoul(is.lb.c_str(), nullptr, 10))
                                    : car.ok ? thousands((uint32_t)lb_of(car.kg)) : "";
    static const char* kDrv[4] = {"FR", "FF", "4WD", "MR"};
    std::string drv = !is.drive.empty() ? is.drive : (car.ok && car.drive >= 0 && car.drive < 4 ? kDrv[car.drive] : "");

    bool can = credits >= price;
    float ty = 708 * u;
    c.tracked_text("PRICE:", lx, ty, 26 * u, 1.8f * u, GT_CREDITS, GT_CREDITS, -1, 1);
    c.tracked_text(thousands(price), lx + 148 * u, ty, 30 * u, 1.8f * u, can ? GT_CREDITS : RED_SOFT, can ? GT_CREDITS : RED_SOFT, -1, 1);
    c.text("DRIVETRAIN  " + drv, lx, ty + 56 * u, 32 * u, GT_RULE, GT_RULE, -1, 1);
    if (!hp.empty()) c.text(hp + "HP", lx, ty + 106 * u, 32 * u, GT_RULE, GT_RULE, -1, 1);
    if (!lb.empty()) c.text(lb + "lb", lx, ty + 156 * u, 32 * u, GT_RULE, GT_RULE, -1, 1);

    // Bottom-right authentic GT1 hollow amber vector circles: SPEC, INFO, and larger BUY (used_car_original.jpg!)
    int i_buy = button_link(v, "CARINFO_BUY"), i_spec = button_link(v, "CARINFO_SPEC"), i_more = button_link(v, "CARINFO_MORE");
    float buy_cx = c.X1 - 196 * u, buy_cy = 812 * u, buy_r = 92 * u;
    float sub_r = 66 * u, info_cx = buy_cx - buy_r - sub_r - 32 * u, spec_cx = info_cx - 2 * sub_r - 28 * u, sub_cy = 832 * u;
    if (i_more < 0) spec_cx = info_cx;
    if (i_spec >= 0) gt1_circle_btn(c, spec_cx, sub_cy, sub_r, "SPEC", "", cur == i_spec);
    if (i_more >= 0) gt1_circle_btn(c, info_cx, sub_cy, sub_r, "INFO", "", cur == i_more);
    if (i_buy >= 0) {
        gt1_circle_btn(c, buy_cx, buy_cy, buy_r, "BUY", "", cur == i_buy, !can);
        std::string note = can ? ("AFTER: " + thousands(credits - price) + " Cr.") : "INSUFFICIENT CREDITS";
        c.text(note, buy_cx, buy_cy - buy_r - 24 * u, 16 * u, can ? GT_SILVER : RED_SOFT, can ? GT_SILVER : RED_SOFT, 0, 1);
    }

    if (gt_testdrive_open()) gt_testdrive_draw(c);
    else if (car.ok) c.footer({{2, "Move"}, {0, "Select"}, {5, "Test Drive"}, {1, "Back"}});
    else c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// ---- a car's description (INFO) -----------------------------------------------------

void car_desc(FeCanvas& c, const View& v) {
    float u = c.u;
    const CarText* t = car_text(v.page.name);
    FeGtCar car = fe_gt_car(info_car());
    std::string title = t && !t->title.empty() ? t->title : car.ok ? car.name : "INFORMATION";
    gt_frame(c, "fe_garage", 0.0f, crumb(v, "INFORMATION"), fe_upper(title));
    gt_rail(c, 0, false);

    float sx0 = 110, sy0 = 36, sx1 = 260, sy1 = 108, k = 3.6f * u;
    float dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, cx = c.X0 + 680 * u, dy0 = 186 * u;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();

    float px0 = c.X0 + 1180 * u, px1 = c.X1 - 88 * u, py0 = 166 * u, py1 = 468 * u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER);
    float tx = px0 + 32 * u, w = px1 - px0 - 64 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, px1 - 62 * u, py0 + 58 * u, 56 * u);
    }
    c.layer();
    c.tracked_text(v.maker ? v.maker->name : "SPECIFICATIONS", tx, py0 + 38 * u, 15 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    if (car.ok) {
        c.text(car.name, tx, py0 + 84 * u, fit(c, car.name, 30 * u, w - 76 * u, 1), WHITE, WHITE, -1, 1);
        c.text(car.grade, tx, py0 + 120 * u, fit(c, car.grade, 19 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        c.stat(tx, px1 - 32 * u, py0 + 170 * u, "POWER", std::to_string(hp_of(car.ps)) + " HP", 20 * u);
        c.stat(tx, px1 - 32 * u, py0 + 214 * u, "WEIGHT", thousands((uint32_t)lb_of(car.kg)) + " lb", 20 * u);
        c.stat(tx, px1 - 32 * u, py0 + 258 * u, "NEW PRICE", thousands(car.price) + " Cr.", 20 * u);
    }

    // Two-column editorial notes box framed in GT_AMBER (above bottom status rule y=954*u)
    float bx0 = c.X0 + 286 * u, bx1 = c.X1 - 88 * u, by0 = 492 * u, by1 = 924 * u;
    c.rect(bx0, by0, bx1, by1, GT_BLACK, GT_BLACK);
    c.box_line(bx0, by0, bx1, by1, 1.8f * u, GT_AMBER);
    float ty0 = by0 + 36 * u;
    if (t) {
        for (const std::string& s : t->sub) {
            c.text(s, bx0 + 36 * u, ty0, 21 * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
            ty0 += 32 * u;
        }
        float gap = 52 * u, colw = (bx1 - bx0 - 72 * u - gap) / 2, room = by1 - 26 * u - ty0;
        std::vector<std::pair<std::string, bool>> lines;
        float cap = 21 * u, lh = 0;
        for (; cap > 13 * u; cap -= 1 * u) {
            lines.clear();
            for (const std::string& p : t->paras) {
                std::vector<std::string> ws = fe_wrap(p, cap, colw);
                for (size_t i = 0; i < ws.size(); i++) lines.push_back({ws[i], i + 1 == ws.size()});
            }
            lh = cap * 1.56f;
            float h = 0;
            for (const auto& l : lines) h += lh + (l.second ? lh * 0.38f : 0);
            if (h / 2 + lh <= room) break;
        }
        float total = 0;
        for (const auto& l : lines) total += lh + (l.second ? lh * 0.38f : 0);
        float y = ty0 + cap * 0.5f, x = bx0 + 36 * u, acc = 0;
        bool second = false;
        for (const auto& l : lines) {
            if (!second && acc >= total / 2 - lh * 0.5f) {
                second = true;
                x += colw + gap;
                y = ty0 + cap * 0.5f;
            }
            c.text(l.first, x, y, cap, GT_RULE, GT_RULE, -1, 1);
            float step = lh + (l.second ? lh * 0.38f : 0);
            y += step;
            acc += step;
        }
        float gx = bx0 + 36 * u + colw + gap * 0.5f;
        c.line(gx, ty0 - 6 * u, gx, by1 - 28 * u, 1.2f * u, GT_AMBER_DIM);
    }
    c.footer({{1, "Back"}});
}

// ---- used: buy or sell ---------------------------------------------------------------

void used_hub(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.0f, v.maker ? v.maker->name : "DEALER", "USED CAR");
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);

    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u, mid = (x0 + x1) * 0.5f;
    struct { const char* label; const char* kicker; const char* desc; } kItems[2] = {
        {"BUY", "PRE-OWNED LINE UP", "Browse this week's pre-owned inventory. Stock and mileage rotate every 10 days."},
        {"SELL", "TRADE-IN VALUATION", "Have the dealer appraise and buy the car you are currently driving."}};

    float R = 132 * u, cy = 368 * u;
    for (int i = 0; i < nb && i < 2; i++) {
        float cx = mid + (i == 0 ? -220 * u : 220 * u);
        gt1_circle_btn(c, cx, cy, R, kItems[i].label, "", cur == i);
    }

    float bx0 = mid - 460 * u, bx1 = mid + 460 * u, by0 = 592 * u, by1 = 848 * u;
    c.rect(bx0, by0, bx1, by1, GT_BLACK, GT_BLACK);
    c.box_line(bx0, by0, bx1, by1, 1.8f * u, GT_AMBER);
    c.rect(bx0, by0, bx0 + 6 * u, by1, GT_AMBER, GT_AMBER);
    int idx = (cur >= 0 && cur < 2) ? cur : 0;
    c.tracked_text(kItems[idx].kicker, bx0 + 40 * u, by0 + 48 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    c.text(std::string(kItems[idx].label) + " USED CAR", bx0 + 40 * u, by0 + 98 * u, 34 * u, WHITE, WHITE, -1, 1);
    c.line(bx0 + 40 * u, by0 + 134 * u, bx1 - 40 * u, by0 + 134 * u, 1.4f * u, GT_AMBER_DIM);
    float ly = by0 + 178 * u;
    for (const std::string& l : fe_wrap(kItems[idx].desc, 22 * u, bx1 - bx0 - 80 * u)) {
        c.text(l, bx0 + 40 * u, ly, 22 * u, GT_RULE, GT_RULE, -1, 1);
        ly += 36 * u;
    }
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// ---- the used car list (used_car_list_original.jpg) ---------------------------------

void used_list(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.0f, v.maker ? v.maker->name : "DEALER", "USED LINE UP");
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    uint32_t credits = mem_r32(CREDITS);
    struct Car { float y; std::string name, price; };
    std::vector<Car> rows;
    for (const TextRow& t : text_rows(-1e9f, 0, 1e9f, 392)) {
        std::string name = row_text(t, -1e9f, 440), price = digits(row_text(t, 440, 1e9f));
        if (name.empty() || price.empty() || name == "Day") continue;
        rows.push_back({t.y, name, price});
    }
    int hl = -1;
    float best = 0;
    for (const FeBox& b : fe_boxes()) {
        float w = b.x1 - b.x0, my = (b.y0 + b.y1) * 0.5f;
        if (w < 300 || b.y1 - b.y0 > 40) continue;
        for (size_t i = 0; i < rows.size(); i++)
            if (std::fabs(rows[i].y - my) < 10 && w > best) { best = w; hl = (int)i; }
    }
    bool on_list = cur == 0;

    // Authentic GT1 "LINE UP" wide-tracked silver header + ochre-bordered table + deep crimson-maroon selection bar
    float x0 = c.X0 + 276 * u, x1 = c.X0 + 1296 * u, y0 = 224 * u, y1 = 900 * u;
    c.tracked_text("LINE  UP", (x0 + x1) * 0.5f, 174 * u, 48 * u, 4.5f * u, GT_RULE, GT_RULE, 0, 1);

    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    size_t nr = std::min<size_t>(rows.size(), 14);
    float rh = nr > 0 ? std::min(58 * u, (y1 - y0) / (float)nr) : 54 * u;
    float table_y1 = nr > 0 ? y0 + rh * (float)nr : y0 + 120 * u;

    for (size_t i = 0; i < nr; i++) {
        float ry0 = y0 + (float)i * rh, ry1 = ry0 + rh;
        bool sel = (int)i == hl;
        if (sel) {
            uint32_t bg = on_list ? rgba(92, 14, 14) : rgba(48, 12, 12);
            c.rect(x0, ry0, x1, ry1, bg, bg);
        }
        if (i > 0) c.line(x0, ry0, x1, ry0, 1.3f * u, rgba(118, 118, 118));
        if (sel && on_list) c.box_line(x0 + 1 * u, ry0 + 1 * u, x1 - 1 * u, ry1 - 1 * u, 2.0f * u, GT_AMBER_HI);

        uint32_t pval = (uint32_t)std::strtoul(rows[i].price.c_str(), nullptr, 10);
        uint32_t tc = sel && on_list ? WHITE : GT_RULE;
        uint32_t pc = pval > credits ? RED_SOFT : (sel && on_list ? GT_CREDITS : GT_RULE);
        float my = (ry0 + ry1) * 0.5f;
        float pw = c.tracked_text(thousands(pval), x1 - 26 * u, my, 25 * u, 1.5f * u, pc, pc, 1, 1);
        float nroom = std::max(160.0f * u, (x1 - x0) - 52 * u - pw - 28 * u);
        c.text(rows[i].name, x0 + 26 * u, my, fit(c, rows[i].name, 25 * u, nroom, 1), tc, tc, -1, 1);
    }
    c.box_line(x0, y0, x1, table_y1, 2.2f * u, rgba(168, 138, 28));
    if (rows.empty()) c.text("No pre-owned vehicles in stock today.", x0 + 36 * u, y0 + 60 * u, 23 * u, GT_SILVER, GT_SILVER, -1, 1);

    // Right column: pure #000000 GT_AMBER-framed summary card
    float px0 = x1 + 36 * u, px1 = c.X1 - 88 * u, py0 = 224 * u, py1 = 900 * u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER);
    float tx = px0 + 32 * u, w = px1 - px0 - 64 * u;
    if (const char* lg = logo_of(v)) {
        c.layer();
        c.logo(lg, (px0 + px1) * 0.5f, py0 + 112 * u, 128 * u);
    }
    c.layer();
    c.tracked_text("PRE-OWNED LOT", tx, py0 + 224 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    c.text(std::to_string(rows.size()) + " IN STOCK", tx, py0 + 258 * u, 16 * u, GT_SILVER, GT_SILVER, -1, 1);
    c.line(tx, py0 + 288 * u, px1 - 32 * u, py0 + 288 * u, 1.4f * u, GT_AMBER_DIM);
    if (hl >= 0 && hl < (int)rows.size()) {
        uint32_t pval = (uint32_t)std::strtoul(rows[hl].price.c_str(), nullptr, 10);
        float y = py0 + 338 * u;
        for (const std::string& l : fe_wrap(rows[hl].name, 28 * u, w)) {
            c.text(l, tx, y, 28 * u, WHITE, WHITE, -1, 1);
            y += 38 * u;
        }
        c.stat(tx, px1 - 32 * u, py1 - 190 * u, "PRICE", thousands(pval) + " Cr.", 24 * u);
        bool can = credits >= pval;
        c.text(can ? "AVAILABLE FOR PURCHASE" : "INSUFFICIENT CREDITS", tx, py1 - 54 * u, 17 * u,
               can ? GREEN : RED_SOFT, can ? GREEN : RED_SOFT, -1, 1);
    }
    c.stat(tx, px1 - 32 * u, py1 - 122 * u, "YOUR CREDITS", thousands(credits) + " Cr.", 21 * u);
    c.footer({{3, "Choose"}, {0, "Inspect Car"}, {1, "Back"}});
}

// ---- specifications --------------------------------------------------------------------

void car_spec(FeCanvas& c, const View& v) {
    float u = c.u;
    FeGtCar car = fe_gt_car(info_car());
    gt_frame(c, "fe_garage", 0.0f, crumb(v, "SPECIFICATIONS"), car.ok ? car.name : "SPECIFICATIONS");
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    struct Row { std::string label, value; };
    std::vector<Row> rows;
    for (const TextRow& t : text_rows(80, 55, 640, 400)) {
        std::string l = row_text(t, -1e9f, 262), val = row_text(t, 262, 1e9f);
        if (l.empty() && val.empty()) continue;
        rows.push_back({l, val});
    }
    float x0 = c.X0 + 286 * u, x1 = c.X1 - 88 * u, y0 = 186 * u, y1 = 900 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, GT_AMBER);
    if (car.ok) {
        if (car.logo) {
            c.layer();
            c.logo(car.logo, x0 + 78 * u, y0 + 72 * u, 68 * u);
            c.layer();
        }
        c.text(car.name, x0 + 136 * u, y0 + 56 * u, fit(c, car.name, 32 * u, x1 - x0 - 172 * u, 1), WHITE, WHITE, -1, 1);
        c.text(car.grade, x0 + 138 * u, y0 + 96 * u, fit(c, car.grade, 20 * u, x1 - x0 - 174 * u, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    }
    c.line(x0 + 36 * u, y0 + 134 * u, x1 - 36 * u, y0 + 134 * u, 1.5f * u, GT_AMBER_DIM);

    float ty = y0 + 176 * u, rh = 42 * u, colw = (x1 - x0 - 116 * u) / 2;
    size_t half = (rows.size() + 1) / 2;
    for (size_t i = 0; i < rows.size(); i++) {
        float cx0 = x0 + 36 * u + (i >= half ? colw + 44 * u : 0), y = ty + (float)(i % half) * rh;
        float lw = c.text(rows[i].label, cx0, y, 18 * u, GT_SILVER, GT_SILVER, -1, 1);
        float vavail = std::max(60.0f * u, colw - lw - 20 * u);
        c.text(rows[i].value, cx0 + colw, y, fit(c, rows[i].value, 21 * u, vavail, 1), WHITE, WHITE, 1, 1);
        c.line(cx0, y + 21 * u, cx0 + colw, y + 21 * u, 1.0f * u, rgba(64, 64, 64));
    }
    int i_page = button_link(v, v.sub == 1 ? "CARSPEC_2" : "CARSPEC_1");
    if (i_page >= 0) {
        bool sel = cur == i_page;
        float bx1 = x1 - 36 * u, bx0 = bx1 - 260 * u, by0 = y1 - 82 * u, by1 = y1 - 26 * u;
        action(c, bx0, by0, bx1, by1, v.sub == 1 ? "NEXT PAGE  >" : "<  FIRST PAGE", "", sel, false);
    }
    if (i_page >= 0 || v.sub == 2)
        c.tracked_text(v.sub == 1 ? "PAGE 1 / 2" : "PAGE 2 / 2", x0 + 36 * u, y1 - 54 * u, 17 * u, 1.8f * u, GT_AMBER, GT_AMBER, -1, 1);
    c.footer({{0, "Select"}, {1, "Back"}});
}

// ---- buying (buy-confirm.png) -----------------------------------------------------------

void buy_dialog(FeCanvas& c, const View& v, bool bought, bool poor = false) {
    float u = c.u;
    FeGtCar car = fe_gt_car(info_car());
    gt_frame(c, "fe_dealer", 0.0f, crumb(v), poor ? "INSUFFICIENT CREDITS" : bought ? "PURCHASE COMPLETE" : "PURCHASE CONFIRMATION");
    int cur = v.sel;
    uint32_t credits = mem_r32(CREDITS);
    float x0 = c.X0 + 400 * u, x1 = c.X1 - 400 * u, y0 = 280 * u, y1 = 816 * u;
    uint32_t rim = poor ? RED_SOFT : GT_AMBER;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.2f * u, rim);
    c.rect(x0, y0, x0 + 6 * u, y1, rim, rim);

    float lx = x0 + 132 * u, ly = y0 + 132 * u;
    if (car.logo) {
        c.layer();
        c.logo(car.logo, lx, ly, 132 * u);
        c.layer();
    }
    float tx = lx + 128 * u, w = x1 - tx - 56 * u;
    c.tracked_text(poor ? "NOT ENOUGH CREDITS" : bought ? "DELIVERED TO GARAGE" : "WILL YOU BUY THIS CAR?", tx, y0 + 64 * u, 17 * u, 2.0f * u,
                   poor ? RED_SOFT : bought ? GREEN : GT_AMBER, poor ? RED_SOFT : bought ? GREEN : GT_AMBER, -1, 1);
    c.text(car.name, tx, y0 + 118 * u, fit(c, car.name, 40 * u, w, 1), WHITE, WHITE, -1, 1);
    c.text(car.grade, tx, y0 + 164 * u, fit(c, car.grade, 22 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.line(x0 + 48 * u, y0 + 214 * u, x1 - 48 * u, y0 + 214 * u, 1.4f * u, GT_AMBER_DIM);

    if (poor) {
        uint32_t price = g_info_price ? g_info_price : car.price;
        c.stat(tx, x1 - 56 * u, y0 + 266 * u, "PRICE", thousands(price) + " Cr.", 25 * u);
        c.stat(tx, x1 - 56 * u, y0 + 322 * u, "YOUR CREDITS", thousands(credits) + " Cr.", 22 * u);
        c.text("Earn more prize money in race events to afford this vehicle.", tx, y0 + 378 * u, 19 * u, GT_SILVER, GT_SILVER, -1, 1);
    } else if (!bought) {
        uint32_t price = g_info_price ? g_info_price : car.price;
        c.stat(tx, x1 - 56 * u, y0 + 266 * u, "PRICE", thousands(price) + " Cr.", 25 * u);
        c.stat(tx, x1 - 56 * u, y0 + 322 * u, credits >= price ? "CREDITS AFTER" : "YOUR CREDITS",
               thousands(credits >= price ? credits - price : credits) + " Cr.", 22 * u);
    } else {
        c.stat(tx, x1 - 56 * u, y0 + 272 * u, "CREDITS REMAINING", thousands(credits) + " Cr.", 25 * u);
        c.text("It is now your active car. Find it under My Home  /  Garage.", tx, y0 + 336 * u, 19 * u, GT_RULE, GT_RULE, -1, 1);
    }
    float by0 = y1 - 118 * u, by1 = y1 - 36 * u;
    if (bought || poor) {
        int i_ok = link_index(v.page, poor ? "POOR_OK" : "OK");
        action(c, x1 - 336 * u, by0, x1 - 56 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        int i_yes = link_index(v.page, "BUY_OK"), i_no = link_index(v.page, "CANCEL");
        float bw = 280 * u;
        action(c, x1 - 56 * u - 2 * bw - 24 * u, by0, x1 - 56 * u - bw - 24 * u, by1, "YES", "Purchase", i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 56 * u - bw, by0, x1 - 56 * u, by1, "NO", "Cancel", i_no >= 0 && cur == i_no, false);
    }
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

void getin_dialog(FeCanvas& c, const View& v) {
    float u = c.u;
    bool done = v.kind == K_GOTIN;
    FeGtCar car = done ? fe_gt_current_car() : fe_gt_car(info_car());
    gt_frame(c, "fe_dealer", 0.0f, crumb(v), done ? "ACTIVE CAR CHANGED" : "PURCHASE COMPLETE");
    int cur = v.sel;
    float x0 = c.X0 + 400 * u, x1 = c.X1 - 400 * u, y0 = 280 * u, y1 = 816 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.2f * u, GT_AMBER);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
    float lx = x0 + 132 * u, ly = y0 + 132 * u;
    if (car.logo) {
        c.layer();
        c.logo(car.logo, lx, ly, 132 * u);
        c.layer();
    }
    float tx = lx + 128 * u, w = x1 - tx - 56 * u;
    c.tracked_text(done ? "ACTIVE CAR SELECTED" : "DELIVERED TO GARAGE", tx, y0 + 64 * u, 17 * u, 2.0f * u, GREEN, GREEN, -1, 1);
    c.text(car.name, tx, y0 + 118 * u, fit(c, car.name, 40 * u, w, 1), WHITE, WHITE, -1, 1);
    c.text(car.grade, tx, y0 + 164 * u, fit(c, car.grade, 22 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.line(x0 + 48 * u, y0 + 214 * u, x1 - 48 * u, y0 + 214 * u, 1.4f * u, GT_AMBER_DIM);
    c.stat(tx, x1 - 56 * u, y0 + 266 * u, "CREDITS REMAINING", thousands(mem_r32(CREDITS)) + " Cr.", 25 * u);
    c.text(done ? "You are now driving this car." : "Change into this car now?", tx, y0 + 332 * u, 20 * u,
           done ? GT_RULE : GT_AMBER_HI, done ? GT_RULE : GT_AMBER_HI, -1, 1);
    float by0 = y1 - 118 * u, by1 = y1 - 36 * u, bw = 280 * u;
    if (done) {
        int i_ok = link_index(v.page, "OK");
        action(c, x1 - 56 * u - bw, by0, x1 - 56 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        int i_yes = link_index(v.page, "BUY_CHANGE_OK"), i_no = link_index(v.page, "CANCEL");
        action(c, x1 - 56 * u - 2 * bw - 24 * u, by0, x1 - 56 * u - bw - 24 * u, by1, "YES", "Drive it now", i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 56 * u - bw, by0, x1 - 56 * u, by1, "NO", "Keep current car", i_no >= 0 && cur == i_no, false);
    }
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// ---- tuning shops -------------------------------------------------------------------------

const char* shop_name(const View& v) {
    for (const Tuner& t : kTuners)
        if (v.shop == t.key) return t.name;
    return "TUNE UP";
}
std::string shop_crumb(const View& v, const char* where = nullptr) {
    std::string s = crumb(v);
    if (v.shop != (v.maker ? v.maker->key : "")) s += std::string("  /  ") + shop_name(v);
    if (where) s += std::string("  /  ") + where;
    return s;
}

// The car the parts are for: purist GT1 amber-wireframe machine fitment block.
void your_car(FeCanvas& c, float x0, float y0, float x1, float y1) {
    float u = c.u;
    FeGtCar car = fe_gt_current_car();
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 1.8f * u, GT_AMBER_DIM);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
    c.tracked_text("CURRENT MACHINE", x0 + 32 * u, y0 + 36 * u, 15 * u, 2.2f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.rect(x0 + 32 * u, y0 + 58 * u, x1 - 30 * u, y0 + 59.5f * u, rgba(224, 146, 0, 85), rgba(224, 146, 0, 85));

    float my = y0 + (y1 - y0 + 58 * u) * 0.5f, tx = x0 + 32 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, tx + 28 * u, my, 50 * u);
        c.layer();
        tx += 76 * u;
    }
    if (car.ok) {
        std::string nm = fe_upper(car.name);
        c.text(nm, tx, my - 14 * u, fit(c, nm, 25 * u, x1 - tx - 28 * u, 1), WHITE, WHITE, -1, 1);
        c.text(fe_upper(car.grade), tx, my + 20 * u, fit(c, fe_upper(car.grade), 17 * u, x1 - tx - 28 * u, 1), GT_SILVER, GT_SILVER, -1, 1);
    } else {
        c.text("NO CAR IN GARAGE", tx, my, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
    }
}

// Purist High-Res GT1 Tune Shop Hub (mazdaspeed.slt):
// pure black canvas, custom oblique works-tuner logotype + wide-tracked PARTS LINE UP,
// 4x2 grid of crisp amber-outlined rounded squares on pure black with upright bold
// Helvetica category labels below each frame, and a clean right-hand technical spec frame.
void shop_hub(FeCanvas& c, const View& v) {
    float u = c.u;
    bool tuner = v.shop != v.maker->key;
    std::string sname = tuner ? shop_name(v) : "TUNE UP";
    gt_frame(c, "fe_workshop", 0.25f, crumb(v), sname);
    int cur = v.sel;
    gt_rail(c, v.rail, true);

    float gx0 = c.X0 + 256 * u, gx1 = c.X0 + 1284 * u;
    // Top logotype header matching mazdaspeed.slt: bold oblique works-tuner mark + wide-tracked PARTS LINE UP
    c.tracked_text(fe_upper(sname), gx0, 158 * u, 50 * u, 2.5f * u, GT_RULE, rgba(192, 192, 196), -1, 0);
    float plw = c.tracked_text("PARTS LINE UP", gx0, 214 * u, 21 * u, 6.5f * u, GT_SILVER, GT_SILVER, -1, 1);
    c.rect(gx0 + plw + 24 * u, 213 * u, gx1, 215 * u, GT_AMBER_DIM, GT_AMBER_DIM);

    float gap_x = 36 * u, cw = (gx1 - gx0 - 3 * gap_x) / 4.0f;   // 230 * u square vector frames
    float y0 = 254 * u, row_step = cw + 92 * u;
    int shown = -1;
    for (int i = 0; i < own_links(v); i++) {
        std::string t = v.page.links[i].to;
        t = t.substr(0, t.find('.'));
        if (t.compare(0, v.shop.size() + 1, v.shop + "-") != 0) continue;
        int cat = category_of(t.substr(v.shop.size() + 1));
        if (cat < 0) continue;
        int col = cat % 4, row = cat / 4;
        float a = gx0 + col * (cw + gap_x), b = y0 + row * row_step;
        bool sel = cur == i;
        if (sel) shown = cat;

        float rad = 22 * u;
        if (sel) {
            c.rrect(a, b, a + cw, b + cw, rad, GT_AMBER_BG, rgba(16, 9, 0, 235));
            c.rrect_line(a - 5 * u, b - 5 * u, a + cw + 5 * u, b + cw + 5 * u, rad + 4 * u, 1.6f * u, rgba(255, 186, 32, 130));
            c.rrect_line(a, b, a + cw, b + cw, rad, 5.0f * u, GT_AMBER_HI);
        } else {
            c.rrect(a, b, a + cw, b + cw, rad, GT_BLACK, GT_BLACK);
            c.rrect_line(a, b, a + cw, b + cw, rad, 3.8f * u, GT_AMBER);
        }

        // High-res vector part illustration centred directly on pure black (no grey circle!)
        float ix = a + cw * 0.5f, iy = b + cw * 0.5f, pad = 22 * u;
        c.image(category_tile(cat), a + pad, b + pad, a + cw - pad, b + cw - pad, sel ? WHITE : rgba(214, 216, 220));
        c.layer();

        // Upright bold Helvetica label centred directly below the amber square
        uint32_t lc = sel ? GT_AMBER_HI : GT_RULE;
        c.text(kCats[cat].name, ix, b + cw + 32 * u, fit(c, kCats[cat].name, 22 * u, cw + 16 * u, 1), lc, lc, 0, 1);
    }

    // Right column: purist GT1 amber-wireframe technical specification & machine fitment boxes
    float px0 = gx1 + 48 * u, px1 = c.X1 - 88 * u, py0 = 254 * u, py1 = 636 * u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER_DIM);
    c.rect(px0, py0, px0 + 6 * u, py1, GT_AMBER, GT_AMBER);

    float tx = px0 + 34 * u, w = px1 - px0 - 68 * u;
    c.tracked_text(tuner ? "WORKS TUNER" : "TUNING PARTS", tx, py0 + 40 * u, 15 * u, 2.2f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.text(fe_upper(sname), tx, py0 + 88 * u, fit(c, fe_upper(sname), 34 * u, w, 0), GT_RULE, GT_RULE, -1, 0);
    c.rect(tx, py0 + 124 * u, px1 - 30 * u, py0 + 126 * u, GT_AMBER, GT_AMBER);

    if (shown >= 0) {
        c.text(kCats[shown].name, tx, py0 + 168 * u, 26 * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        float y = py0 + 216 * u;
        for (const std::string& l : fe_wrap(kCats[shown].desc, 20 * u, w)) {
            c.text(l, tx, y, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
            y += 33 * u;
        }
    } else {
        float y = py0 + 174 * u;
        for (const std::string& l : fe_wrap("Select a parts category to inspect and fit components.", 20 * u, w)) {
            c.text(l, tx, y, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
            y += 33 * u;
        }
    }

    your_car(c, px0, 668 * u, px1, 884 * u);
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// Authentic GT1 category parts page (mazdaspeed-brake.png):
// top rounded-square amber category badge + oblique works-tuner logotype + PARTS LINE UP,
// faint dark watermark of the category part behind hollow amber rounded-square checkboxes.
void shop_category(FeCanvas& c, const View& v) {
    float u = c.u;
    const Category& cat = kCats[v.sub];
    gt_frame(c, "fe_workshop", 0.0f, v.maker ? v.maker->name : "DEALER", std::string(shop_name(v)) + " / " + cat.name);
    int cur = v.sel;
    gt_rail(c, v.rail, true);

    float x0 = c.X0 + 276 * u, x1 = c.X0 + 1236 * u;
    // Top category icon badge + oblique tuner logotype + PARTS LINE UP
    float ibx = x0, iby = 136 * u, ibs = 124 * u;
    c.rrect(ibx, iby, ibx + ibs, iby + ibs, 16 * u, GT_BLACK, GT_BLACK);
    c.rrect_line(ibx, iby, ibx + ibs, iby + ibs, 16 * u, 3.2f * u, GT_AMBER);
    c.image(category_tile(v.sub), ibx + 14 * u, iby + 14 * u, ibx + ibs - 14 * u, iby + ibs - 14 * u, GT_RULE);
    c.layer();
    c.text(cat.name, ibx + ibs * 0.5f, iby + ibs + 22 * u, fit(c, cat.name, 18 * u, ibs + 24 * u, 1), GT_RULE, GT_RULE, 0, 1);

    float hx = ibx + ibs + 34 * u;
    c.tracked_text(fe_upper(shop_name(v)), hx, 184 * u, 50 * u, 2.5f * u, GT_RULE, rgba(192, 192, 196), -1, 0);
    float plw = c.tracked_text("PARTS LINE UP", hx, 240 * u, 21 * u, 6.0f * u, GT_SILVER, GT_SILVER, -1, 1);
    c.rect(hx + plw + 24 * u, 239 * u, x1, 241 * u, GT_AMBER_DIM, GT_AMBER_DIM);

    // Subtle dark watermark of the category component behind the list (mazdaspeed-brake.png)
    float wcx = (x0 + x1) * 0.5f, wcy = 600 * u, wr = 220 * u;
    c.image(category_tile(v.sub), wcx - wr, wcy - wr, wcx + wr, wcy + wr, rgba(255, 255, 255, 34));
    c.layer();

    int shown = -1;
    std::vector<std::pair<int, const Part*>> items;
    for (int i = 0; i < own_links(v); i++) {
        std::string id = part_target(v.shop, v.page.links[i].to);
        if (!id.empty()) items.push_back({i, part_of(id)});
    }
    float rh = items.size() > 4 ? 86 * u : 102 * u, gap = 16 * u, y = 322 * u;
    for (auto& it : items) {
        bool sel = cur == it.first;
        if (sel) shown = (int)(&it - &items[0]);
        if (sel) {
            c.rect(x0, y, x1, y + rh, rgba(64, 20, 10, 220), rgba(40, 12, 6, 220));
            c.box_line(x0, y, x1, y + rh, 2.0f * u, GT_AMBER_HI);
        } else {
            c.rect(x0, y, x1, y + rh, rgba(0, 0, 0, 175), rgba(0, 0, 0, 175));
            c.box_line(x0, y, x1, y + rh, 1.2f * u, rgba(72, 72, 72));
        }
        // Authentic GT1 hollow amber rounded-square checkbox (mazdaspeed-brake.png)
        float sq = 38 * u, sx = x0 + 24 * u, sy = y + (rh - sq) * 0.5f;
        if (sel) c.rrect(sx + 6 * u, sy + 6 * u, sx + sq - 6 * u, sy + sq - 6 * u, 3 * u, GT_AMBER_HI, GT_AMBER_HI);
        c.rrect_line(sx, sy, sx + sq, sy + sq, 6 * u, (sel ? 3.8f : 3.2f) * u, sel ? GT_AMBER_HI : GT_AMBER);

        uint32_t tc = sel ? GT_AMBER_HI : GT_RULE;
        c.tracked_text(fe_upper(it.second->name), sx + sq + 24 * u, y + rh * 0.38f, 26 * u, 1.2f * u, tc, tc, -1, 1);
        std::string kind = *it.second->variant
                               ? (it.second->variant[0] == 'S' && it.second->variant[1] == 't' ? "MULTI-STAGE TUNING" : "MULTIPLE COMPOUNDS / SPECS")
                               : "SINGLE SPECIFICATION";
        c.tracked_text(kind, sx + sq + 26 * u, y + rh * 0.72f, 14 * u, 1.8f * u, sel ? GT_RULE : GT_GREY, sel ? GT_RULE : GT_GREY, -1, 1);
        y += rh + gap;
    }

    // Right column: pure #000000 GT_AMBER-framed technical notes + your_car
    float px0 = x1 + 40 * u, px1 = c.X1 - 88 * u, py0 = 254 * u, py1 = 640 * u;
    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER_DIM);
    c.rect(px0, py0, px0 + 6 * u, py1, GT_AMBER, GT_AMBER);
    float tx = px0 + 34 * u, w = px1 - px0 - 68 * u;
    c.tracked_text(cat.name, tx, py0 + 40 * u, 15 * u, 2.2f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    const char* ptitle = shown >= 0 ? items[shown].second->name : cat.name;
    c.text(ptitle, tx, py0 + 88 * u, fit(c, ptitle, 28 * u, w, 1), WHITE, WHITE, -1, 1);
    c.line(tx, py0 + 124 * u, px1 - 30 * u, py0 + 124 * u, 1.4f * u, GT_AMBER_DIM);
    const char* desc = shown >= 0 ? items[shown].second->desc : cat.desc;
    float ty = py0 + 168 * u;
    for (const std::string& l : fe_wrap(desc, 20 * u, w)) {
        c.text(l, tx, ty, 20 * u, GT_SILVER, GT_SILVER, -1, 1);
        ty += 33 * u;
    }
    your_car(c, px0, 668 * u, px1, 884 * u);
    c.footer({{3, "Choose"}, {0, "Inspect Part"}, {1, "Back"}});
}

struct PartValues { std::string price, now, after; bool owned = false; };
PartValues part_values() {
    PartValues r;
    for (const TextRow& t : text_rows(430, 270, 530, 400)) {
        std::string s = row_text(t);
        if (s.empty()) continue;
        if (s.find("Purchased") != std::string::npos) { r.owned = true; continue; }
        bool hp = s.size() > 2 && s.substr(s.size() - 2) == "HP";
        if (!hp && r.price.empty()) r.price = digits(s);
        else if (hp && r.now.empty()) r.now = digits(s);
        else if (hp) r.after = digits(s);
    }
    return r;
}

// Authentic GT1 Part Blueprint & Purchase Screen (mazdaspeed-brake1.png):
// upper-left white-on-black technical line blueprint, upper-right upright title & technical notes,
// lower-left amber-checkbox variant selector + active car, lower-right "| Price _____" L-bracket + hollow amber BUY circle.
void shop_part(FeCanvas& c, const View& v) {
    float u = c.u;
    const Part* p = part_of(v.part);
    const Category& cat = kCats[v.sub];
    gt_frame(c, "fe_workshop", 0.0f, v.maker ? v.maker->name : "DEALER", std::string(shop_name(v)) + " / " + cat.name);
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    uint32_t credits = mem_r32(CREDITS);
    PartValues pv = part_values();
    uint32_t price = pv.price.empty() ? 0 : (uint32_t)std::strtoul(pv.price.c_str(), nullptr, 10);
    g_part_price = price;

    // Upper-left: white-on-black technical blueprint (or 3D car for Racing Modification)
    float ix0 = c.X0 + 276 * u, ix1 = c.X0 + 1040 * u, iy0 = 152 * u, iy1 = 524 * u;
    c.rect(ix0, iy0, ix1, iy1, GT_BLACK, GT_BLACK);
    if (v.part == "OTHERS1") {
        float sw = 214 * 2.7f * u, sh = 121 * 2.7f * u, cx = (ix0 + ix1) * 0.5f, cy = (iy0 + iy1) * 0.5f;
        c.game(92, 27, 306, 148, cx - sw * 0.5f, cy - sh * 0.5f, cx + sw * 0.5f, cy + sh * 0.5f);
    } else if (const char* pic = part_picture(v.part)) {
        float cx = (ix0 + ix1) * 0.5f, cy = (iy0 + iy1) * 0.5f;
        float w = std::min(ix1 - ix0 - 16 * u, (iy1 - iy0 - 16 * u) * 2.2f), h = w / 2.2f;
        c.image(pic, cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
    }
    c.layer();

    // Upper-right: upright Helvetica part title, variant, and technical description (mazdaspeed-brake1.png)
    float rx0 = ix1 + 36 * u, rx1 = c.X1 - 88 * u, rw = rx1 - rx0;
    c.text(p->name, rx0, 178 * u, fit(c, p->name, 38 * u, rw, 1), GT_RULE, GT_RULE, -1, 1);
    float dy = 226 * u;
    if (*p->variant) {
        c.tracked_text(fe_upper(p->variant), rx0, 224 * u, 20 * u, 1.8f * u, GT_AMBER_HI, GT_AMBER_HI, -1, 1);
        dy = 268 * u;
    }
    c.line(rx0, dy - 14 * u, rx1, dy - 14 * u, 1.4f * u, GT_AMBER_DIM);
    float ty = dy + 16 * u;
    for (const std::string& l : fe_wrap(p->desc, 22 * u, rw)) {
        c.text(l, rx0, ty, 22 * u, GT_SILVER, GT_SILVER, -1, 1);
        ty += 36 * u;
    }

    // Lower-left: variant checkboxes (GT1 hollow amber rounded-square boxes) + your_car
    std::vector<ChipRow> crows = part_chip_rows(v);
    float cy = 548 * u;
    if (crows.empty()) {
        // Static GT1 checkbox badge naming the single part (matching mazdaspeed-brake1.png "[ ] SPORTS BRAKE KIT")
        float sq = 42 * u;
        c.rrect_line(ix0 + 16 * u, cy, ix0 + 16 * u + sq, cy + sq, 6 * u, 3.6f * u, GT_AMBER);
        c.tracked_text(fe_upper(p->name), ix0 + 16 * u + sq + 22 * u, cy + sq * 0.5f, 26 * u, 1.4f * u, GT_RULE, GT_RULE, -1, 1);
        cy += 72 * u;
    } else {
        for (const ChipRow& row : crows) {
            float cx = ix0;
            if (!row.label.empty()) {
                c.tracked_text(fe_upper(row.label), cx, cy + 24 * u, 16 * u, 1.6f * u, GT_AMBER, GT_AMBER, -1, 1);
                cx += 92 * u;
            }
            bool any = !row.chips.empty();
            for (const Chip& ch : row.chips) {
                bool sel = cur == ch.link;
                float tw = c.text_w(ch.label, 19 * u, 1) + 74 * u, bx1 = cx + tw;
                c.rect(cx, cy, bx1, cy + 50 * u, sel ? rgba(74, 20, 12) : GT_BLACK, sel ? rgba(74, 20, 12) : GT_BLACK);
                c.box_line(cx, cy, bx1, cy + 50 * u, (sel ? 2.2f : 1.3f) * u,
                           sel ? GT_AMBER_HI : ch.active ? GT_AMBER : rgba(82, 82, 82));
                float sq = 24 * u, sx = cx + 14 * u, sy = cy + 13 * u;
                if (ch.active) c.rrect(sx + 4 * u, sy + 4 * u, sx + sq - 4 * u, sy + sq - 4 * u, 2 * u, GT_AMBER_HI, GT_AMBER_HI);
                c.rrect_line(sx, sy, sx + sq, sy + sq, 4 * u, 2.4f * u, sel ? GT_AMBER_HI : GT_AMBER);
                uint32_t tc = sel ? GT_AMBER_HI : ch.active ? WHITE : GT_SILVER;
                c.text(ch.label, sx + sq + 14 * u, cy + 25 * u, 19 * u, tc, tc, -1, 1);
                cx = bx1 + 12 * u;
            }
            if (any) cy += 62 * u;
        }
    }
    your_car(c, ix0, 756 * u, ix1, 904 * u);

    // Lower-right: authentic GT1 amber L-bracket "| Price ________" + hollow amber BUY circle (mazdaspeed-brake1.png!)
    int i_buy = button_link(v, "BUY");
    bool have_car = fe_gt_current_car().ok;
    bool can = price && credits >= price && !pv.owned;
    float buy_r = 92 * u, buy_cx = rx1 - buy_r - 8 * u, buy_cy = 804 * u;
    float lx0 = rx0, lx1 = buy_cx - buy_r - 36 * u;

    if (!pv.now.empty()) {
        int gain = pv.after.empty() ? 0 : atoi(pv.after.c_str()) - atoi(pv.now.c_str());
        c.text("POWER", lx0, 694 * u, 16 * u, GT_SILVER, GT_SILVER, -1, 1);
        std::string pwr = pv.now + " HP  ->  " + (pv.after.empty() ? pv.now : pv.after) + " HP";
        if (gain > 0) pwr += "  (+" + std::to_string(gain) + ")";
        c.text(pwr, lx1, 694 * u, 21 * u, gain > 0 ? GREEN : WHITE, gain > 0 ? GREEN : WHITE, 1, 1);
        c.line(lx0, 718 * u, lx1, 718 * u, 1.2f * u, rgba(72, 72, 72));
    }

    // Thick GT1 amber L-bracket framing Price
    float py_top = 762 * u, py_bot = 820 * u;
    c.rect(lx0, py_top, lx0 + 10 * u, py_bot, GT_AMBER, GT_AMBER);
    c.rect(lx0, py_bot - 3.5f * u, lx1, py_bot, GT_AMBER, GT_AMBER);
    c.text("Price", lx0 + 22 * u, 792 * u, 26 * u, GT_RULE, GT_RULE, -1, 1);
    std::string ps = pv.owned ? "PURCHASED" : price ? thousands(price) : have_car ? "N/A" : "NO CAR";
    uint32_t pcol = pv.owned ? GREEN : !price ? GT_GREY : can ? GT_CREDITS : RED_SOFT;
    c.tracked_text(ps, lx1 - 6 * u, 792 * u, 28 * u, 1.5f * u, pcol, pcol, 1, 1);

    std::string sub = pv.owned ? "Already fitted to your car"
                    : !price ? (have_car ? "Not compatible with current car" : "No active car")
                    : can ? ("Credits after: " + thousands(credits - price) + " Cr.")
                          : "Insufficient credits";
    c.text(sub, lx0, 852 * u, 17 * u, can ? GT_SILVER : (pv.owned ? GREEN : RED_SOFT), can ? GT_SILVER : (pv.owned ? GREEN : RED_SOFT), -1, 1);

    if (i_buy >= 0) {
        gt1_circle_btn(c, buy_cx, buy_cy, buy_r, "BUY", "", cur == i_buy, !can);
    }
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// Buying a part: "Will you buy?", "Fit it now?", "Installed".
void part_dialog(FeCanvas& c, const View& v) {
    float u = c.u;
    const Part* p = part_of(v.part);
    bool fitted = v.kind == K_PUTON || v.kind == K_PUTON2;
    bool need = v.kind == K_PARTNEED;
    const char* title = fitted ? "PART INSTALLED" : v.kind == K_PARTFIT ? "INSTALL PART?" : v.kind == K_PARTPOOR ? "INSUFFICIENT CREDITS"
                      : v.kind == K_PARTDO ? "BUY AND INSTALL?" : need ? "PREREQUISITE REQUIRED" : "PURCHASE PART?";
    gt_frame(c, "fe_workshop", 0.0f, shop_crumb(v, v.sub >= 0 ? kCats[v.sub].name : nullptr), title);
    int cur = v.sel;
    uint32_t credits = mem_r32(CREDITS);
    FeGtCar car = fe_gt_current_car();
    float x0 = c.X0 + 400 * u, x1 = c.X1 - 400 * u, y0 = 280 * u, y1 = 816 * u;
    uint32_t rim = (v.kind == K_PARTPOOR || need) ? RED_SOFT : GT_AMBER;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.2f * u, rim);
    c.rect(x0, y0, x0 + 6 * u, y1, rim, rim);
    float tx = x0 + 56 * u, w = x1 - x0 - 112 * u;
    const char* kicker = fitted ? "INSTALLED SUCCESSFULLY" : v.kind == K_PARTFIT ? "PART PURCHASED" : v.kind == K_PARTPOOR ? "NOT ENOUGH CREDITS"
                       : v.kind == K_PARTDO ? "PERMANENT MODIFICATION" : need ? "STAGE REQUIREMENT" : "CONFIRM PURCHASE";
    uint32_t kc = fitted ? GREEN : (v.kind == K_PARTPOOR || need) ? RED_SOFT : GT_AMBER;
    c.tracked_text(kicker, tx, y0 + 58 * u, 17 * u, 2.0f * u, kc, kc, -1, 1);
    c.text(p->name, tx, y0 + 114 * u, fit(c, p->name, 40 * u, w, 1), WHITE, WHITE, -1, 1);
    std::string line = *p->variant ? std::string(p->variant) : "";
    if (car.ok) line += (line.empty() ? "" : "  ·  ") + car.name;
    c.text(line, tx, y0 + 162 * u, fit(c, line, 21 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.line(tx, y0 + 202 * u, x1 - 56 * u, y0 + 202 * u, 1.4f * u, GT_AMBER_DIM);

    if (fitted) {
        std::vector<std::string> vals;
        std::string unit;
        for (const char* un : {"HP", "kg", "KG", "lb"}) {
            if (vals.size() >= 2) break;
            vals.clear();
            for (const TextRow& t : text_rows(0, 0, 640, 400)) {
                std::string s = row_text(t);
                size_t k = 0;
                while ((k = s.find(un, k)) != std::string::npos) {
                    size_t b = k, e = k;
                    while (e > 0 && s[e - 1] == ' ') e--;
                    b = e;
                    while (b > 0 && (std::isdigit((unsigned char)s[b - 1]) || s[b - 1] == ',')) b--;
                    if (b < e) vals.push_back(digits(s.substr(b, e - b)));
                    k += 2;
                }
            }
            unit = un;
        }
        if (unit == "KG") unit = "kg";
        if (vals.size() >= 2) {
            std::string a = thousands((uint32_t)atoi(vals[0].c_str())) + " " + unit, b = thousands((uint32_t)atoi(vals[1].c_str())) + " " + unit;
            c.text(a, tx, y0 + 282 * u, 38 * u, GT_SILVER, GT_SILVER, -1, 1);
            float wa = c.text_w(a, 38 * u, 1);
            c.quad(tx + wa + 28 * u, y0 + 268 * u, tx + wa + 54 * u, y0 + 282 * u, tx + wa + 28 * u, y0 + 296 * u, tx + wa + 28 * u, y0 + 268 * u, GT_AMBER_HI, GT_AMBER_HI);
            c.text(b, tx + wa + 82 * u, y0 + 282 * u, 38 * u, GREEN, GREEN, -1, 1);
        } else {
            c.text("Installed on your active vehicle.", tx, y0 + 276 * u, 22 * u, GT_RULE, GT_RULE, -1, 1);
        }
    } else if (v.kind == K_PARTFIT) {
        c.text("Part added to your inventory. Install it on your car now?", tx, y0 + 272 * u, 22 * u, GT_RULE, GT_RULE, -1, 1);
    } else if (need) {
        std::string msg;
        for (const TextRow& t : text_rows(0, 0, 640, 400)) {
            std::string s = row_text(t);
            if (s.find("required") != std::string::npos) msg = s;
        }
        if (msg.empty()) msg = "Stage " + v.page.name.substr(6) + " must be fitted first.";
        float y = y0 + 268 * u;
        for (const std::string& l : fe_wrap(msg, 24 * u, w)) {
            c.text(l, tx, y, 24 * u, WHITE, WHITE, -1, 1);
            y += 38 * u;
        }
    } else {
        c.stat(tx, x1 - 56 * u, y0 + 262 * u, "PRICE", thousands(g_part_price) + " Cr.", 25 * u);
        bool can = credits >= g_part_price;
        c.stat(tx, x1 - 56 * u, y0 + 318 * u, can && v.kind != K_PARTPOOR ? "CREDITS AFTER" : "YOUR CREDITS",
               thousands(can && v.kind != K_PARTPOOR ? credits - g_part_price : credits) + " Cr.", 22 * u);
    }
    float by0 = y1 - 118 * u, by1 = y1 - 36 * u, bw = 280 * u;
    int i_yes = -1, i_no = link_index(v.page, "CANCEL");
    for (const char* k : {"BUY_OK", "BUY_PUTON_OK", "DO_OK"})
        if (i_yes < 0) i_yes = link_index(v.page, k);
    if (fitted || v.kind == K_PARTPOOR || need) {
        int i_ok = link_index(v.page, v.kind == K_PARTPOOR ? "POOR_OK" : "OK");
        if (i_ok < 0 && v.page.links.size() == 1) i_ok = 0;
        action(c, x1 - 56 * u - bw, by0, x1 - 56 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        action(c, x1 - 56 * u - 2 * bw - 24 * u, by0, x1 - 56 * u - bw - 24 * u, by1, "YES",
               v.kind == K_PARTFIT ? "Install now" : v.kind == K_PARTDO ? "Buy & install" : "Purchase",
               i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 56 * u - bw, by0, x1 - 56 * u, by1, "NO", v.kind == K_PARTFIT ? "Install later" : "Cancel", i_no >= 0 && cur == i_no, false);
    }
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// ---- selling ------------------------------------------------------------------------------

void sell_page(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_garage", 0.0f, v.maker ? v.maker->name : "DEALER", "SELL CAR");
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    const FeGtCar& car = g_sell_car;
    std::string offer;
    for (const TextRow& t : text_rows(380, 320, 640, 395)) offer += digits(row_text(t));
    if (!offer.empty()) g_sell_price = (uint32_t)std::strtoul(offer.c_str(), nullptr, 10);

    float px0 = c.X1 - 88 * u - 560 * u, px1 = c.X1 - 88 * u, py0 = 224 * u, py1 = 900 * u;
    float tx = px0 + 36 * u, w = px1 - px0 - 72 * u;
    int i_sell = button_link(v, "USED_SELL");
    if (!car.ok) {
        c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
        c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER);
        c.tracked_text("TRADE-IN VALUATION", tx, py0 + 48 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
        c.text("NO ACTIVE CAR", tx, py0 + 108 * u, 34 * u, WHITE, WHITE, -1, 1);
        c.text(car.count ? "Select a car in My Home / Garage first." : "Your garage is empty.", tx, py0 + 156 * u,
               fit(c, "Select a car in My Home / Garage first.", 20 * u, w, 1), GT_SILVER, GT_SILVER, -1, 1);
        c.stat(tx, px1 - 36 * u, py0 + 250 * u, "YOUR CREDITS", thousands(mem_r32(CREDITS)) + " Cr.", 22 * u);
        if (i_sell >= 0) gt1_circle_btn(c, (px0 + px1) * 0.5f, py1 - 128 * u, 86 * u, "SELL", "", cur == i_sell, true);
        c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
        return;
    }

    float sx0 = 108, sy0 = 40, sx1 = 306, sy1 = 160, k = 3.7f * u;
    float cx = c.X0 + 780 * u, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, dy0 = 266 * u;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.layer();

    c.rect(px0, py0, px1, py1, GT_BLACK, GT_BLACK);
    c.box_line(px0, py0, px1, py1, 1.8f * u, GT_AMBER);
    if (car.logo) {
        c.layer();
        c.logo(car.logo, px1 - 68 * u, py0 + 66 * u, 60 * u);
    }
    c.layer();
    c.tracked_text("TRADE-IN VALUATION", tx, py0 + 48 * u, 16 * u, 2.0f * u, GT_AMBER, GT_AMBER, -1, 1);
    c.text(car.name, tx, py0 + 104 * u, fit(c, car.name, 34 * u, w - 84 * u, 1), WHITE, WHITE, -1, 1);
    c.text(car.grade, tx, py0 + 148 * u, fit(c, car.grade, 21 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.line(tx, py0 + 186 * u, px1 - 36 * u, py0 + 186 * u, 1.4f * u, GT_AMBER_DIM);

    c.tracked_text("OFFERED VALUATION", tx, py0 + 236 * u, 15 * u, 1.8f * u, GT_SILVER, GT_SILVER, -1, 1);
    c.text(g_sell_price ? thousands(g_sell_price) + " Cr." : "-", tx, py0 + 292 * u, 44 * u, GT_CREDITS, GT_CREDITS, -1, 1);
    uint32_t credits = mem_r32(CREDITS);
    c.stat(tx, px1 - 36 * u, py0 + 372 * u, "CREDITS AFTER SALE", thousands(credits + g_sell_price) + " Cr.", 22 * u);
    if (i_sell >= 0) gt1_circle_btn(c, (px0 + px1) * 0.5f, py1 - 128 * u, 88 * u, "SELL", "", cur == i_sell);
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

void sell_dialog(FeCanvas& c, const View& v) {
    float u = c.u;
    bool sold = v.kind == K_SOLD;
    gt_frame(c, "fe_dealer", 0.0f, crumb(v, "USED CAR"), sold ? "VEHICLE SOLD" : "CONFIRM SALE");
    int cur = v.sel;
    const FeGtCar& car = g_sell_car;
    float x0 = c.X0 + 400 * u, x1 = c.X1 - 400 * u, y0 = 280 * u, y1 = 816 * u;
    c.rect(x0, y0, x1, y1, GT_BLACK, GT_BLACK);
    c.box_line(x0, y0, x1, y1, 2.2f * u, GT_AMBER);
    c.rect(x0, y0, x0 + 6 * u, y1, GT_AMBER, GT_AMBER);
    float lx = x0 + 132 * u, ly = y0 + 132 * u;
    if (car.logo) {
        c.layer();
        c.logo(car.logo, lx, ly, 132 * u);
        c.layer();
    }
    float tx = lx + 128 * u, w = x1 - tx - 56 * u;
    c.tracked_text(sold ? "SALE COMPLETED" : "DO YOU WANT TO SELL THIS CAR?", tx, y0 + 64 * u, 17 * u, 2.0f * u,
                   sold ? GREEN : GT_AMBER, sold ? GREEN : GT_AMBER, -1, 1);
    c.text(car.name, tx, y0 + 118 * u, fit(c, car.name, 40 * u, w, 1), WHITE, WHITE, -1, 1);
    c.text(car.grade, tx, y0 + 164 * u, fit(c, car.grade, 22 * u, w, 1), GT_AMBER_HI, GT_AMBER_HI, -1, 1);
    c.line(x0 + 48 * u, y0 + 214 * u, x1 - 48 * u, y0 + 214 * u, 1.4f * u, GT_AMBER_DIM);
    uint32_t credits = mem_r32(CREDITS);
    if (sold) c.stat(tx, x1 - 56 * u, y0 + 272 * u, "YOUR CREDITS", thousands(credits) + " Cr.", 25 * u);
    else {
        c.stat(tx, x1 - 56 * u, y0 + 266 * u, "OFFERED VALUATION", thousands(g_sell_price) + " Cr.", 25 * u);
        c.stat(tx, x1 - 56 * u, y0 + 322 * u, "CREDITS AFTER SALE", thousands(credits + g_sell_price) + " Cr.", 22 * u);
    }
    float by0 = y1 - 118 * u, by1 = y1 - 36 * u, bw = 280 * u;
    if (sold) {
        int i_ok = link_index(v.page, "OK");
        action(c, x1 - 56 * u - bw, by0, x1 - 56 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        int i_yes = link_index(v.page, "SELL_OK"), i_no = link_index(v.page, "CANCEL");
        action(c, x1 - 56 * u - 2 * bw - 24 * u, by0, x1 - 56 * u - bw - 24 * u, by1, "YES", "Sell car", i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 56 * u - bw, by0, x1 - 56 * u, by1, "NO", "Keep car", i_no >= 0 && cur == i_no, false);
    }
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

}  // namespace

bool gt_dealer_build(FeCanvas& c) {
    View v;
    if (!current(v)) return false;
    c.brand = "GRAN TURISMO  SIMULATION";
    switch (v.kind) {
    case K_MAIN: maker_main(c, v); return true;
    case K_NEW: lineup(c, v); return true;
    case K_INFO: car_info(c, v); return true;
    case K_USED: used_hub(c, v); return true;
    case K_USEDLIST: used_list(c, v); return true;
    case K_SPEC: car_spec(c, v); return true;
    case K_CONFIRM: buy_dialog(c, v, false); return true;
    case K_BOUGHT: buy_dialog(c, v, true); return true;
    case K_POOR: buy_dialog(c, v, false, true); return true;
    case K_SHOP: shop_hub(c, v); return true;
    case K_CAT: shop_category(c, v); return true;
    case K_PART: shop_part(c, v); return true;
    case K_PARTBUY: case K_PARTFIT: case K_PUTON: case K_PARTPOOR: case K_PARTDO: case K_PUTON2: case K_PARTNEED: part_dialog(c, v); return true;
    case K_SELL: sell_page(c, v); return true;
    case K_SELLCONF: case K_SOLD: sell_dialog(c, v); return true;
    case K_DESC: car_desc(c, v); return true;
    case K_GETIN: case K_GOTIN: getin_dialog(c, v); return true;
    default: return false;
    }
}
#endif
