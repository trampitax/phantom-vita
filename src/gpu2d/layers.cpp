#include "layers.hpp"

#include <algorithm>
#include <cstring>

namespace gpu2d {

namespace {

uint32_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }

}  // namespace

bool BgSource::operator==(const BgSource& o) const {
    return engine == o.engine && kind == o.kind && colors256 == o.colors256 && ext_palette == o.ext_palette &&
           ext_slot == o.ext_slot && tileset == o.tileset && tilemap == o.tilemap && width == o.width &&
           height == o.height;
}

BgSource bg_source(int engine, int bg, int kind, const EngineLine& l) {
    BgSource s;
    const uint32_t cnt = l.bgcnt[bg], size = (cnt >> 14) & 3;
    s.engine = uint8_t(engine);
    s.tileset = (cnt & 0x3C) << 12;
    s.tilemap = (cnt & 0x1F00) << 3;
    if (engine == 0) {
        s.tileset += (l.dispcnt & 0x07000000) >> 8;
        s.tilemap += (l.dispcnt & 0x38000000) >> 11;
    }
    const bool ext = l.dispcnt & 0x40000000;
    if (kind == 1) {
        s.kind = BgSource::Text;
        s.colors256 = (cnt & 0x80) != 0;
        s.ext_palette = s.colors256 && ext;
        if (s.ext_palette) s.ext_slot = uint8_t((bg < 2 && (cnt & 0x2000)) ? 2 + bg : bg);
        s.width = (cnt & 0x4000) ? 512 : 256;
        s.height = (cnt & 0x8000) ? 512 : 256;
        return s;
    }
    s.width = s.height = uint16_t(128u << size);
    if (kind == 2) {
        s.kind = BgSource::Affine;
    } else if (kind == 4) {
        s.kind = BgSource::Bitmap;
        s.tileset = s.tilemap = 0;
        s.width = size == 1 ? 1024 : 512;
        s.height = size == 0 ? 1024 : size == 2 ? 256 : 512;
    } else if (cnt & 0x80) {
        s.kind = (cnt & 4) ? BgSource::Direct : BgSource::Bitmap;
        s.tileset = 0;
        s.tilemap = (cnt & 0x1F00) << 6;
        s.width = size == 0 ? 128 : size == 1 ? 256 : 512;
        s.height = size == 0 ? 128 : size == 3 ? 512 : 256;
    } else {
        s.kind = BgSource::ExtendedTiles;
        s.ext_palette = ext;
        if (ext) s.ext_slot = uint8_t(bg);
    }
    return s;
}

void draw_bg(const FrameData& d, const BgSource& s, std::vector<uint32_t>& out, uint32_t& rows) {
    const uint8_t* vram = s.engine == 0 ? d.bg_a : d.bg_b;
    const uint32_t mask = s.engine == 0 ? 0x7FFFF : 0x1FFFF;
    const uint8_t* pal = d.palette + s.engine * 0x400;
    const uint8_t* ext = (s.engine == 0 ? d.bg_ext_a : d.bg_ext_b) + s.ext_slot * 8192;
    const uint32_t w = s.width, h = s.height;
    out.resize(size_t(w) * h);
    rows = 0;
    uint32_t lut[256];
    for (uint32_t i = 0; i < 256; i++) lut[i] = color6(rd16(pal + i * 2)) | (31u << 24);

    if (s.kind == BgSource::Bitmap || s.kind == BgSource::Direct) {
        for (uint32_t i = 0; i < w * h; i++) {
            if (s.kind == BgSource::Direct) {
                const uint32_t c = rd16(vram + ((s.tilemap + i * 2) & mask));
                out[i] = (c & 0x8000) ? color6(c & 0x7FFF) | (31u << 24) : 0;
            } else {
                const uint32_t c = vram[(s.tilemap + i) & mask];
                out[i] = c ? lut[c] : 0;
            }
        }
        if (s.kind == BgSource::Bitmap) rows = 0xFFFF;
        return;
    }

    // tiles
    uint32_t ext_lut[256];
    int ext_row = -1;
    const uint32_t tw = w / 8, th = h / 8;
    for (uint32_t ty = 0; ty < th; ty++) {
        for (uint32_t tx = 0; tx < tw; tx++) {
            uint32_t tile;
            if (s.kind == BgSource::Text) {
                // (screens of 32x32 tiles, 2 KiB each: across first, then down)
                const uint32_t screen = (tx >> 5) + (ty >> 5) * (w == 512 ? 2 : 1);
                tile = rd16(vram + ((s.tilemap + screen * 0x800 + (ty & 31) * 64 + (tx & 31) * 2) & mask));
            } else if (s.kind == BgSource::Affine) {
                tile = vram[(s.tilemap + ty * tw + tx) & mask];
            } else {
                tile = rd16(vram + ((s.tilemap + (ty * tw + tx) * 2) & mask));
            }
            const bool hflip = s.kind != BgSource::Affine && (tile & 0x400);
            const bool vflip = s.kind != BgSource::Affine && (tile & 0x800);
            const uint32_t number = s.kind == BgSource::Affine ? tile : tile & 0x3FF;
            uint32_t* dst = &out[size_t(ty) * 8 * w + tx * 8];
            if (s.kind == BgSource::Text && !s.colors256) {
                const uint32_t* colors = lut + (tile >> 12) * 16;
                uint32_t any = 0;
                for (uint32_t y = 0; y < 8; y++, dst += w) {
                    const uint8_t* p = vram + ((s.tileset + number * 32 + (vflip ? 7 - y : y) * 4) & mask);
                    uint32_t bits = p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24);
                    any |= bits;
                    for (uint32_t x = 0; x < 8; x++, bits >>= 4)
                        dst[hflip ? 7 - x : x] = (bits & 15) ? colors[bits & 15] : 0;
                }
                if (any) rows |= 1u << (tile >> 12);
                continue;
            }
            const uint32_t* colors = lut;
            if (s.ext_palette) {
                const int row = int(tile >> 12);
                if (row != ext_row) {
                    for (uint32_t i = 0; i < 256; i++) ext_lut[i] = color6(rd16(ext + row * 512 + i * 2)) | (31u << 24);
                    ext_row = row;
                }
                colors = ext_lut;
            } else {
                rows = 0xFFFF;
            }
            for (uint32_t y = 0; y < 8; y++, dst += w) {
                const uint8_t* p = vram + ((s.tileset + number * 64 + (vflip ? 7 - y : y) * 8) & mask);
                for (uint32_t x = 0; x < 8; x++) dst[hflip ? 7 - x : x] = p[x] ? colors[p[x]] : 0;
            }
        }
    }
}

// SoftRenderer2D::DrawSprites, DrawSprite_Normal, DrawSprite_Rotscale and ApplySpriteMosaicX.
void draw_sprites(const FrameData& d, int e, uint32_t* out, int extra) {
    const int pitch_out = 256 + 2 * extra;
    const bool moved = extra && e == 0 && d.wide;
    static constexpr uint8_t kWidth[16] = {8, 16, 8, 8, 16, 32, 8, 8, 32, 32, 16, 8, 64, 64, 32, 8};
    static constexpr uint8_t kHeight[16] = {8, 8, 16, 8, 16, 8, 32, 8, 32, 16, 32, 8, 64, 32, 64, 8};
    constexpr uint32_t kMosaic = 0x80000000;  // (while drawing: in the alpha byte's top bit)
    std::memset(out, 0, size_t(pitch_out) * 192 * sizeof(uint32_t));
    const uint8_t* oam = d.oam + e * 0x400;
    const uint8_t* vram = e == 0 ? d.obj_a : d.obj_b;
    const uint32_t mask = e == 0 ? 0x3FFFF : 0x1FFFF;
    const uint8_t* pal = d.palette + e * 0x400 + 0x200;
    const uint8_t* ext = e == 0 ? d.obj_ext_a : d.obj_ext_b;
    const ObjLine* lines = e == 0 ? d.lines.obj_a : d.lines.obj_b;
    const EngineLine* engine = e == 0 ? d.lines.a : d.lines.b;

    // back to front: BG priority, then number, highest first
    for (int key = 4 * 128 - 1; key >= 0; key--) {
        const uint8_t* a = oam + (key & 127) * 8;
        const uint32_t attr0 = rd16(a), attr1 = rd16(a + 2), attr2 = rd16(a + 4);
        if (int((attr2 >> 10) & 3) != key >> 7) continue;
        const uint32_t type = (attr0 >> 8) & 3, mode = (attr0 >> 10) & 3;
        if (type == 2 || mode == 2) continue;
        const uint32_t size = (attr0 >> 14) | ((attr1 & 0xC000) >> 12);
        const int width = kWidth[size], height = kHeight[size];
        const int bw = type == 3 ? width * 2 : width, bh = type == 3 ? height * 2 : height;
        const int xpos = int(attr1 & 0x1FF) - ((attr1 & 0x100) ? 512 : 0);
        const int x0 = std::max(xpos, 0), x1 = std::min(xpos + bw, 256);
        if (x0 >= x1) continue;
        const bool mosaic = attr0 & 0x1000, c256 = attr0 & 0x2000;
        const uint32_t tilenum = attr2 & 0x3FF, prio = (attr2 >> 10) & 3, alpha = attr2 >> 12;
        if (mode == 3 && alpha == 0) continue;
        const uint32_t code = 1 + prio + 4 * (mode == 3 ? 2 + alpha : mode == 1 ? 1 : 0);
        const uint32_t top = (code << 24) | (mosaic ? kMosaic : 0);

        uint32_t lut[256];
        int lut_for = -1;  // the palette in it: 0 standard, 1 extended (one that depends on the line's DISPCNT)
        for (int i = 0; i < bh; i++) {
            const int ln = (int(attr0 & 0xFF) + i) & 0xFF;
            if (ln >= 192) continue;
            const ObjLine& l = lines[ln];
            if (!l.enable || !l.powered) continue;
            int ypos = i;
            if (mosaic) {
                ypos = int((l.mosaic_line - (attr0 & 0xFF)) & 0xFF);
                if (ypos >= bh) ypos = 0;
            }
            uint32_t* dst = out + ln * pitch_out + extra + (moved ? d.hud.dx[key & 127] : 0);

            // where the line's texels are: a row of the sprite is at base + its row's offset
            uint32_t base, pitch;  // pitch: from a row of tiles (or a bitmap's row) to the next
            if (mode == 3) {
                if ((l.dispcnt & 0x60) == 0x60) continue;
                if (l.dispcnt & 0x40) base = tilenum << (7 + ((l.dispcnt >> 22) & 1)), pitch = uint32_t(width) * 2;
                else if (l.dispcnt & 0x20) base = ((tilenum & 0x1F) << 4) + ((tilenum & 0x3E0) << 7), pitch = 512;
                else base = ((tilenum & 0x0F) << 4) + ((tilenum & 0x3F0) << 7), pitch = 256;
            } else {
                base = tilenum, pitch = 0x20;
                if (l.dispcnt & 0x10) base <<= (l.dispcnt >> 20) & 3, pitch = (uint32_t(width) >> 3) << (c256 ? 1 : 0);
                base <<= 5, pitch <<= 5;
                const int want = c256 && (l.dispcnt & 0x80000000) ? 1 : 0;
                if (want != lut_for) {
                    lut_for = want;
                    const uint8_t* from = want ? ext + (attr2 >> 12) * 512 : c256 ? pal : pal + (attr2 >> 12) * 32;
                    for (int c = 0; c < (c256 ? 256 : 16); c++) lut[c] = color6(rd16(from + c * 2)) | top;
                }
            }
            auto texel = [&](uint32_t tx, uint32_t ty) -> uint32_t {
                if (mode == 3) {
                    const uint32_t c = rd16(vram + ((base + ty * pitch + tx * 2) & mask));
                    return (c & 0x8000) ? color6(c & 0x7FFF) | top : 0;
                }
                const uint32_t row = base + (ty >> 3) * pitch;
                uint32_t c;
                if (c256) {
                    c = vram[(row + ((ty & 7) << 3) + ((tx >> 3) << 6) + (tx & 7)) & mask];
                } else {
                    c = vram[(row + ((ty & 7) << 2) + ((tx >> 3) << 5) + ((tx & 7) >> 1)) & mask];
                    c = (tx & 1) ? c >> 4 : c & 15;
                }
                return c ? lut[c] : 0;
            };
            if (type & 1) {
                const uint8_t* r = oam + ((attr1 >> 9) & 0x1F) * 32 + 6;
                const int ra = int16_t(rd16(r)), rb = int16_t(rd16(r + 8)), rc = int16_t(rd16(r + 16)),
                          rd = int16_t(rd16(r + 24));
                int rx = (x0 - xpos - bw / 2) * ra + (ypos - bh / 2) * rb + (width << 7);
                int ry = (x0 - xpos - bw / 2) * rc + (ypos - bh / 2) * rd + (height << 7);
                for (int x = x0; x < x1; x++, rx += ra, ry += rc) {
                    if (uint32_t(rx) >= uint32_t(width << 8) || uint32_t(ry) >= uint32_t(height << 8)) continue;
                    if (const uint32_t t = texel(uint32_t(rx) >> 8, uint32_t(ry) >> 8)) dst[x] = t;
                }
            } else {
                const uint32_t ty = uint32_t((attr1 & 0x2000) ? height - 1 - ypos : ypos);
                for (int x = x0; x < x1; x++) {
                    const int col = (attr1 & 0x1000) ? width - 1 - (x - xpos) : x - xpos;
                    if (const uint32_t t = texel(uint32_t(col), ty)) dst[x] = t;
                }
                if (moved && d.hud.sheet && size == 12 && (xpos == 0 || xpos == 192)) {
                    // (the sheet over the whole screen goes on into the margins)
                    for (int i = 0; i < extra; i++) {
                        const int col = xpos ? i : 64 - extra + i;
                        if (const uint32_t t = texel(uint32_t((attr1 & 0x1000) ? 63 - col : col), ty)) dst[xpos ? 256 + i : i - extra] = t;
                    }
                }
            }
        }
    }

    // mosaic along the line: within a run, a pixel keeps the one before it unless it breaks the run
    for (int ln = 0; ln < 192; ln++) {
        uint32_t* dst = out + ln * pitch_out;
        if (const int mosw = engine[ln].obj_mosaic_w) {
            uint32_t latch = 0;
            for (int x = 0; x < pitch_out; x++) {
                const uint32_t cur = dst[x];
                auto prio = [](uint32_t p) { return p ? (((p >> 24) & 0x7F) - 1) & 3 : 0; };
                if (x < extra || (x - extra) % (mosw + 1) == 0 || !(cur & kMosaic) || !(latch & kMosaic) || prio(cur) < prio(latch)) latch = cur;
                dst[x] = latch;
            }
        }
        for (int x = 0; x < pitch_out; x++) dst[x] &= ~kMosaic;
    }
}

}  // namespace gpu2d
