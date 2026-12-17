// FastComposer's shaders (fast.hpp), written once for GLSL ES 3.00 and Cg by the rules of src/gpu3d/render3d_shader.hpp:
// no integers, no branches (conditions are 0 or 1, through step()), textures read where the vertices say.
#pragma once

namespace gpu2d {

inline constexpr const char* kFastGlslPrelude = R"(#version 300 es
precision highp float;
precision highp sampler2D;
#define TEX2D(t, uv) texture(t, uv)
#define MIX(a, b, k) mix(a, b, k)
uniform sampler2D u_l0, u_l1, u_l2, u_l3, u_sprites;
)";
inline constexpr const char* kFastCgPrelude = R"(
#define TEX2D(t, uv) tex2D(t, uv)
#define MIX(a, b, k) lerp(a, b, k)
#define vec2 float2
#define vec3 float3
#define vec4 float4
uniform sampler2D u_l0 : TEXUNIT0;
uniform sampler2D u_l1 : TEXUNIT1;
uniform sampler2D u_l2 : TEXUNIT2;
uniform sampler2D u_l3 : TEXUNIT3;
uniform sampler2D u_sprites : TEXUNIT4;
)";

// A BG's picture (or the 3D's) put on its layer; CLIP: nothing outside the picture (an affine BG that does not wrap).
inline constexpr const char* kFastCopyBody = R"(
vec4 fast_pixel(vec2 uv) {
    vec4 c = TEX2D(u_l0, uv);
#if CLIP
    c = c * (step(0.0, uv.x) * step(uv.x, 0.9999999) * step(0.0, uv.y) * step(uv.y, 0.9999999));
#endif
    return c;
}
)";

// The merge: SoftRenderer2D::DrawScanline_BGOBJ, ColorComposite and what follows it, over a rectangle of one state.
//
// The layers come sorted, u_l0 the topmost: each with its place in melonDS's order (u_ord: BG priority * 5 + 1 + BG;
// sprites priority * 5; lower is on top), whether it is shown (u_on), is a first or second target of the colour
// effects (u_t1, u_t2), or is the 3D (u_is3d, whose alpha byte is its alpha).
//
// ONE: only u_l0 can show there, and the backdrop (the 3D alone, over most of the picture): the same, with the rest left out.
//
// Every effect of melonDS's GPU_ColorOp.h is floor((top * A + other * B + 8) / 16) a channel, exactly: blending (EVA,
// EVB; the 3D's and bitmap sprites' by their alpha), brightness up (16 - EVY, EVY, other = 63) and down (16 - EVY, 0).
inline constexpr const char* kFastMergeBody = R"(
uniform vec4 u_on, u_ord, u_t1, u_t2, u_is3d;
uniform vec4 u_obj;     // the sprites: shown, first target, second target
uniform vec4 u_back;    // the backdrop's colour
uniform vec2 u_backt;   // and whether it is a first, a second target
uniform vec4 u_fx;      // the first targets' effect: A, B, whether it needs a second target, whether other is white
uniform vec2 u_ev;      // EVA, EVB
uniform vec2 u_master;  // master brightness: floor((c * x + y) / 16)

#if ONE
vec4 fast_pixel(vec2 uv0) {
    vec4 l0 = floor(TEX2D(u_l0, uv0) * 255.0 + 0.5);
    vec4 on = step(0.5, l0.w) * u_on;
#else
vec4 fast_pixel(vec2 uv, vec2 uv0, vec2 uv1, vec2 uv2, vec2 uv3) {
    vec4 l0 = floor(TEX2D(u_l0, uv0) * 255.0 + 0.5);
    vec4 l1 = floor(TEX2D(u_l1, uv1) * 255.0 + 0.5);
    vec4 l2 = floor(TEX2D(u_l2, uv2) * 255.0 + 0.5);
    vec4 l3 = floor(TEX2D(u_l3, uv3) * 255.0 + 0.5);
    vec4 s = floor(TEX2D(u_sprites, uv) * 255.0 + 0.5);
    vec4 on = step(vec4(0.5, 0.5, 0.5, 0.5), vec4(l0.w, l1.w, l2.w, l3.w)) * u_on;
#endif

    // the two topmost pixels: colour and alpha; place, first target, second target, 3D
    vec4 top = u_back;
    vec4 ti = vec4(100.0, u_backt.x, u_backt.y, 0.0);
    vec3 low = vec3(0.0, 0.0, 0.0);
    vec2 li = vec2(101.0, 0.0);
#if !ONE
    low = MIX(low, top.xyz, on.w); li = MIX(li, ti.xz, on.w);
    top = MIX(top, l3, on.w); ti = MIX(ti, vec4(u_ord.w, u_t1.w, u_t2.w, u_is3d.w), on.w);
    low = MIX(low, top.xyz, on.z); li = MIX(li, ti.xz, on.z);
    top = MIX(top, l2, on.z); ti = MIX(ti, vec4(u_ord.z, u_t1.z, u_t2.z, u_is3d.z), on.z);
    low = MIX(low, top.xyz, on.y); li = MIX(li, ti.xz, on.y);
    top = MIX(top, l1, on.y); ti = MIX(ti, vec4(u_ord.y, u_t1.y, u_t2.y, u_is3d.y), on.y);
#endif
    low = MIX(low, top.xyz, on.x); li = MIX(li, ti.xz, on.x);
    top = MIX(top, l0, on.x); ti = MIX(ti, vec4(u_ord.x, u_t1.x, u_t2.x, u_is3d.x), on.x);

#if ONE
    float low_t2 = li.y;
    float effect = (1.0 - ti.w * low_t2) * ti.y * MIX(1.0, low_t2, u_fx.z);
    vec2 k = MIX(vec2(16.0, 0.0), u_fx.xy, effect);
    k = MIX(k, vec2((top.w + 1.0) * 0.5, (31.0 - top.w) * 0.5), ti.w * low_t2);
#else
    // the sprite's, where its priority puts it
    float has = step(0.5, s.w) * u_obj.x;
    float code = max(s.w - 1.0, 0.0);
    float kind = floor(code / 4.0);
    float place = (code - kind * 4.0) * 5.0;
    float first = has * step(place, ti.x);
    float second = has * (1.0 - first) * step(place, li.x);
    low = MIX(MIX(low, s.xyz, second), top.xyz, first);
    float low_t2 = MIX(MIX(li.y, u_obj.z, second), ti.z, first);
    top = MIX(top, s, first);
    ti = MIX(ti, vec4(place, u_obj.y, u_obj.z, 0.0), first);

    // ColorComposite: how the two blend
    float semi = first * step(0.5, kind) * low_t2;
    float bitmap = step(1.5, kind);
    float depth3 = ti.w * low_t2;
    float effect = (1.0 - semi) * (1.0 - depth3) * ti.y * MIX(1.0, low_t2, u_fx.z);
    vec2 k = vec2(16.0, 0.0);
    k = MIX(k, u_fx.xy, effect);
    k = MIX(k, vec2((top.w + 1.0) * 0.5, (31.0 - top.w) * 0.5), depth3);
    k = MIX(k, MIX(u_ev, vec2(kind - 1.0, 17.0 - kind), bitmap), semi);
#endif
    vec3 other = MIX(low, vec3(63.0, 63.0, 63.0), effect * u_fx.w);
    vec3 c = min(floor((top.xyz * k.x + other * k.y + 8.0) / 16.0), vec3(63.0, 63.0, 63.0));

    c = floor((c * u_master.x + u_master.y) / 16.0);
    return vec4((c * 4.0 + floor(c / 16.0)) / 255.0, 1.0);
}
)";

inline constexpr const char* kFastGlslVertex = R"(#version 300 es
in vec2 a_pos;
in vec2 a_uv;
out vec2 v_uv;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    v_uv = a_uv;
}
)";
inline constexpr const char* kFastGlslMain = R"(
in vec2 v_uv;
out vec4 o_color;
void main() { o_color = fast_pixel(v_uv); }
)";
inline constexpr const char* kFastCgVertex = R"(
void main(float2 a_pos, float2 a_uv, float4 out gl_Position : POSITION, float2 out v_uv : TEXCOORD0) {
    gl_Position = float4(a_pos, 0.0, 1.0);
    v_uv = a_uv;
}
)";
inline constexpr const char* kFastCgMain = R"(
void main(float2 v_uv : TEXCOORD0, out float4 o_color : COLOR) { o_color = fast_pixel(v_uv); }
)";

// The merge's: each layer's coordinates of its own, u_tall times as far down (2: the 3D's picture itself, which has engine A's lines only).
inline constexpr const char* kMergeGlslVertex = R"(
in vec2 a_pos;
in vec2 a_uv;
uniform vec4 u_tall;
out vec2 v_uv0;
#if !ONE
out vec2 v_uv;
out vec2 v_uv1;
out vec2 v_uv2;
out vec2 v_uv3;
#endif
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    v_uv0 = vec2(a_uv.x, a_uv.y * u_tall.x);
#if !ONE
    v_uv = a_uv;
    v_uv1 = vec2(a_uv.x, a_uv.y * u_tall.y);
    v_uv2 = vec2(a_uv.x, a_uv.y * u_tall.z);
    v_uv3 = vec2(a_uv.x, a_uv.y * u_tall.w);
#endif
}
)";
inline constexpr const char* kMergeGlslMain = R"(
in vec2 v_uv0;
out vec4 o_color;
#if ONE
void main() { o_color = fast_pixel(v_uv0); }
#else
in vec2 v_uv;
in vec2 v_uv1;
in vec2 v_uv2;
in vec2 v_uv3;
void main() { o_color = fast_pixel(v_uv, v_uv0, v_uv1, v_uv2, v_uv3); }
#endif
)";
inline constexpr const char* kMergeCgVertex = R"(
#if ONE
void main(float2 a_pos, float2 a_uv, float4 out gl_Position : POSITION, float2 out v_uv0 : TEXCOORD0, uniform float4 u_tall) {
    gl_Position = float4(a_pos, 0.0, 1.0);
    v_uv0 = float2(a_uv.x, a_uv.y * u_tall.x);
}
#else
void main(float2 a_pos, float2 a_uv, float4 out gl_Position : POSITION, float2 out v_uv0 : TEXCOORD0, float2 out v_uv1 : TEXCOORD1,
          float2 out v_uv2 : TEXCOORD2, float2 out v_uv3 : TEXCOORD3, float2 out v_uv : TEXCOORD4, uniform float4 u_tall) {
    gl_Position = float4(a_pos, 0.0, 1.0);
    v_uv = a_uv;
    v_uv0 = float2(a_uv.x, a_uv.y * u_tall.x);
    v_uv1 = float2(a_uv.x, a_uv.y * u_tall.y);
    v_uv2 = float2(a_uv.x, a_uv.y * u_tall.z);
    v_uv3 = float2(a_uv.x, a_uv.y * u_tall.w);
}
#endif
)";
inline constexpr const char* kMergeCgMain = R"(
#if ONE
void main(float2 v_uv0 : TEXCOORD0, out float4 o_color : COLOR) { o_color = fast_pixel(v_uv0); }
#else
void main(float2 v_uv0 : TEXCOORD0, float2 v_uv1 : TEXCOORD1, float2 v_uv2 : TEXCOORD2, float2 v_uv3 : TEXCOORD3, float2 v_uv : TEXCOORD4,
          out float4 o_color : COLOR) {
    o_color = fast_pixel(v_uv, v_uv0, v_uv1, v_uv2, v_uv3);
}
#endif
)";

}  // namespace gpu2d
