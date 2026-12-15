// The 3D pass's shaders (render3d.hpp), written once for GLSL ES 3.00 (the desktop) and Cg (vitaGL on the Vita), by
// step 2's rules (src/gpu2d/compose_shader.hpp): `uint` through U()/I(), every float made an integer through
// floor() first (psp2 Cg rounds to the nearest), GLOBAL for file-scope variables, no arrays, no signed shifts.
//
// Every vertex attribute and varying is a float (Cg has no integer or flat varyings): what is the same over a
// polygon (its alpha, mode, ID, TexParam, TexPalette) rides on each vertex, in pieces a float holds exactly, and the
// fragment takes it back to the nearest integer.
//
// The texture VRAM block (an RGBA8 texture 512 wide, read 32 bits at a time) holds: the flattened texture VRAM
// (512 KiB) at 0, the texture palettes (128 KiB) at 0x80000, and a row of tables at 0xA0000: the toon table (32
// colours) at +0, the edge colours (8) at +0x40.
#pragma once

namespace gpu3d {

constexpr unsigned kVramRows = 321;  // 640 KiB, and the row of tables
constexpr unsigned kTablesAt = 0xA0000, kToonAt = kTablesAt, kEdgeAt = kTablesAt + 0x40;

// ---- the dialects ----

inline constexpr const char* kGlslPrelude = R"(#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
#define U(x) uint(x)
#define I(x) int(x)
#define GLOBAL
#define PIX(v) uint(floor(v))

uniform usampler2D u_vram;
uint FETCH32(uint w) {
    uvec4 b = texelFetch(u_vram, ivec2(int(w & 511u), int(w >> 9)), 0);
    return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
}
// the final pass: the colour and ID pictures (256x192 RGBA8)
uniform sampler2D u_color;
uniform sampler2D u_id;
vec4 COLOR3D(uint x, uint y) { return texelFetch(u_color, ivec2(int(x), int(y)), 0); }
vec4 ID3D(uint x, uint y) { return texelFetch(u_id, ivec2(int(x), int(y)), 0); }
)";

inline constexpr const char* kCgPrelude = R"(
#define uint unsigned int
#define U(x) ((unsigned int)(x))
#define I(x) ((int)(x))
#define GLOBAL static
#define PIX(v) U(floor(v))
#define vec2 float2
#define vec3 float3
#define vec4 float4

uniform usampler2D u_vram : TEXUNIT0;
uint FETCH32(uint w) {
    return tex2D<unsigned int>(u_vram, float2((float(w & 511u) + 0.5) / 512.0, (float(w >> 9) + 0.5) / VRAM_ROWS));
}
uniform sampler2D u_color : TEXUNIT1;
uniform sampler2D u_id : TEXUNIT2;
float2 uv3d(uint x, uint y) { return float2((float(x) + 0.5) / 256.0, (float(FLIP_Y != 0 ? 191u - y : y) + 0.5) / 192.0); }
vec4 COLOR3D(uint x, uint y) { return tex2D(u_color, uv3d(x, y)); }
vec4 ID3D(uint x, uint y) { return tex2D(u_id, uv3d(x, y)); }
)";

// ---- shared ----

inline constexpr const char* kCommon = R"(
uint rd32(uint a) { return FETCH32(a >> 2); }
uint tex8(uint a) { uint b = a & 0x7FFFFu; return (rd32(b) >> ((b & 3u) * 8u)) & 0xFFu; }
uint tex16(uint a) { uint b = a & 0x7FFFEu; return (rd32(b) >> ((b & 2u) * 8u)) & 0xFFFFu; }
uint pal16(uint a) { uint b = 0x80000u + (a & 0x1FFFEu); return (rd32(b) >> ((b & 2u) * 8u)) & 0xFFFFu; }
uint table16(uint a) { uint b = TABLES_AT + a; return (rd32(b) >> ((b & 2u) * 8u)) & 0xFFFFu; }

// a 5-bit channel widened to 6 as the software renderer does (0 stays 0)
float widen5(uint c) {
    uint t = (c << 1) & 0x3Eu;
    return t != 0u ? float(t + 1u) : 0.0;
}
vec3 widen(uint c) { return vec3(widen5(c), widen5(c >> 5), widen5(c >> 10)); }

// (each byte a quarter above its value: see compose_shader.hpp's pack32)
vec4 pack32(uint v) {
    return (vec4(float(v & 0xFFu), float((v >> 8) & 0xFFu), float((v >> 16) & 0xFFu), float(v >> 24)) + 0.25) / 255.0;
}
uint byte_of(float f) { return U(floor(f * 255.0 + 0.5)); }
)";

// SoftRenderer3D::RenderPixel and TextureLookup.
inline constexpr const char* kPolygonBody = R"(
uniform float u_dispcnt;
uniform float u_alpha_ref;
uniform float u_pass;    // 0: the polygon's opaque pixels (alpha 31), 1: its translucent ones
uniform float u_idpass;  // 1: out go the polygon ID (bit 6 set: drawn) and the depth (24 bits), for edge marking

// a texture coordinate (texels) wrapped, mirrored or clamped as the polygon's TexParam says: repeat and flip bits
uint wrap_coord(int c, uint size, bool repeat, bool flip) {
    if (!repeat) return c < 0 ? 0u : c >= I(size) ? size - 1u : U(c);
    // (4096: a multiple of every size, twice over: the coordinate made positive without changing what it wraps to)
    uint u = U(c + 4096);
    if (flip && (u & size) != 0u) return (size - 1u) - (u & (size - 1u));
    return u & (size - 1u);
}

// SoftRenderer3D::TextureLookup: the texel's 15-bit colour and 5-bit alpha
void texture_lookup(uint texparam, uint texpal, int s0, int t0, out uint color, out uint alpha) {
    uint vramaddr = (texparam & 0xFFFFu) << 3;
    uint width = 8u << ((texparam >> 20) & 7u);
    uint height = 8u << ((texparam >> 23) & 7u);
    uint s = wrap_coord(s0, width, (texparam & 0x10000u) != 0u, (texparam & 0x40000u) != 0u);
    uint t = wrap_coord(t0, height, (texparam & 0x20000u) != 0u, (texparam & 0x80000u) != 0u);
    uint alpha0 = (texparam & 0x20000000u) != 0u ? 0u : 31u;
    uint fmt = (texparam >> 26) & 7u;
    color = 0u;
    alpha = 0u;
    if (fmt == 1u) {  // A3I5
        uint pixel = tex8(vramaddr + t * width + s);
        color = pal16((texpal << 4) + ((pixel & 0x1Fu) << 1));
        alpha = ((pixel >> 3) & 0x1Cu) + (pixel >> 6);
    } else if (fmt == 2u) {  // 4 colours
        uint pixel = (tex8(vramaddr + ((t * width + s) >> 2)) >> ((s & 3u) << 1)) & 3u;
        color = pal16((texpal << 3) + (pixel << 1));
        alpha = pixel == 0u ? alpha0 : 31u;
    } else if (fmt == 3u) {  // 16 colours
        uint pixel = tex8(vramaddr + ((t * width + s) >> 1));
        pixel = (s & 1u) != 0u ? pixel >> 4 : pixel & 0xFu;
        color = pal16((texpal << 4) + (pixel << 1));
        alpha = pixel == 0u ? alpha0 : 31u;
    } else if (fmt == 4u) {  // 256 colours
        uint pixel = tex8(vramaddr + t * width + s);
        color = pal16((texpal << 4) + (pixel << 1));
        alpha = pixel == 0u ? alpha0 : 31u;
    } else if (fmt == 5u) {  // compressed 4x4
        uint addr = (vramaddr + (t & 0x3FCu) * (width >> 2) + (s & 0x3FCu) + (t & 3u)) & 0x7FFFFu;
        uint slot1 = 0x20000u + ((addr & 0x1FFFCu) >> 1);
        if (addr >= 0x40000u) slot1 += 0x10000u;
        uint val = (addr >= 0x20000u && addr < 0x40000u) ? 0u : (tex8(addr) >> (2u * (s & 3u)));
        uint palinfo = tex16(slot1);
        uint base = (texpal << 4) + ((palinfo & 0x3FFFu) << 2);
        uint mode = palinfo >> 14;
        uint c0 = pal16(base), c1 = pal16(base + 2u);
        alpha = 31u;
        val = val & 3u;
        if (val == 0u) {
            color = c0;
        } else if (val == 1u) {
            color = c1;
        } else if (val == 2u) {
            if (mode == 1u) {
                color = (((c0 & 0x1Fu) + (c1 & 0x1Fu)) >> 1) | ((((c0 & 0x3E0u) + (c1 & 0x3E0u)) >> 1) & 0x3E0u) |
                        ((((c0 & 0x7C00u) + (c1 & 0x7C00u)) >> 1) & 0x7C00u);
            } else if (mode == 3u) {
                color = (((c0 & 0x1Fu) * 5u + (c1 & 0x1Fu) * 3u) >> 3) |
                        ((((c0 & 0x3E0u) * 5u + (c1 & 0x3E0u) * 3u) >> 3) & 0x3E0u) |
                        ((((c0 & 0x7C00u) * 5u + (c1 & 0x7C00u) * 3u) >> 3) & 0x7C00u);
            } else {
                color = pal16(base + 4u);
            }
        } else {
            if (mode == 2u) {
                color = pal16(base + 6u);
            } else if (mode == 3u) {
                color = (((c0 & 0x1Fu) * 3u + (c1 & 0x1Fu) * 5u) >> 3) |
                        ((((c0 & 0x3E0u) * 3u + (c1 & 0x3E0u) * 5u) >> 3) & 0x3E0u) |
                        ((((c0 & 0x7C00u) * 3u + (c1 & 0x7C00u) * 5u) >> 3) & 0x7C00u);
            } else {
                color = 0u;
                alpha = 0u;
            }
        }
    } else if (fmt == 6u) {  // A5I3
        uint pixel = tex8(vramaddr + t * width + s);
        color = pal16((texpal << 4) + ((pixel & 7u) << 1));
        alpha = pixel >> 3;
    } else if (fmt == 7u) {  // direct colour
        color = tex16(vramaddr + ((t * width + s) << 1));
        alpha = (color & 0x8000u) != 0u ? 31u : 0u;
    }
}

vec3 toon_color(float vr) { return widen(table16(U(floor(vr / 2.0)) * 2u)); }

// The pixel's colour (or, in the ID pass, ID and depth); false where it is not drawn. info: the polygon's alpha +
// mode * 32 + ID * 128, TexParam's low and high 16 bits, TexPalette. depth: 0-1, as the depth test takes it.
bool polygon_pixel(vec3 vcolor, vec2 st, vec4 info, float depth, out vec4 o_color) {
    uint dispcnt = U(floor(u_dispcnt + 0.5));
    uint m = U(floor(info.x + 0.5));
    uint polyalpha = m & 31u, mode = (m >> 5) & 3u, id = m >> 7;
    uint texparam = U(floor(info.y + 0.5)) | (U(floor(info.z + 0.5)) << 16);
    uint texpal = U(floor(info.w + 0.5));

    vec3 v = floor(vcolor / 8.0);
    float vr0 = v.x;
    if (mode == 2u) {
        if ((dispcnt & 2u) != 0u) v = vec3(v.x, v.x, v.x);  // highlight: every channel takes red
        else v = toon_color(v.x);                          // toon: the table's colour
    }
    vec3 c = v;
    uint a = polyalpha;
    if ((dispcnt & 1u) != 0u && ((texparam >> 26) & 7u) != 0u) {
        uint tcolor, talpha;
        texture_lookup(texparam, texpal, I(floor(st.x / 16.0)), I(floor(st.y / 16.0)), tcolor, talpha);
        vec3 t = widen(tcolor);
        if ((mode & 1u) != 0u) {  // decal
            if (talpha == 0u) c = v;
            else if (talpha == 31u) c = t;
            else c = floor((t * float(talpha) + v * float(31u - talpha)) / 32.0);
            a = polyalpha;
        } else {  // modulate
            c = floor(((t + 1.0) * (v + 1.0) - 1.0) / 64.0);
            a = ((talpha + 1u) * (polyalpha + 1u) - 1u) >> 5;
        }
    }
    if (mode == 2u && (dispcnt & 2u) != 0u) c = min(c + toon_color(vr0), 63.0);

    // the alpha test, and the pass this pixel belongs to
    if ((dispcnt & 4u) != 0u ? a <= U(floor(u_alpha_ref + 0.5)) : a == 0u) return false;
    if ((a == 31u) != (u_pass < 0.5)) return false;

    if (u_idpass > 0.5) {
        uint z = U(floor(min(depth * 16777216.0, 16777215.0)));
        o_color = pack32((id | 0x40u) | ((z & 0xFFFFFFu) << 8));
    } else {
        o_color = vec4((c + 0.25) / 255.0, float(a) / 31.0);
    }
    return true;
}
)";

// The final pass: SoftRenderer3D::ScanlineFinalPass's edge marking (and anti-aliasing's blend of a marked edge). A
// pixel an opaque polygon drew, next to one (left, right, above, below) of another polygon ID that is further away,
// takes the edge colour of its ID's group. Outside the picture, the clear ID and depth. Out goes the pixel as melonDS's
// colour buffer has it (r | g << 8 | b << 16 | a << 24, 6-bit channels, 5-bit alpha), as the 2D composition reads it.
inline constexpr const char* kFinalBody = R"(
uniform float u_dispcnt;
uniform float u_clear_id;
uniform float u_clear_z;

GLOBAL uint g_id, g_z;
void id_z(int x, int y) {
    if (x < 0 || y < 0 || x > 255 || y > 191) {
        g_id = U(floor(u_clear_id + 0.5));
        g_z = U(floor(u_clear_z + 0.5));
        return;
    }
    vec4 b = ID3D(U(x), U(y));
    g_id = byte_of(b.x);
    g_z = byte_of(b.y) | (byte_of(b.z) << 8) | (byte_of(b.w) << 16);
}

GLOBAL bool g_edge;
GLOBAL int g_ux, g_uy;
void neighbour(int x, int y, uint id, uint z) {
    id_z(x, y);
    if ((g_id & 0x3Fu) != id && z < g_z) {
        if (!g_edge) {
            g_ux = x < 0 ? 0 : x > 255 ? 255 : x;
            g_uy = y < 0 ? 0 : y > 191 ? 191 : y;
        }
        g_edge = true;
    }
}

vec4 final_pixel(uint x, uint y) {
    uint dispcnt = U(floor(u_dispcnt + 0.5));
    vec4 c = COLOR3D(x, y);
    uint r = byte_of(c.x), g = byte_of(c.y), b = byte_of(c.z), a = U(floor(c.w * 31.0 + 0.5));
    if ((dispcnt & 32u) != 0u) {
        id_z(I(x), I(y));
        uint id = g_id, z = g_z;
        if ((id & 0x40u) != 0u) {  // an opaque polygon drew it
            id = id & 0x3Fu;
            g_edge = false;
            neighbour(I(x) - 1, I(y), id, z);
            neighbour(I(x) + 1, I(y), id, z);
            neighbour(I(x), I(y) - 1, id, z);
            neighbour(I(x), I(y) + 1, id, z);
            if (g_edge) {
                uint e = table16(EDGE_AT - TABLES_AT + (id >> 3) * 2u);
                uint er = (e << 1) & 0x3Eu, eg = (e >> 4) & 0x3Eu, eb = (e >> 9) & 0x3Eu;
                r = er != 0u ? er + 1u : 0u;
                g = eg != 0u ? eg + 1u : 0u;
                b = eb != 0u ? eb + 1u : 0u;
                if ((dispcnt & 16u) != 0u) {
                    // anti-aliasing: melonDS gives a marked edge half coverage (0x10) and blends it with the pixel
                    // under it, 17 parts to 15 (the colour only if that pixel has alpha); here the further neighbour
                    vec4 bc = COLOR3D(U(g_ux), U(g_uy));
                    uint ba = U(floor(bc.w * 31.0 + 0.5));
                    if (ba > 0u) {
                        r = (r * 17u + byte_of(bc.x) * 15u) >> 5;
                        g = (g * 17u + byte_of(bc.y) * 15u) >> 5;
                        b = (b * 17u + byte_of(bc.z) * 15u) >> 5;
                    }
                    a = (a * 17u + ba * 15u) >> 5;
                }
            }
        }
    }
    return pack32(r | (g << 8) | (b << 16) | (a << 24));
}
)";

// ---- each dialect's entry points ----
//
// The polygons' vertices: a_pos (clip space: the screen position and depth times w, and w, so that what varies is
// interpolated perspective-correct, as melonDS's Interpolator does with FinalW), a_color (0-511), a_st (12.4), a_info
// (see polygon_pixel). The depth reaches the fragment as v_zw (z * w: times the fragment's 1/w, z interpolated
// straight across the screen, as melonDS's Z-buffering) or, W-buffering (WBUFFER 1), as the fragment's w itself.

inline constexpr const char* kGlslPolygonVertex = R"(#version 300 es
in vec4 a_pos;
in vec3 a_color;
in vec2 a_st;
in vec4 a_info;
out vec3 v_color;
out vec2 v_st;
out vec4 v_info;
out float v_zw;
void main() {
    gl_Position = a_pos;
    v_color = a_color;
    v_st = a_st;
    v_info = a_info;
    v_zw = a_pos.z;
}
)";

inline constexpr const char* kGlslPolygonMain = R"(
in vec3 v_color;
in vec2 v_st;
in vec4 v_info;
in float v_zw;
out vec4 o_color;
void main() {
    float invw = gl_FragCoord.w;
#if WBUFFER
    float depth = clamp((1.0 / invw) / 16777216.0, 0.0, 1.0);
    gl_FragDepth = depth;
#else
    float depth = clamp(v_zw * invw * 0.5 + 0.5, 0.0, 1.0);
#endif
    vec4 c;
    if (!polygon_pixel(v_color, v_st, v_info, depth, c)) discard;
    o_color = c;
}
)";

inline constexpr const char* kCgPolygonVertex = R"(
void main(float4 a_pos, float3 a_color, float2 a_st, float4 a_info, float4 out gl_Position : POSITION,
          float3 out v_color : TEXCOORD0, float2 out v_st : TEXCOORD1, float4 out v_info : TEXCOORD2,
          float out v_zw : TEXCOORD3) {
    gl_Position = a_pos;
    v_color = a_color;
    v_st = a_st;
    v_info = a_info;
    v_zw = a_pos.z;
}
)";

inline constexpr const char* kCgPolygonMain = R"(
void main(float3 v_color : TEXCOORD0, float2 v_st : TEXCOORD1, float4 v_info : TEXCOORD2, float v_zw : TEXCOORD3,
          float4 wpos : WPOS, out float4 o_color : COLOR
#if WBUFFER
          , out float o_depth : DEPTH
#endif
          ) {
    float invw = wpos.w;
#if WBUFFER
    float depth = clamp((1.0 / invw) / 16777216.0, 0.0, 1.0);
    o_depth = depth;
#else
    float depth = clamp(v_zw * invw * 0.5 + 0.5, 0.0, 1.0);
#endif
    float4 c;
    if (!polygon_pixel(v_color, v_st, v_info, depth, c)) discard;
    o_color = c;
}
)";

// The final pass: one triangle over the picture; v_pix the pixel (x + 0.5, line + 0.5).
inline constexpr const char* kGlslFinalVertex = R"(#version 300 es
in vec2 a_pos;
out vec2 v_pix;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    v_pix = (a_pos * 0.5 + 0.5) * vec2(256.0, 192.0);
}
)";

inline constexpr const char* kGlslFinalMain = R"(
in vec2 v_pix;
out vec4 o_color;
void main() { o_color = final_pixel(PIX(v_pix.x), PIX(v_pix.y)); }
)";

inline constexpr const char* kCgFinalVertex = R"(
void main(float2 a_pos, float4 out gl_Position : POSITION, float2 out v_pix : TEXCOORD0) {
    gl_Position = float4(a_pos, 0.0, 1.0);
    v_pix = (a_pos * 0.5 + 0.5) * float2(256.0, 192.0);
}
)";

inline constexpr const char* kCgFinalMain = R"(
void main(float2 v_pix : TEXCOORD0, out float4 o_color : COLOR) { o_color = final_pixel(PIX(v_pix.x), PIX(v_pix.y)); }
)";

}  // namespace gpu3d
