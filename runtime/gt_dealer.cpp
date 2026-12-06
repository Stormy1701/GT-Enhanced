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

const uint32_t DEALER = rgba(255, 156, 0), DEALER_D = rgba(214, 96, 0), RED_SOFT = rgba(255, 96, 80),
               GREEN = rgba(80, 210, 120), INK = rgba(16, 18, 24);

std::string crumb(const View& v, const char* where = nullptr) {
    std::string s = "SIMULATION MODE  /  ";
    s += v.maker ? v.maker->name : "DEALER";
    if (where) s += std::string("  /  ") + where;
    return s;
}

const char* logo_of(const View& v) { return v.maker ? fe_maker_logo(v.maker->name) : nullptr; }

// A selectable panel: lifted with an orange glow when selected.
void panel(FeCanvas& c, float x0, float y0, float x1, float y1, bool sel, float r = 18) {
    float u = c.u;
    if (sel) {
        float p = 0.5f + 0.5f * (float)std::sin((double)c.t / 60.0 * 4.0);
        c.rrect(x0 - 10 * u, y0 - 10 * u, x1 + 10 * u, y1 + 10 * u, (r + 8) * u, rgba(255, 112, 28, (int)(50 + 40 * p)), rgba(255, 112, 28, 20));
        c.rrect(x0 - 3 * u, y0 - 3 * u, x1 + 3 * u, y1 + 3 * u, (r + 2) * u, ACCENT, ACCENT_D);
    }
    c.rrect(x0, y0, x1, y1, r * u, sel ? rgba(24, 27, 36, 246) : PANEL, sel ? rgba(10, 11, 16, 250) : PANEL_D);
}

// Fit a string into a width by shrinking its cap height.
float fit(FeCanvas& c, const std::string& s, float cap, float width, int font = 0) {
    float w = c.text_w(s, cap, font);
    return w > width && w > 0 ? cap * width / w : cap;
}

// ---- icons ----------------------------------------------------------------------------

void car_icon(FeCanvas& c, float cx, float cy, float s, uint32_t col, uint32_t hole) {
    // a coupe in profile: body, cabin, two wheels
    c.rrect(cx - s, cy - s * 0.12f, cx + s, cy + s * 0.3f, s * 0.14f, col, col);
    c.quad(cx - s * 0.55f, cy - s * 0.1f, cx - s * 0.28f, cy - s * 0.46f, cx + s * 0.3f, cy - s * 0.46f, cx + s * 0.62f, cy - s * 0.1f, col, col);
    c.quad(cx - s * 0.42f, cy - s * 0.13f, cx - s * 0.22f, cy - s * 0.38f, cx - s * 0.02f, cy - s * 0.38f, cx - s * 0.02f, cy - s * 0.13f, hole, hole);
    c.quad(cx + s * 0.06f, cy - s * 0.13f, cx + s * 0.06f, cy - s * 0.38f, cx + s * 0.26f, cy - s * 0.38f, cx + s * 0.48f, cy - s * 0.13f, hole, hole);
    for (float wx : {-0.55f, 0.58f}) {
        c.disc(cx + s * wx, cy + s * 0.3f, s * 0.24f, hole, hole);
        c.disc(cx + s * wx, cy + s * 0.3f, s * 0.17f, col, col);
        c.disc(cx + s * wx, cy + s * 0.3f, s * 0.07f, hole, hole);
    }
}
void star(FeCanvas& c, float cx, float cy, float r, uint32_t col) {
    for (int i = 0; i < 5; i++) {
        float a = -1.5708f + i * 1.25664f, b = a + 0.62832f, b2 = a - 0.62832f;
        float ox = cx + std::cos(a) * r, oy = cy + std::sin(a) * r;
        float ix = cx + std::cos(b) * r * 0.42f, iy = cy + std::sin(b) * r * 0.42f;
        float jx = cx + std::cos(b2) * r * 0.42f, jy = cy + std::sin(b2) * r * 0.42f;
        c.quad(cx, cy, jx, jy, ox, oy, ix, iy, col, col);
    }
}
void wrench(FeCanvas& c, float cx, float cy, float s, uint32_t col, uint32_t hole) {
    float ax = cx - s * 0.62f, ay = cy + s * 0.62f, bx = cx + s * 0.42f, by = cy - s * 0.42f;
    c.line(ax, ay, bx, by, s * 0.26f, col);
    c.disc(ax, ay, s * 0.2f, col, col);
    c.disc(bx, by, s * 0.42f, col, col);
    // the jaw: a notch toward the top right
    c.quad(bx, by, bx + s * 0.18f, by - s * 0.46f, bx + s * 0.5f, by - s * 0.5f, bx + s * 0.46f, by - s * 0.18f, hole, hole);
    c.disc(bx + s * 0.03f, by - s * 0.03f, s * 0.13f, hole, hole);
}
void tag(FeCanvas& c, float cx, float cy, float s, uint32_t col, uint32_t hole) {
    // a price tag, tilted
    float x0 = cx - s * 0.75f, x1 = cx + s * 0.55f, y0 = cy - s * 0.42f, y1 = cy + s * 0.42f;
    c.rrect(x0, y0, x1, y1, s * 0.1f, col, col);
    c.quad(x1 - 1, y0, cx + s * 0.95f, cy, cx + s * 0.95f, cy, x1 - 1, y1, col, col);
    c.disc(cx + s * 0.6f, cy, s * 0.1f, hole, hole);
    c.text("Cr", cx - s * 0.12f, cy, s * 0.46f, hole, hole, 0, 0);
}
void cart(FeCanvas& c, float cx, float cy, float s, uint32_t col) {   // a coin stack (sell)
    for (int i = 0; i < 4; i++) {
        float y = cy + s * 0.5f - i * s * 0.28f;
        c.rrect(cx - s * 0.6f, y - s * 0.14f, cx + s * 0.6f, y + s * 0.14f, s * 0.14f, col, col);
        c.rect(cx - s * 0.6f, y + s * 0.02f, cx + s * 0.6f, y + s * 0.05f, rgba(0, 0, 0, 90), rgba(0, 0, 0, 90));
    }
    c.disc(cx + s * 0.45f, cy - s * 0.48f, s * 0.36f, col, col);
    c.text("Cr", cx + s * 0.45f, cy - s * 0.48f, s * 0.34f, INK, INK, 0, 0);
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

void choice_icon(FeCanvas& c, int icon, float cx, float cy, float s, uint32_t col, uint32_t hole) {
    switch (icon) {
    case 0: car_icon(c, cx, cy + s * 0.05f, s, col, hole); star(c, cx + s * 0.78f, cy - s * 0.62f, s * 0.3f, col); break;
    case 1: car_icon(c, cx - s * 0.15f, cy + s * 0.12f, s * 0.82f, col, hole); tag(c, cx + s * 0.55f, cy - s * 0.55f, s * 0.42f, col, hole); break;
    case 2: star(c, cx, cy, s * 0.95f, col); break;
    case 3: wrench(c, cx, cy, s * 0.9f, col, hole); break;
    case 4: cart(c, cx, cy, s * 0.9f, col); break;
    }
}

void maker_main(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.2f, "SIMULATION MODE  /  DEALER", v.maker->name);
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);
    // the emblem banner
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u, by0 = 236 * u, by1 = 500 * u;
    c.rrect(x0, by0, x1, by1, 18 * u, rgba(14, 16, 22, 200), rgba(6, 7, 10, 220));
    c.rect(x0 + 18 * u, by0, x1 - 18 * u, by0 + 5 * u, DEALER, DEALER_D);
    float lx = x0 + 150 * u, ly = (by0 + by1) * 0.5f;
    c.layer();
    if (const char* lg = logo_of(v)) c.logo(lg, lx, ly, 168 * u);
    c.layer();
    float tx = lx + 160 * u;
    c.text(std::string("AUTHORIZED DEALER  /  ") + fe_upper(v.maker->country), tx, by0 + 74 * u, 20 * u, DEALER, rgba(255, 196, 90), -1, 1);
    c.text(v.maker->name, tx - 4 * u, by0 + 140 * u, fit(c, v.maker->name, 76 * u, x1 - tx - 60 * u), WHITE, rgba(206, 214, 230), -1, 0, 0, 4 * u);
    c.text(nb == 4 ? "New cars, used cars, the maker's own special model and its works tuner."
                   : "New cars, the maker's tuning parts, and a buyer for the car you no longer need.",
           tx, by0 + 204 * u, 22 * u, SOFT, SOFT, -1, 1);
    // the choices
    float gap = 32 * u, cw = (x1 - x0 - gap * (nb - 1)) / std::max(1, nb), cy0 = 530 * u, cy1 = 920 * u;
    for (int i = 0; i < nb; i++) {
        Choice ch = choice_of(v, v.page.links[i].to);
        bool sel = cur == i;
        float a = x0 + i * (cw + gap), lift = sel ? 12 * u : 0, y0 = cy0 - lift, y1 = cy1 - lift;
        panel(c, a, y0, a + cw, y1, sel);
        c.rrect(a, y0, a + cw, y0 + 150 * u, 18 * u, sel ? rgba(255, 140, 40, 70) : rgba(255, 255, 255, 14), rgba(255, 255, 255, 0));
        uint32_t ic = sel ? ACCENT : SOFT;
        choice_icon(c, ch.icon, a + cw * 0.5f, y0 + 104 * u, 58 * u, ic, sel ? rgba(24, 27, 36) : rgba(14, 16, 22));
        c.layer();
        c.text(ch.kicker, a + 32 * u, y0 + 206 * u, 16 * u, sel ? ACCENT : DIM, sel ? rgba(255, 150, 80) : DIM, -1, 1);
        c.text(ch.label, a + 30 * u, y0 + 248 * u, fit(c, ch.label, 36 * u, cw - 60 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        float ly2 = y0 + 300 * u;
        for (const std::string& l : fe_wrap(ch.desc, 18 * u, cw - 60 * u)) {
            c.text(l, a + 32 * u, ly2, 18 * u, sel ? SOFT : DIM, sel ? SOFT : DIM, -1, 1);
            ly2 += 28 * u;
        }
    }
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// ---- the new car line-up ----------------------------------------------------------

void car_lines(FeCanvas& c, const FeGtCar& car, float x, float y, float w, float cap, uint32_t c0, uint32_t c1) {
    c.text(car.name, x, y, fit(c, car.name, cap, w), c0, c1, -1, 0, 0, 2 * c.u);
}

void lineup(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.45f, crumb(v), "NEW CAR");
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);
    uint32_t credits = mem_r32(CREDITS);
    // the cars (links CC<code>) and the page link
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
    // grid: two columns of four, in the game's order (down the left, then the right)
    float gx0 = c.X0 + 300 * u, gx1 = c.X0 + 1250 * u, gy0 = 262 * u, gap = 22 * u;
    bool one_col = cars.size() <= 4;
    float cw = one_col ? gx1 - gx0 : (gx1 - gx0 - gap) / 2, ch = 138 * u;
    if (page_link >= 0) {   // the page tabs
        bool sel = cur == page_link;
        float px1 = gx1, px0 = px1 - 260 * u, py0 = 196 * u, py1 = 240 * u;
        c.text(v.sub == 1 ? "LINE-UP  1 / 2" : "LINE-UP  2 / 2", gx0 + 4 * u, 218 * u, 20 * u, DIM, DIM, -1, 1);
        if (sel) c.slant(px0 - 6 * u, py0 - 6 * u, px1 + 6 * u, py1 + 6 * u, 10 * u, rgba(255, 112, 28, 70), rgba(255, 112, 28, 30), 8 * u);
        c.slant(px0, py0, px1, py1, 10 * u, sel ? rgba(250, 251, 255) : PANEL, sel ? rgba(212, 218, 232) : PANEL_D, 1.2f * u);
        std::string lab = v.sub == 1 ? "NEXT PAGE  >" : "<  PREVIOUS PAGE";
        c.text(lab, (px0 + px1) * 0.5f, (py0 + py1) * 0.5f, 18 * u, sel ? INK : SOFT, sel ? INK : SOFT, 0, 1);
    }
    const FeGtCar* shown = nullptr;
    for (size_t k = 0; k < cars.size(); k++) {
        const Slot& s = cars[k];
        int col = (int)k / 4, row = (int)k % 4;
        if (one_col) { col = 0; row = (int)k; }
        float x0 = gx0 + col * (cw + gap), y0 = gy0 + row * (ch + gap), x1 = x0 + cw, y1 = y0 + ch;
        bool sel = cur == s.link;
        if (sel) shown = &s.car;
        panel(c, x0, y0, x1, y1, sel, 14);
        // the car: its HD picture (tools/hd_cars.py, every car from the same angle) in
        // place of the game's thumbnail; the game's (without its gliding pointer) if unknown
        float th = ch - 24 * u, tw = th * 1.7f, tx0 = x0 + 12 * u, ty0 = y0 + 12 * u;
        c.rrect(tx0 - 2 * u, ty0 - 2 * u, tx0 + tw + 2 * u, ty0 + th + 2 * u, 8 * u, rgba(255, 255, 255, 18), rgba(0, 0, 0, 120));
        if (s.car.ok && s.car.code.size() == 5) {
            c.disc(tx0 + tw * 0.5f, ty0 + th * 0.8f, tw * 0.42f, rgba(255, 255, 255, sel ? 34 : 18), rgba(255, 255, 255, 0));
            c.layer();
            float pw = tw - 8 * u, ph = pw * 264.0f / 560.0f, px = tx0 + 4 * u, py = ty0 + th - ph - 2 * u;
            c.image("car_" + s.car.code, px, py, px + pw, py + ph);
        } else {
            const Link& L = v.page.links[s.link];
            const float skip[4] = {-1e4f, -1e4f, 1e4f, 1e4f};
            c.sprite((L.x0 + 5) * 0.5f, (L.y0 + 5) * 0.5f, (L.x0 + 63) * 0.5f, (L.y1 - 5) * 0.5f, tx0, ty0, tx0 + tw, ty0 + th, -1, true, skip);
        }
        c.layer();
        float tx = tx0 + tw + 22 * u, room = x1 - tx - 20 * u;
        if (s.car.ok) {
            car_lines(c, s.car, tx, y0 + 34 * u, room, 27 * u, sel ? WHITE : WHITE, rgba(210, 218, 234));
            c.text(s.car.grade, tx, y0 + 70 * u, fit(c, s.car.grade, 19 * u, room, 1), SOFT, SOFT, -1, 1);
            bool can = credits >= s.car.price;
            c.text(thousands(s.car.price) + " Cr.", tx, y0 + 108 * u, 22 * u, can ? rgba(255, 206, 120) : RED_SOFT, can ? rgba(255, 176, 70) : RED_SOFT, -1, 0);
            c.text(std::to_string(hp_of(s.car.ps)) + " HP", x1 - 22 * u, y0 + 108 * u, 18 * u, DIM, DIM, 1, 1);
        }
    }
    // the car under the pointer
    float px0 = gx1 + 40 * u, px1 = c.X1 - 96 * u, py0 = 262 * u, py1 = 900 * u;
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, DEALER, DEALER_D);
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u;
    if (const char* lg = logo_of(v)) {
        c.layer();
        c.logo(lg, px1 - 86 * u, py0 + 86 * u, 78 * u);
    }
    c.layer();
    c.text(v.maker->name, tx, py0 + 60 * u, 18 * u, DEALER, rgba(255, 196, 90), -1, 1);
    c.text(std::to_string(cars.size()) + (cars.size() == 1 ? " CAR ON THIS PAGE" : " CARS ON THIS PAGE"), tx, py0 + 92 * u, 16 * u, DIM, DIM, -1, 1);
    if (shown && shown->ok) {
        float y = py0 + 200 * u;
        for (const std::string& l : fe_wrap(shown->name, 40 * u, w)) {
            c.text(l, tx, y, 40 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
            y += 52 * u;
        }
        c.text(shown->grade, tx, y, fit(c, shown->grade, 24 * u, w, 1), SOFT, SOFT, -1, 1);
        float sy = py1 - 300 * u;
        c.stat(tx, px1 - 40 * u, sy, "PRICE", thousands(shown->price) + " Cr.", 26 * u);
        c.stat(tx, px1 - 40 * u, sy + 62 * u, "POWER", std::to_string(hp_of(shown->ps)) + " HP", 26 * u);
        c.stat(tx, px1 - 40 * u, sy + 124 * u, "WEIGHT", thousands((uint32_t)lb_of(shown->kg)) + " lb", 26 * u);
        bool can = credits >= shown->price;
        c.text(can ? "You can afford this car." : "Not enough credits for this car.", tx, sy + 196 * u, 20 * u,
               can ? GREEN : RED_SOFT, can ? GREEN : RED_SOFT, -1, 1);
    } else {
        float y = py0 + 200 * u;
        for (const std::string& l : fe_wrap("Choose a car to see it in the showroom: its colours, specifications and the maker's notes.", 22 * u, w)) {
            c.text(l, tx, y, 22 * u, SOFT, SOFT, -1, 1);
            y += 36 * u;
        }
    }
    c.footer({{2, "Move"}, {0, "Look at the car"}, {1, "Back"}});
}

// ---- a car: new, used or the special model ----------------------------------------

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

void action(FeCanvas& c, float x0, float y0, float x1, float y1, const char* label, const char* sub, bool sel, bool big) {
    float u = c.u;
    if (sel) c.slant(x0 - 6 * u, y0 - 6 * u, x1 + 6 * u, y1 + 6 * u, 10 * u, rgba(255, 112, 28, 80), rgba(255, 112, 28, 30), 10 * u);
    uint32_t a = big ? (sel ? ACCENT : rgba(150, 62, 18, 235)) : (sel ? rgba(250, 251, 255) : PANEL);
    uint32_t b = big ? (sel ? ACCENT_D : rgba(96, 36, 10, 235)) : (sel ? rgba(212, 218, 232) : PANEL_D);
    c.slant(x0, y0, x1, y1, 10 * u, a, b, 1.2f * u);
    uint32_t tc = big ? WHITE : (sel ? INK : WHITE), dc = big ? rgba(255, 226, 206) : (sel ? rgba(60, 64, 76) : DIM);
    float my = (y0 + y1) * 0.5f;
    if (sub && *sub) {
        c.text(label, x0 + 28 * u, my - 12 * u, (big ? 34 : 24) * u, tc, tc, -1, 0, 0, big ? 2 * u : 0);
        c.text(sub, x0 + 30 * u, my + 22 * u, 16 * u, dc, dc, -1, 1);
    } else {
        c.text(label, x0 + 28 * u, my, (big ? 34 : 24) * u, tc, tc, -1, 0);
    }
}

void car_info(FeCanvas& c, const View& v) {
    float u = c.u;
    static const char* kTitle[3] = {"NEW CAR", "USED CAR", "SPECIAL MODEL"};
    gt_frame(c, "fe_garage", 0.0f, crumb(v, kTitle[v.sub]), kTitle[v.sub]);
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);
    FeGtCar car = fe_gt_car(info_car());
    InfoStrings is = info_strings();
    uint32_t credits = mem_r32(CREDITS);
    // the car: the game's 3D layer, enlarged (its spot: about x 100..290, y 40..130 of 320 x 240)
    float sx0 = 96, sy0 = 34, sx1 = 300, sy1 = 132, k = 3.9f * u;
    float cx = c.X0 + 830 * u, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, dy0 = 300 * u;
    int i_sel = link_index(v.page, "CAR_SELECT");
    if (i_sel >= 0 && cur == i_sel) {   // the car itself selected: a ring under it
        float p = 0.5f + 0.5f * (float)std::sin((double)c.t / 60.0 * 4.0);
        c.disc(cx, dy0 + dh * 0.86f, dw * 0.42f, rgba(255, 112, 28, (int)(40 + 40 * p)), rgba(255, 112, 28, 0));
    }
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    // previous / next (used cars)
    int i_prev = link_index(v.page, "CARINFO_PREV"), i_next = link_index(v.page, "CARINFO_NEXT");
    auto arrow = [&](float ax, float ay, int dir, bool sel) {
        float r = 34 * u;
        if (sel) c.disc(ax, ay, r * 1.6f, rgba(255, 112, 28, 70), rgba(255, 112, 28, 0));
        c.disc(ax, ay, r, sel ? rgba(250, 251, 255) : rgba(22, 24, 32, 235), sel ? rgba(212, 218, 232) : rgba(10, 11, 15, 235));
        uint32_t col = sel ? INK : SOFT;
        c.quad(ax + dir * 14 * u, ay, ax - dir * 8 * u, ay - 16 * u, ax - dir * 8 * u, ay + 16 * u, ax + dir * 14 * u, ay, col, col);
    };
    if (i_prev >= 0) arrow(cx - dw * 0.5f - 10 * u, dy0 + dh * 0.55f, -1, cur == i_prev);
    if (i_next >= 0) arrow(cx + dw * 0.5f + 10 * u, dy0 + dh * 0.55f, 1, cur == i_next);
    // the colour, under the car
    int i_col = link_index(v.page, "CARINFO_COLOR_NEXT");
    float coly = 800 * u;
    if (!is.colour.empty() || i_col >= 0) {
        bool sel = i_col >= 0 && cur == i_col;
        float w = 120 * u + std::max(c.text_w(is.colour, 22 * u, 1), 120 * u) + (i_col >= 0 ? 190 * u : 40 * u);
        float x0 = cx - w * 0.5f, x1 = cx + w * 0.5f;
        if (sel) c.slant(x0 - 6 * u, coly - 6 * u, x1 + 6 * u, coly + 66 * u, 12 * u, rgba(255, 112, 28, 80), rgba(255, 112, 28, 30), 10 * u);
        c.slant(x0, coly, x1, coly + 60 * u, 12 * u, sel ? rgba(250, 251, 255) : PANEL, sel ? rgba(212, 218, 232) : PANEL_D, 1.2f * u);
        c.text("COLOR", x0 + 34 * u, coly + 30 * u, 15 * u, sel ? rgba(60, 64, 76) : DIM, sel ? rgba(60, 64, 76) : DIM, -1, 1);
        c.text(is.colour, x0 + 120 * u, coly + 30 * u, 22 * u, sel ? INK : WHITE, sel ? INK : WHITE, -1, 1);
        if (i_col >= 0) c.text("CHANGE  >", x1 - 34 * u, coly + 30 * u, 16 * u, sel ? ACCENT_D : ACCENT, sel ? ACCENT_D : ACCENT, 1, 1);
    }
    // the panel at the right: name, numbers, actions
    float px0 = c.X1 - 96 * u - 560 * u, px1 = c.X1 - 96 * u, py0 = 236 * u, py1 = 900 * u;
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, v.sub == I_SPECIAL ? rgba(220, 36, 40) : DEALER, v.sub == I_SPECIAL ? rgba(130, 14, 20) : DEALER_D);
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, px1 - 76 * u, py0 + 70 * u, 62 * u);
    }
    c.layer();
    c.text(kTitle[v.sub], tx, py0 + 56 * u, 17 * u, v.sub == I_SPECIAL ? RED_SOFT : DEALER, v.sub == I_SPECIAL ? RED_SOFT : rgba(255, 196, 90), -1, 1);
    if (car.ok) {
        c.text(car.name, tx, py0 + 128 * u, fit(c, car.name, 40 * u, w - 90 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text(car.grade, tx, py0 + 172 * u, fit(c, car.grade, 22 * u, w, 1), SOFT, SOFT, -1, 1);
    }
    uint32_t price = !is.price.empty() ? (uint32_t)std::strtoul(is.price.c_str(), nullptr, 10) : car.price;
    g_info_price = price;
    std::string hp = !is.hp.empty() ? is.hp : car.ok ? std::to_string(hp_of(car.ps)) : "";
    std::string lb = !is.lb.empty() ? thousands((uint32_t)std::strtoul(is.lb.c_str(), nullptr, 10))
                                    : car.ok ? thousands((uint32_t)lb_of(car.kg)) : "";
    float sy = py0 + 240 * u;
    c.stat(tx, px1 - 40 * u, sy, "PRICE", thousands(price) + " Cr.", 28 * u);
    c.stat(tx, px1 - 40 * u, sy + 54 * u, "DRIVETRAIN", is.drive, 23 * u);
    c.stat(tx, px1 - 40 * u, sy + 100 * u, "POWER", hp.empty() ? "" : hp + " HP", 23 * u);
    c.stat(tx, px1 - 40 * u, sy + 146 * u, "WEIGHT", lb.empty() ? "" : lb + " lb", 23 * u);
    bool can = credits >= price;
    std::string after = can ? "Credits after: " + thousands(credits - price) + " Cr." : "Not enough credits";
    // actions
    int i_buy = button_link(v, "CARINFO_BUY"), i_spec = button_link(v, "CARINFO_SPEC"), i_more = button_link(v, "CARINFO_MORE");
    float ay0 = py1 - 236 * u, ah = 76 * u, half = (w - 18 * u) * 0.5f;
    if (i_spec >= 0) action(c, tx, ay0, i_more >= 0 ? tx + half : px1 - 40 * u, ay0 + ah, "SPEC", "Specifications", cur == i_spec, false);
    if (i_more >= 0) action(c, tx + half + 18 * u, ay0, px1 - 40 * u, ay0 + ah, "INFO", "About this car", cur == i_more, false);
    if (i_buy >= 0) action(c, tx, py1 - 130 * u, px1 - 40 * u, py1 - 34 * u, "BUY", after.c_str(), cur == i_buy, true);
    if (gt_testdrive_open()) gt_testdrive_draw(c);   // the course choice (gt_garage.cpp)
    else if (car.ok) c.footer({{2, "Move"}, {0, "Select"}, {5, "Test drive"}, {1, "Back"}});
    else c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// ---- a car's description (INFO) -----------------------------------------------------
//
// The game's page: the car's name as a picture, the 3D car turning (about x 120..250,
// y 40..105 of 320 x 240), the text baked into the page's picture. Here: the 3D car,
// the car's numbers, and the text (hd/carinfo.txt) in two columns.
void car_desc(FeCanvas& c, const View& v) {
    float u = c.u;
    const CarText* t = car_text(v.page.name);
    FeGtCar car = fe_gt_car(info_car());
    std::string title = t && !t->title.empty() ? t->title : car.ok ? car.name : "ABOUT THIS CAR";
    gt_frame(c, "fe_garage", 0.3f, crumb(v, "ABOUT THIS CAR"), fe_upper(title));
    gt_rail(c, 0, false);
    // the car
    float sx0 = 110, sy0 = 36, sx1 = 260, sy1 = 108, k = 3.6f * u;
    float dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, cx = c.X0 + 700 * u, dy0 = 214 * u;
    c.disc(cx, dy0 + dh * 0.8f, dw * 0.46f, rgba(255, 255, 255, 14), rgba(255, 255, 255, 0));
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    // the car's panel at the right
    float px0 = c.X0 + 1240 * u, px1 = c.X1 - 96 * u, py0 = 236 * u, py1 = 560 * u;
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, DEALER, DEALER_D);
    float tx = px0 + 36 * u, w = px1 - px0 - 72 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, px1 - 70 * u, py0 + 66 * u, 58 * u);
    }
    c.layer();
    c.text(v.maker ? v.maker->name : "ABOUT THIS CAR", tx, py0 + 50 * u, 17 * u, DEALER, rgba(255, 196, 90), -1, 1);
    if (car.ok) {
        c.text(car.name, tx, py0 + 108 * u, fit(c, car.name, 34 * u, w - 80 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text(car.grade, tx, py0 + 148 * u, fit(c, car.grade, 20 * u, w, 1), SOFT, SOFT, -1, 1);
        c.stat(tx, px1 - 36 * u, py0 + 206 * u, "POWER", std::to_string(hp_of(car.ps)) + " HP", 22 * u);
        c.stat(tx, px1 - 36 * u, py0 + 248 * u, "WEIGHT", thousands((uint32_t)lb_of(car.kg)) + " lb", 22 * u);
        c.stat(tx, px1 - 36 * u, py0 + 290 * u, "NEW PRICE", thousands(car.price) + " Cr.", 22 * u);
    }
    // the description
    float bx0 = c.X0 + 300 * u, bx1 = c.X1 - 96 * u, by0 = 590 * u, by1 = 960 * u;
    c.slant(bx0, by0, bx1, by1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(bx0, by0, bx1, by0 + 6 * u, DEALER, DEALER_D);
    float ty0 = by0 + 44 * u;
    if (t) {
        for (const std::string& s : t->sub) {
            c.text(s, bx0 + 44 * u, ty0, 22 * u, rgba(255, 206, 120), rgba(255, 176, 70), -1, 1);
            ty0 += 36 * u;
        }
        // two columns, the paragraphs flowing from the first into the second; the text is
        // made smaller until it fits
        float gap = 56 * u, colw = (bx1 - bx0 - 88 * u - gap) / 2, room = by1 - 30 * u - ty0;
        std::vector<std::pair<std::string, bool>> lines;   // a line, the last of its paragraph
        float cap = 22 * u, lh = 0;
        for (; cap > 14 * u; cap -= 1 * u) {
            lines.clear();
            for (const std::string& p : t->paras) {
                std::vector<std::string> ws = fe_wrap(p, cap, colw);
                for (size_t i = 0; i < ws.size(); i++) lines.push_back({ws[i], i + 1 == ws.size()});
            }
            lh = cap * 1.6f;
            float h = 0;
            for (const auto& l : lines) h += lh + (l.second ? lh * 0.4f : 0);
            if (h / 2 + lh <= room) break;
        }
        // split near the middle, at a line
        float total = 0;
        for (const auto& l : lines) total += lh + (l.second ? lh * 0.4f : 0);
        float y = ty0 + cap * 0.5f, x = bx0 + 44 * u, acc = 0;
        bool second = false;
        for (const auto& l : lines) {
            if (!second && acc >= total / 2 - lh * 0.5f) {
                second = true;
                x += colw + gap;
                y = ty0 + cap * 0.5f;
            }
            c.text(l.first, x, y, cap, SOFT, SOFT, -1, 1);
            float step = lh + (l.second ? lh * 0.4f : 0);
            y += step;
            acc += step;
        }
        float gx = bx0 + 44 * u + colw + gap * 0.5f;
        c.rect(gx, ty0 - 10 * u, gx + 1.5f * u, by1 - 40 * u, rgba(255, 255, 255, 24), rgba(255, 255, 255, 24));
    }
    c.footer({{1, "Back"}});
}

// ---- used: buy or sell ---------------------------------------------------------------

void used_hub(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.35f, crumb(v), "USED CAR");
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u, gap = 48 * u, cw = (x1 - x0 - gap) / 2, y0 = 268 * u, y1 = 820 * u;
    struct { const char* label; const char* kicker; const char* desc; int icon; } kItems[2] = {
        {"BUY", "USED CARS", "Look through this week's used cars. The list changes from day to day.", 1},
        {"SELL", "TRADE IN", "Sell one of the cars in your garage to the dealer.", 4}};
    for (int i = 0; i < nb && i < 2; i++) {
        bool sel = cur == i;
        float a = x0 + i * (cw + gap), lift = sel ? 12 * u : 0;
        panel(c, a, y0 - lift, a + cw, y1 - lift, sel);
        choice_icon(c, kItems[i].icon, a + cw * 0.5f, y0 - lift + 170 * u, 100 * u, sel ? ACCENT : SOFT, sel ? rgba(24, 27, 36) : rgba(14, 16, 22));
        c.layer();
        c.text(kItems[i].kicker, a + 48 * u, y0 - lift + 340 * u, 18 * u, sel ? ACCENT : DIM, sel ? rgba(255, 150, 80) : DIM, -1, 1);
        c.text(kItems[i].label, a + 44 * u, y0 - lift + 400 * u, 64 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 3 * u);
        float ly = y0 - lift + 470 * u;
        for (const std::string& l : fe_wrap(kItems[i].desc, 22 * u, cw - 96 * u)) {
            c.text(l, a + 48 * u, ly, 22 * u, sel ? SOFT : DIM, sel ? SOFT : DIM, -1, 1);
            ly += 36 * u;
        }
    }
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

// ---- the used car list ---------------------------------------------------------------
//
// The game's list widget prints one row per car (name, then the price at
// the right, about 30 px apart) and marks the row under its cursor with a
// box; rows are read from those strings, the cursor from that box.
void used_list(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_dealer", 0.55f, crumb(v, "USED CAR"), "USED CAR LIST");
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);
    uint32_t credits = mem_r32(CREDITS);
    struct Car { float y; std::string name, price; };
    std::vector<Car> rows;
    // rows scrolled out of the list are still drawn (clipped by the game): only those in its view
    for (const TextRow& t : text_rows(-1e9f, 0, 1e9f, 392)) {
        std::string name = row_text(t, -1e9f, 440), price = digits(row_text(t, 440, 1e9f));
        if (name.empty() || price.empty() || name == "Day") continue;
        rows.push_back({t.y, name, price});
    }
    // the cursor's box: the widest box behind a row
    int hl = -1;
    float best = 0;
    for (const FeBox& b : fe_boxes()) {
        float w = b.x1 - b.x0, my = (b.y0 + b.y1) * 0.5f;
        if (w < 300 || b.y1 - b.y0 > 40) continue;
        for (size_t i = 0; i < rows.size(); i++)
            if (std::fabs(rows[i].y - my) < 10 && w > best) { best = w; hl = (int)i; }
    }
    bool on_list = cur == 0;
    float x0 = c.X0 + 300 * u, x1 = c.X0 + 1250 * u, y0 = 236 * u;
    float rh = std::min(50 * u, (590 * u) / std::max<size_t>(1, rows.size()) - 4 * u);
    c.slant(x0, y0, x1, 900 * u, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, DEALER, DEALER_D);
    c.text("CAR", x0 + 40 * u, y0 + 40 * u, 16 * u, DIM, DIM, -1, 1);
    c.text("PRICE", x1 - 40 * u, y0 + 40 * u, 16 * u, DIM, DIM, 1, 1);
    float ry = y0 + 70 * u;
    for (size_t i = 0; i < rows.size() && i < 16; i++, ry += rh + 4 * u) {
        bool sel = (int)i == hl;
        c.card(x0 + 20 * u + (sel ? 14 * u : 0), ry, x1 - 20 * u, ry + rh, sel && on_list, false, DEALER);
        uint32_t tc = sel && on_list ? INK : WHITE;
        uint32_t pc = (uint32_t)std::strtoul(rows[i].price.c_str(), nullptr, 10) > credits ? RED_SOFT
                      : sel && on_list ? INK : rgba(255, 206, 120);
        float my = ry + rh * 0.5f;
        c.text(rows[i].name, x0 + 70 * u + (sel ? 14 * u : 0), my, 22 * u, tc, tc, -1, 1);
        c.text(thousands((uint32_t)std::strtoul(rows[i].price.c_str(), nullptr, 10)) + " Cr.", x1 - 50 * u, my, 22 * u, pc, pc, 1, 1);
    }
    if (rows.empty()) c.text("No used cars today.", x0 + 40 * u, y0 + 120 * u, 24 * u, SOFT, SOFT, -1, 1);
    // the row under the cursor
    float px0 = x1 + 40 * u, px1 = c.X1 - 96 * u, py0 = 236 * u;
    c.slant(px0, py0, px1, 900 * u, 0, PANEL, PANEL_D, 1.5f * u);
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u;
    if (const char* lg = logo_of(v)) {
        c.layer();
        c.logo(lg, (px0 + px1) * 0.5f, py0 + 150 * u, 150 * u);
    }
    c.layer();
    c.text("USED CARS", tx, py0 + 300 * u, 17 * u, DEALER, rgba(255, 196, 90), -1, 1);
    c.text("THIS WEEK'S CARS", tx, py0 + 330 * u, 15 * u, DIM, DIM, -1, 1);
    if (hl >= 0) {
        float y = py0 + 400 * u;
        for (const std::string& l : fe_wrap(rows[hl].name, 30 * u, w)) {
            c.text(l, tx, y, 30 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
            y += 42 * u;
        }
        c.stat(tx, px1 - 40 * u, 760 * u, "PRICE", thousands((uint32_t)std::strtoul(rows[hl].price.c_str(), nullptr, 10)) + " Cr.", 26 * u);
    }
    c.stat(tx, px1 - 40 * u, 830 * u, "YOUR CREDITS", thousands(credits) + " Cr.", 22 * u);
    c.footer({{3, "Choose"}, {0, "Look at the car"}, {1, "Back"}});
}

// ---- specifications --------------------------------------------------------------------

void car_spec(FeCanvas& c, const View& v) {
    float u = c.u;
    FeGtCar car = fe_gt_car(info_car());
    gt_frame(c, "fe_garage", 0.6f, crumb(v, "SPECIFICATIONS"), car.ok ? car.name : "SPECIFICATIONS");
    int nb = own_links(v), cur = v.sel;
    gt_rail(c, v.rail, true);
    struct Row { std::string label, value; };
    std::vector<Row> rows;
    for (const TextRow& t : text_rows(80, 55, 640, 400)) {
        std::string l = row_text(t, -1e9f, 262), val = row_text(t, 262, 1e9f);
        if (l.empty() && val.empty()) continue;
        rows.push_back({l, val});
    }
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u, y0 = 236 * u;
    c.slant(x0, y0, x1, 900 * u, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, DEALER, DEALER_D);
    if (car.ok) {
        if (car.logo) {
            c.layer();
            c.logo(car.logo, x0 + 90 * u, y0 + 86 * u, 72 * u);
            c.layer();
        }
        c.text(car.name, x0 + 160 * u, y0 + 70 * u, 34 * u, WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text(car.grade, x0 + 162 * u, y0 + 112 * u, 22 * u, SOFT, SOFT, -1, 1);
    }
    // two columns of rows
    float ty = y0 + 176 * u, rh = 40 * u, colw = (x1 - x0 - 120 * u) / 2;
    size_t half = (rows.size() + 1) / 2;
    for (size_t i = 0; i < rows.size(); i++) {
        float cx0 = x0 + 40 * u + (i >= half ? colw + 40 * u : 0), y = ty + (float)(i % half) * rh;
        c.text(rows[i].label, cx0, y, 18 * u, DIM, DIM, -1, 1);
        c.text(rows[i].value, cx0 + colw, y, 22 * u, WHITE, SOFT, 1, 1);
        c.rect(cx0, y + 20 * u, cx0 + colw, y + 21.5f * u, rgba(255, 255, 255, 26), rgba(255, 255, 255, 26));
    }
    int i_page = button_link(v, v.sub == 1 ? "CARSPEC_2" : "CARSPEC_1");
    if (i_page >= 0) {
        bool sel = cur == i_page;
        float bx1 = x1 - 40 * u, bx0 = bx1 - 280 * u, by0 = 840 * u - 36 * u, by1 = 840 * u + 20 * u;
        action(c, bx0, by0, bx1, by1, v.sub == 1 ? "NEXT PAGE  >" : "<  FIRST PAGE", "", sel, false);
    }
    if (i_page >= 0 || v.sub == 2) c.text(v.sub == 1 ? "PAGE 1 / 2" : "PAGE 2 / 2", x0 + 40 * u, 840 * u - 8 * u, 18 * u, DIM, DIM, -1, 1);
    c.footer({{0, "Select"}, {1, "Back"}});
}

// ---- buying -----------------------------------------------------------------------------

void buy_dialog(FeCanvas& c, const View& v, bool bought, bool poor = false) {
    float u = c.u;
    FeGtCar car = fe_gt_car(info_car());
    gt_frame(c, "fe_dealer", 0.6f, crumb(v), poor ? "NOT ENOUGH CREDITS" : bought ? "YOU HAVE BOUGHT" : "BUY THIS CAR?");
    int cur = v.sel;
    uint32_t credits = mem_r32(CREDITS);
    float x0 = c.X0 + 420 * u, x1 = c.X1 - 420 * u, y0 = 330 * u, y1 = 820 * u;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, poor ? rgba(220, 36, 40) : bought ? GREEN : DEALER, poor ? rgba(130, 14, 20) : bought ? rgba(40, 150, 80) : DEALER_D);
    float lx = x0 + 150 * u, ly = y0 + 170 * u;
    if (car.logo) {
        c.layer();
        c.logo(car.logo, lx, ly, 150 * u);
        c.layer();
    }
    float tx = lx + 150 * u, w = x1 - tx - 60 * u;
    c.text(poor ? "YOU CANNOT AFFORD IT YET" : bought ? "WELCOME TO YOUR GARAGE" : "WILL YOU BUY?", tx, y0 + 82 * u, 18 * u,
           poor ? RED_SOFT : bought ? GREEN : DEALER, poor ? RED_SOFT : bought ? GREEN : rgba(255, 196, 90), -1, 1);
    c.text(car.name, tx, y0 + 140 * u, fit(c, car.name, 44 * u, w), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text(car.grade, tx, y0 + 188 * u, fit(c, car.grade, 24 * u, w, 1), SOFT, SOFT, -1, 1);
    if (poor) {
        uint32_t price = g_info_price ? g_info_price : car.price;
        c.stat(tx, x1 - 60 * u, y0 + 262 * u, "PRICE", thousands(price) + " Cr.", 26 * u);
        c.stat(tx, x1 - 60 * u, y0 + 318 * u, "YOUR CREDITS", thousands(credits) + " Cr.", 22 * u);
        c.text("Win prize money in the races, then come back for it.", tx, y0 + 372 * u, 19 * u, SOFT, SOFT, -1, 1);
    } else if (!bought) {
        uint32_t price = g_info_price ? g_info_price : car.price;   // the info page's (a used car's own price)
        c.stat(tx, x1 - 60 * u, y0 + 262 * u, "PRICE", thousands(price) + " Cr.", 26 * u);
        c.stat(tx, x1 - 60 * u, y0 + 318 * u, credits >= price ? "CREDITS AFTER" : "YOUR CREDITS",
               thousands(credits >= price ? credits - price : credits) + " Cr.", 22 * u);
    } else {
        c.stat(tx, x1 - 60 * u, y0 + 270 * u, "CREDITS LEFT", thousands(credits) + " Cr.", 26 * u);
        c.text("It is now the car you drive. Find it under My Home  /  Garage.", tx, y0 + 330 * u, 19 * u, SOFT, SOFT, -1, 1);
    }
    float by0 = y1 - 130 * u, by1 = y1 - 40 * u;
    if (bought || poor) {
        int i_ok = link_index(v.page, poor ? "POOR_OK" : "OK");
        action(c, x1 - 360 * u, by0, x1 - 60 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        int i_yes = link_index(v.page, "BUY_OK"), i_no = link_index(v.page, "CANCEL");
        float bw = 300 * u;
        action(c, x1 - 60 * u - 2 * bw - 30 * u, by0, x1 - 60 * u - bw - 30 * u, by1, "YES", "Buy it", i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 60 * u - bw, by0, x1 - 60 * u, by1, "NO", "Not now", i_no >= 0 && cur == i_no, false);
    }
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// A car bought while another is in use: "get into it now?" (BUY-CAR-CONF), then CHANGE.
void getin_dialog(FeCanvas& c, const View& v) {
    float u = c.u;
    bool done = v.kind == K_GOTIN;
    FeGtCar car = done ? fe_gt_current_car() : fe_gt_car(info_car());
    gt_frame(c, "fe_dealer", 0.6f, crumb(v), done ? "YOUR NEW CAR" : "YOU HAVE BOUGHT");
    int cur = v.sel;
    float x0 = c.X0 + 420 * u, x1 = c.X1 - 420 * u, y0 = 330 * u, y1 = 820 * u;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, GREEN, rgba(40, 150, 80));
    float lx = x0 + 150 * u, ly = y0 + 170 * u;
    if (car.logo) {
        c.layer();
        c.logo(car.logo, lx, ly, 150 * u);
        c.layer();
    }
    float tx = lx + 150 * u, w = x1 - tx - 60 * u;
    c.text(done ? "YOU HAVE GOTTEN INTO" : "HAS BEEN PURCHASED", tx, y0 + 82 * u, 18 * u, GREEN, GREEN, -1, 1);
    c.text(car.name, tx, y0 + 140 * u, fit(c, car.name, 44 * u, w), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text(car.grade, tx, y0 + 188 * u, fit(c, car.grade, 24 * u, w, 1), SOFT, SOFT, -1, 1);
    c.stat(tx, x1 - 60 * u, y0 + 270 * u, "CREDITS LEFT", thousands(mem_r32(CREDITS)) + " Cr.", 26 * u);
    c.text(done ? "It is now the car you drive." : "Will you get into the car now?", tx, y0 + 330 * u, 19 * u,
           done ? SOFT : rgba(255, 196, 90), done ? SOFT : rgba(255, 196, 90), -1, 1);
    float by0 = y1 - 130 * u, by1 = y1 - 40 * u, bw = 300 * u;
    if (done) {
        int i_ok = link_index(v.page, "OK");
        action(c, x1 - 60 * u - bw, by0, x1 - 60 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        int i_yes = link_index(v.page, "BUY_CHANGE_OK"), i_no = link_index(v.page, "CANCEL");
        action(c, x1 - 60 * u - 2 * bw - 30 * u, by0, x1 - 60 * u - bw - 30 * u, by1, "YES", "Drive it now", i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 60 * u - bw, by0, x1 - 60 * u, by1, "NO", "Keep my car", i_no >= 0 && cur == i_no, false);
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

// The car the parts are for: the car in use.
void your_car(FeCanvas& c, float x0, float y0, float x1, float y1) {
    float u = c.u;
    FeGtCar car = fe_gt_current_car();
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x0 + 8 * u, y1, ACCENT, ACCENT_D);
    c.text("FOR YOUR CAR", x0 + 36 * u, y0 + 34 * u, 15 * u, DIM, DIM, -1, 1);
    float my = (y0 + y1) * 0.5f + 14 * u, tx = x0 + 36 * u;
    if (car.ok && car.logo) {
        c.layer();
        c.logo(car.logo, tx + 30 * u, my, 48 * u);
        c.layer();
        tx += 78 * u;
    }
    if (car.ok) {
        c.text(car.name, tx, my - 10 * u, fit(c, car.name, 28 * u, x1 - tx - 30 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text(car.grade, tx, my + 22 * u, fit(c, car.grade, 17 * u, x1 - tx - 30 * u, 1), SOFT, SOFT, -1, 1);
    } else {
        c.text("No car: buy one to fit parts.", tx, my, 22 * u, SOFT, SOFT, -1, 1);
    }
}

void shop_hub(FeCanvas& c, const View& v) {
    float u = c.u;
    bool tuner = v.shop != v.maker->key;
    gt_frame(c, "fe_workshop", 0.25f, crumb(v), tuner ? shop_name(v) : "TUNE UP");
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    c.text(tuner ? std::string("Works tuning parts from ") + shop_name(v) + ", fitted to the car you drive."
                 : std::string("The maker's own tuning parts, fitted to the car you drive."),
           c.X0 + 96 * u, 176 * u, 22 * u, SOFT, SOFT, -1, 1);
    float x0 = c.X0 + 300 * u, x1 = c.X1 - 96 * u - 470 * u, gap = 22 * u, y0 = 236 * u;
    float cw = (x1 - x0 - 3 * gap) / 4, ch = 312 * u;
    int shown = -1;
    for (int i = 0; i < own_links(v); i++) {
        std::string t = v.page.links[i].to;
        t = t.substr(0, t.find('.'));
        if (t.compare(0, v.shop.size() + 1, v.shop + "-") != 0) continue;
        int cat = category_of(t.substr(v.shop.size() + 1));
        if (cat < 0) continue;
        // the game's order: muffler, brake, engine, transmission / turbo, suspension, tire, others
        int slot = cat < 4 ? cat : cat;
        int col = slot % 4, row = slot / 4;
        float a = x0 + col * (cw + gap), b = y0 + row * (ch + gap);
        bool sel = cur == i;
        if (sel) shown = cat;
        panel(c, a, b - (sel ? 8 * u : 0), a + cw, b + ch - (sel ? 8 * u : 0), sel, 16);
        float lift = sel ? 8 * u : 0;
        float ix = a + cw * 0.5f, iy = b - lift + 118 * u;
        uint32_t bg = sel ? rgba(46, 34, 30) : rgba(24, 27, 35);
        c.disc(ix, iy, 96 * u, sel ? rgba(255, 140, 40, 70) : rgba(255, 255, 255, 18), rgba(255, 255, 255, 0));
        c.disc(ix, iy, 84 * u, bg, bg);
        c.image(category_tile(cat), ix - 74 * u, iy - 74 * u, ix + 74 * u, iy + 74 * u, sel ? WHITE : rgba(196, 200, 212));
        c.layer();
        c.text(kCats[cat].name, a + cw * 0.5f, b - lift + 252 * u, fit(c, kCats[cat].name, 26 * u, cw - 30 * u), WHITE, rgba(210, 218, 234), 0, 0, 0, 2 * u);
    }
    // the category under the pointer, and the car
    float px0 = x1 + 40 * u, px1 = c.X1 - 96 * u;
    c.slant(px0, y0, px1, 700 * u, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, y0, px1, y0 + 6 * u, DEALER, DEALER_D);
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u;
    c.text(tuner ? "WORKS TUNER" : "TUNING PARTS", tx, y0 + 52 * u, 17 * u, DEALER, rgba(255, 196, 90), -1, 1);
    c.text(tuner ? shop_name(v) : v.maker->name, tx, y0 + 104 * u, fit(c, tuner ? shop_name(v) : v.maker->name, 44 * u, w), WHITE,
           rgba(210, 218, 234), -1, 0, 0, 3 * u);
    if (shown >= 0) {
        c.text(kCats[shown].name, tx, y0 + 196 * u, 28 * u, ACCENT, rgba(255, 150, 80), -1, 0);
        float y = y0 + 246 * u;
        for (const std::string& l : fe_wrap(kCats[shown].desc, 21 * u, w)) {
            c.text(l, tx, y, 21 * u, SOFT, SOFT, -1, 1);
            y += 34 * u;
        }
    } else {
        float y = y0 + 196 * u;
        for (const std::string& l : fe_wrap("Choose a category of parts.", 21 * u, w)) {
            c.text(l, tx, y, 21 * u, SOFT, SOFT, -1, 1);
            y += 34 * u;
        }
    }
    your_car(c, px0, 730 * u, px1, 880 * u);
    c.footer({{2, "Move"}, {0, "Enter"}, {1, "Back"}});
}

void shop_category(FeCanvas& c, const View& v) {
    float u = c.u;
    const Category& cat = kCats[v.sub];
    gt_frame(c, "fe_workshop", 0.4f, shop_crumb(v), cat.name);
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    float x0 = c.X0 + 300 * u, x1 = c.X0 + 1110 * u, y0 = 236 * u;
    int shown = -1;
    std::vector<std::pair<int, const Part*>> items;
    for (int i = 0; i < own_links(v); i++) {
        std::string id = part_target(v.shop, v.page.links[i].to);
        if (!id.empty()) items.push_back({i, part_of(id)});
    }
    float rh = 104 * u, gap = 18 * u, y = y0;
    for (auto& it : items) {
        bool sel = cur == it.first;
        if (sel) shown = (int)(&it - &items[0]);
        c.card(x0 + (sel ? 18 * u : 0), y, x1, y + rh, sel, false, DEALER);
        uint32_t tc = sel ? INK : WHITE, dc = sel ? rgba(60, 64, 76) : DIM;
        c.text(it.second->name, x0 + 60 * u + (sel ? 18 * u : 0), y + 40 * u, 30 * u, tc, tc, -1, 0);
        std::string kind = *it.second->variant ? std::string("Choose from ") +
                               (it.second->variant[0] == 'S' && it.second->variant[1] == 't' ? "stages" : "several versions")
                                               : "One version";
        c.text(kind, x0 + 62 * u + (sel ? 18 * u : 0), y + 76 * u, 17 * u, dc, dc, -1, 1);
        y += rh + gap;
    }
    // the category: the game's emblem for it, and the part under the pointer
    float px0 = x1 + 40 * u, px1 = c.X1 - 96 * u;
    c.slant(px0, y0, px1, 700 * u, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, y0, px1, y0 + 6 * u, DEALER, DEALER_D);
    {
        float ix = px1 - 93 * u, iy = y0 + 83 * u;
        uint32_t bg = rgba(24, 27, 35);
        c.disc(ix, iy, 58 * u, bg, bg);
        c.image(category_tile(v.sub), ix - 44 * u, iy - 44 * u, ix + 44 * u, iy + 44 * u);
    }
    c.layer();
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u;
    c.text(shop_name(v), tx, y0 + 56 * u, 17 * u, DEALER, rgba(255, 196, 90), -1, 1);
    c.text(cat.name, tx, y0 + 104 * u, fit(c, cat.name, 40 * u, w - 140 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    const char* desc = shown >= 0 ? items[shown].second->desc : cat.desc;
    if (shown >= 0) c.text(items[shown].second->name, tx, y0 + 200 * u, fit(c, items[shown].second->name, 26 * u, w), ACCENT, rgba(255, 150, 80), -1, 0);
    float ty = y0 + 250 * u;
    for (const std::string& l : fe_wrap(desc, 20 * u, w)) {
        c.text(l, tx, ty, 20 * u, SOFT, SOFT, -1, 1);
        ty += 32 * u;
    }
    your_car(c, px0, 730 * u, px1, 880 * u);
    c.footer({{3, "Choose"}, {0, "Look at the part"}, {1, "Back"}});
}

// What the part page prints in its value box (x 440..525): the price (or "Purchased"),
// then current and new power.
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

void shop_part(FeCanvas& c, const View& v) {
    float u = c.u;
    const Part* p = part_of(v.part);
    const Category& cat = kCats[v.sub];
    gt_frame(c, "fe_workshop", 0.4f, shop_crumb(v, cat.name), p->name);
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    uint32_t credits = mem_r32(CREDITS);
    PartValues pv = part_values();
    uint32_t price = pv.price.empty() ? 0 : (uint32_t)std::strtoul(pv.price.c_str(), nullptr, 10);
    g_part_price = price;
    // the part: the game's drawing of it (its racing modification is the 3D car)
    float ix0 = c.X0 + 300 * u, ix1 = c.X0 + 1090 * u, iy0 = 236 * u, iy1 = 590 * u;
    c.rrect(ix0, iy0, ix1, iy1, 18 * u, rgba(10, 12, 16, 200), rgba(4, 5, 8, 220));
    if (v.part == "OTHERS1") {
        float sw = 214 * 2.6f * u, sh = 121 * 2.6f * u, cx = (ix0 + ix1) * 0.5f, cy = (iy0 + iy1) * 0.5f;
        c.game(92, 27, 306, 148, cx - sw * 0.5f, cy - sh * 0.5f, cx + sw * 0.5f, cy + sh * 0.5f);
    } else if (const char* pic = part_picture(v.part)) {   // the HD remake of the game's drawing of it
        // 2.2 : 1 pictures (tools/hd_parts.py ASPECT), fitted into the box
        float cx = (ix0 + ix1) * 0.5f, cy = (iy0 + iy1) * 0.5f;
        float w = std::min(ix1 - ix0 - 24 * u, (iy1 - iy0 - 24 * u) * 2.2f), h = w / 2.2f;
        c.image(pic, cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
    }
    c.layer();
    // the variants: the page's links to its siblings (tires: type circles, compound boxes;
    // stabilizers: a row per side)
    float cy = 618 * u;
    for (const ChipRow& row : part_chip_rows(v)) {
        float cx = ix0;
        if (!row.label.empty()) {
            std::string l = row.label;
            for (char& ch : l) ch = (char)std::toupper((unsigned char)ch);
            c.text(l, cx, cy + 26 * u, 16 * u, DIM, DIM, -1, 1);
            cx += 84 * u;
        }
        bool any = !row.chips.empty();
        for (const Chip& ch : row.chips) {
            bool sel = cur == ch.link;
            float w = c.text_w(ch.label, 20 * u, 1) + 56 * u, x1 = cx + w;
            if (sel) c.slant(cx - 6 * u, cy - 6 * u, x1 + 6 * u, cy + 58 * u, 10 * u, rgba(255, 112, 28, 80), rgba(255, 112, 28, 30), 10 * u);
            uint32_t a = sel ? rgba(250, 251, 255) : ch.active ? rgba(150, 62, 18, 240) : PANEL;
            uint32_t b = sel ? rgba(212, 218, 232) : ch.active ? rgba(96, 36, 10, 240) : PANEL_D;
            c.slant(cx, cy, x1, cy + 52 * u, 10 * u, a, b, 1.2f * u);
            if (ch.active) c.rect(cx + 8 * u, cy + 46 * u, x1 - 4 * u, cy + 52 * u, ACCENT, ACCENT_D);
            c.text(ch.label, cx + 28 * u, cy + 26 * u, 20 * u, sel ? INK : WHITE, sel ? INK : WHITE, -1, 1);
            cx = x1 + 14 * u;
        }
        if (any) cy += 68 * u;
    }
    // the part: name, description, price, power, BUY
    float px0 = ix1 + 40 * u, px1 = c.X1 - 96 * u, py0 = 236 * u, py1 = 900 * u;
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, DEALER, DEALER_D);
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u;
    c.text(std::string(shop_name(v)) + "  /  " + cat.name, tx, py0 + 50 * u, 16 * u, DEALER, rgba(255, 196, 90), -1, 1);
    c.text(p->name, tx, py0 + 100 * u, fit(c, p->name, 36 * u, w), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    if (*p->variant) c.text(p->variant, tx, py0 + 144 * u, 22 * u, ACCENT, rgba(255, 150, 80), -1, 1);
    float ty = py0 + 194 * u;
    for (const std::string& l : fe_wrap(p->desc, 19 * u, w)) {
        c.text(l, tx, ty, 19 * u, SOFT, SOFT, -1, 1);
        ty += 30 * u;
    }
    float sy = py1 - 290 * u;
    bool have_car = fe_gt_current_car().ok;
    std::string ps = pv.owned ? "Purchased" : price ? thousands(price) + " Cr." : have_car ? "Not for this car" : "No car";
    c.stat(tx, px1 - 40 * u, sy, "PRICE", ps, 26 * u);
    if (!pv.now.empty()) {
        c.stat(tx, px1 - 40 * u, sy + 50 * u, "POWER NOW", pv.now + " HP", 22 * u);
        int gain = pv.after.empty() ? 0 : atoi(pv.after.c_str()) - atoi(pv.now.c_str());
        c.stat(tx, px1 - 40 * u, sy + 94 * u, "WITH THIS PART", pv.after.empty() ? "" : pv.after + " HP  (+" + std::to_string(gain) + ")", 22 * u);
    }
    int i_buy = button_link(v, "BUY");
    bool can = price && credits >= price && !pv.owned;
    std::string sub = pv.owned ? "Already fitted" : !price ? (have_car ? "Does not fit your car" : "You have no car to fit it to") : can ? "Credits after: " + thousands(credits - price) + " Cr."
                                                                                       : "Not enough credits";
    if (i_buy >= 0) action(c, tx, py1 - 120 * u, px1 - 40 * u, py1 - 30 * u, "BUY", sub.c_str(), cur == i_buy, true);
    your_car(c, ix0, 770 * u, ix1, 900 * u);
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// Buying a part: "Will you buy?", "Fit it now?", "Installed".
void part_dialog(FeCanvas& c, const View& v) {
    float u = c.u;
    const Part* p = part_of(v.part);
    bool fitted = v.kind == K_PUTON || v.kind == K_PUTON2;
    bool need = v.kind == K_PARTNEED;
    const char* title = fitted ? "PART FITTED" : v.kind == K_PARTFIT ? "FIT IT NOW?" : v.kind == K_PARTPOOR ? "NOT ENOUGH CREDITS"
                      : v.kind == K_PARTDO ? "BUY AND FIT?" : need ? "NOT YET" : "BUY THIS PART?";
    gt_frame(c, "fe_workshop", 0.6f, shop_crumb(v, v.sub >= 0 ? kCats[v.sub].name : nullptr), title);
    int cur = v.sel;
    uint32_t credits = mem_r32(CREDITS);
    FeGtCar car = fe_gt_current_car();
    float x0 = c.X0 + 420 * u, x1 = c.X1 - 420 * u, y0 = 330 * u, y1 = 820 * u;
    uint32_t top = fitted ? GREEN : v.kind == K_PARTPOOR || need ? rgba(220, 36, 40) : DEALER;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, top, top);
    float tx = x0 + 60 * u, w = x1 - x0 - 120 * u;
    const char* kicker = fitted ? "INSTALLED SUCCESSFULLY" : v.kind == K_PARTFIT ? "PURCHASED" : v.kind == K_PARTPOOR ? "YOU CANNOT AFFORD IT YET"
                       : v.kind == K_PARTDO ? "WILL YOU BUY? IT IS FITTED STRAIGHT AWAY" : need ? "ONE STAGE AT A TIME" : "WILL YOU BUY?";
    c.text(kicker, tx, y0 + 70 * u, 18 * u, top, top, -1, 1);
    c.text(p->name, tx, y0 + 128 * u, fit(c, p->name, 44 * u, w), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    std::string line = *p->variant ? std::string(p->variant) : "";
    if (car.ok) line += (line.empty() ? "" : "  /  ") + std::string("for ") + car.name;
    c.text(line, tx, y0 + 178 * u, 22 * u, SOFT, SOFT, -1, 1);
    if (fitted) {
        // before and after, as the game prints them: two "nnnHP" strings (weight reduction: kg)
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
            c.text(a, tx, y0 + 270 * u, 40 * u, DIM, DIM, -1, 0);
            float wa = c.text_w(a, 40 * u, 0);
            c.quad(tx + wa + 30 * u, y0 + 258 * u, tx + wa + 60 * u, y0 + 270 * u, tx + wa + 30 * u, y0 + 282 * u, tx + wa + 30 * u, y0 + 258 * u, ACCENT, ACCENT);
            c.text(b, tx + wa + 90 * u, y0 + 270 * u, 40 * u, GREEN, GREEN, -1, 0, 0, 2 * u);
        } else {
            c.text("Fitted to your car.", tx, y0 + 270 * u, 22 * u, SOFT, SOFT, -1, 1);
        }
    } else if (v.kind == K_PARTFIT) {
        c.text("It is in your garage. Fit it to your car now?", tx, y0 + 260 * u, 22 * u, SOFT, SOFT, -1, 1);
    } else if (need) {
        // the game's message ("Stage 1 weight reduction required"), else one from the page name
        std::string msg;
        for (const TextRow& t : text_rows(0, 0, 640, 400)) {
            std::string s = row_text(t);
            if (s.find("required") != std::string::npos) msg = s;
        }
        if (msg.empty()) msg = "Stage " + v.page.name.substr(6) + " must be fitted first.";
        float y = y0 + 260 * u;
        for (const std::string& l : fe_wrap(msg, 26 * u, w)) {
            c.text(l, tx, y, 26 * u, WHITE, WHITE, -1, 1);
            y += 40 * u;
        }
    } else {
        c.stat(tx, x1 - 60 * u, y0 + 262 * u, "PRICE", thousands(g_part_price) + " Cr.", 26 * u);
        bool can = credits >= g_part_price;
        c.stat(tx, x1 - 60 * u, y0 + 318 * u, can && v.kind != K_PARTPOOR ? "CREDITS AFTER" : "YOUR CREDITS",
               thousands(can && v.kind != K_PARTPOOR ? credits - g_part_price : credits) + " Cr.", 22 * u);
    }
    float by0 = y1 - 130 * u, by1 = y1 - 40 * u, bw = 300 * u;
    int i_yes = -1, i_no = link_index(v.page, "CANCEL");
    for (const char* k : {"BUY_OK", "BUY_PUTON_OK", "DO_OK"})
        if (i_yes < 0) i_yes = link_index(v.page, k);
    if (fitted || v.kind == K_PARTPOOR || need) {
        int i_ok = link_index(v.page, v.kind == K_PARTPOOR ? "POOR_OK" : "OK");
        if (i_ok < 0 && v.page.links.size() == 1) i_ok = 0;
        action(c, x1 - 60 * u - bw, by0, x1 - 60 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        action(c, x1 - 60 * u - 2 * bw - 30 * u, by0, x1 - 60 * u - bw - 30 * u, by1, "YES", v.kind == K_PARTFIT ? "Fit it now" : v.kind == K_PARTDO ? "Buy and fit" : "Buy it",
               i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 60 * u - bw, by0, x1 - 60 * u, by1, "NO", v.kind == K_PARTFIT ? "Keep it for later" : "Not now", i_no >= 0 && cur == i_no, false);
    }
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

// ---- selling ------------------------------------------------------------------------------

void sell_page(FeCanvas& c, const View& v) {
    float u = c.u;
    gt_frame(c, "fe_garage", 0.0f, crumb(v, "USED CAR"), "SELL CAR");
    int cur = v.sel;
    gt_rail(c, v.rail, true);
    const FeGtCar& car = g_sell_car;
    // the price offered, as the game prints it (x 400.., y 335..380)
    std::string offer;
    for (const TextRow& t : text_rows(380, 320, 640, 395)) offer += digits(row_text(t));
    if (!offer.empty()) g_sell_price = (uint32_t)std::strtoul(offer.c_str(), nullptr, 10);
    float px0 = c.X1 - 96 * u - 560 * u, px1 = c.X1 - 96 * u, py0 = 236 * u, py1 = 900 * u;
    float tx = px0 + 40 * u, w = px1 - px0 - 80 * u;
    int i_sell = button_link(v, "USED_SELL");
    if (!car.ok) {   // no car in use: the game shows an empty spot and an offer of 0
        c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
        c.rect(px0, py0, px1, py0 + 6 * u, DEALER, DEALER_D);
        c.layer();
        c.text("TRADE IN", tx, py0 + 56 * u, 17 * u, DEALER, rgba(255, 196, 90), -1, 1);
        c.text("NO CAR IN USE", tx, py0 + 128 * u, fit(c, "NO CAR IN USE", 40 * u, w), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
        c.text(car.count ? "Choose a car in your garage to sell it." : "Your garage is empty.", tx, py0 + 172 * u,
               fit(c, "Choose a car in your garage to sell it.", 20 * u, w, 1), SOFT, SOFT, -1, 1);
        c.stat(tx, px1 - 40 * u, py0 + 270 * u, "YOUR CREDITS", thousands(mem_r32(CREDITS)) + " Cr.", 22 * u);
        if (i_sell >= 0) action(c, tx, py1 - 120 * u, px1 - 40 * u, py1 - 30 * u, "SELL", "No car to sell", cur == i_sell, false);
        c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
        return;
    }
    // the car: the game's 3D layer (its spot: x 108..305, y 33..163 of 320 x 240)
    float sx0 = 108, sy0 = 40, sx1 = 306, sy1 = 160, k = 3.4f * u;
    float cx = c.X0 + 830 * u, dw = (sx1 - sx0) * k, dh = (sy1 - sy0) * k, dy0 = 290 * u;
    c.game(sx0, sy0, sx1, sy1, cx - dw * 0.5f, dy0, cx + dw * 0.5f, dy0 + dh);
    c.slant(px0, py0, px1, py1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(px0, py0, px1, py0 + 6 * u, DEALER, DEALER_D);
    if (car.logo) {
        c.layer();
        c.logo(car.logo, px1 - 76 * u, py0 + 70 * u, 62 * u);
    }
    c.layer();
    c.text("TRADE IN", tx, py0 + 56 * u, 17 * u, DEALER, rgba(255, 196, 90), -1, 1);
    c.text(car.name, tx, py0 + 128 * u, fit(c, car.name, 40 * u, w - 90 * u), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text(car.grade, tx, py0 + 172 * u, fit(c, car.grade, 22 * u, w, 1), SOFT, SOFT, -1, 1);
    c.text("PRICE OFFERED FOR YOUR CAR", tx, py0 + 270 * u, 16 * u, DIM, DIM, -1, 1);
    c.text(g_sell_price ? thousands(g_sell_price) + " Cr." : "", tx, py0 + 330 * u, 52 * u, rgba(255, 206, 120), rgba(255, 176, 70), -1, 0, 0, 3 * u);
    uint32_t credits = mem_r32(CREDITS);
    c.stat(tx, px1 - 40 * u, py0 + 410 * u, "CREDITS AFTER", thousands(credits + g_sell_price) + " Cr.", 22 * u);
    if (i_sell >= 0) action(c, tx, py1 - 120 * u, px1 - 40 * u, py1 - 30 * u, "SELL", "Sell this car to the dealer", cur == i_sell, true);
    c.footer({{2, "Move"}, {0, "Select"}, {1, "Back"}});
}

void sell_dialog(FeCanvas& c, const View& v) {
    float u = c.u;
    bool sold = v.kind == K_SOLD;
    gt_frame(c, "fe_dealer", 0.6f, crumb(v, "USED CAR"), sold ? "SOLD" : "SELL THIS CAR?");
    int cur = v.sel;
    const FeGtCar& car = g_sell_car;
    float x0 = c.X0 + 420 * u, x1 = c.X1 - 420 * u, y0 = 330 * u, y1 = 820 * u;
    c.slant(x0, y0, x1, y1, 0, PANEL, PANEL_D, 1.5f * u);
    c.rect(x0, y0, x1, y0 + 6 * u, sold ? GREEN : DEALER, sold ? rgba(40, 150, 80) : DEALER_D);
    float lx = x0 + 150 * u, ly = y0 + 170 * u;
    if (car.logo) {
        c.layer();
        c.logo(car.logo, lx, ly, 150 * u);
        c.layer();
    }
    float tx = lx + 150 * u, w = x1 - tx - 60 * u;
    c.text(sold ? "HAS BEEN SOLD" : "DO YOU WANT TO SELL?", tx, y0 + 82 * u, 18 * u, sold ? GREEN : DEALER, sold ? GREEN : rgba(255, 196, 90), -1, 1);
    c.text(car.name, tx, y0 + 140 * u, fit(c, car.name, 44 * u, w), WHITE, rgba(210, 218, 234), -1, 0, 0, 2 * u);
    c.text(car.grade, tx, y0 + 188 * u, fit(c, car.grade, 24 * u, w, 1), SOFT, SOFT, -1, 1);
    uint32_t credits = mem_r32(CREDITS);
    if (sold) c.stat(tx, x1 - 60 * u, y0 + 270 * u, "YOUR CREDITS", thousands(credits) + " Cr.", 26 * u);
    else {
        c.stat(tx, x1 - 60 * u, y0 + 262 * u, "PRICE OFFERED", thousands(g_sell_price) + " Cr.", 26 * u);
        c.stat(tx, x1 - 60 * u, y0 + 318 * u, "CREDITS AFTER", thousands(credits + g_sell_price) + " Cr.", 22 * u);
    }
    float by0 = y1 - 130 * u, by1 = y1 - 40 * u, bw = 300 * u;
    if (sold) {
        int i_ok = link_index(v.page, "OK");
        action(c, x1 - 60 * u - bw, by0, x1 - 60 * u, by1, "OK", "", i_ok >= 0 && cur == i_ok, true);
    } else {
        int i_yes = link_index(v.page, "SELL_OK"), i_no = link_index(v.page, "CANCEL");
        action(c, x1 - 60 * u - 2 * bw - 30 * u, by0, x1 - 60 * u - bw - 30 * u, by1, "YES", "Sell it", i_yes >= 0 && cur == i_yes, true);
        action(c, x1 - 60 * u - bw, by0, x1 - 60 * u, by1, "NO", "Keep it", i_no >= 0 && cur == i_no, false);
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
