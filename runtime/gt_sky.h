// Race sky: the camera each ordering table's sky was drawn with (gt_sky.cpp).
#pragma once
#include <cstdint>

struct GtSkyView {
    const char* name;       // HD panorama stem, "sky_<course>"
    float m[9];             // GTE rotation (world -> view, view y down), row-major
    float h, ofx, ofy;      // GTE projection plane distance and screen offset
};

// The sky view when `ot_entry` (a DMA ordering-table entry) is one of the two
// entries a recent race sky was linked into.
bool gt_sky_view(uint32_t ot_entry, GtSkyView* out);
void gt_sky_exec();
// "sky_<course>" (the HD sky stem; hills are hill_<course>_*) for the course
// GTMAIN is loading or racing, or null outside GTMAIN.
const char* gt_sky_course_stem();
