// HD course maps for the redrawn front end: the Arcade course select and
// Custom Race. Each course's outline is the chain of its track sections'
// start points (course_maps.inc, written by tools/course_maps.py from the
// course geometry; the race HUD's map follows the same chain live), drawn as
// vector strokes at output resolution: a dark verge, the road, the start /
// finish line, an arrow for the direction of the lap and a light running
// round the lap. "rev_" courses run the other way.
#include "front_end.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

struct CourseMapDef { const char* file; const float (*pts)[2]; int n; };
#include "course_maps.inc"

using namespace fe;

const CourseMapDef* find(const std::string& name, bool& reverse) {
    std::string f = name;
    reverse = false;
    if (f.rfind("arcade_", 0) == 0) f = f.substr(7);
    if (f.rfind("2p_", 0) == 0) f = f.substr(3);
    if (f.rfind("rev_", 0) == 0) { f = f.substr(4); reverse = true; }
    for (const CourseMapDef& d : kCourseMaps)
        if (f == d.file) return &d;
    return nullptr;
}

// The outline smoothed (Catmull-Rom through the section starts), in metres:
// x east, y south (screen down = world -Z, like the game's own maps).
const std::vector<float>& smooth(const CourseMapDef& d) {
    static std::vector<std::pair<const CourseMapDef*, std::vector<float>>> cache;
    for (auto& e : cache)
        if (e.first == &d) return e.second;
    std::vector<float> out;
    int m = d.n;
    auto C = [&](int i, int k) { int j = ((i % m) + m) % m; return k == 0 ? d.pts[j][0] : -d.pts[j][1]; };
    for (int i = 0; i < m; i++) {
        float len = std::hypot(C(i + 1, 0) - C(i, 0), C(i + 1, 1) - C(i, 1));
        int sub = std::clamp((int)std::ceil(len / 2.0f), 1, 24);   // a point every ~2 m
        for (int s = 0; s < sub; s++) {
            float t = (float)s / sub, t2 = t * t, t3 = t2 * t;
            for (int k = 0; k < 2; k++) {
                float p0 = C(i - 1, k), p1 = C(i, k), p2 = C(i + 1, k), p3 = C(i + 2, k);
                out.push_back(0.5f * (2 * p1 + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 +
                                      (-p0 + 3 * p1 - 3 * p2 + p3) * t3));
            }
        }
    }
    cache.push_back({&d, std::move(out)});
    return cache.back().second;
}

}  // namespace

bool fe_course_map(FeCanvas& c, const std::string& course, float x0, float y0, float x1, float y1, bool dim) {
    bool rev = false;
    const CourseMapDef* d = find(course, rev);
    if (!d || d->n < 3) return false;
    const std::vector<float>& p = smooth(*d);
    size_t n = p.size() / 2;
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (size_t i = 0; i < n; i++) {
        minx = std::min(minx, p[2 * i]); maxx = std::max(maxx, p[2 * i]);
        miny = std::min(miny, p[2 * i + 1]); maxy = std::max(maxy, p[2 * i + 1]);
    }
    float u = c.u, pad = 26 * u;
    float s = std::min((x1 - x0 - 2 * pad) / std::max(1.0f, maxx - minx), (y1 - y0 - 2 * pad) / std::max(1.0f, maxy - miny));
    float ox = (x0 + x1) * 0.5f - (minx + maxx) * 0.5f * s, oy = (y0 + y1) * 0.5f - (miny + maxy) * 0.5f * s;
    auto X = [&](size_t i) { return ox + p[2 * (i % n)] * s; };
    auto Y = [&](size_t i) { return oy + p[2 * (i % n) + 1] * s; };

    UiItem st;
    st.kind = UiItem::STROKE;
    st.align = 1;   // closed
    st.pts.resize(2 * n);
    for (size_t i = 0; i < n; i++) { st.pts[2 * i] = X(i); st.pts[2 * i + 1] = Y(i); }
    float feather = 1.5f * u;
    int a = dim ? 110 : 255;
    // soft shadow, dark verge, the road, a thin centre line
    st.r = 22 * u; st.outline = 14 * u; st.c0 = rgba(0, 0, 0, dim ? 50 : 90); st.c1 = rgba(0, 0, 0, 0);
    c.shape(st);
    st.r = 13 * u; st.outline = feather; st.c0 = rgba(10, 11, 15, a * 240 / 255); st.c1 = rgba(10, 11, 15, 0);
    c.shape(st);
    st.r = 8.5f * u; st.c0 = rgba(236, 240, 248, a); st.c1 = rgba(236, 240, 248, 0);
    c.shape(st);
    st.r = 1.2f * u; st.c0 = rgba(150, 158, 174, a * 140 / 255); st.c1 = rgba(150, 158, 174, 0);
    c.shape(st);

    // direction at the start: forward along the lap (backward on "rev_")
    auto dir_at = [&](size_t i, float& dx, float& dy) {
        size_t j = (i + 3) % n, k = (i + n - 3) % n;
        dx = X(j) - X(k); dy = Y(j) - Y(k);
        if (rev) { dx = -dx; dy = -dy; }
        float l = std::max(1e-3f, std::hypot(dx, dy));
        dx /= l; dy /= l;
    };
    // a light running round the lap (one lap in 7 s) with a fading tail
    if (!dim) {
        double ph = std::fmod((double)c.t / (60.0 * 7.0), 1.0);
        size_t head = (size_t)(ph * (double)n) % n;
        if (rev) head = (n - head) % n;
        const int tail = (int)std::min<size_t>(n / 6, 90);
        UiItem tr;
        tr.kind = UiItem::STROKE;
        for (int k = tail; k >= 0; k--) {
            size_t i = rev ? (head + (size_t)k) % n : (head + n - (size_t)k) % n;
            tr.pts.push_back(X(i));
            tr.pts.push_back(Y(i));
        }
        tr.r = 4.5f * u; tr.outline = 4 * u; tr.c0 = rgba(255, 112, 28, 150); tr.c1 = rgba(255, 112, 28, 0);
        c.shape(tr);
        c.disc(X(head), Y(head), 10 * u, rgba(255, 150, 80, 200), rgba(255, 112, 28, 0));
        c.disc(X(head), Y(head), 5.5f * u, rgba(255, 240, 225), rgba(255, 150, 80));
    }
    // start / finish: a chequered bar across the road (a white bar, dark
    // squares on it), and arrows on the road just after it along the lap
    float dx, dy;
    dir_at(0, dx, dy);
    float nx = -dy, ny = dx, hw = 18 * u, sq = 8.5f * u, cx = X(0), cy = Y(0);
    auto box = [&](float a0, float a1, float b0, float b1, uint32_t col) {
        c.quad(cx + nx * a0 + dx * b0, cy + ny * a0 + dy * b0, cx + nx * a1 + dx * b0, cy + ny * a1 + dy * b0,
               cx + nx * a1 + dx * b1, cy + ny * a1 + dy * b1, cx + nx * a0 + dx * b1, cy + ny * a0 + dy * b1, col, col);
    };
    box(-hw - 2 * u, hw + 2 * u, -sq - 2 * u, sq + 2 * u, rgba(10, 11, 15, a));
    box(-hw, hw, -sq, sq, rgba(255, 255, 255, a));
    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 4; k++)
            if ((r + k) & 1) box(-hw + k * hw * 0.5f, -hw + (k + 1) * hw * 0.5f, (r - 1) * sq, r * sq, rgba(16, 16, 20, a));
    for (int k = 0; k < 2; k++) {   // two chevrons on the road
        size_t i = (rev ? n - n / 40 - (size_t)k * n / 70 : n / 40 + (size_t)k * n / 70) % n;
        float ex, ey;
        dir_at(i, ex, ey);
        float qx = -ey, qy = ex, ax = X(i), ay = Y(i), L = 6 * u, Wd = 7 * u, T = 4 * u;
        uint32_t col = dim ? rgba(255, 112, 28, 110) : ACCENT;
        // a chevron as two bars meeting at the tip
        c.quad(ax + ex * L, ay + ey * L, ax + ex * (L - T), ay + ey * (L - T), ax - ex * L + qx * Wd - ex * T,
               ay - ey * L + qy * Wd - ey * T, ax - ex * L + qx * Wd, ay - ey * L + qy * Wd, col, col, 0.8f * u);
        c.quad(ax + ex * L, ay + ey * L, ax - ex * L - qx * Wd, ay - ey * L - qy * Wd, ax - ex * L - qx * Wd - ex * T,
               ay - ey * L - qy * Wd - ey * T, ax + ex * (L - T), ay + ey * (L - T), col, col, 0.8f * u);
    }
    return true;
}
