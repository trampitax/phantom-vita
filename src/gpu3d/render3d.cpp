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
flat out uvec2 v_tex;
void main() {
    gl_Position = a_pos;
    v_color = a_color;
    v_st = a_st;
    v_alpha = int(a_alpha + 0.5);
    v_mode = int(a_mode + 0.5);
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
flat in uvec2 v_tex;
uniform usampler2D u_vram;  // the texture VRAM (512 KiB), then the palettes (128 KiB): 4 bytes a texel, 512 a row
uniform int u_toon[32];
uniform int u_dispcnt;
uniform int u_wbuffer;
uniform int u_alpha_ref;
uniform int u_pass;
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

    o_color = vec4((vec3(c) + 0.25) / 255.0, float(a) / 31.0);
    // W-buffering: the depth is w itself, interpolated perspective-correct (1 / gl_FragCoord.w)
    if (u_wbuffer != 0) gl_FragDepth = clamp((1.0 / gl_FragCoord.w) / 16777216.0, 0.0, 1.0);
    else gl_FragDepth = gl_FragCoord.z;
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
    return glGetError() == GL_NO_ERROR || (error_ = "GL error while setting up the 3D", false);
}

void Renderer::shutdown() {
    glDeleteFramebuffers(1, &fbo_);
    glDeleteRenderbuffers(1, &depth_);
    glDeleteTextures(1, &color_);
    glDeleteTextures(1, &vram_);
    glDeleteProgram(program_);
    fbo_ = depth_ = color_ = program_ = vram_ = 0;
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
                              float(alpha), float(mode), p.texparam, p.texpal});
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
        // its translucent pixels: blend where the buffer's alpha is not 0, replace where it is; depth only with attr
        // bit 11
        if (alpha < 31 || fmt == 1 || fmt == 6) {
            glUniform1i(u_pass_, 1);
            glDepthMask((p.attr & (1 << 11)) ? GL_TRUE : GL_FALSE);
            glEnable(GL_BLEND);
            if (f.dispcnt & (1 << 3)) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
            else glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ONE);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
            glStencilFunc(GL_EQUAL, 1, 0xFF);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            // then where the buffer's alpha is 0: replaces, and marks the pixel (0 to 1)
            glDisable(GL_BLEND);
            glStencilFunc(GL_EQUAL, 0, 0xFF);
            glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
        }
    }
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    for (int i = 0; i < 6; i++) glDisableVertexAttribArray(i);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::read(std::vector<uint32_t>& out) {
    out.resize(256 * 192);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 256, 192, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (uint32_t& p : out) {
        const uint32_t a = ((p >> 24) * 31 + 127) / 255;
        p = (p & 0x00FFFFFF) | (a << 24);
    }
}

}  // namespace gpu3d
