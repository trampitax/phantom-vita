// The composition shader (compose.hpp), GLSL ES 3.00. compose.cpp puts in front of it the #defines that say where
// each field is in the block of bytes (OFF_*: FrameData's fields, L_*: EngineLine's, SZ_LINE: an EngineLine).
//
// Each function follows the melonDS code it is named after, in integers as melonDS does: the colour is 6 bits a
// channel (r | g << 8 | b << 16), and bits 24-31 carry what drew it (BG n: 1 << n, backdrop 0x20, 3D 0x40 with its
// alpha in bits 24-28, sprites 0x80), which the colour effects read.
#pragma once

namespace gpu2d {

inline constexpr const char* kComposeVertex = R"(
void main() {
    // one triangle over the whole target
    vec2 p = vec2(float((gl_VertexID & 1) << 2), float((gl_VertexID & 2) << 1)) - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

inline constexpr const char* kComposeFragment = R"(
precision highp float;
precision highp int;
precision highp usampler2D;

uniform usampler2D u_mem;  // the FrameData, 1024 bytes a row
out vec4 o_color;

uint rd8(uint a) { return texelFetch(u_mem, ivec2(int(a & 1023u), int(a >> 10)), 0).r; }
uint rd16(uint a) { return rd8(a) | (rd8(a + 1u) << 8); }
uint rd32(uint a) { return rd16(a) | (rd16(a + 2u) << 16); }

uint g_engine;  // 0 A, 1 B
uint g_rec;     // this line's EngineLine
uint g_vram;    // this engine's BG VRAM, and its mask
uint g_mask;

uint L8(uint off) { return rd8(g_rec + off); }
uint L16(uint off) { return rd16(g_rec + off); }
uint L32(uint off) { return rd32(g_rec + off); }

// a 15-bit colour as melonDS takes it (DrawPixel, DrawScanline_BGOBJ's backdrop)
uint color6(uint c) {
    uint r = (c & 0x001Fu) << 1;
    uint g = ((c & 0x03E0u) >> 4) | ((c & 0x8000u) >> 15);
    uint b = (c & 0x7C00u) >> 9;
    return r | (g << 8) | (b << 16);
}

// GPU_ColorOp.h
uint ColorBlend4(uint val1, uint val2, uint eva, uint evb) {
    uint r =  (((val1 & 0x00003Fu) * eva) + ((val2 & 0x00003Fu) * evb) + 0x000008u) >> 4;
    uint g = ((((val1 & 0x003F00u) * eva) + ((val2 & 0x003F00u) * evb) + 0x000800u) >> 4) & 0x007F00u;
    uint b = ((((val1 & 0x3F0000u) * eva) + ((val2 & 0x3F0000u) * evb) + 0x080000u) >> 4) & 0x7F0000u;
    if (r > 0x00003Fu) r = 0x00003Fu;
    if (g > 0x003F00u) g = 0x003F00u;
    if (b > 0x3F0000u) b = 0x3F0000u;
    return r | g | b | 0xFF000000u;
}

uint ColorBlend5(uint val1, uint val2) {
    uint eva = ((val1 >> 24) & 0x1Fu) + 1u;
    uint evb = 32u - eva;
    if (eva == 32u) return val1;
    uint r =  (((val1 & 0x00003Fu) * eva) + ((val2 & 0x00003Fu) * evb) + 0x000010u) >> 5;
    uint g = ((((val1 & 0x003F00u) * eva) + ((val2 & 0x003F00u) * evb) + 0x001000u) >> 5) & 0x007F00u;
    uint b = ((((val1 & 0x3F0000u) * eva) + ((val2 & 0x3F0000u) * evb) + 0x100000u) >> 5) & 0x7F0000u;
    if (r > 0x00003Fu) r = 0x00003Fu;
    if (g > 0x003F00u) g = 0x003F00u;
    if (b > 0x3F0000u) b = 0x3F0000u;
    return r | g | b | 0xFF000000u;
}

uint ColorBrightnessUp(uint val, uint factor, uint bias) {
    uint rb = val & 0x3F003Fu;
    uint g = val & 0x003F00u;
    rb += (((((0x3F003Fu - rb) * factor) + (bias * 0x010001u)) >> 4) & 0x3F003Fu);
    g +=  (((((0x003F00u - g ) * factor) + (bias * 0x000100u)) >> 4) & 0x003F00u);
    return rb | g | 0xFF000000u;
}

uint ColorBrightnessDown(uint val, uint factor, uint bias) {
    uint rb = val & 0x3F003Fu;
    uint g = val & 0x003F00u;
    rb -= ((((rb * factor) + (bias * 0x010001u)) >> 4) & 0x3F003Fu);
    g -=  ((((g  * factor) + (bias * 0x000100u)) >> 4) & 0x003F00u);
    return rb | g | 0xFF000000u;
}

// GPU2D::CalculateWindowMask's walk along the line, for one pixel: the window's horizontal half of its state turns
// off at x2 and on at x1 (off first where they meet), from where the last line left it.
bool window_in(uint x, uint x1, uint x2, uint act) {
    bool off = x2 <= x;
    bool on = x1 <= x && x1 != x2;
    uint h = act & 2u;
    if (off && on) h = x1 > x2 ? 2u : 0u;
    else if (off) h = 0u;
    else if (on) h = 2u;
    return ((act & 1u) | h) == 3u;
}

uint window_mask(uint x, uint dispcnt) {
    if ((dispcnt & 0xE000u) == 0u) return 0xFFu;
    uint m = L8(L_WINCNT + 2u);
    // (the OBJ window, bit 15, needs the sprites)
    if ((dispcnt & 0x4000u) != 0u && window_in(x, L8(L_WIN1 + 0u), L8(L_WIN1 + 1u), L8(L_WIN1_ACTIVE)))
        m = L8(L_WINCNT + 1u);
    if ((dispcnt & 0x2000u) != 0u && window_in(x, L8(L_WIN0 + 0u), L8(L_WIN0 + 1u), L8(L_WIN0_ACTIVE)))
        m = L8(L_WINCNT + 0u);
    return m;
}

// SoftRenderer2D::DrawBG_Text, for one pixel: its 15-bit colour, or false where the BG is transparent.
bool DrawBG_Text(uint bg, uint x, uint line, uint dispcnt, out uint col) {
    uint bgcnt = L16(L_BGCNT + bg * 2u);
    uint xoff = L16(L_BG_X + bg * 2u);
    uint yoff = L16(L_BG_Y + bg * 2u);
    yoff = (yoff + ((bgcnt & 0x40u) != 0u ? L32(L_BG_MOSAIC_LINE) : line)) & 0xFFFFu;

    uint xpos = xoff + x;
    uint mosaic_w = L8(L_BG_MOSAIC_W);
    if ((bgcnt & 0x40u) != 0u && mosaic_w > 0u) xpos -= x % (mosaic_w + 1u);

    uint tileset = (bgcnt & 0x003Cu) << 12;
    uint tilemap = (bgcnt & 0x1F00u) << 3;
    if (g_engine == 0u) {
        tileset += (dispcnt & 0x07000000u) >> 8;
        tilemap += (dispcnt & 0x38000000u) >> 11;
    }
    if ((bgcnt & 0x8000u) != 0u) {
        tilemap += (yoff & 0x1F8u) << 3;
        if ((bgcnt & 0x4000u) != 0u) tilemap += (yoff & 0x100u) << 3;
    } else {
        tilemap += (yoff & 0xF8u) << 3;
    }
    uint widexmask = (bgcnt & 0x4000u) != 0u ? 0x100u : 0u;

    uint tile = rd16(g_vram + ((tilemap + ((xpos & 0xF8u) >> 2) + ((xpos & widexmask) << 3)) & g_mask));
    uint ty = (tile & 0x800u) != 0u ? 7u - (yoff & 7u) : (yoff & 7u);
    uint tx = (tile & 0x400u) != 0u ? 7u - (xpos & 7u) : (xpos & 7u);
    uint palbase = OFF_PALETTE + g_engine * 0x400u;

    uint color;
    uint pal;
    if ((bgcnt & 0x80u) != 0u) {
        // 256 colours
        uint pixels = tileset + ((tile & 0x03FFu) << 6) + (ty << 3);
        color = rd8(g_vram + ((pixels + tx) & g_mask));
        if ((dispcnt & 0x40000000u) != 0u) {
            uint slot = (bg < 2u && (bgcnt & 0x2000u) != 0u) ? 2u + bg : bg;
            pal = (g_engine == 0u ? OFF_BG_EXT_A : OFF_BG_EXT_B) + slot * 8192u + (tile >> 12) * 512u;
        } else {
            pal = palbase;
        }
    } else {
        // 16 colours
        uint pixels = tileset + ((tile & 0x03FFu) << 5) + (ty << 2);
        uint b = rd8(g_vram + ((pixels + (tx >> 1)) & g_mask));
        color = (tx & 1u) != 0u ? b >> 4 : b & 0x0Fu;
        pal = palbase + (tile >> 12) * 32u;
    }
    if (color == 0u) return false;
    col = rd16(pal + color * 2u);
    return true;
}

// The two topmost pixels so far (BGOBJLine[i] and [256 + i]): a pixel drawn goes on top.
uint g_val1, g_val2;
void put(uint val) {
    g_val2 = g_val1;
    g_val1 = val;
}

// One BG, of the kind the BG mode makes it (DrawScanlineBGMode*); the kinds not composed yet draw nothing.
void draw_bg(uint bg, uint x, uint line, uint dispcnt, uint wmask) {
    uint mode = dispcnt & 7u;
    bool text;
    if (bg == 3u) text = mode == 0u;
    else if (bg == 2u) text = mode == 0u || mode == 1u || mode == 3u;
    else if (bg == 1u) text = mode != 6u;
    else {
        if (g_engine == 0u && (dispcnt & 8u) != 0u) {
            // DrawBG_3D
            uint c = rd32(OFF_OUT3D + (line * 256u + x) * 4u);
            if ((c >> 24) != 0u && (wmask & 1u) != 0u) put(c | 0x40000000u);
            return;
        }
        text = mode != 6u;
    }
    uint col;
    if (text && (wmask & (1u << bg)) != 0u && DrawBG_Text(bg, x, line, dispcnt, col))
        put(color6(col) | (0x01000000u << bg));
}

// SoftRenderer2D::ColorComposite
uint ColorComposite(uint val1, uint val2, uint wmask) {
    uint coloreffect = 0u;
    uint eva = 0u, evb = 0u;
    uint flag1 = val1 >> 24;
    uint flag2 = val2 >> 24;
    uint blendCnt = L16(L_BLENDCNT);

    uint target2;
    if ((flag2 & 0x80u) != 0u) target2 = 0x1000u;
    else if ((flag2 & 0x40u) != 0u) target2 = 0x0100u;
    else target2 = flag2 << 8;

    if ((flag1 & 0x80u) != 0u && (blendCnt & target2) != 0u) {
        // sprite blending
        coloreffect = 1u;
        if ((flag1 & 0x40u) != 0u) {
            eva = flag1 & 0x1Fu;
            evb = 16u - eva;
        } else {
            eva = L8(L_EVA);
            evb = L8(L_EVB);
        }
    } else if ((flag1 & 0x40u) != 0u && (blendCnt & target2) != 0u) {
        // 3D layer blending
        coloreffect = 4u;
    } else {
        if ((flag1 & 0x80u) != 0u) flag1 = 0x10u;
        else if ((flag1 & 0x40u) != 0u) flag1 = 0x01u;

        if ((blendCnt & flag1) != 0u && (wmask & 0x20u) != 0u) {
            coloreffect = (blendCnt >> 6) & 3u;
            if (coloreffect == 1u) {
                if ((blendCnt & target2) != 0u) {
                    eva = L8(L_EVA);
                    evb = L8(L_EVB);
                } else {
                    coloreffect = 0u;
                }
            }
        }
    }

    if (coloreffect == 1u) return ColorBlend4(val1, val2, eva, evb);
    if (coloreffect == 2u) return ColorBrightnessUp(val1, L8(L_EVY), 0x8u);
    if (coloreffect == 3u) return ColorBrightnessDown(val1, L8(L_EVY), 0x7u);
    if (coloreffect == 4u) return ColorBlend5(val1, val2);
    return val1;
}

// SoftRenderer2D::DrawScanline_BGOBJ, for one pixel
uint DrawScanline_BGOBJ(uint x, uint line, uint dispcnt) {
    g_val1 = color6(rd16(OFF_PALETTE + g_engine * 0x400u)) | 0x20000000u;
    g_val2 = 0u;
    uint wmask = window_mask(x, dispcnt);
    uint mode = dispcnt & 7u;
    uint enable = L8(L_LAYER_ENABLE);
    for (int p = 3; p >= 0; p--) {
        uint prio = uint(p);
        for (int b = 3; b >= 0; b--) {
            uint bg = uint(b);
            if ((L16(L_BGCNT + bg * 2u) & 3u) != prio || (enable & (1u << bg)) == 0u) continue;
            if ((mode == 6u && (bg == 1u || bg == 3u)) || (mode == 7u && bg >= 2u)) continue;
            draw_bg(bg, x, line, dispcnt, wmask);
        }
        // (the sprites of this priority go here)
    }
    return ColorComposite(g_val1, g_val2, wmask);
}

void main() {
    uint x = uint(gl_FragCoord.x);
    uint row = uint(gl_FragCoord.y);
    g_engine = row / 192u;
    uint line = row % 192u;
    g_rec = (g_engine == 0u ? OFF_LINES_A : OFF_LINES_B) + line * SZ_LINE;
    g_vram = g_engine == 0u ? OFF_BG_A : OFF_BG_B;
    g_mask = g_engine == 0u ? 0x7FFFFu : 0x1FFFFu;
    uint dispcnt = L32(L_DISPCNT);

    // SoftRenderer2D::DrawScanline
    uint col;
    if (L8(L_POWERED) == 0u) col = g_engine == 0u ? 0u : 0x3F3F3Fu;
    else if (L8(L_FORCED_BLANK) != 0u) col = 0x3F3F3Fu;
    else col = DrawScanline_BGOBJ(x, line, dispcnt);

    // SoftRenderer::DrawScanlineA/B: the display mode (A's VRAM and FIFO modes are not composed: black), then
    // ApplyMasterBrightness
    uint dmode = (dispcnt >> 16) & (g_engine == 0u ? 3u : 1u);
    if (dmode == 0u) {
        col = 0x3F3F3Fu;
    } else {
        if (dmode != 1u) col = 0u;
        uint mb = L16(L_MASTER_BRIGHTNESS);
        uint factor = min(mb & 0x1Fu, 16u);
        if ((mb >> 14) == 1u) col = ColorBrightnessUp(col, factor, 0x0u);
        else if ((mb >> 14) == 2u) col = ColorBrightnessDown(col, factor, 0xFu);
    }

    // SoftRenderer::DrawScanline: screens off, black; else ExpandColor
    uvec3 c6 = uvec3(col & 0x3Fu, (col >> 8) & 0x3Fu, (col >> 16) & 0x3Fu);
    uvec3 c8 = (c6 << 2) | (c6 >> 4);
    if (rd8(OFF_SCREENS_ON + line) == 0u) c8 = uvec3(0u);
    o_color = vec4(vec3(c8) / 255.0, 1.0);
}
)";

}  // namespace gpu2d
