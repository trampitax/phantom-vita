// The composition shaders (compose.hpp), GLSL ES 3.00. compose.cpp puts in front of each the #defines that say where
// each field is in the block of bytes (OFF_*: FrameData's fields, L_*: EngineLine's, O_*: ObjLine's, SZ_*: sizes),
// then kComposeCommon.
//
// Two passes. The sprite pass draws each sprite as a quad (built on the CPU from OAM: compose.cpp) into a picture of
// melonDS's sprite line buffers (OBJLine, a 32-bit value a pixel as RGBA8), its depth being BG priority * 128 + sprite
// number, so the depth test keeps the pixel melonDS's DrawSpritePixel keeps; OBJ-window sprites, in a pass of their
// own, into a picture of OBJWindow. The composition pass then works out each pixel of both engines.
//
// Each function follows the melonDS code it is named after, in integers as melonDS does: the colour is 6 bits a
// channel (r | g << 8 | b << 16), and bits 24-31 carry what drew it (BG n: 1 << n, backdrop 0x20, 3D 0x40 with its
// alpha in bits 24-28, sprites 0x80 semi-transparent or 0x10, bitmap sprites 0xC0 with their alpha), which the colour
// effects read.
#pragma once

namespace gpu2d {

inline constexpr const char* kComposeVertex = R"(
void main() {
    // one triangle over the whole target
    vec2 p = vec2(float((gl_VertexID & 1) << 2), float((gl_VertexID & 2) << 1)) - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

inline constexpr const char* kComposeCommon = R"(
precision highp float;
precision highp int;
precision highp usampler2D;

uniform usampler2D u_mem;  // the FrameData, 1024 bytes a row

uint rd8(uint a) { return texelFetch(u_mem, ivec2(int(a & 1023u), int(a >> 10)), 0).r; }
uint rd16(uint a) { return rd8(a) | (rd8(a + 1u) << 8); }
uint rd32(uint a) { return rd16(a) | (rd16(a + 2u) << 16); }
uint sext16(uint v) { return (v & 0x8000u) != 0u ? v | 0xFFFF0000u : v; }

// a 32-bit value in an RGBA8 picture, and back
vec4 pack32(uint v) {
    return vec4(float(v & 0xFFu), float((v >> 8) & 0xFFu), float((v >> 16) & 0xFFu), float(v >> 24)) / 255.0;
}
uint unpack32(vec4 c) {
    uvec4 b = uvec4(c * 255.0 + 0.5);
    return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
}
)";

// The sprite pass: one quad a sprite, in target pixels (engine A's lines in rows 0-191, B's in 192-383), with its
// depth and which sprite it is (engine * 128 + number).
inline constexpr const char* kSpriteVertex = R"(
layout(location = 0) in vec3 a_pos;
layout(location = 1) in uint a_id;
flat out uint v_id;
void main() {
    v_id = a_id;
    gl_Position = vec4(a_pos.x / 128.0 - 1.0, a_pos.y / 192.0 - 1.0, a_pos.z * 2.0 - 1.0, 1.0);
}
)";

// SoftRenderer2D::DrawSprites, DrawSprite_Normal, DrawSprite_Rotscale and DrawSpritePixel, for one pixel of one
// sprite: the OBJLine value it puts there, or OBJWindow's (u_window), or nothing (discard) where it is transparent.
inline constexpr const char* kSpriteFragment = R"(
flat in uint v_id;
uniform uint u_window;
out vec4 o_color;

const uint kWidth[16] = uint[16](8u, 16u, 8u, 8u, 16u, 32u, 8u, 8u, 32u, 32u, 16u, 8u, 64u, 64u, 32u, 8u);
const uint kHeight[16] = uint[16](8u, 8u, 16u, 8u, 16u, 8u, 32u, 8u, 32u, 16u, 32u, 8u, 64u, 32u, 64u, 8u);

void main() {
    uint x = uint(gl_FragCoord.x);
    uint row = uint(gl_FragCoord.y);
    uint engine = row / 192u;
    uint line = row % 192u;
    uint num = v_id & 127u;
    uint orec = (engine == 0u ? OFF_OBJ_LINES_A : OFF_OBJ_LINES_B) + line * SZ_OBJ_LINE;
    if (rd8(orec + O_ENABLE) == 0u || rd8(orec + O_POWERED) == 0u) discard;
    uint dispcnt = rd32(orec + O_DISPCNT);
    uint vram = engine == 0u ? OFF_OBJ_A : OFF_OBJ_B;
    uint mask = engine == 0u ? 0x3FFFFu : 0x1FFFFu;

    uint oam = OFF_OAM + engine * 0x400u + num * 8u;
    uint attr0 = rd16(oam), attr1 = rd16(oam + 2u), attr2 = rd16(oam + 4u);
    uint sprtype = (attr0 >> 8) & 3u;
    bool window = ((attr0 >> 10) & 3u) == 2u;
    uint sizeparam = (attr0 >> 14) | ((attr1 & 0xC000u) >> 12);
    uint width = kWidth[sizeparam], height = kHeight[sizeparam];
    uint boundwidth = width, boundheight = height;
    if (sprtype == 3u) {
        boundwidth <<= 1;
        boundheight <<= 1;
    }
    uint ypos = attr0 & 0xFFu;
    if (((line - ypos) & 0xFFu) >= boundheight) discard;
    int xpos = int(attr1 & 0x1FFu) - ((attr1 & 0x100u) != 0u ? 512 : 0);
    if ((attr0 & 0x1000u) != 0u && !window) {
        ypos = (rd32(orec + O_MOSAIC_LINE) - ypos) & 0xFFu;
        if (ypos >= boundheight) ypos = 0u;
    } else {
        ypos = (line - ypos) & 0xFFu;
    }
    uint xoff = uint(int(x) - xpos);

    uint pixelattr = ((attr2 & 0x0C00u) << 6) | 0x80000u | 0x40000u;  // BG priority, OBJ_IsSprite, OBJ_IsOpaque
    uint tilenum = attr2 & 0x03FFu;
    uint spritemode = window ? 0u : ((attr0 >> 10) & 3u);
    if ((attr0 & 0x1000u) != 0u && !window) pixelattr |= 0x100000u;  // OBJ_Mosaic

    bool opaque = false;
    uint color = 0u;
    if (spritemode == 3u) {
        // bitmap sprite
        uint alpha = attr2 >> 12;
        if (alpha == 0u || (dispcnt & 0x60u) == 0x60u) discard;
        alpha++;
        pixelattr |= 0xC0000000u | (alpha << 24);
    } else {
        pixelattr |= spritemode == 1u ? 0x80000000u : 0x10000000u;
        if (!window) {
            if ((attr0 & 0x2000u) != 0u) {
                if ((dispcnt & 0x80000000u) == 0u) pixelattr |= 0x1000u;  // OBJ_StandardPal
                else pixelattr |= (attr2 & 0xF000u) >> 4;
            } else {
                pixelattr |= 0x1000u | ((attr2 & 0xF000u) >> 8);
            }
        }
    }

    if ((sprtype & 1u) != 0u) {
        // DrawSprite_Rotscale
        uint rp = OFF_OAM + engine * 0x400u + ((attr1 >> 9) & 0x1Fu) * 32u + 6u;
        int rotA = int(sext16(rd16(rp))), rotB = int(sext16(rd16(rp + 8u)));
        int rotC = int(sext16(rd16(rp + 16u))), rotD = int(sext16(rd16(rp + 24u)));
        int cx = int(boundwidth >> 1), cy = int(boundheight >> 1);
        int rotX = (int(xoff) - cx) * rotA + (int(ypos) - cy) * rotB + int(width << 7);
        int rotY = (int(xoff) - cx) * rotC + (int(ypos) - cy) * rotD + int(height << 7);
        if (uint(rotX) >= (width << 8) || uint(rotY) >= (height << 8)) discard;
        uint rx = uint(rotX), ry = uint(rotY);
        if (spritemode == 3u) {
            uint pixelsaddr, ytilefactor;
            if ((dispcnt & 0x40u) != 0u) {
                pixelsaddr = tilenum << (7u + ((dispcnt >> 22) & 1u));
                ytilefactor = width * 2u;
            } else if ((dispcnt & 0x20u) != 0u) {
                pixelsaddr = ((tilenum & 0x01Fu) << 4) + ((tilenum & 0x3E0u) << 7);
                ytilefactor = 256u * 2u;
            } else {
                pixelsaddr = ((tilenum & 0x00Fu) << 4) + ((tilenum & 0x3F0u) << 7);
                ytilefactor = 128u * 2u;
            }
            color = rd16(vram + ((pixelsaddr + (ry >> 8) * ytilefactor + ((rx >> 8) << 1)) & mask));
            opaque = (color & 0x8000u) != 0u;
        } else {
            uint pixelsaddr = tilenum;
            uint ytilefactor;
            if ((dispcnt & 0x10u) != 0u) {
                pixelsaddr <<= (dispcnt >> 20) & 3u;
                ytilefactor = (width >> 3) << ((attr0 & 0x2000u) != 0u ? 1u : 0u);
            } else {
                ytilefactor = 0x20u;
            }
            ytilefactor <<= 5;
            pixelsaddr <<= 5;
            if ((attr0 & 0x2000u) != 0u) {
                color = rd8(vram + ((pixelsaddr + (ry >> 11) * ytilefactor + ((ry & 0x700u) >> 5) + (rx >> 11) * 64u +
                                     ((rx & 0x700u) >> 8)) & mask));
            } else {
                color = rd8(vram + ((pixelsaddr + (ry >> 11) * ytilefactor + ((ry & 0x700u) >> 6) + (rx >> 11) * 32u +
                                     ((rx & 0x700u) >> 9)) & mask));
                color = (rx & 0x100u) != 0u ? color >> 4 : color & 0x0Fu;
            }
            opaque = color != 0u;
        }
    } else {
        // DrawSprite_Normal
        if ((attr1 & 0x2000u) != 0u) ypos = height - 1u - ypos;  // flipped vertically
        uint col = (attr1 & 0x1000u) != 0u ? width - 1u - xoff : xoff;  // flipped horizontally
        if (spritemode == 3u) {
            uint pixelsaddr;
            if ((dispcnt & 0x40u) != 0u) {
                pixelsaddr = (tilenum << (7u + ((dispcnt >> 22) & 1u))) + ypos * width * 2u;
            } else if ((dispcnt & 0x20u) != 0u) {
                pixelsaddr = ((tilenum & 0x01Fu) << 4) + ((tilenum & 0x3E0u) << 7) + ypos * 256u * 2u;
            } else {
                pixelsaddr = ((tilenum & 0x00Fu) << 4) + ((tilenum & 0x3F0u) << 7) + ypos * 128u * 2u;
            }
            color = rd16(vram + ((pixelsaddr + col * 2u) & mask));
            opaque = (color & 0x8000u) != 0u;
        } else {
            uint pixelsaddr = tilenum;
            if ((dispcnt & 0x10u) != 0u) {
                pixelsaddr <<= (dispcnt >> 20) & 3u;
                pixelsaddr += ((ypos >> 3) * (width >> 3)) << ((attr0 & 0x2000u) != 0u ? 1u : 0u);
            } else {
                pixelsaddr += (ypos >> 3) * 0x20u;
            }
            pixelsaddr <<= 5;
            if ((attr0 & 0x2000u) != 0u) {
                color = rd8(vram + ((pixelsaddr + ((ypos & 7u) << 3) + ((col >> 3) << 6) + (col & 7u)) & mask));
            } else {
                color = rd8(vram + ((pixelsaddr + ((ypos & 7u) << 2) + ((col >> 3) << 5) + ((col & 7u) >> 1)) & mask));
                color = (col & 1u) != 0u ? color >> 4 : color & 0x0Fu;
            }
            opaque = color != 0u;
        }
    }
    if (!opaque) discard;
    o_color = u_window != 0u ? vec4(1.0) : pack32(color | pixelattr);
}
)";

inline constexpr const char* kComposeFragment = R"(
uniform sampler2D u_obj;     // the sprite pass: OBJLine
uniform sampler2D u_objwin;  // and OBJWindow
out vec4 o_color;

uint g_engine;  // 0 A, 1 B
uint g_row;     // the target's row: engine * 192 + line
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
    if ((dispcnt & 0x8000u) != 0u && texelFetch(u_objwin, ivec2(int(x), int(g_row)), 0).r > 0.5)
        m = L8(L_WINCNT + 3u);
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

// The affine BGs' point for a pixel: the line's reference point, advanced by PA and PC a pixel (with mosaic, to the
// pixel the mosaic holds: as melonDS's finalX = rotX - im * rotA).
void affine_point(uint bg, uint x, out uint fx, out uint fy) {
    uint i = bg - 2u;
    uint bgcnt = L16(L_BGCNT + bg * 2u);
    uint mosaic_w = L8(L_BG_MOSAIC_W);
    if ((bgcnt & 0x40u) != 0u && mosaic_w > 0u) x -= x % (mosaic_w + 1u);
    fx = L32(L_AFF_X + i * 4u) + x * sext16(L16(L_PA + i * 2u));
    fy = L32(L_AFF_Y + i * 4u) + x * sext16(L16(L_PC + i * 2u));
}

// SoftRenderer2D::DrawBG_Affine, for one pixel
bool DrawBG_Affine(uint bg, uint x, uint dispcnt, out uint col) {
    uint bgcnt = L16(L_BGCNT + bg * 2u);
    uint size = (bgcnt >> 14) & 3u;
    uint coordmask = (0x07800u << size) | 0x07800u;
    uint yshift = 7u + size - 3u;
    uint overflowmask = (bgcnt & 0x2000u) != 0u ? 0u : ~(coordmask | 0x7FFu);
    uint tileset = (bgcnt & 0x003Cu) << 12;
    uint tilemap = (bgcnt & 0x1F00u) << 3;
    if (g_engine == 0u) {
        tileset += (dispcnt & 0x07000000u) >> 8;
        tilemap += (dispcnt & 0x38000000u) >> 11;
    }
    uint fx, fy;
    affine_point(bg, x, fx, fy);
    if (((fx | fy) & overflowmask) != 0u) return false;
    uint tile = rd8(g_vram + ((tilemap + (((fy & coordmask) >> 11) << yshift) + ((fx & coordmask) >> 11)) & g_mask));
    uint color = rd8(g_vram + ((tileset + (tile << 6) + (((fy >> 8) & 7u) << 3) + ((fx >> 8) & 7u)) & g_mask));
    if (color == 0u) return false;
    col = rd16(OFF_PALETTE + g_engine * 0x400u + color * 2u);
    return true;
}

// SoftRenderer2D::DrawBG_Extended, for one pixel
bool DrawBG_Extended(uint bg, uint x, uint dispcnt, out uint col) {
    uint bgcnt = L16(L_BGCNT + bg * 2u);
    uint size = (bgcnt >> 14) & 3u;
    uint fx, fy;
    affine_point(bg, x, fx, fy);
    if ((bgcnt & 0x80u) != 0u) {
        // bitmap
        uint xmask, ymask, yshift;
        if (size == 0u) { xmask = 0x07FFFu; ymask = 0x07FFFu; yshift = 7u; }
        else if (size == 1u) { xmask = 0x0FFFFu; ymask = 0x0FFFFu; yshift = 8u; }
        else if (size == 2u) { xmask = 0x1FFFFu; ymask = 0x0FFFFu; yshift = 9u; }
        else { xmask = 0x1FFFFu; ymask = 0x1FFFFu; yshift = 9u; }
        if ((bgcnt & 0x2000u) == 0u && ((fx & ~xmask) != 0u || (fy & ~ymask) != 0u)) return false;
        uint tilemap = (bgcnt & 0x1F00u) << 6;
        if ((bgcnt & 4u) != 0u) {
            // direct colour
            uint c = rd16(g_vram + ((tilemap + (((((fy & ymask) >> 8) << yshift) + ((fx & xmask) >> 8)) << 1)) & g_mask));
            if ((c & 0x8000u) == 0u) return false;
            col = c & 0x7FFFu;
            return true;
        }
        uint color = rd8(g_vram + ((tilemap + (((fy & ymask) >> 8) << yshift) + ((fx & xmask) >> 8)) & g_mask));
        if (color == 0u) return false;
        col = rd16(OFF_PALETTE + g_engine * 0x400u + color * 2u);
        return true;
    }
    // affine tiles with 16-bit entries (flips, extended palettes)
    uint coordmask = (0x07800u << size) | 0x07800u;
    uint yshift = 7u + size - 3u;
    uint overflowmask = (bgcnt & 0x2000u) != 0u ? 0u : ~(coordmask | 0x7FFu);
    if (((fx | fy) & overflowmask) != 0u) return false;
    uint tileset = (bgcnt & 0x003Cu) << 12;
    uint tilemap = (bgcnt & 0x1F00u) << 3;
    if (g_engine == 0u) {
        tileset += (dispcnt & 0x07000000u) >> 8;
        tilemap += (dispcnt & 0x38000000u) >> 11;
    }
    uint tile = rd16(g_vram + ((tilemap + (((((fy & coordmask) >> 11) << yshift) + ((fx & coordmask) >> 11)) << 1)) & g_mask));
    uint tx = (fx >> 8) & 7u, ty = (fy >> 8) & 7u;
    if ((tile & 0x400u) != 0u) tx = 7u - tx;
    if ((tile & 0x800u) != 0u) ty = 7u - ty;
    uint color = rd8(g_vram + ((tileset + ((tile & 0x03FFu) << 6) + (ty << 3) + tx) & g_mask));
    if (color == 0u) return false;
    uint pal = (dispcnt & 0x40000000u) != 0u
        ? (g_engine == 0u ? OFF_BG_EXT_A : OFF_BG_EXT_B) + bg * 8192u + (tile >> 12) * 512u
        : OFF_PALETTE + g_engine * 0x400u;
    col = rd16(pal + color * 2u);
    return true;
}

// SoftRenderer2D::DrawBG_Large (BG2), for one pixel
bool DrawBG_Large(uint x, out uint col) {
    uint bgcnt = L16(L_BGCNT + 4u);
    uint size = (bgcnt >> 14) & 3u;
    uint xmask, ymask, yshift;
    if (size == 0u) { xmask = 0x1FFFFu; ymask = 0x3FFFFu; yshift = 9u; }
    else if (size == 1u) { xmask = 0x3FFFFu; ymask = 0x1FFFFu; yshift = 10u; }
    else if (size == 2u) { xmask = 0x1FFFFu; ymask = 0x0FFFFu; yshift = 9u; }
    else { xmask = 0x1FFFFu; ymask = 0x1FFFFu; yshift = 9u; }
    uint fx, fy;
    affine_point(2u, x, fx, fy);
    if ((bgcnt & 0x2000u) == 0u && ((fx & ~xmask) != 0u || (fy & ~ymask) != 0u)) return false;
    uint color = rd8(g_vram + (((((fy & ymask) >> 8) << yshift) + ((fx & xmask) >> 8)) & g_mask));
    if (color == 0u) return false;
    col = rd16(OFF_PALETTE + g_engine * 0x400u + color * 2u);
    return true;
}

// What the BG mode makes each BG (DrawScanlineBGMode*): 0 nothing, 1 text, 2 affine, 3 extended, 4 large, 5 the 3D.
uint bg_kind(uint bg, uint mode, uint dispcnt) {
    if (bg == 3u) return mode == 0u ? 1u : mode <= 2u ? 2u : mode <= 5u ? 3u : 0u;
    if (bg == 2u) return mode == 0u || mode == 1u || mode == 3u ? 1u : mode == 2u || mode == 4u ? 2u
                       : mode == 5u ? 3u : mode == 6u ? 4u : 0u;
    if (bg == 1u) return mode == 6u ? 0u : 1u;
    if (g_engine == 0u && (dispcnt & 8u) != 0u) return 5u;
    return mode == 6u ? 0u : 1u;
}

void draw_bg(uint bg, uint x, uint line, uint dispcnt, uint wmask) {
    uint kind = bg_kind(bg, dispcnt & 7u, dispcnt);
    if (kind == 0u) return;
    if (kind == 5u) {
        // DrawBG_3D
        uint c = rd32(OFF_OUT3D + (line * 256u + x) * 4u);
        if ((c >> 24) != 0u && (wmask & 1u) != 0u) put(c | 0x40000000u);
        return;
    }
    if ((wmask & (1u << bg)) == 0u) return;
    uint col;
    bool drawn;
    if (kind == 1u) drawn = DrawBG_Text(bg, x, line, dispcnt, col);
    else if (kind == 2u) drawn = DrawBG_Affine(bg, x, dispcnt, col);
    else if (kind == 3u) drawn = DrawBG_Extended(bg, x, dispcnt, col);
    else drawn = DrawBG_Large(x, col);
    if (drawn) put(color6(col) | (0x01000000u << bg));
}

// The sprite line's pixel at x (OBJLine), after SoftRenderer2D::ApplySpriteMosaicX: within each run of mosaic width,
// a pixel keeps the one latched before it unless it breaks the run.
uint obj_at(uint x) { return unpack32(texelFetch(u_obj, ivec2(int(x), int(g_row)), 0)); }
uint obj_pixel(uint x) {
    uint mosw = L8(L_OBJ_MOSAIC_W);
    if (mosw == 0u) return obj_at(x);
    uint start = x - x % (mosw + 1u);
    uint latch = obj_at(start);
    for (uint i = start + 1u; i <= x; i++) {
        uint cur = obj_at(i);
        if ((cur & 0x100000u) == 0u || (latch & 0x100000u) == 0u || (cur & 0x30000u) < (latch & 0x30000u))
            latch = cur;
    }
    return latch;
}

// SoftRenderer2D::InterleaveSprites, for one pixel
void interleave_sprites(uint prio, uint pixel, uint wmask) {
    if ((pixel & 0x70000u) != ((prio << 16) | 0x40000u) || (wmask & 0x10u) == 0u) return;
    uint color;
    if ((pixel & 0x8000u) != 0u) color = pixel & 0x7FFFu;
    else if ((pixel & 0x1000u) != 0u) color = rd16(OFF_PALETTE + (g_engine == 0u ? 0x200u : 0x600u) + (pixel & 0xFFu) * 2u);
    else color = rd16((g_engine == 0u ? OFF_OBJ_EXT_A : OFF_OBJ_EXT_B) + (pixel & 0xFFFu) * 2u);
    put(color6(color) | (pixel & 0xFF000000u));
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
    uint enable = L8(L_LAYER_ENABLE);
    uint obj = (enable & 0x10u) != 0u ? obj_pixel(x) : 0u;
    for (int p = 3; p >= 0; p--) {
        uint prio = uint(p);
        for (int b = 3; b >= 0; b--) {
            uint bg = uint(b);
            if ((L16(L_BGCNT + bg * 2u) & 3u) != prio || (enable & (1u << bg)) == 0u) continue;
            draw_bg(bg, x, line, dispcnt, wmask);
        }
        if (obj != 0u) interleave_sprites(prio, obj, wmask);
    }
    return ColorComposite(g_val1, g_val2, wmask);
}

void main() {
    uint x = uint(gl_FragCoord.x);
    uint row = uint(gl_FragCoord.y);
    g_engine = row / 192u;
    g_row = row;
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
