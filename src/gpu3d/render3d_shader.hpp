// The 3D pass's shaders (render3d.hpp), written once for GLSL ES 3.00 (the desktop) and Cg (vitaGL on the Vita).
//
// Made for the Vita's GPU, after run 25.1 (docs/PLAN.md: textures decoded texel by texel in the shader took most of
// ~130 ms a picture): no integers, textures sampled as any other (decoded on the CPU: texture3d.hpp) straight at the
// coordinates the vertices bring, no depth written from the fragment, and `discard` only in the programs for polygons
// that need it, so the GPU can drop what is hidden before shading it. What a polygon needs is chosen by #defines:
//   TEXTURED 0|1;  MODE 0 modulate, 1 decal, 2 toon or highlight;  TEST 0|1: only alphas within u_range are drawn.
// (psp2 Cg turns a float into an integer to the nearest: the array indices go through floor() first.)
#pragma once

namespace gpu3d {

inline constexpr const char* kGlslPrelude = R"(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
#define I(x) int(x)
#define TEX2D(t, uv) texture(t, uv)
#define MIX(a, b, k) mix(a, b, k)
uniform sampler2D u_tex;    // the polygons' texture: 6-bit channels and 5-bit alpha, as bytes
uniform sampler2D u_color;  // the final pass: the polygons' picture, and their IDs and depths
uniform sampler2D u_id;
)";

inline constexpr const char* kCgPrelude = R"(
#define I(x) ((int)(x))
#define TEX2D(t, uv) tex2D(t, uv)
#define MIX(a, b, k) lerp(a, b, k)
#define vec2 float2
#define vec3 float3
#define vec4 float4
uniform sampler2D u_tex : TEXUNIT0;
uniform sampler2D u_color : TEXUNIT1;
uniform sampler2D u_id : TEXUNIT2;
)";

// SoftRenderer3D::RenderPixel: the colour (0-63 a channel) and alpha (0-31) of a polygon's pixel.
inline constexpr const char* kPolygonBody = R"(
uniform vec3 u_toon[32];
uniform float u_highlight;  // MODE 2: 1 highlight, 0 toon
uniform vec2 u_range;       // TEST: the least and most alpha drawn

vec4 polygon_pixel(vec3 vcolor, vec2 st, float polyalpha) {
    // (the small amount: a colour the same at every vertex must not land just under itself)
    vec3 v = floor(vcolor * 0.125 + 0.002);
    float a = floor(polyalpha + 0.5);
#if MODE == 2
    vec3 tone = u_toon[I(floor(v.x * 0.5))];
    v = tone + (vec3(v.x, v.x, v.x) - tone) * u_highlight;
#endif
    vec3 c = v;
#if TEXTURED
    vec4 t = floor(TEX2D(u_tex, st) * 255.0 + 0.5);
#if MODE == 1
    if (t.w > 30.5) c = t.xyz;
    else if (t.w > 0.5) c = floor((t.xyz * t.w + v * (31.0 - t.w)) / 32.0);
#else
    c = floor(((t.xyz + 1.0) * (v + 1.0) - 1.0) / 64.0);
    a = floor(((t.w + 1.0) * (a + 1.0) - 1.0) / 32.0);
#endif
#endif
#if MODE == 2
    c = min(c + tone * u_highlight, 63.0);
#endif
    return vec4(c, a);
}
)";

// The ID pass (edge marking): the polygon's ID (64 added: its edges are marked), and its depth in 24 bits, the high
// byte first. TEXTURED: where the texture is opaque only, and not to be marked: the DS marks along a polygon's own
// edges, never along what its texture cuts out (the pool of light at a cave's way out had a dark outline), and those
// polygons are cut-outs, with nothing opaque at their edges.
inline constexpr const char* kIdBody = R"(
vec4 id_pixel(float id, float depth) {
    float z = floor(clamp(depth, 0.0, 1.0) * 16777215.0);
    float hi = floor(z / 65536.0);
    float rest = z - hi * 65536.0;
    float mid = floor(rest / 256.0);
#if TEXTURED
    float drawn = 0.0;
#else
    float drawn = 64.0;
#endif
    return (vec4(floor(id + 0.5) + drawn, hi, mid, rest - mid * 256.0) + 0.25) / 255.0;
}
)";

// The final pass: SoftRenderer3D::ScanlineFinalPass's edge marking (EDGES 1 or 2). A pixel an opaque polygon drew,
// next to one (left, right, above, below) of another polygon ID that is further away, takes the edge colour of its
// ID's group; outside the picture, the clear ID and depth. With anti-aliasing melonDS gives a marked edge half
// coverage (0x10) and blends it with the pixel under it, 17 parts to 15 (the colour only if that pixel has alpha):
// here, with the further neighbour (EDGES 2 only). Out goes the pixel in melonDS's colour buffer's format (r, g, b 6
// bits, alpha 5 bits, as bytes), as the 2D composition reads it.
// INSIDE: not for the pixels along the picture's edge, whose neighbours are all in it.
// (No branches: written with them, the console's compiler gave up with "fatal internal error", run 25.2. Conditions
// are 0 or 1, through step().)
inline constexpr const char* kFinalBody = R"(
vec4 out_pixel(vec3 c, float a) { return (vec4(c, a) + 0.25) / 255.0; }

#if EDGES
uniform vec3 u_edge[8];
uniform vec4 u_clear;  // the clear ID and depth, as the ID picture holds them (0-255)
uniform float u_aa;

vec4 id_at(vec2 uv) { return floor(TEX2D(u_id, uv) * 255.0 + 0.5); }
float depth_of(vec4 i) { return i.y * 65536.0 + i.z * 256.0 + i.w; }
#endif

// uv: the pixel; lr, ud: its neighbours (left and right; the line before and after); pix: how far it is, in pixels, from
// the picture's left, top, right and bottom
vec4 final_pixel(vec2 uv, vec4 lr, vec4 ud, vec4 pix) {
    vec4 p = TEX2D(u_color, uv);
    vec3 c = floor(p.xyz * 255.0 + 0.5);
    float a = floor(p.w * 31.0 + 0.5);
#if EDGES
    vec4 me = id_at(uv);
#if INSIDE
    vec4 n0 = id_at(lr.xy), n1 = id_at(lr.zw), n2 = id_at(ud.xy), n3 = id_at(ud.zw);
#else
    vec4 n0 = MIX(id_at(lr.xy), u_clear, step(pix.x, 1.0));
    vec4 n1 = MIX(id_at(lr.zw), u_clear, step(pix.z, 1.0));
    vec4 n2 = MIX(id_at(ud.xy), u_clear, step(pix.y, 1.0));
    vec4 n3 = MIX(id_at(ud.zw), u_clear, step(pix.w, 1.0));
#endif
    float id = max(me.x - 64.0, 0.0);
    float z = depth_of(me);
    // (the four neighbours at once: another ID, and further away)
    vec4 nid = vec4(n0.x, n1.x, n2.x, n3.x);
    nid = nid - 64.0 * step(vec4(63.5, 63.5, 63.5, 63.5), nid);
    vec4 nz = vec4(n0.y, n1.y, n2.y, n3.y) * 65536.0 + vec4(n0.z, n1.z, n2.z, n3.z) * 256.0 + vec4(n0.w, n1.w, n2.w, n3.w);
    vec4 e = step(vec4(0.5, 0.5, 0.5, 0.5), abs(nid - id)) * step(vec4(z, z, z, z) + 0.5, nz);
    float marked = step(63.5, me.x) * max(max(e.x, e.y), max(e.z, e.w));
    vec3 ec = u_edge[I(floor(id / 8.0))];
    float ea = a;
#if EDGES == 2
    vec2 under = MIX(MIX(MIX(MIX(uv, ud.zw, e.w), ud.xy, e.z), lr.zw, e.y), lr.xy, e.x);
    vec4 b = TEX2D(u_color, under);
    float ba = floor(b.w * 31.0 + 0.5);
    vec3 half_c = floor((ec * 17.0 + floor(b.xyz * 255.0 + 0.5) * 15.0) / 32.0);
    ec = MIX(ec, half_c, step(0.5, ba) * u_aa);
    ea = MIX(a, floor((a * 17.0 + ba * 15.0) / 32.0), u_aa);
#endif
    c = MIX(c, ec, marked);
    a = MIX(a, ea, marked);
#endif
    return out_pixel(c, a);
}
)";

// ---- each dialect's entry points ----
//
// The polygons' vertices: a_pos (clip space: the screen position and depth times w, and w, so that what varies is
// interpolated perspective-correct, as melonDS's Interpolator does with FinalW), a_color (0-511), a_st (0-1 over the
// texture), a_info (the polygon's alpha and ID). The ID pass's depth comes as v_zw, z * w: times the fragment's 1/w,
// z as it runs straight across the screen.

inline constexpr const char* kGlslPolygonVertex = R"(#version 300 es
in vec4 a_pos;
in vec3 a_color;
in vec2 a_st;
in vec2 a_info;
out vec3 v_color;
out vec2 v_st;
out float v_alpha;
void main() {
    gl_Position = a_pos;
    v_color = a_color;
    v_st = a_st;
    v_alpha = a_info.x;
}
)";
inline constexpr const char* kGlslPolygonMain = R"(
in vec3 v_color;
in vec2 v_st;
in float v_alpha;
out vec4 o_color;
void main() {
    vec4 p = polygon_pixel(v_color, v_st, v_alpha);
#if TEST
    if (p.w < u_range.x - 0.5 || p.w > u_range.y + 0.5) discard;
#endif
    o_color = vec4((p.xyz + 0.25) / 255.0, p.w / 31.0);
}
)";
inline constexpr const char* kCgPolygonVertex = R"(
void main(float4 a_pos, float3 a_color, float2 a_st, float2 a_info, float4 out gl_Position : POSITION,
          float2 out v_st : TEXCOORD0, float3 out v_color : TEXCOORD1, float out v_alpha : TEXCOORD2) {
    gl_Position = a_pos;
    v_color = a_color;
    v_st = a_st;
    v_alpha = a_info.x;
}
)";
inline constexpr const char* kCgPolygonMain = R"(
void main(float2 v_st : TEXCOORD0, float3 v_color : TEXCOORD1, float v_alpha : TEXCOORD2, out float4 o_color : COLOR) {
    float4 p = polygon_pixel(v_color, v_st, v_alpha);
#if TEST
    if (p.w < u_range.x - 0.5 || p.w > u_range.y + 0.5) discard;
#endif
    o_color = float4((p.xyz + 0.25) / 255.0, p.w / 31.0);
}
)";

inline constexpr const char* kGlslIdVertex = R"(#version 300 es
in vec4 a_pos;
in vec2 a_st;
in vec2 a_info;
out vec2 v_st;
out vec2 v_id;
void main() {
    gl_Position = a_pos;
    v_st = a_st;
    v_id = vec2(a_info.y, a_pos.z);
}
)";
inline constexpr const char* kGlslIdMain = R"(
in vec2 v_st;
in vec2 v_id;
out vec4 o_color;
void main() {
#if TEXTURED
    if (TEX2D(u_tex, v_st).w * 255.0 < 30.5) discard;
#endif
    o_color = id_pixel(v_id.x, v_id.y * gl_FragCoord.w * 0.5 + 0.5);
}
)";
inline constexpr const char* kCgIdVertex = R"(
void main(float4 a_pos, float2 a_st, float2 a_info, float4 out gl_Position : POSITION, float2 out v_st : TEXCOORD0,
          float2 out v_id : TEXCOORD1) {
    gl_Position = a_pos;
    v_st = a_st;
    v_id = float2(a_info.y, a_pos.z);
}
)";
inline constexpr const char* kCgIdMain = R"(
void main(float2 v_st : TEXCOORD0, float2 v_id : TEXCOORD1, float4 wpos : WPOS, out float4 o_color : COLOR) {
#if TEXTURED
    if (tex2D(u_tex, v_st).w * 255.0 < 30.5) discard;
#endif
    o_color = id_pixel(v_id.x, v_id.y * wpos.w * 0.5 + 0.5);
}
)";

// The final pass: one triangle over the picture. (FLIP_Y: the targets' rows stored the other way up.)
// u_size: the picture's size in pixels. (A uniform of the vertex shader alone: vitaGL knows one of each name.)
inline constexpr const char* kGlslFinalVertex = R"(
in vec2 a_pos;
out vec2 v_uv;
out vec4 v_lr;
out vec4 v_ud;
out vec4 v_pix;
uniform vec2 u_size;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    vec2 uv = a_pos * 0.5 + 0.5;
    v_pix = vec4(uv * u_size, u_size - uv * u_size);
    v_uv = uv;
    v_lr = vec4(uv.x - 1.0 / u_size.x, uv.y, uv.x + 1.0 / u_size.x, uv.y);
    v_ud = vec4(uv.x, uv.y - 1.0 / u_size.y, uv.x, uv.y + 1.0 / u_size.y);
}
)";
inline constexpr const char* kGlslFinalMain = R"(
in vec2 v_uv;
in vec4 v_lr;
in vec4 v_ud;
in vec4 v_pix;
out vec4 o_color;
void main() { o_color = final_pixel(v_uv, v_lr, v_ud, v_pix); }
)";
inline constexpr const char* kCgFinalVertex = R"(
void main(float2 a_pos, float4 out gl_Position : POSITION, float2 out v_uv : TEXCOORD0, float4 out v_lr : TEXCOORD1,
          float4 out v_ud : TEXCOORD2, float4 out v_pix : TEXCOORD3, uniform float2 u_size) {
    gl_Position = float4(a_pos, 0.0, 1.0);
    float2 uv = a_pos * 0.5 + 0.5;
    v_pix = float4(uv * u_size, u_size - uv * u_size);
    float down = 1.0 / u_size.y;
#if FLIP_Y
    uv.y = 1.0 - uv.y;
    down = -down;
#endif
    v_uv = uv;
    v_lr = float4(uv.x - 1.0 / u_size.x, uv.y, uv.x + 1.0 / u_size.x, uv.y);
    v_ud = float4(uv.x, uv.y - down, uv.x, uv.y + down);
}
)";
inline constexpr const char* kCgFinalMain = R"(
void main(float2 v_uv : TEXCOORD0, float4 v_lr : TEXCOORD1, float4 v_ud : TEXCOORD2, float4 v_pix : TEXCOORD3,
          out float4 o_color : COLOR) {
    o_color = final_pixel(v_uv, v_lr, v_ud, v_pix);
}
)";

}  // namespace gpu3d
