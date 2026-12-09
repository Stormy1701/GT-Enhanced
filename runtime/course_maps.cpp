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
    float feather = 1.4f * u;
    int a = dim ? 105 : 255;
    // GT1 pure vector track outline: dark outer casing + bright GT1 yellow-gold ribbon
    uint32_t gold = rgba(236, 216, 24, a), gold_hi = rgba(255, 242, 120, a * 180 / 255);
    st.r = 14.0f * u; st.outline = feather; st.c0 = rgba(0, 0, 0, a); st.c1 = rgba(0, 0, 0, 0);
    c.shape(st);
    st.r = 8.5f * u; st.outline = feather; st.c0 = gold; st.c1 = gold & 0x00FFFFFFu;
    c.shape(st);
    st.r = 2.2f * u; st.outline = 1.0f * u; st.c0 = gold_hi; st.c1 = gold_hi & 0x00FFFFFFu;
    c.shape(st);

    // direction at the start: forward along the lap (backward on "rev_")
    auto dir_at = [&](size_t i, float& dx, float& dy) {
        size_t j = (i + 3) % n, k = (i + n - 3) % n;
        dx = X(j) - X(k); dy = Y(j) - Y(k);
        if (rev) { dx = -dx; dy = -dy; }
        float l = std::max(1e-3f, std::hypot(dx, dy));
        dx /= l; dy /= l;
    };
    // subtle warm gold pulse running round the lap (one lap in 7 s)
    if (!dim) {
        double ph = std::fmod((double)c.t / (60.0 * 7.0), 1.0);
        size_t head = (size_t)(ph * (double)n) % n;
        if (rev) head = (n - head) % n;
        const int tail = (int)std::min<size_t>(n / 7, 75);
        UiItem tr;
        tr.kind = UiItem::STROKE;
        for (int k = tail; k >= 0; k--) {
            size_t i = rev ? (head + (size_t)k) % n : (head + n - (size_t)k) % n;
            tr.pts.push_back(X(i));
            tr.pts.push_back(Y(i));
        }
        tr.r = 4.5f * u; tr.outline = 2.5f * u; tr.c0 = rgba(255, 250, 190, 170); tr.c1 = rgba(255, 218, 40, 0);
        c.shape(tr);
        c.disc(X(head), Y(head), 6.5f * u, rgba(255, 255, 240), rgba(236, 216, 24, 0));
    }
    // start / finish: crisp GT1 chequered box across the road + white L-arrow pointing along lap direction
    float dx, dy;
    dir_at(0, dx, dy);
    float nx = -dy, ny = dx, hw = 16 * u, sq = 8.0f * u, cx = X(0), cy = Y(0);
    auto box = [&](float a0, float a1, float b0, float b1, uint32_t col) {
        c.quad(cx + nx * a0 + dx * b0, cy + ny * a0 + dy * b0, cx + nx * a1 + dx * b0, cy + ny * a1 + dy * b0,
               cx + nx * a1 + dx * b1, cy + ny * a1 + dy * b1, cx + nx * a0 + dx * b1, cy + ny * a0 + dy * b1, col, col);
    };
    box(-hw - 2 * u, hw + 2 * u, -sq - 2 * u, sq + 2 * u, rgba(0, 0, 0, a));
    box(-hw, hw, -sq, sq, rgba(255, 255, 255, a));
    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 4; k++)
            if ((r + k) & 1) box(-hw + k * hw * 0.5f, -hw + (k + 1) * hw * 0.5f, (r - 1) * sq, r * sq, rgba(0, 0, 0, a));
    // GT1 white directional stem + arrowhead offset outside the start/finish box
    float out_sign = ((cx - (x0 + x1) * 0.5f) * nx + (cy - (y0 + y1) * 0.5f) * ny) >= 0 ? 1.0f : -1.0f;
    float sx0 = cx + nx * out_sign * (hw + 4 * u), sy0 = cy + ny * out_sign * (hw + 4 * u);
    float sx1 = cx + nx * out_sign * (hw + 24 * u), sy1 = cy + ny * out_sign * (hw + 24 * u);
    float tx1 = sx1 + dx * 26 * u, ty1 = sy1 + dy * 26 * u;
    uint32_t acol = rgba(242, 242, 242, a);
    c.stroke({sx0, sy0, sx1, sy1, tx1, ty1}, false, 3.0f * u, acol, 0.9f);
    float ah = 8.5f * u, aw = 6.5f * u;
    c.quad(tx1 + dx * ah, ty1 + dy * ah, tx1 - dx * 2 * u + nx * aw, ty1 - dy * 2 * u + ny * aw,
           tx1 - dx * 2 * u - nx * aw, ty1 - dy * 2 * u - ny * aw, tx1 + dx * ah, ty1 + dy * ah, acol, acol, 0.8f * u);
    return true;
}
