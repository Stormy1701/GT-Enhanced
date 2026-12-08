// News and announcements for the title screen's tile (news.h).
//
// The news site (github.com/Stormy1701/recomp-news) builds JSON feeds from the
// posts uploaded there and serves them from GitHub Pages:
//   <base>/feeds/general.json   every game
//   <base>/feeds/gte.json       Gran Turismo Enhanced
// Both are fetched once per run from a thread, the first time the title screen
// is shown; each good answer is kept in cache/news_<feed>.json, which is read
// first so the tile has the last news straight away and when offline. A failed
// download changes nothing. [news] enabled=0 turns it off, url= points it at
// another copy of the site.
#include "news.h"
#include <algorithm>
#include <atomic>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include "json_lite.h"
#include "rt.h"
#include "updater.h"

int config_int(const char* key, int def);
std::string config_str(const char* key, const char* def);

namespace {

constexpr const char* kDefaultBase = "https://stormy1701.github.io/recomp-news";
constexpr const char* kFeeds[2] = {"general", "gte"};
constexpr int kSchema = 1;

std::mutex g_mu;
std::vector<NewsItem> g_feed[2];   // per feed, as last read
std::atomic<bool> g_started{false};

std::string now_iso() {
    time_t t = time(nullptr);
    tm g{};
    gmtime_s(&g, &t);
    char b[32];
    strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S", &g);
    return b;
}

// UTF-8 -> what the UI font can draw (ASCII): typographic quotes, dashes and
// accented Latin letters folded, anything else left out.
std::string ascii(const std::string& s) {
    static const char* kLatin1 =   // U+00C0..U+00FF
        "AAAAAAACEEEEIIII" "DNOOOOOxOUUUUYTs" "aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";
    std::string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp = c;
        int n = 1;
        if (c >= 0xF0) n = 4, cp = c & 7;
        else if (c >= 0xE0) n = 3, cp = c & 15;
        else if (c >= 0xC0) n = 2, cp = c & 31;
        if (n > 1) {
            if (i + n > s.size()) break;
            for (int k = 1; k < n; k++) cp = cp << 6 | ((unsigned char)s[i + k] & 63);
        }
        i += n;
        if (cp == '\n' || cp == '\r' || cp == '\t' || cp == 0xA0) cp = ' ';
        if (cp >= 32 && cp < 127) o += (char)cp;
        else if (cp >= 0xC0 && cp <= 0xFF) o += kLatin1[cp - 0xC0];
        else if (cp == 0x2018 || cp == 0x2019 || cp == 0x2032) o += '\'';
        else if (cp == 0x201C || cp == 0x201D || cp == 0x2033) o += '"';
        else if (cp >= 0x2010 && cp <= 0x2015) o += '-';
        else if (cp == 0x2026) o += "...";
        else if (cp == 0x2022 || cp == 0x00B7) o += '-';
        else if (cp == 0x00A9) o += "(c)";
        else if (cp == 0x2122) o += "TM";
    }
    // collapse runs of spaces
    std::string r;
    for (char ch : o)
        if (!(ch == ' ' && (r.empty() || r.back() == ' '))) r += ch;
    while (!r.empty() && r.back() == ' ') r.pop_back();
    return r;
}

// A feed's JSON -> its live items. False if it isn't a feed we can read.
bool parse_feed(const std::string& body, const char* want, std::vector<NewsItem>& out) {
    jsonlite::Parser p{body.data(), body.data() + body.size()};
    jsonlite::Json j = p.value();
    if (p.fail || j.t != jsonlite::Json::OBJ) return false;
    if ((int)j["schema"].n != kSchema || j["feed"].str() != want) return false;
    std::string now = now_iso();
    out.clear();
    for (const jsonlite::Json& it : j["items"].a) {
        NewsItem n;
        n.id = it["id"].str();
        n.title = ascii(it["title"].str());
        n.summary = ascii(it["summary"].str());
        n.date = it["date"].str();
        n.announcement = it["type"].str() == "announcement";
        n.pinned = it["pinned"].t == jsonlite::Json::BOOL && it["pinned"].b;
        std::string exp = it["expires"].str();
        if (n.id.empty() || n.title.empty()) continue;
        if (!exp.empty() && exp.compare(0, 19, now) <= 0) continue;   // a cached copy may be older than the expiry
        if (!n.date.empty() && n.date.compare(0, 19, now) > 0) continue;
        out.push_back(std::move(n));
    }
    return true;
}

std::string cache_path(const char* feed) { return std::string("cache/news_") + feed + ".json"; }

void load_cache() {
    for (int f = 0; f < 2; f++) {
        std::ifstream in(cache_path(kFeeds[f]), std::ios::binary);
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        std::vector<NewsItem> items;
        if (parse_feed(ss.str(), kFeeds[f], items)) {
            std::lock_guard<std::mutex> lk(g_mu);
            g_feed[f] = std::move(items);
        }
    }
}

void fetch(std::string base) {
    while (!base.empty() && base.back() == '/') base.pop_back();
    for (int f = 0; f < 2; f++) {
        std::string url = base + "/feeds/" + kFeeds[f] + ".json", body, err;
        int status = https_get_text(url, body, err, 2u << 20);
        std::vector<NewsItem> items;
        if (status != 200 || !parse_feed(body, kFeeds[f], items)) {
            rt_log(0, "news: %s: %s", kFeeds[f], status == 0 ? err.c_str() : status == 200 ? "not a feed" : "HTTP error");
            continue;
        }
        rt_log(0, "news: %s: %d item(s)", kFeeds[f], (int)items.size());
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_feed[f] = std::move(items);
        }
        std::error_code ec;
        std::filesystem::create_directories("cache", ec);
        std::string path = cache_path(kFeeds[f]), tmp = path + ".tmp";
        {
            std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
            o.write(body.data(), (std::streamsize)body.size());
            if (!o) continue;
        }
        std::filesystem::rename(tmp, path, ec);
    }
}

}  // namespace

void news_start() {
    if (g_started.exchange(true)) return;
    if (!config_int("news.enabled", 1)) return;
    load_cache();
    std::string base = config_str("news.url", kDefaultBase);
    if (base.rfind("https://", 0) != 0) base = kDefaultBase;
    std::thread(fetch, base).detach();
}

std::vector<NewsItem> news_items() {
    std::vector<NewsItem> all;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        all = g_feed[1];
        all.insert(all.end(), g_feed[0].begin(), g_feed[0].end());
    }
    std::stable_sort(all.begin(), all.end(), [](const NewsItem& a, const NewsItem& b) {
        if (a.pinned != b.pinned) return a.pinned;
        return a.date > b.date;
    });
    return all;
}

std::string news_date_text(const std::string& iso) {
    static const char* kMon[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    int y = 0, m = 0, d = 0;
    if (sscanf(iso.c_str(), "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12) return "";
    return std::to_string(d) + " " + kMon[m - 1] + " " + std::to_string(y);
}

bool news_is_recent(const std::string& iso) {
    tm t{};
    if (sscanf(iso.c_str(), "%d-%d-%dT%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min) < 3) return false;
    t.tm_year -= 1900, t.tm_mon -= 1;
    time_t then = _mkgmtime(&t);
    return then != -1 && difftime(time(nullptr), then) < 7 * 86400.0;
}
