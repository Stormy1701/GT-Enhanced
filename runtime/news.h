// News and announcements from the recomps' news site (github.com/Stormy1701/recomp-news,
// published on GitHub Pages): the general feed and this game's own, merged, shown in a
// tile on the title screen (front_end.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct NewsItem {
    std::string id;        // "gte/2026-12-08-version-1-2", stable
    bool announcement = false;
    bool pinned = false;
    std::string title;     // plain ASCII (the UI font has nothing else)
    std::string summary;   // plain ASCII, one paragraph
    std::string date;      // ISO 8601 UTC, "2026-12-08T11:04:15.000Z"
};

// Starts the download once (a thread; the last copy that came in is read from the
// cache at once, so the tile works offline). Off with [news] enabled=0.
void news_start();
// Live items, pinned first, then newest; changes when the download lands.
std::vector<NewsItem> news_items();
// "8 DEC 2026" from an item's date.
std::string news_date_text(const std::string& iso);
// The item is from the last week.
bool news_is_recent(const std::string& iso);
