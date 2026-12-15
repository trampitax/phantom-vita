// The composition shaders (compose.hpp), written once for GLSL ES 3.00 (the desktop) and Cg (vitaGL on the Vita).
//
// compose.cpp builds each shader from: the dialect's prelude (kGlslPrelude or kCgPrelude: types, the macros below,
// the textures and how they are read), the #defines that say where each field is in the block of bytes (OFF_*:
// FrameData's fields, L_*: EngineLine's, O_*: ObjLine's, SZ_*: sizes), kComposeCommon, the pass's body, and the
// dialect's main.
//
// The shared code keeps to what both dialects read the same: `uint` (Cg: unsigned int), casts only through U() and
// I(), literals with a `u` suffix where they are unsigned, `GLOBAL` before variables at file scope (Cg: static, or
// they would be uniforms), no arrays, UMOD() for remainders, no gl_FragCoord (the pixel comes in as a varying), and
// the block of bytes read 32 bits at a time (FETCH32: a texel of an RGBA8 texture 512 wide). psp2 Cg also keeps
// `row` as a keyword (run 20: hence `rw`).
//
// The passes. The sprite pass draws each sprite as a quad (built on the CPU from OAM: compose.cpp) into a picture of
// melonDS's sprite line buffers (OBJLine, a 32-bit value a pixel as RGBA8), back to front (BG priority * 128 + sprite
// number, highest first), so the pixel left is the one melonDS's DrawSpritePixel keeps; OBJ-window sprites, in a pass of their
// own, into a picture of OBJWindow. The BG passes draw each BG into a picture of its own, with the program of its
// kind (text, affine, extended or large). The merge pass then works out each pixel of both engines from those, the
// 3D layer and the line records. Every picture has engine A's lines in rows 0-191, B's in rows 192-383.
//
// Each function follows the melonDS code it is named after, in integers as melonDS does: the colour is 6 bits a
// channel (r | g << 8 | b << 16), and bits 24-31 carry what drew it (BG n: 1 << n, backdrop 0x20, 3D 0x40 with its
// alpha in bits 24-28, sprites 0x80 semi-transparent or 0x10, bitmap sprites 0xC0 with their alpha), which the colour
// effects read.
#pragma once

namespace gpu2d {

// ---- the dialects ----

inline constexpr const char* kGlslPrelude = R"(#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
#define U(x) uint(x)
#define I(x) int(x)
#define GLOBAL
#define UMOD(a, b) ((a) % (b))
#define PIX(v) uint(floor(v))  // (the varying's pixel: see kCgPrelude)

uniform usampler2D u_mem;    // the FrameData (RGBA8UI, 512 texels a row)
uniform sampler2D u_obj;     // the sprite pass: OBJLine
uniform sampler2D u_objwin;  // and OBJWindow

uint FETCH32(uint w) {
    uvec4 b = texelFetch(u_mem, ivec2(int(w & 511u), int(w >> 9)), 0);
    return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
}
uint OBJ32(uint x, uint rw) {
    uvec4 b = uvec4(texelFetch(u_obj, ivec2(int(x), int(rw)), 0) * 255.0 + 0.5);
    return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
}
bool OBJWIN(uint x, uint rw) { return texelFetch(u_objwin, ivec2(int(x), int(rw)), 0).r > 0.5; }

uniform sampler2D u_bg0, u_bg1, u_bg2, u_bg3;  // the BG passes
uint BG32(uint bg, uint x, uint rw) {
    ivec2 p = ivec2(int(x), int(rw));
    vec4 c = bg == 0u ? texelFetch(u_bg0, p, 0) : bg == 1u ? texelFetch(u_bg1, p, 0)
           : bg == 2u ? texelFetch(u_bg2, p, 0) : texelFetch(u_bg3, p, 0);
    uvec4 b = uvec4(c * 255.0 + 0.5);
    return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
}

uniform sampler2D u_3d;  // GPU step 3: the 3D layer (256x192, melonDS's colour buffer's format as RGBA bytes)
uint TEX3D(uint x, uint ln) {
    uvec4 b = uvec4(texelFetch(u_3d, ivec2(int(x), int(ln)), 0) * 255.0 + 0.5);
    return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
}
)";

// psp2 Cg: an RGBA8 texture read through a usampler2D as tex2D<unsigned int> gives the texel's four bytes as one
// integer (as DSVita reads its VRAM textures). MEM_ROWS and FLIP_Y are defined by compose.cpp.
inline constexpr const char* kCgPrelude = R"(
#define uint unsigned int
#define U(x) ((unsigned int)(x))
#define I(x) ((int)(x))
#define GLOBAL static
#define UMOD(a, b) ((a) - U(floor((float(a) + 0.5) / float(b))) * (b))
// psp2 Cg turns a float into an integer to the nearest (GLSL: toward zero): so every float made an integer goes
// through floor() first. (Runs 20.2-22.3: a pixel from its varying, x + 0.5, came out as x + 1 now and then, and a
// sprite's number from v_id + 0.5 as the next sprite's: gpu2d_replay set the Vita's pictures beside the desktop's.)
#define PIX(v) U(floor(v))
#define vec2 float2
#define vec3 float3
#define vec4 float4

uniform usampler2D u_mem : TEXUNIT0;
uniform usampler2D u_obj : TEXUNIT1;
uniform sampler2D u_objwin : TEXUNIT2;

uint FETCH32(uint w) {
    return tex2D<unsigned int>(u_mem, float2((float(w & 511u) + 0.5) / 512.0, (float(w >> 9) + 0.5) / MEM_ROWS));
}
// (FLIP_Y: the targets' rows stored the other way up, should vitaGL keep them so: the bench's gpu2d_flip)
float obj_v(uint rw) { return (float(FLIP_Y != 0 ? 383u - rw : rw) + 0.5) / 384.0; }
uint OBJ32(uint x, uint rw) { return tex2D<unsigned int>(u_obj, float2((float(x) + 0.5) / 256.0, obj_v(rw))); }
bool OBJWIN(uint x, uint rw) { return tex2D(u_objwin, float2((float(x) + 0.5) / 256.0, obj_v(rw))).r > 0.5; }

uniform usampler2D u_bg0 : TEXUNIT3;
uniform usampler2D u_bg1 : TEXUNIT4;
uniform usampler2D u_bg2 : TEXUNIT5;
uniform usampler2D u_bg3 : TEXUNIT6;
uint BG32(uint bg, uint x, uint rw) {
    float2 uv = float2((float(x) + 0.5) / 256.0, obj_v(rw));
    if (bg == 0u) return tex2D<unsigned int>(u_bg0, uv);
    if (bg == 1u) return tex2D<unsigned int>(u_bg1, uv);
    if (bg == 2u) return tex2D<unsigned int>(u_bg2, uv);
    return tex2D<unsigned int>(u_bg3, uv);
}

uniform usampler2D u_3d : TEXUNIT7;
uint TEX3D(uint x, uint ln) {
    return tex2D<unsigned int>(u_3d, float2((float(x) + 0.5) / 256.0, (float(FLIP_Y != 0 ? 191u - ln : ln) + 0.5) / 192.0));
}
)";

// ---- shared by both passes ----

inline constexpr const char* kComposeCommon = R"(
// (addresses aligned to the size read: as melonDS reads them, and as the structs lay their fields out)
uint rd32(uint a) { return FETCH32(a >> 2); }
uint rd16(uint a) { return (FETCH32(a >> 2) >> ((a & 2u) * 8u)) & 0xFFFFu; }
uint rd8(uint a) { return (FETCH32(a >> 2) >> ((a & 3u) * 8u)) & 0xFFu; }
uint sext16(uint v) { return (v & 0x8000u) != 0u ? v | 0xFFFF0000u : v; }

// (each byte a quarter above its value: the output's conversion to 8 bits gives the byte back whether it rounds, as
// GL does, or truncates; v / 255.0 alone can land a hair below and truncate to the byte under it)
vec4 pack32(uint v) {
    return (vec4(float(v & 0xFFu), float((v >> 8) & 0xFFu), float((v >> 16) & 0xFFu), float(v >> 24)) + 0.25) / 255.0;
}
)";

// ---- the sprite pass ----

// SoftRenderer2D::DrawSprites, DrawSprite_Normal, DrawSprite_Rotscale and DrawSpritePixel, for one pixel of one
// sprite: the OBJLine value it puts there (or, window, OBJWindow's), or nothing (discard) where it is transparent.
inline constexpr const char* kSpriteBody = R"(
void sprite_size(uint sizeparam, out uint w, out uint h) {
    uint shape = sizeparam & 3u, size = sizeparam >> 2;
    if (shape == 0u) {
        w = 8u << size;
        h = w;
    } else if (shape == 1u) {
        w = size == 0u ? 16u : size == 3u ? 64u : 32u;
        h = size == 0u ? 8u : size == 1u ? 8u : size == 2u ? 16u : 32u;
    } else if (shape == 2u) {
        w = size == 0u ? 8u : size == 1u ? 8u : size == 2u ? 16u : 32u;
        h = size == 0u ? 16u : size == 3u ? 64u : 32u;
    } else {
        w = 8u;
        h = 8u;
    }
}

vec4 sprite_pixel(uint x, uint ln, uint engine, uint num, bool win) {
    uint orec = (engine == 0u ? OFF_OBJ_LINES_A : OFF_OBJ_LINES_B) + ln * SZ_OBJ_LINE;
    uint flags = rd32(orec + O_ENABLE);  // enable, powered: bytes 0 and 1
    if ((flags & 0xFFu) == 0u || (flags & 0xFF00u) == 0u) discard;
    uint dispcnt = rd32(orec + O_DISPCNT);
    uint vram = engine == 0u ? OFF_OBJ_A : OFF_OBJ_B;
    uint mask = engine == 0u ? 0x3FFFFu : 0x1FFFFu;

    uint oam = OFF_OAM + engine * 0x400u + num * 8u;
    uint attr01 = rd32(oam);
    uint attr0 = attr01 & 0xFFFFu, attr1 = attr01 >> 16, attr2 = rd16(oam + 4u);
    uint sprtype = (attr0 >> 8) & 3u;
    uint width, height;
    sprite_size((attr0 >> 14) | ((attr1 & 0xC000u) >> 12), width, height);
    uint boundwidth = width, boundheight = height;
    if (sprtype == 3u) {
        boundwidth = width << 1;
        boundheight = height << 1;
    }
    uint ypos = attr0 & 0xFFu;
    if (((ln - ypos) & 0xFFu) >= boundheight) discard;
    int xpos = I(attr1 & 0x1FFu) - ((attr1 & 0x100u) != 0u ? 512 : 0);
    if ((attr0 & 0x1000u) != 0u && !win) {
        ypos = (rd32(orec + O_MOSAIC_LINE) - ypos) & 0xFFu;
        if (ypos >= boundheight) ypos = 0u;
    } else {
        ypos = (ln - ypos) & 0xFFu;
    }
    uint xoff = U(I(x) - xpos);

    uint pixelattr = ((attr2 & 0x0C00u) << 6) | 0x80000u | 0x40000u;  // BG priority, OBJ_IsSprite, OBJ_IsOpaque
    uint tilenum = attr2 & 0x03FFu;
    uint spritemode = win ? 0u : ((attr0 >> 10) & 3u);
    if ((attr0 & 0x1000u) != 0u && !win) pixelattr |= 0x100000u;  // OBJ_Mosaic

    if (spritemode == 3u) {
        // bitmap sprite
        uint alpha = attr2 >> 12;
        if (alpha == 0u || (dispcnt & 0x60u) == 0x60u) discard;
        pixelattr |= 0xC0000000u | ((alpha + 1u) << 24);
    } else {
        pixelattr |= spritemode == 1u ? 0x80000000u : 0x10000000u;
        if (!win) {
            if ((attr0 & 0x2000u) != 0u) {
                if ((dispcnt & 0x80000000u) == 0u) pixelattr |= 0x1000u;  // OBJ_StandardPal
                else pixelattr |= (attr2 & 0xF000u) >> 4;
            } else {
                pixelattr |= 0x1000u | ((attr2 & 0xF000u) >> 8);
            }
        }
    }

    bool opaque = false;
    uint color = 0u;
    if ((sprtype & 1u) != 0u) {
        // DrawSprite_Rotscale
        uint rp = OFF_OAM + engine * 0x400u + ((attr1 >> 9) & 0x1Fu) * 32u + 6u;
        int rotA = I(sext16(rd16(rp))), rotB = I(sext16(rd16(rp + 8u)));
        int rotC = I(sext16(rd16(rp + 16u))), rotD = I(sext16(rd16(rp + 24u)));
        int cx = I(boundwidth >> 1), cy = I(boundheight >> 1);
        int rotX = (I(xoff) - cx) * rotA + (I(ypos) - cy) * rotB + I(width << 7);
        int rotY = (I(xoff) - cx) * rotC + (I(ypos) - cy) * rotD + I(height << 7);
        if (rotX < 0 || rotY < 0 || U(rotX) >= (width << 8) || U(rotY) >= (height << 8)) discard;
        uint rx = U(rotX), ry = U(rotY);
        if (spritemode == 3u) {
            uint pixelsaddr, ytilefactor;
            if ((dispcnt & 0x40u) != 0u) {
                pixelsaddr = tilenum << (7u + ((dispcnt >> 22) & 1u));
                ytilefactor = width * 2u;
            } else if ((dispcnt & 0x20u) != 0u) {
                pixelsaddr = ((tilenum & 0x01Fu) << 4) + ((tilenum & 0x3E0u) << 7);
                ytilefactor = 512u;
            } else {
                pixelsaddr = ((tilenum & 0x00Fu) << 4) + ((tilenum & 0x3F0u) << 7);
                ytilefactor = 256u;
            }
            color = rd16(vram + ((pixelsaddr + (ry >> 8) * ytilefactor + ((rx >> 8) << 1)) & mask));
            opaque = (color & 0x8000u) != 0u;
        } else {
            uint pixelsaddr = tilenum;
            uint ytilefactor = 0x20u;
            if ((dispcnt & 0x10u) != 0u) {
                pixelsaddr = pixelsaddr << ((dispcnt >> 20) & 3u);
                ytilefactor = (width >> 3) << ((attr0 & 0x2000u) != 0u ? 1u : 0u);
            }
            ytilefactor = ytilefactor << 5;
            pixelsaddr = pixelsaddr << 5;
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
                pixelsaddr = ((tilenum & 0x01Fu) << 4) + ((tilenum & 0x3E0u) << 7) + ypos * 512u;
            } else {
                pixelsaddr = ((tilenum & 0x00Fu) << 4) + ((tilenum & 0x3F0u) << 7) + ypos * 256u;
            }
            color = rd16(vram + ((pixelsaddr + col * 2u) & mask));
            opaque = (color & 0x8000u) != 0u;
        } else {
            uint pixelsaddr = tilenum;
            if ((dispcnt & 0x10u) != 0u) {
                pixelsaddr = pixelsaddr << ((dispcnt >> 20) & 3u);
                pixelsaddr += ((ypos >> 3) * (width >> 3)) << ((attr0 & 0x2000u) != 0u ? 1u : 0u);
            } else {
                pixelsaddr += (ypos >> 3) * 0x20u;
            }
            pixelsaddr = pixelsaddr << 5;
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
    return win ? vec4(1.0, 1.0, 1.0, 1.0) : pack32(color | pixelattr);
}
)";

// ---- the composition: what every pass reading the line records shares ----
inline constexpr const char* kLineCommon = R"(
GLOBAL uint g_engine;  // 0 A, 1 B
GLOBAL uint g_row;     // the target's row: engine * 192 + line
GLOBAL uint g_rec;     // this line's EngineLine
GLOBAL uint g_vram;    // this engine's BG VRAM, and its mask
GLOBAL uint g_mask;
GLOBAL uint g_dispcnt;
GLOBAL uint g_bgcnt01, g_bgcnt23;  // BG0CNT | BG1CNT << 16, BG2CNT | BG3CNT << 16

uint L8(uint off) { return rd8(g_rec + off); }
uint L16(uint off) { return rd16(g_rec + off); }
uint L32(uint off) { return rd32(g_rec + off); }
uint bgcnt(uint bg) {
    uint w = bg < 2u ? g_bgcnt01 : g_bgcnt23;
    return (bg & 1u) != 0u ? w >> 16 : w & 0xFFFFu;
}


// a 15-bit colour as melonDS takes it (DrawPixel, DrawScanline_BGOBJ's backdrop)
uint color6(uint c) {
    uint r = (c & 0x001Fu) << 1;
    uint g = ((c & 0x03E0u) >> 4) | ((c & 0x8000u) >> 15);
    uint b = (c & 0x7C00u) >> 9;
    return r | (g << 8) | (b << 16);
}


// GPU2D::CalculateWindowMask's walk along the line, for one pixel: the window's horizontal half of its state turns
// off at x2 and on at x1 (off first where they meet), from where the last line left it.
bool window_in(uint x, uint coords, uint act) {
    uint x1 = coords & 0xFFu, x2 = (coords >> 8) & 0xFFu;
    bool off = x2 <= x;
    bool on = x1 <= x && x1 != x2;
    uint h = act & 2u;
    if (off && on) h = x1 > x2 ? 2u : 0u;
    else if (off) h = 0u;
    else if (on) h = 2u;
    return ((act & 1u) | h) == 3u;
}

uint window_mask(uint x) {
    if ((g_dispcnt & 0xE000u) == 0u) return 0xFFu;
    uint wincnt = L32(L_WINCNT);  // WININ (0, 1), WINOUT (2), OBJ window (3)
    uint act01 = L16(L_WIN0_ACTIVE);  // win0_active, win1_active
    uint m = (wincnt >> 16) & 0xFFu;
    if ((g_dispcnt & 0x8000u) != 0u && OBJWIN(x, g_row)) m = wincnt >> 24;
    if ((g_dispcnt & 0x4000u) != 0u && window_in(x, L32(L_WIN1), act01 >> 8)) m = (wincnt >> 8) & 0xFFu;
    if ((g_dispcnt & 0x2000u) != 0u && window_in(x, L32(L_WIN0), act01 & 0xFFu)) m = wincnt & 0xFFu;
    return m;
}


// What the BG mode makes each BG (DrawScanlineBGMode*): 0 nothing, 1 text, 2 affine, 3 extended, 4 large, 5 the 3D.
uint bg_kind(uint bg, uint mode) {
    if (bg == 3u) return mode == 0u ? 1u : mode <= 2u ? 2u : mode <= 5u ? 3u : 0u;
    if (bg == 2u) return (mode == 0u || mode == 1u || mode == 3u) ? 1u : (mode == 2u || mode == 4u) ? 2u
                       : mode == 5u ? 3u : mode == 6u ? 4u : 0u;
    if (bg == 1u) return mode == 6u ? 0u : 1u;
    if (g_engine == 0u && (g_dispcnt & 8u) != 0u) return 5u;
    return mode == 6u ? 0u : 1u;
}


// This pixel's line: its record and what is read from it everywhere.
void setup_line(uint ln, uint engine) {
    g_engine = engine;
    g_row = engine * 192u + ln;
    g_rec = (engine == 0u ? OFF_LINES_A : OFF_LINES_B) + ln * SZ_LINE;
    g_vram = engine == 0u ? OFF_BG_A : OFF_BG_B;
    g_mask = engine == 0u ? 0x7FFFFu : 0x1FFFFu;
    g_dispcnt = L32(L_DISPCNT);
    g_bgcnt01 = L32(L_BGCNT);
    g_bgcnt23 = L32(L_BGCNT + 4u);
}
)";

// ---- the BG passes: one program per kind of BG, each BG into its own target (BGOBJLine's value, or 0) ----
// Each defines draw_kind, which kBgPixel calls. The CPU draws a BG's lines with the program of the kind the line's BG
// mode makes it (compose.cpp): no program carries all the kinds (one did: the console's compiler took longer than 15 s
// and the memory the game needed, run 20.1).

inline constexpr const char* kBgText = R"(
// SoftRenderer2D::DrawBG_Text, for one pixel: its 15-bit colour, or false where the BG is transparent.
bool DrawBG_Text(uint bg, uint x, uint ln, out uint col) {
    uint cnt = bgcnt(bg);
    uint xoff = L16(L_BG_X + bg * 2u);
    uint yoff = L16(L_BG_Y + bg * 2u);
    yoff = (yoff + ((cnt & 0x40u) != 0u ? L32(L_BG_MOSAIC_LINE) : ln)) & 0xFFFFu;

    uint xpos = xoff + x;
    uint mosaic_w = L8(L_BG_MOSAIC_W);
    if ((cnt & 0x40u) != 0u && mosaic_w > 0u) xpos -= UMOD(x, mosaic_w + 1u);

    uint tileset = (cnt & 0x003Cu) << 12;
    uint tilemap = (cnt & 0x1F00u) << 3;
    if (g_engine == 0u) {
        tileset += (g_dispcnt & 0x07000000u) >> 8;
        tilemap += (g_dispcnt & 0x38000000u) >> 11;
    }
    if ((cnt & 0x8000u) != 0u) {
        tilemap += (yoff & 0x1F8u) << 3;
        if ((cnt & 0x4000u) != 0u) tilemap += (yoff & 0x100u) << 3;
    } else {
        tilemap += (yoff & 0xF8u) << 3;
    }
    uint widexmask = (cnt & 0x4000u) != 0u ? 0x100u : 0u;

    uint tile = rd16(g_vram + ((tilemap + ((xpos & 0xF8u) >> 2) + ((xpos & widexmask) << 3)) & g_mask));
    uint ty = (tile & 0x800u) != 0u ? 7u - (yoff & 7u) : (yoff & 7u);
    uint tx = (tile & 0x400u) != 0u ? 7u - (xpos & 7u) : (xpos & 7u);
    uint palbase = OFF_PALETTE + g_engine * 0x400u;

    uint color;
    uint pal;
    if ((cnt & 0x80u) != 0u) {
        // 256 colours
        uint pixels = tileset + ((tile & 0x03FFu) << 6) + (ty << 3);
        color = rd8(g_vram + ((pixels + tx) & g_mask));
        if ((g_dispcnt & 0x40000000u) != 0u) {
            uint slot = (bg < 2u && (cnt & 0x2000u) != 0u) ? 2u + bg : bg;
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


bool draw_kind(uint bg, uint x, uint ln, out uint col) { return DrawBG_Text(bg, x, ln, col); }
)";

inline constexpr const char* kBgAffine = R"(
// The affine BGs' point for a pixel: the line's reference point, advanced by PA and PC a pixel (with mosaic, to the
// pixel the mosaic holds: as melonDS's finalX = rotX - im * rotA).
void affine_point(uint bg, uint x, out uint fx, out uint fy) {
    uint i = bg - 2u;
    uint mosaic_w = L8(L_BG_MOSAIC_W);
    if ((bgcnt(bg) & 0x40u) != 0u && mosaic_w > 0u) x -= UMOD(x, mosaic_w + 1u);
    fx = L32(L_AFF_X + i * 4u) + x * sext16(L16(L_PA + i * 2u));
    fy = L32(L_AFF_Y + i * 4u) + x * sext16(L16(L_PC + i * 2u));
}


// SoftRenderer2D::DrawBG_Affine, for one pixel
bool DrawBG_Affine(uint bg, uint x, out uint col) {
    uint cnt = bgcnt(bg);
    uint size = (cnt >> 14) & 3u;
    uint coordmask = (0x07800u << size) | 0x07800u;
    uint yshift = 4u + size;
    uint overflowmask = (cnt & 0x2000u) != 0u ? 0u : (0xFFFFFFFFu ^ (coordmask | 0x7FFu));
    uint tileset = (cnt & 0x003Cu) << 12;
    uint tilemap = (cnt & 0x1F00u) << 3;
    if (g_engine == 0u) {
        tileset += (g_dispcnt & 0x07000000u) >> 8;
        tilemap += (g_dispcnt & 0x38000000u) >> 11;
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


bool draw_kind(uint bg, uint x, uint ln, out uint col) { return DrawBG_Affine(bg, x, col); }
)";

inline constexpr const char* kBgExtended = R"(
// The affine BGs' point for a pixel: the line's reference point, advanced by PA and PC a pixel (with mosaic, to the
// pixel the mosaic holds: as melonDS's finalX = rotX - im * rotA).
void affine_point(uint bg, uint x, out uint fx, out uint fy) {
    uint i = bg - 2u;
    uint mosaic_w = L8(L_BG_MOSAIC_W);
    if ((bgcnt(bg) & 0x40u) != 0u && mosaic_w > 0u) x -= UMOD(x, mosaic_w + 1u);
    fx = L32(L_AFF_X + i * 4u) + x * sext16(L16(L_PA + i * 2u));
    fy = L32(L_AFF_Y + i * 4u) + x * sext16(L16(L_PC + i * 2u));
}


// The bitmap BGs' masks for their size (DrawBG_Extended: large false; DrawBG_Large: true).
void bitmap_masks(uint size, bool large, out uint xmask, out uint ymask, out uint yshift) {
    if (large) {
        xmask = size == 1u ? 0x3FFFFu : 0x1FFFFu;
        ymask = size == 0u ? 0x3FFFFu : size == 2u ? 0x0FFFFu : 0x1FFFFu;
        yshift = size == 1u ? 10u : 9u;
    } else {
        xmask = size == 0u ? 0x07FFFu : size == 1u ? 0x0FFFFu : 0x1FFFFu;
        ymask = size == 0u ? 0x07FFFu : size == 3u ? 0x1FFFFu : 0x0FFFFu;
        yshift = size == 0u ? 7u : size == 1u ? 8u : 9u;
    }
}

// SoftRenderer2D::DrawBG_Extended and DrawBG_Large (large: BG2 in BG mode 6), for one pixel
bool DrawBG_Extended(uint bg, uint x, bool large, out uint col) {
    uint cnt = bgcnt(bg);
    uint size = (cnt >> 14) & 3u;
    uint fx, fy;
    affine_point(bg, x, fx, fy);
    if (large || (cnt & 0x80u) != 0u) {
        // bitmap
        uint xmask, ymask, yshift;
        bitmap_masks(size, large, xmask, ymask, yshift);
        if ((cnt & 0x2000u) == 0u && ((fx & (0xFFFFFFFFu ^ xmask)) != 0u || (fy & (0xFFFFFFFFu ^ ymask)) != 0u))
            return false;
        uint base = large ? 0u : (cnt & 0x1F00u) << 6;
        uint pixel = (((fy & ymask) >> 8) << yshift) + ((fx & xmask) >> 8);
        if (!large && (cnt & 4u) != 0u) {
            // direct colour
            uint c = rd16(g_vram + ((base + (pixel << 1)) & g_mask));
            if ((c & 0x8000u) == 0u) return false;
            col = c & 0x7FFFu;
            return true;
        }
        uint color = rd8(g_vram + ((base + pixel) & g_mask));
        if (color == 0u) return false;
        col = rd16(OFF_PALETTE + g_engine * 0x400u + color * 2u);
        return true;
    }
    // affine tiles with 16-bit entries (flips, extended palettes)
    uint coordmask = (0x07800u << size) | 0x07800u;
    uint yshift = 4u + size;
    uint overflowmask = (cnt & 0x2000u) != 0u ? 0u : (0xFFFFFFFFu ^ (coordmask | 0x7FFu));
    if (((fx | fy) & overflowmask) != 0u) return false;
    uint tileset = (cnt & 0x003Cu) << 12;
    uint tilemap = (cnt & 0x1F00u) << 3;
    if (g_engine == 0u) {
        tileset += (g_dispcnt & 0x07000000u) >> 8;
        tilemap += (g_dispcnt & 0x38000000u) >> 11;
    }
    uint tile = rd16(g_vram + ((tilemap + (((((fy & coordmask) >> 11) << yshift) + ((fx & coordmask) >> 11)) << 1)) & g_mask));
    uint tx = (fx >> 8) & 7u, ty = (fy >> 8) & 7u;
    if ((tile & 0x400u) != 0u) tx = 7u - tx;
    if ((tile & 0x800u) != 0u) ty = 7u - ty;
    uint color = rd8(g_vram + ((tileset + ((tile & 0x03FFu) << 6) + (ty << 3) + tx) & g_mask));
    if (color == 0u) return false;
    uint pal = (g_dispcnt & 0x40000000u) != 0u
        ? (g_engine == 0u ? OFF_BG_EXT_A : OFF_BG_EXT_B) + bg * 8192u + (tile >> 12) * 512u
        : OFF_PALETTE + g_engine * 0x400u;
    col = rd16(pal + color * 2u);
    return true;
}


bool draw_kind(uint bg, uint x, uint ln, out uint col) {
    return DrawBG_Extended(bg, x, bg_kind(bg, g_dispcnt & 7u) == 4u, col);
}
)";

inline constexpr const char* kBgPixel = R"(
// One BG pass's pixel: the BG's value as it goes into BGOBJLine (colour and flags), or nothing (discard).
vec4 bg_pixel(uint x, uint ln, uint engine, uint bg) {
    setup_line(ln, engine);
    if ((window_mask(x) & (1u << bg)) == 0u) discard;
    uint col = 0u;
    if (!draw_kind(bg, x, ln, col)) discard;
    return pack32(color6(col) | (0x01000000u << bg));
}
)";

// ---- the merge pass: every layer of both engines into the picture ----

inline constexpr const char* kMergeBody = R"(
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


// The two topmost pixels (BGOBJLine[i] and [256 + i]). melonDS draws, for each priority from 3 to 0, BG3 to BG0 and
// then that priority's sprites, each over what is there; here each layer comes with its place in that order (lower:
// drawn later, so on top) and the two lowest are kept: the same two.
GLOBAL uint g_val1, g_val2, g_ord1, g_ord2;
void put(uint val, uint ord) {
    if (ord < g_ord1) {
        g_val2 = g_val1;
        g_ord2 = g_ord1;
        g_val1 = val;
        g_ord1 = ord;
    } else if (ord < g_ord2) {
        g_val2 = val;
        g_ord2 = ord;
    }
}

// The 3D layer's pixel, as SoftRenderer3D::GetLine hands it over: from the FrameData, or (GPU step 3) from the
// picture drawn on the GPU, with the 3D X scroll applied here (0-255 moves the line left, 256-511 right).
uint out3d(uint x, uint ln) {
    if (rd32(OFF_GPU3D) == 0u) return rd32(OFF_OUT3D + (ln * 256u + x) * 4u);
    if (rd32(OFF_3D_ABORT) != 0u) return 0u;
    uint xpos = rd32(OFF_3D_XPOS) & 0x1FFu;
    uint sx = x;
    if ((xpos & 0x100u) != 0u) {
        uint gap = 512u - xpos;
        if (x < gap) return 0u;
        sx = x - gap;
    } else {
        sx = x + xpos;
        if (sx > 255u) return 0u;
    }
    return TEX3D(sx, ln);
}

void draw_bg(uint bg, uint x, uint ln, uint wmask) {
    uint kind = bg_kind(bg, g_dispcnt & 7u);
    uint ord = (bgcnt(bg) & 3u) * 5u + 1u + bg;
    if (kind == 5u) {
        // DrawBG_3D
        uint c = out3d(x, ln);
        if ((c >> 24) != 0u && (wmask & 1u) != 0u) put(c | 0x40000000u, ord);
        return;
    }
    // the BG passes' pixel (0 where the BG drew nothing: transparent, outside its window, or not drawn this line)
    uint v = kind == 0u ? 0u : BG32(bg, x, g_row);
    if (v != 0u) put(v, ord);
}

// The sprite line's pixel at x (OBJLine), after SoftRenderer2D::ApplySpriteMosaicX: within each run of mosaic width,
// a pixel keeps the one latched before it unless it breaks the run.
uint obj_pixel(uint x) {
    uint mosw = L8(L_OBJ_MOSAIC_W);
    if (mosw == 0u) return OBJ32(x, g_row);
    uint start = x - UMOD(x, mosw + 1u);
    uint latch = OBJ32(start, g_row);
    for (int k = 1; k < 16; k++) {
        uint i = start + U(k);
        if (i > x) break;
        uint cur = OBJ32(i, g_row);
        if ((cur & 0x100000u) == 0u || (latch & 0x100000u) == 0u || (cur & 0x30000u) < (latch & 0x30000u))
            latch = cur;
    }
    return latch;
}

// SoftRenderer2D::InterleaveSprites, for one pixel
void draw_sprite(uint pixel, uint wmask) {
    if ((pixel & 0x40000u) == 0u || (wmask & 0x10u) == 0u) return;
    uint color;
    if ((pixel & 0x8000u) != 0u) color = pixel & 0x7FFFu;
    else if ((pixel & 0x1000u) != 0u) color = rd16(OFF_PALETTE + (g_engine == 0u ? 0x200u : 0x600u) + (pixel & 0xFFu) * 2u);
    else color = rd16((g_engine == 0u ? OFF_OBJ_EXT_A : OFF_OBJ_EXT_B) + (pixel & 0xFFFu) * 2u);
    put(color6(color) | (pixel & 0xFF000000u), ((pixel >> 16) & 3u) * 5u);
}

// SoftRenderer2D::ColorComposite
uint ColorComposite(uint val1, uint val2, uint wmask) {
    uint coloreffect = 0u;
    uint eva = 0u, evb = 0u;
    uint flag1 = val1 >> 24;
    uint flag2 = val2 >> 24;
    uint evs = L32(L_BLEND_WORD);  // eva, evb, evy, (pad); then blendcnt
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
            eva = evs & 0xFFu;
            evb = (evs >> 8) & 0xFFu;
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
                    eva = evs & 0xFFu;
                    evb = (evs >> 8) & 0xFFu;
                } else {
                    coloreffect = 0u;
                }
            }
        }
    }

    if (coloreffect == 1u) return ColorBlend4(val1, val2, eva, evb);
    if (coloreffect == 2u) return ColorBrightnessUp(val1, (evs >> 16) & 0xFFu, 0x8u);
    if (coloreffect == 3u) return ColorBrightnessDown(val1, (evs >> 16) & 0xFFu, 0x7u);
    if (coloreffect == 4u) return ColorBlend5(val1, val2);
    return val1;
}

// SoftRenderer2D::DrawScanline_BGOBJ, for one pixel
uint DrawScanline_BGOBJ(uint x, uint ln) {
    g_val1 = color6(rd16(OFF_PALETTE + g_engine * 0x400u)) | 0x20000000u;
    g_ord1 = 100u;
    g_val2 = 0u;
    g_ord2 = 101u;
    uint wmask = window_mask(x);
    uint enable = L8(L_LAYER_ENABLE);
    if ((enable & 1u) != 0u) draw_bg(0u, x, ln, wmask);
    if ((enable & 2u) != 0u) draw_bg(1u, x, ln, wmask);
    if ((enable & 4u) != 0u) draw_bg(2u, x, ln, wmask);
    if ((enable & 8u) != 0u) draw_bg(3u, x, ln, wmask);
    if ((enable & 0x10u) != 0u) draw_sprite(obj_pixel(x), wmask);
    return ColorComposite(g_val1, g_val2, wmask);
}

vec4 compose_pixel(uint x, uint ln, uint engine) {
    setup_line(ln, engine);
    uint st = L32(L_LAYER_ENABLE);  // layer_enable, obj_enable, forced_blank, powered

    // SoftRenderer2D::DrawScanline
    uint col;
    if (((st >> 24) & 0xFFu) == 0u) col = engine == 0u ? 0u : 0x3F3F3Fu;
    else if (((st >> 16) & 0xFFu) != 0u) col = 0x3F3F3Fu;
    else col = DrawScanline_BGOBJ(x, ln);

    // SoftRenderer::DrawScanlineA/B: the display mode (A's VRAM and FIFO modes are not composed: black), then
    // ApplyMasterBrightness
    uint dmode = (g_dispcnt >> 16) & (engine == 0u ? 3u : 1u);
    if (dmode == 0u) {
        col = 0x3F3F3Fu;
    } else {
        if (dmode != 1u) col = 0u;
        uint mb = L16(L_MASTER_BRIGHTNESS);
        uint factor = (mb & 0x1Fu) > 16u ? 16u : (mb & 0x1Fu);
        if ((mb >> 14) == 1u) col = ColorBrightnessUp(col, factor, 0x0u);
        else if ((mb >> 14) == 2u) col = ColorBrightnessDown(col, factor, 0xFu);
    }

    // SoftRenderer::DrawScanline: screens off, black; else ExpandColor
    if (rd8(OFF_SCREENS_ON + ln) == 0u) return vec4(0.0, 0.0, 0.0, 1.0);
    uint r = col & 0x3Fu, g = (col >> 8) & 0x3Fu, b = (col >> 16) & 0x3Fu;
    return vec4(float((r << 2) | (r >> 4)), float((g << 2) | (g >> 4)), float((b << 2) | (b >> 4)), 255.0) / 255.0;
}
)";

// ---- each dialect's entry points ----
//
// Vertices, both passes: a_pos (clip space x, y, depth), a_pix (the target pixel's x and line, 0-256 and 0-192, at
// the quad's corners), a_id (the engine; in the sprite pass, engine * 128 + sprite number). The pixel's x and line
// reach the fragment as v_pix, its centre (x + 0.5, line + 0.5).

inline constexpr const char* kGlslVertex = R"(#version 300 es
in vec3 a_pos;
in vec2 a_pix;
in float a_id;
out vec2 v_pix;
out float v_id;
void main() {
    v_pix = a_pix;
    v_id = a_id;
    gl_Position = vec4(a_pos, 1.0);
}
)";

inline constexpr const char* kGlslComposeMain = R"(
in vec2 v_pix;
in float v_id;
out vec4 o_color;
void main() { o_color = compose_pixel(PIX(v_pix.x), PIX(v_pix.y), v_id > 0.5 ? 1u : 0u); }
)";

inline constexpr const char* kGlslSpriteMain = R"(
uniform float u_window;
in vec2 v_pix;
in float v_id;
out vec4 o_color;
void main() {
    uint id = uint(v_id + 0.5);
    o_color = sprite_pixel(PIX(v_pix.x), PIX(v_pix.y), id >> 7, id & 127u, u_window > 0.5);
}
)";

inline constexpr const char* kGlslBgMain = R"(
in vec2 v_pix;
in float v_id;
out vec4 o_color;
void main() {
    uint id = uint(v_id + 0.5);
    o_color = bg_pixel(PIX(v_pix.x), PIX(v_pix.y), id >> 2, id & 3u);
}
)";

inline constexpr const char* kCgVertex = R"(
void main(float3 a_pos, float2 a_pix, float a_id, float4 out gl_Position : POSITION, float2 out v_pix : TEXCOORD0,
          float out v_id : TEXCOORD1) {
    v_pix = a_pix;
    v_id = a_id;
    gl_Position = float4(a_pos, 1.0);
}
)";

inline constexpr const char* kCgComposeMain = R"(
void main(float2 v_pix : TEXCOORD0, float v_id : TEXCOORD1, out float4 o_color : COLOR) {
    o_color = compose_pixel(PIX(v_pix.x), PIX(v_pix.y), v_id > 0.5 ? 1u : 0u);
}
)";

inline constexpr const char* kCgSpriteMain = R"(
uniform float u_window;
void main(float2 v_pix : TEXCOORD0, float v_id : TEXCOORD1, out float4 o_color : COLOR) {
    uint id = U(floor(v_id + 0.5));
    o_color = sprite_pixel(PIX(v_pix.x), PIX(v_pix.y), id >> 7, id & 127u, u_window > 0.5);
}
)";

inline constexpr const char* kCgBgMain = R"(
void main(float2 v_pix : TEXCOORD0, float v_id : TEXCOORD1, out float4 o_color : COLOR) {
    uint id = U(floor(v_id + 0.5));
    o_color = bg_pixel(PIX(v_pix.x), PIX(v_pix.y), id >> 2, id & 3u);
}
)";

}  // namespace gpu2d
