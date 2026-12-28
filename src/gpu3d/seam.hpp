// The one camera (gx::set_seam): a scene the DS splits over both screens drawn as one picture. Each screen's list is
// built with its view moved its own way, so both cover the two screens; the touch screen's list is drawn, with what
// only the top screen's list has (a boss) added. The two lists are a frame apart and their cameras need not be quite
// the same: what the top list has is placed by a map of the screen, fitted on the polygons both lists have (the same
// polygon by its attributes, texture and texture coordinates). After phantom-tracks' ntr/seam_union.h and LinkFarore's
// PH-PC-Recomp (gpu3d.c union_add_top; GPL-2.0-or-later).
#pragma once

#include "frame3d.hpp"

namespace gpu3d {

struct SeamFit {
    int shared = 0;    // polygons both lists have (once each)
    int inliers = 0;   // of their vertices, those where the map put them
    int added = 0;     // polygons of the top list added
    bool good = false;
    double error = 0;  // the median, in screen pixels
    // The map: the touch list's clip x, y, z, w from the top list's (rows of 4; the two cameras' matrices make one such map
    // exactly, as phantom-tracks' 4x4); and the touch list's viewport: pixels = a * clip / w + b.
    double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    double ax = 128, bx = 128, ay = -96, by = 96;
};

// `out`: `touch` with what only `top` has, mapped (its place and its depth); not its textures (tex, texpal and their
// versions), which the caller gives it. Keeps the last good map in `fit` when this one
// is not. Keeps its working memory from one call to the next (one thread calls it): a frame's merge allocates nothing
// once the lists stop growing, which leaves the heap whole for a save state's large blocks.
void seam_merge(const Frame& touch, const Frame& top, Frame& out, SeamFit& fit);

// Which screen the picture was shown on, against the screen its list was built for: false after a few wrong in a row
// (then gx::seam_wrong()).
bool seam_on_screen(int half, int screen);

}  // namespace gpu3d
