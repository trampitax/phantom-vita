#include "wide.hpp"

#include <algorithm>
#include <iterator>
#include <cmath>
#include <cstring>

namespace gpu2d {

namespace {

constexpr uint8_t kWidth[16] = {8, 16, 8, 8, 16, 32, 8, 8, 32, 32, 16, 8, 64, 64, 32, 8};
constexpr uint8_t kHeight[16] = {8, 8, 16, 8, 16, 8, 32, 8, 32, 16, 32, 8, 64, 32, 64, 8};
constexpr int kTopBand = 56, kBottomBand = 150;  // the rows of the HUD
constexpr float kSpread = float(256 + 2 * kWideExtra) / 256.0f;

struct Box {
    int x0, y0, x1, y1;
};

}  // namespace

bool sheet_over(const uint8_t* oam) {
    uint32_t tiles = 0;
    for (int i = 0; i < 128; i++) {
        const uint8_t* a = oam + i * 8;
        const int attr0 = a[0] | a[1] << 8, attr1 = a[2] | a[3] << 8, x = attr1 & 0x1FF, y = attr0 & 0xFF;
        if ((attr0 >> 8) & 3 || attr0 >> 14 || attr1 >> 14 != 3 || x >= 256 || y >= 192 || (x | y) & 63) continue;
        tiles |= 1u << (y / 64 * 4 + x / 64);
    }
    return tiles == 0xFFF;
}

const Hud& HudMoves::step(const uint8_t* oam, bool message) {
    if (done_ && message == message_ && !std::memcmp(oam, oam_, sizeof oam_)) return hud_;
    const Hud before = hud_;
    const bool asked = message;
    hud_ = Hud();

    int num[128], parent[128], n = 0;
    Box box[128];
    for (int i = 0; i < 128; i++) {
        const uint8_t* a = oam + i * 8;
        const int attr0 = a[0] | a[1] << 8, attr1 = a[2] | a[3] << 8, type = (attr0 >> 8) & 3;
        if (type == 2 || ((attr0 >> 10) & 3) == 2) continue;
        const int size = (attr0 >> 14) | ((attr1 & 0xC000) >> 12), by = type == 3 ? 2 : 1;
        const int x = (attr1 & 0x1FF) - ((attr1 & 0x100) ? 512 : 0), y = (attr0 & 0xFF) - ((attr0 & 0xFF) >= 192 ? 256 : 0);
        const Box b = {x, y, x + kWidth[size] * by, y + kHeight[size] * by};
        if (b.x1 <= 0 || b.x0 >= 256 || b.y1 <= 0 || b.y0 >= 192) continue;
        num[n] = i, parent[n] = n, box[n++] = b;
    }
    hud_.sheet = sheet_over(oam);
    if (hud_.sheet) message = true;
    const auto find = [&](int i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            const Box &a = box[i], &b = box[j];
            if (a.x0 <= b.x1 + 1 && b.x0 <= a.x1 + 1 && a.y0 <= b.y1 + 1 && b.y0 <= a.y1 + 1) parent[find(j)] = find(i);
        }
    Box all[128];
    for (int i = 0; i < n; i++) all[i] = box[i];
    for (int i = 0; i < n; i++) {
        Box& r = all[find(i)];
        r = {std::min(r.x0, box[i].x0), std::min(r.y0, box[i].y0), std::max(r.x1, box[i].x1), std::max(r.y1, box[i].y1)};
    }

    int move[128] = {};
    for (int i = 0; i < n; i++) {
        if (parent[i] != i) continue;
        const Box& b = all[i];
        const int w = b.x1 - b.x0, h = b.y1 - b.y0;
        const bool top = b.y1 <= kTopBand, bottom = b.y0 >= kBottomBand;
        if (top || bottom) {
            const bool left = b.x0 <= 4, right = b.x1 >= 252;
            if (left) move[i] = -kWideExtra;  // (a bar as wide as the screen too: it comes out of Menu, on the left)
            else if (right) move[i] = kWideExtra;
            else if (top && b.x1 <= 128) move[i] = -kWideExtra;
            else if (top && b.x0 >= 128) move[i] = kWideExtra;
        } else if (h > 64 && w <= 64 && (b.x0 <= 4 || b.x1 >= 252)) {  // (the ship's Go and Stop)
            move[i] = b.x0 <= 4 ? -kWideExtra : kWideExtra;
        } else if (!message && w <= 64 && h <= 64) {
            move[i] = int(std::lround((float(b.x0 + b.x1) / 2 - 128) * (kSpread - 1)));
        }
    }
    for (int i = 0; i < n; i++) {
        int dx = move[find(i)];
        const int k = num[i];
        // (the same sprite at the same place: where it was)
        if (done_ && before.dx[k] && std::abs(before.dx[k]) == kWideExtra && !std::memcmp(oam + k * 8, oam_ + k * 8, 6))
            dx = before.dx[k];
        hud_.dx[k] = int8_t(dx);
        if (dx && hud_.count < int(std::size(hud_.pieces))) {
            // (one piece a cluster: those of the same row of the list together)
            Hud::Piece* last = hud_.count ? &hud_.pieces[hud_.count - 1] : nullptr;
            const Box& b = box[i];
            if (last && last->dx == dx && last->x0 <= b.x1 + 1 && b.x0 <= last->x1 + 1 && last->y0 <= b.y1 + 1 && b.y0 <= last->y1 + 1)
                *last = {int16_t(std::min<int>(last->x0, b.x0)), int16_t(std::min<int>(last->y0, b.y0)),
                         int16_t(std::max<int>(last->x1, b.x1)), int16_t(std::max<int>(last->y1, b.y1)), int16_t(dx)};
            else
                hud_.pieces[hud_.count++] = {int16_t(b.x0), int16_t(b.y0), int16_t(b.x1), int16_t(b.y1), int16_t(dx)};
        }
    }
    std::memcpy(oam_, oam, sizeof oam_);
    message_ = asked, done_ = true;
    return hud_;
}

int wide_touch(const Hud& hud, bool message, float x, float y) {
    const auto whole = [](float v) { return std::clamp(int(std::floor(v)), 0, 255); };
    for (int i = 0; i < hud.count; i++) {
        const Hud::Piece& p = hud.pieces[i];
        if (x >= p.x0 + p.dx && x < p.x1 + p.dx && y >= p.y0 && y < p.y1) return whole(x - p.dx);
    }
    const int at = whole(message ? x : 128 + (x - 128) / kSpread);
    // (the world beside a piece that went out: not where the game still has that piece)
    if (!message)
        for (int i = 0; i < hud.count; i++) {
            const Hud::Piece& p = hud.pieces[i];
            if (std::abs(p.dx) == kWideExtra && at >= p.x0 && at < p.x1 && y >= p.y0 && y < p.y1) return whole(p.dx > 0 ? p.x0 - 2 : p.x1 + 1);
        }
    return at;
}

}  // namespace gpu2d
