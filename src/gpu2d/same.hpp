// Whether a frame is the one before again, pixel for pixel: the game makes a picture every third refresh, and between them nothing is to
// be composed or shown anew.
#pragma once

#include <cstring>

#include "frame_data.hpp"

namespace gpu2d {

class Same {
public:
    // picture, tex, pal: which 3D picture, from which texture memory (gpu3d::Frame::recorded, tex_version, pal_version; 0: not known).
    // True if the frame last given was the same in all that shows; else this one is kept in its place.
    bool next(const FrameData& d, uint64_t picture, uint32_t tex, uint32_t pal) {
        // (a captured one is the other screen's next: it counts each time)
        const bool known = d.gpu3d && picture && tex && pal && !d.captured && !d.shows_capture;
        if (known && known_ && picture == picture_ && tex == tex_ && pal == pal_ && d.render3d_xpos == xpos_ && d.render3d_abort == abort_ &&
            d.wide == wide_ && !std::memcmp(d.version, version_, sizeof version_) && !std::memcmp(d.oam, oam_, sizeof oam_) &&
            !std::memcmp(d.palette, palette_, sizeof palette_) && !std::memcmp(&d.hud, &hud_, sizeof hud_) &&
            !std::memcmp(&d.lines, &lines_, sizeof lines_))
            return true;
        known_ = known;
        if (!known) return false;
        picture_ = picture, tex_ = tex, pal_ = pal, xpos_ = d.render3d_xpos, abort_ = d.render3d_abort, wide_ = d.wide;
        std::memcpy(version_, d.version, sizeof version_);
        std::memcpy(oam_, d.oam, sizeof oam_);
        std::memcpy(palette_, d.palette, sizeof palette_);
        std::memcpy(static_cast<void*>(&hud_), &d.hud, sizeof hud_);
        std::memcpy(&lines_, &d.lines, sizeof lines_);
        return false;
    }
    void forget() { known_ = false; }

private:
    bool known_ = false;
    uint64_t picture_ = 0;
    uint32_t tex_ = 0, pal_ = 0, xpos_ = 0, abort_ = 0, wide_ = 0;
    uint32_t version_[kRegions];
    uint8_t oam_[2048], palette_[2048];
    Hud hud_;
    FrameLines lines_;
};

}  // namespace gpu2d
