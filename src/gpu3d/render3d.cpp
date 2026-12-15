#include "render3d.hpp"

#include <GLES3/gl3.h>

#include <cstring>

namespace gpu3d {

namespace {

// The vertex: clip space from the vertex's screen position, depth and w (w makes the colours' interpolation
// perspective-correct, as melonDS's Interpolator does with FinalW).
constexpr const char* kVertex = R"(#version 300 es
in vec4 a_pos;
in vec3 a_color;
in vec2 a_st;
in float a_alpha;
in float a_mode;
in uvec2 a_tex;  // the polygon's TexParam, TexPalette
out vec3 v_color;
out vec2 v_st;
flat out int v_alpha;
flat out int v_mode;
flat out int v_id;
flat out uvec2 v_tex;
void main() {
    gl_Position = a_pos;
    v_color = a_color;
    v_st = a_st;
    v_alpha = int(a_alpha + 0.5);
    int m = int(a_mode + 0.5);  // the mode, and the polygon ID above it (mode + id * 4)
    v_mode = m & 3;
    v_id = m >> 2;
    v_tex = a_tex;
}
)";

// SoftRenderer3D::RenderPixel and TextureLookup, out in the colour buffer's format: the colour's 6-bit channels as
// bytes, the alpha as a / 31 (the blending's factor; read() turns it back into 5 bits). u_pass: 0 keeps the opaque
// pixels (alpha 31), 1 the translucent ones, as melonDS plots each.
constexpr const char* kFragment = R"(#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
in vec3 v_color;
in vec2 v_st;
flat in int v_alpha;
flat in int v_mode;
flat in int v_id;
flat in uvec2 v_tex;
uniform usampler2D u_vram;  // the texture VRAM (512 KiB), then the palettes (128 KiB): 4 bytes a texel, 512 a row
uniform int u_toon[32];
uniform int u_dispcnt;
uniform int u_wbuffer;
uniform int u_alpha_ref;
uniform int u_pass;
uniform int u_idpass;  // 1: out goes the polygon ID (bit 6 set: drawn) and the depth, 24 bits (edge marking's)
out vec4 o_color;

uint rd32(uint a) {
    uint w = a >> 2;
    uvec4 b = texelFetch(u_vram, ivec2(int(w & 511u), int(w >> 9)), 0);
    return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
}
uint tex8(uint a) { a &= 0x7FFFFu; return (rd32(a) >> ((a & 3u) * 8u)) & 0xFFu; }
uint tex16(uint a) { a &= 0x7FFFEu; return (rd32(a) >> ((a & 2u) * 8u)) & 0xFFFFu; }
uint pal16(uint a) { a = 0x80000u + (a & 0x1FFFEu); return (rd32(a) >> ((a & 2u) * 8u)) & 0xFFFFu; }

ivec3 widen(uint c) {
    ivec3 t = ivec3(int((c << 1) & 0x3Eu), int((c >> 4) & 0x3Eu), int((c >> 9) & 0x3Eu));
    return t + ivec3(notEqual(t, ivec3(0)));
}

ivec3 toon_color(int vr) { return widen(uint(u_toon[vr >> 1])); }

// SoftRenderer3D::TextureLookup: the texel's 15-bit colour and 5-bit alpha
void texture_lookup(uint texparam, uint texpal, int s, int t, out uint color, out int alpha) {
    uint vramaddr = (texparam & 0xFFFFu) << 3;
    int width = 8 << int((texparam >> 20) & 7u);
    int height = 8 << int((texparam >> 23) & 7u);
    s >>= 4;
    t >>= 4;
    if ((texparam & (1u << 16)) != 0u) {
        if ((texparam & (1u << 18)) != 0u) s = (s & width) != 0 ? (width - 1) - (s & (width - 1)) : (s & (width - 1));
        else s &= width - 1;
    } else {
        s = clamp(s, 0, width - 1);
    }
    if ((texparam & (1u << 17)) != 0u) {
        if ((texparam & (1u << 19)) != 0u) t = (t & height) != 0 ? (height - 1) - (t & (height - 1)) : (t & (height - 1));
        else t &= height - 1;
    } else {
        t = clamp(t, 0, height - 1);
    }
    int alpha0 = (texparam & (1u << 29)) != 0u ? 0 : 31;
    uint us = uint(s), ut = uint(t), uw = uint(width);
    uint fmt = (texparam >> 26) & 7u;
    color = 0u;
    alpha = 0;
    if (fmt == 1u) {  // A3I5
        uint pixel = tex8(vramaddr + ut * uw + us);
        color = pal16((texpal << 4) + ((pixel & 0x1Fu) << 1));
        alpha = int(((pixel >> 3) & 0x1Cu) + (pixel >> 6));
    } else if (fmt == 2u) {  // 4 colours
        uint pixel = (tex8(vramaddr + ((ut * uw + us) >> 2)) >> ((us & 3u) << 1)) & 3u;
        color = pal16((texpal << 3) + (pixel << 1));
        alpha = pixel == 0u ? alpha0 : 31;
    } else if (fmt == 3u) {  // 16 colours
        uint pixel = tex8(vramaddr + ((ut * uw + us) >> 1));
        pixel = (us & 1u) != 0u ? pixel >> 4 : pixel & 0xFu;
        color = pal16((texpal << 4) + (pixel << 1));
        alpha = pixel == 0u ? alpha0 : 31;
    } else if (fmt == 4u) {  // 256 colours
        uint pixel = tex8(vramaddr + ut * uw + us);
        color = pal16((texpal << 4) + (pixel << 1));
        alpha = pixel == 0u ? alpha0 : 31;
    } else if (fmt == 5u) {  // compressed 4x4
        uint addr = vramaddr + (ut & 0x3FCu) * (uw >> 2) + (us & 0x3FCu) + (ut & 3u);
        addr &= 0x7FFFFu;
        uint slot1 = 0x20000u + ((addr & 0x1FFFCu) >> 1);
        if (addr >= 0x40000u) slot1 += 0x10000u;
        uint val = (addr >= 0x20000u && addr < 0x40000u) ? 0u : (tex8(addr) >> (2u * (us & 3u)));
        uint palinfo = tex16(slot1);
        uint base = (texpal << 4) + ((palinfo & 0x3FFFu) << 2);
        uint mode = palinfo >> 14;
        uint c0 = pal16(base), c1 = pal16(base + 2u);
        alpha = 31;
        val &= 3u;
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
                alpha = 0;
            }
        }
    } else if (fmt == 6u) {  // A5I3
        uint pixel = tex8(vramaddr + ut * uw + us);
        color = pal16((texpal << 4) + ((pixel & 7u) << 1));
        alpha = int(pixel >> 3);
    } else if (fmt == 7u) {  // direct colour
        color = tex16(vramaddr + ((ut * uw + us) << 1));
        alpha = (color & 0x8000u) != 0u ? 31 : 0;
    }
}

void main() {
    ivec3 v = ivec3(floor(v_color / 8.0));
    int vr0 = v.r;
    int polyalpha = v_alpha;
    if (v_mode == 2) {
        if ((u_dispcnt & 2) != 0) v = ivec3(v.r);  // highlight: every channel takes red
        else v = toon_color(v.r);                  // toon: the table's colour
    }
    ivec3 c;
    int a;
    uint texparam = v_tex.x;
    if ((u_dispcnt & 1) != 0 && ((texparam >> 26) & 7u) != 0u) {
        uint tcolor;
        int talpha;
        texture_lookup(texparam, v_tex.y, int(floor(v_st.x)), int(floor(v_st.y)), tcolor, talpha);
        ivec3 t = widen(tcolor);
        if ((v_mode & 1) != 0) {  // decal
            c = talpha == 0 ? v : talpha == 31 ? t : (t * talpha + v * (31 - talpha)) >> 5;
            a = polyalpha;
        } else {  // modulate
            c = ((t + 1) * (v + 1) - 1) >> 6;
            a = ((talpha + 1) * (polyalpha + 1) - 1) >> 5;
        }
    } else {
        c = v;
        a = polyalpha;
    }
    if (v_mode == 2 && (u_dispcnt & 2) != 0) c = min(c + toon_color(vr0), ivec3(63));

    // the alpha test, and the pass this pixel belongs to
    if ((u_dispcnt & 4) != 0 ? a <= u_alpha_ref : a == 0) discard;
    if ((a == 31) != (u_pass == 0)) discard;

    // W-buffering: the depth is w itself, interpolated perspective-correct (1 / gl_FragCoord.w)
    float depth = u_wbuffer != 0 ? clamp((1.0 / gl_FragCoord.w) / 16777216.0, 0.0, 1.0) : gl_FragCoord.z;
    gl_FragDepth = depth;
    if (u_idpass != 0) {
        uint z = uint(min(depth * 16777216.0, 16777215.0));
        o_color = (vec4(float(v_id | 0x40), float(z & 0xFFu), float((z >> 8) & 0xFFu), float(z >> 16)) + 0.25) / 255.0;
    } else {
        o_color = vec4((vec3(c) + 0.25) / 255.0, float(a) / 31.0);
    }
}
)";

// The final pass, SoftRenderer3D::ScanlineFinalPass's edge marking: a pixel an opaque polygon drew, next to one
// (left, right, above, below) of another polygon ID that is further away, takes the edge colour of its ID's group.
// Outside the picture, the clear ID and depth. (melonDS marks only the pixels on its polygons' edges; a pixel with a
// further pixel of another ID beside it is on one in all but odd cases.)
constexpr const char* kEdgeVertex = R"(#version 300 es
in vec2 a_pos;
void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }
)";
constexpr const char* kEdgeFragment = R"(#version 300 es
precision highp float;
precision highp int;
uniform sampler2D u_color;
uniform sampler2D u_id;
uniform int u_edge[8];
uniform int u_dispcnt;
uniform int u_clear_id;
uniform int u_clear_z;
out vec4 o_color;

void id_z(ivec2 p, out int id, out int z) {
    if (p.x < 0 || p.y < 0 || p.x > 255 || p.y > 191) {
        id = u_clear_id;
        z = u_clear_z;
        return;
    }
    ivec4 b = ivec4(texelFetch(u_id, p, 0) * 255.0 + 0.5);
    id = b.r;
    z = b.g | (b.b << 8) | (b.a << 16);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 c = texelFetch(u_color, p, 0);
    o_color = c;
    if ((u_dispcnt & 32) == 0) return;
    int id, z;
    id_z(p, id, z);
    if ((id & 0x40) == 0) return;  // no opaque polygon drew it
    id &= 0x3F;
    bool edge = false;
    ivec2 under = p;  // (anti-aliasing: the pixel taken as the one under the edge, the further neighbour)
    ivec2 n[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
    for (int i = 0; i < 4; i++) {
        int nid, nz;
        id_z(p + n[i], nid, nz);
        if ((nid & 0x3F) != id && z < nz) {
            if (!edge) under = clamp(p + n[i], ivec2(0), ivec2(255, 191));
            edge = true;
        }
    }
    if (!edge) return;
    int e = u_edge[id >> 3];
    ivec3 t = ivec3((e << 1) & 0x3E, (e >> 4) & 0x3E, (e >> 9) & 0x3E);
    t += ivec3(notEqual(t, ivec3(0)));
    int ta = int(c.a * 31.0 + 0.5);
    if ((u_dispcnt & 16) != 0) {
        // anti-aliasing: melonDS gives a marked edge half coverage (0x10) and blends it with the pixel under it,
        // 17 parts to 15 (the colour only if that pixel has alpha)
        vec4 bc = texelFetch(u_color, under, 0);
        ivec3 b = ivec3(bc.rgb * 255.0);
        int ba = int(bc.a * 31.0 + 0.5);
        if (ba > 0) t = (t * 17 + b * 15) >> 5;
        ta = (ta * 17 + ba * 15) >> 5;
    }
    o_color = vec4((vec3(t) + 0.25) / 255.0, float(ta) / 31.0);
}
)";

GLuint compile(GLenum type, const char* src, std::string& error) {
    const GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        error = std::string("3D shader: ") + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

// The DS's 15-bit colour as the software renderer widens it to 6 bits a channel.
uint32_t widen(uint32_t c, int shift) {
    uint32_t v = (shift >= 0 ? c << shift : c >> -shift) & 0x3E;
    return v ? v + 1 : 0;
}

}  // namespace

bool Renderer::init() {
    const GLuint vs = compile(GL_VERTEX_SHADER, kVertex, error_);
    if (!vs) return false;
    const GLuint fs = compile(GL_FRAGMENT_SHADER, kFragment, error_);
    if (!fs) return false;
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glBindAttribLocation(program_, 0, "a_pos");
    glBindAttribLocation(program_, 1, "a_color");
    glBindAttribLocation(program_, 2, "a_alpha");
    glBindAttribLocation(program_, 3, "a_mode");
    glBindAttribLocation(program_, 4, "a_st");
    glBindAttribLocation(program_, 5, "a_tex");
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        error_ = "3D program: link failed";
        return false;
    }
    u_toon_ = glGetUniformLocation(program_, "u_toon");
    u_dispcnt_ = glGetUniformLocation(program_, "u_dispcnt");
    u_wbuffer_ = glGetUniformLocation(program_, "u_wbuffer");
    u_alpha_ref_ = glGetUniformLocation(program_, "u_alpha_ref");
    u_pass_ = glGetUniformLocation(program_, "u_pass");
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "u_vram"), 0);

    // the texture VRAM and palettes: 640 KiB, 512 RGBA8UI texels (2 KiB) a row
    glGenTextures(1, &vram_);
    glBindTexture(GL_TEXTURE_2D, vram_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 512, 320, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    staging_.assign(512 * 320 * 4, 0);

    glGenTextures(1, &color_);
    glBindTexture(GL_TEXTURE_2D, color_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 192, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenRenderbuffers(1, &depth_);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 256, 192);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete) {
        error_ = "3D framebuffer incomplete";
        return false;
    }
    // the polygon IDs and depths (edge marking), with a depth buffer of their own
    auto target = [](unsigned& tex) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 192, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        unsigned fbo = 0;
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        return fbo;
    };
    id_fbo_ = target(id_);
    glGenRenderbuffers(1, &id_depth_);
    glBindRenderbuffer(GL_RENDERBUFFER, id_depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 256, 192);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, id_depth_);
    bool ok2 = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    final_fbo_ = target(final_);
    ok2 = ok2 && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok2) {
        error_ = "3D edge framebuffers incomplete";
        return false;
    }
    u_idpass_ = glGetUniformLocation(program_, "u_idpass");

    const GLuint evs = compile(GL_VERTEX_SHADER, kEdgeVertex, error_);
    if (!evs) return false;
    const GLuint efs = compile(GL_FRAGMENT_SHADER, kEdgeFragment, error_);
    if (!efs) return false;
    edge_program_ = glCreateProgram();
    glAttachShader(edge_program_, evs);
    glAttachShader(edge_program_, efs);
    glBindAttribLocation(edge_program_, 0, "a_pos");
    glLinkProgram(edge_program_);
    glDeleteShader(evs);
    glDeleteShader(efs);
    glGetProgramiv(edge_program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        error_ = "3D edge program: link failed";
        return false;
    }
    glUseProgram(edge_program_);
    glUniform1i(glGetUniformLocation(edge_program_, "u_color"), 0);
    glUniform1i(glGetUniformLocation(edge_program_, "u_id"), 1);
    return glGetError() == GL_NO_ERROR || (error_ = "GL error while setting up the 3D", false);
}

void Renderer::shutdown() {
    glDeleteFramebuffers(1, &fbo_);
    glDeleteRenderbuffers(1, &depth_);
    glDeleteTextures(1, &color_);
    glDeleteTextures(1, &vram_);
    glDeleteProgram(program_);
    const GLuint fbos[] = {id_fbo_, final_fbo_};
    glDeleteFramebuffers(2, fbos);
    glDeleteRenderbuffers(1, &id_depth_);
    const GLuint texs[] = {id_, final_};
    glDeleteTextures(2, texs);
    glDeleteProgram(edge_program_);
    fbo_ = depth_ = color_ = program_ = vram_ = 0;
    id_fbo_ = final_fbo_ = id_depth_ = id_ = final_ = edge_program_ = 0;
}

void Renderer::draw(const Frame& f) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, 256, 192);
    glDisable(GL_SCISSOR_TEST);

    // SoftRenderer3D::ClearBuffers (not the clear bitmap)
    const uint32_t a1 = f.clear_attr1;
    const float clear_alpha = float((a1 >> 16) & 0x1F);
    glClearColor((float(widen(a1, 1)) + 0.25f) / 255.0f, (float(widen(a1, -4)) + 0.25f) / 255.0f,
                 (float(widen(a1, -9)) + 0.25f) / 255.0f, clear_alpha / 31.0f);
    glClearDepthf(float((f.clear_attr2 & 0x7FFF) * 0x200 + 0x1FF) / 16777216.0f);
    // stencil 1 where the buffer's alpha is not 0: a translucent pixel there blends, elsewhere it replaces
    // (SoftRenderer3D::AlphaBlend)
    glClearStencil(clear_alpha > 0 ? 1 : 0);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFF);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    glUseProgram(program_);
    GLint toon[32];
    for (int i = 0; i < 32; i++) toon[i] = f.toon[i];
    glUniform1iv(u_toon_, 32, toon);
    glUniform1i(u_dispcnt_, int(f.dispcnt));
    glUniform1i(u_wbuffer_, !f.polys.empty() && f.polys[0].wbuffer ? 1 : 0);
    glUniform1i(u_alpha_ref_, f.alpha_ref);
    if (f.tex.size() == 0x80000 && f.texpal.size() == 0x20000) {
        std::memcpy(staging_.data(), f.tex.data(), 0x80000);
        std::memcpy(staging_.data() + 0x80000, f.texpal.data(), 0x20000);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, vram_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 320, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, staging_.data());
    }

    // every polygon as a fan of triangles, in melonDS's order
    verts_.clear();
    struct Draw {
        GLint first;
        GLsizei count;
        const Polygon* p;
    };
    std::vector<Draw> draws;
    for (const Polygon& p : f.polys) {
        const uint32_t alpha = (p.attr >> 16) & 0x1F;
        const uint32_t mode = (p.attr >> 4) & 3;
        if (p.count < 3 || p.line || alpha == 0 || mode == 3) continue;  // (not yet: lines, wireframe, shadows)
        const GLint first = GLint(verts_.size());
        auto put = [&](const gpu3d::Vertex& v) {
            const float w = float(v.w ? v.w : 1);
            // (half a pixel on: GL takes a pixel at its centre, melonDS's rasteriser at its corner)
            const float x = (float(v.x) + 0.5f) / 128.0f - 1.0f, y = (float(v.y) + 0.5f) / 96.0f - 1.0f;
            const float z = float(v.z) / 8388608.0f - 1.0f;  // 24 bits to -1..1
            verts_.push_back({x * w, y * w, z * w, w, float(v.r), float(v.g), float(v.b), float(v.s), float(v.t),
                              float(alpha), float(mode + ((p.attr >> 24) & 0x3F) * 4), p.texparam, p.texpal});
        };
        for (uint32_t j = 1; j + 1 < p.count; j++) {
            put(f.verts[p.first]);
            put(f.verts[p.first + j]);
            put(f.verts[p.first + j + 1]);
        }
        draws.push_back({first, GLsizei(verts_.size()) - first, &p});
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    const char* base = reinterpret_cast<const char*>(verts_.data());
    const GLsizei stride = sizeof(Vertex);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, x));
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, r));
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, alpha));
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, mode));
    glEnableVertexAttribArray(4);
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, s));
    glVertexAttribIPointer(5, 2, GL_UNSIGNED_INT, stride, base + offsetof(Vertex, texparam));

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    // The stencil holds what melonDS's attribute buffer says of the pixel's translucency: 0 nothing drawn there with
    // alpha (a translucent pixel replaces), 1 alpha but no translucent polygon (it blends), (id + 1) * 2 + 1 a
    // translucent polygon of that ID (it blends, unless it has the same ID: PlotTranslucentPixel).
    for (const Draw& d : draws) {
        const Polygon& p = *d.p;
        const uint32_t alpha = (p.attr >> 16) & 0x1F;
        const uint32_t fmt = (f.dispcnt & 1) ? (p.texparam >> 26) & 7 : 0;
        glDepthFunc((p.attr & (1 << 14)) ? GL_LEQUAL : GL_LESS);  // (the "equal" test: within a margin, roughly)
        // its opaque pixels (alpha 31): replace, write depth
        if (alpha == 31) {
            glUniform1i(u_pass_, 0);
            glDisable(GL_BLEND);
            glDepthMask(GL_TRUE);
            glStencilFunc(GL_ALWAYS, 1, 0xFF);
            glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
        }
        // its translucent pixels: depth only with attr bit 11
        if (alpha < 31 || fmt == 1 || fmt == 6) {
            const GLint mark = GLint((((p.attr >> 24) & 0x3F) + 1) * 2 + 1);
            glUniform1i(u_pass_, 1);
            glDepthMask((p.attr & (1 << 11)) ? GL_TRUE : GL_FALSE);
            glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            // where nothing with alpha is (bit 0 clear: every other value has it): replace
            glDisable(GL_BLEND);
            glStencilFunc(GL_NOTEQUAL, mark, 0x01);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            // elsewhere, but not over its own ID: blend (those it just drew carry its ID now)
            glEnable(GL_BLEND);
            if (f.dispcnt & (1 << 3)) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
            else glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ONE);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
            glStencilFunc(GL_NOTEQUAL, mark, 0xFF);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            glDisable(GL_BLEND);
        }
    }
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);

    // the opaque pixels' polygon IDs and depths, for edge marking: the opaque polygons again, in their own picture
    const uint32_t clear_id = (f.clear_attr1 >> 24) & 0x3F;
    const uint32_t clear_z = (f.clear_attr2 & 0x7FFF) * 0x200 + 0x1FF;
    if (f.dispcnt & (1 << 5)) {
        glBindFramebuffer(GL_FRAMEBUFFER, id_fbo_);
        glClearColor((float(clear_id) + 0.25f) / 255.0f, (float(clear_z & 0xFF) + 0.25f) / 255.0f,
                     (float((clear_z >> 8) & 0xFF) + 0.25f) / 255.0f, (float(clear_z >> 16) + 0.25f) / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glUniform1i(u_idpass_, 1);
        glUniform1i(u_pass_, 0);
        for (const Draw& d : draws) {
            if (((d.p->attr >> 16) & 0x1F) != 31) continue;
            glDepthFunc((d.p->attr & (1 << 14)) ? GL_LEQUAL : GL_LESS);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
        }
        glUniform1i(u_idpass_, 0);
    }
    glDisable(GL_DEPTH_TEST);
    for (int i = 0; i < 6; i++) glDisableVertexAttribArray(i);

    // the final pass: edge marking
    glBindFramebuffer(GL_FRAMEBUFFER, final_fbo_);
    glUseProgram(edge_program_);
    GLint edge[8];
    for (int i = 0; i < 8; i++) edge[i] = f.edge[i];
    glUniform1iv(glGetUniformLocation(edge_program_, "u_edge"), 8, edge);
    glUniform1i(glGetUniformLocation(edge_program_, "u_dispcnt"), int(f.dispcnt));
    glUniform1i(glGetUniformLocation(edge_program_, "u_clear_id"), int(clear_id));
    glUniform1i(glGetUniformLocation(edge_program_, "u_clear_z"), int(clear_z));
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, id_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, color_);
    static const float quad[] = {-1, -1, 3, -1, -1, 3};
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::read(std::vector<uint32_t>& out) {
    out.resize(256 * 192);
    glBindFramebuffer(GL_FRAMEBUFFER, final_fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 256, 192, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (uint32_t& p : out) {
        const uint32_t a = ((p >> 24) * 31 + 127) / 255;
        p = (p & 0x00FFFFFF) | (a << 24);
    }
}

}  // namespace gpu3d
