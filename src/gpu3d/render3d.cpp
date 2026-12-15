// The 3D picture drawn on the GPU (see render3d.hpp): GLES 3.0 on the desktop, vitaGL (Cg) on the Vita.
#include "render3d.hpp"

#ifdef __vita__
#include <vitaGL.h>
#else
#include <GLES3/gl3.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "render3d_shader.hpp"

namespace gpu3d {

namespace {

constexpr int kRowTexels = 512, kRowBytes = kRowTexels * 4;
constexpr size_t kTexBytes = 0x80000, kPalBytes = 0x20000;

std::string defines(bool flip, bool wbuffer) {
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "#define FLIP_Y %d\n#define WBUFFER %d\n#define VRAM_ROWS %u.0\n#define TABLES_AT %uu\n"
                  "#define EDGE_AT %uu\n",
                  flip ? 1 : 0, wbuffer ? 1 : 0, kVramRows, kTablesAt, kEdgeAt);
    return buf;
}

GLuint shader(bool vertex, const std::string& src, std::string& error) {
#ifdef __vita__
    // (vitaGL takes Cg only as GL_CG_*_SHADER_EXT: see src/vita/present_gl.cpp)
    const GLuint s = glCreateShader(vertex ? GL_CG_VERTEX_SHADER_EXT : GL_CG_FRAGMENT_SHADER_EXT);
#else
    const GLuint s = glCreateShader(vertex ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
#endif
    const char* p = src.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096] = {};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        error = std::string("3D ") + (vertex ? "vertex" : "fragment") + " shader: " + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

void dump(const std::string& prefix, const std::string& name, const std::string& src) {
    if (prefix.empty()) return;
    if (std::FILE* f = std::fopen((prefix + name + ".txt").c_str(), "w")) {
        std::fputs(src.c_str(), f);
        std::fclose(f);
    }
}

// A program: the dialect's prelude, the defines, the common code, the body, the main.
GLuint program(const char* name, const char* body, bool polygon, bool flip, bool wbuffer, const std::string& dump_prefix,
               std::string& error, std::string& notes) {
    const auto t0 = std::chrono::steady_clock::now();
#ifdef __vita__
    const std::string vertex = polygon ? kCgPolygonVertex : kCgFinalVertex;
    const std::string fragment =
        defines(flip, wbuffer) + kCgPrelude + kCommon + body + (polygon ? kCgPolygonMain : kCgFinalMain);
#else
    const std::string vertex = polygon ? kGlslPolygonVertex : kGlslFinalVertex;
    const std::string fragment = std::string(kGlslPrelude) + defines(flip, wbuffer) + kCommon + body +
                                 (polygon ? kGlslPolygonMain : kGlslFinalMain);
#endif
    const GLuint vs = shader(true, vertex, error);
    if (!vs) {
        dump(dump_prefix, std::string(name) + "-vertex", vertex);
        return 0;
    }
    const GLuint fs = shader(false, fragment, error);
    if (!fs) {
        dump(dump_prefix, std::string(name) + "-fragment", fragment);
        return 0;
    }
    const GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "a_pos");
    if (polygon) {
        glBindAttribLocation(p, 1, "a_color");
        glBindAttribLocation(p, 2, "a_st");
        glBindAttribLocation(p, 3, "a_info");
    }
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        error = std::string("3D program ") + name + ": link failed";
        glDeleteProgram(p);
        return 0;
    }
    glUseProgram(p);
    // (Cg binds the samplers by their TEXUNIT; GLSL through these)
    glUniform1i(glGetUniformLocation(p, "u_vram"), 0);
    glUniform1i(glGetUniformLocation(p, "u_color"), 1);
    glUniform1i(glGetUniformLocation(p, "u_id"), 2);
    char buf[96];
    std::snprintf(buf, sizeof buf, "gpu3d: program %s: %.1f s\n", name,
                  std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    notes += buf;
    return p;
}

void nearest() {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// A 256x192 RGBA8 picture to draw into, and its framebuffer (bound when this returns).
GLuint target(GLuint& tex) {
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 192, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    nearest();
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return fbo;
}

GLuint depth_buffer(GLenum format, GLenum attachment) {
    GLuint rb = 0;
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, format, 256, 192);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, attachment, GL_RENDERBUFFER, rb);
    return rb;
}

// The DS's 15-bit colour as the software renderer widens it to 6 bits a channel.
uint32_t widen(uint32_t c, int shift) {
    uint32_t v = (shift >= 0 ? c << shift : c >> -shift) & 0x3E;
    return v ? v + 1 : 0;
}

void uniform(GLuint p, const char* name, float v) { glUniform1f(glGetUniformLocation(p, name), v); }

}  // namespace

bool Renderer::init(bool flip, bool in_place) {
    flip_ = flip;
    for (int w = 0; w < 2; w++) {
        programs_[w] = program(w ? "polygons-w" : "polygons-z", kPolygonBody, true, flip, w != 0, dump_prefix_, error_,
                               notes_);
        if (!programs_[w]) return false;
    }
    final_program_ = program("final", kFinalBody, false, flip, false, dump_prefix_, error_, notes_);
    if (!final_program_) return false;

    // the texture VRAM, the palettes and the tables: 512 texels (2 KiB) a row
    glGenTextures(1, &vram_);
    glBindTexture(GL_TEXTURE_2D, vram_);
#ifdef __vita__
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kRowTexels, kVramRows, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    nearest();
    // written in place when its layout is linear (as gpu2d::Composer's block)
    if (const SceGxmTexture* g = vglGetGxmTexture(GL_TEXTURE_2D)) {
        const SceGxmTextureType type = sceGxmTextureGetType(g);
        if (type == SCE_GXM_TEXTURE_LINEAR) mem_stride_ = unsigned(kRowBytes);
        else if (type == SCE_GXM_TEXTURE_LINEAR_STRIDED) mem_stride_ = sceGxmTextureGetStride(g);
        if (mem_stride_ && in_place) mem_ = static_cast<uint8_t*>(sceGxmTextureGetData(g));
    }
#else
    (void)in_place;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, kRowTexels, kVramRows, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, nullptr);
    nearest();
#endif
    staging_.assign(size_t(kVramRows) * kRowBytes, 0);

    // the polygons' picture, with depth and stencil
    fbo_ = target(color_);
    depth_ = depth_buffer(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT);
    bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    // the polygon IDs and depths (edge marking), with a depth buffer of their own
    id_fbo_ = target(id_);
    id_depth_ = depth_buffer(GL_DEPTH_COMPONENT24, GL_DEPTH_ATTACHMENT);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    final_fbo_ = target(final_);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete) {
        error_ = "3D framebuffer incomplete";
        return false;
    }
    if (glGetError() != GL_NO_ERROR) {
        error_ = "GL error while setting up the 3D";
        return false;
    }
    return true;
}

void Renderer::shutdown() {
    const GLuint fbos[] = {fbo_, id_fbo_, final_fbo_};
    glDeleteFramebuffers(3, fbos);
    const GLuint rbs[] = {depth_, id_depth_};
    glDeleteRenderbuffers(2, rbs);
    const GLuint texs[] = {color_, id_, final_, vram_};
    glDeleteTextures(4, texs);
    for (unsigned& p : programs_) glDeleteProgram(p), p = 0;
    glDeleteProgram(final_program_);
    fbo_ = depth_ = color_ = vram_ = id_fbo_ = id_depth_ = id_ = final_ = final_fbo_ = final_program_ = 0;
    mem_ = nullptr;
    tex_version_ = pal_version_ = 0;
}

// The texture VRAM and palettes, each only when the frame's differ from what the texture holds; the tables always.
void Renderer::upload(const Frame& f) {
    const bool tex = f.tex.size() == kTexBytes && (f.tex_version == 0 || f.tex_version != tex_version_);
    const bool pal = f.texpal.size() == kPalBytes && (f.pal_version == 0 || f.pal_version != pal_version_);
    // the row of tables
    uint8_t tables[kRowBytes] = {};
    std::memcpy(tables + (kToonAt - kTablesAt), f.toon, sizeof f.toon);
    std::memcpy(tables + (kEdgeAt - kTablesAt), f.edge, sizeof f.edge);
    if (mem_) {
        // (in place: the GPU must no longer be reading it, which the caller sees to; rows 256 at a time)
        auto put = [&](size_t at, const uint8_t* src, size_t n) {
            for (size_t y = at / kRowBytes, left = n; left > 0; y++) {
                const size_t k = std::min(left, size_t(kRowBytes));
                std::memcpy(mem_ + y * mem_stride_, src, k);
                src += k;
                left -= k;
            }
        };
        if (tex) put(0, f.tex.data(), kTexBytes);
        if (pal) put(kTexBytes, f.texpal.data(), kPalBytes);
        put(kTablesAt, tables, kRowBytes);
    } else {
        if (tex) std::memcpy(staging_.data(), f.tex.data(), kTexBytes);
        if (pal) std::memcpy(staging_.data() + kTexBytes, f.texpal.data(), kPalBytes);
        std::memcpy(staging_.data() + kTablesAt, tables, kRowBytes);
        // (the rows that changed: all of them, or only the tables')
        const int first = tex ? 0 : pal ? int(kTexBytes / kRowBytes) : int(kTablesAt / kRowBytes);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, vram_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
#ifdef __vita__
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first, kRowTexels, int(kVramRows) - first, GL_RGBA, GL_UNSIGNED_BYTE,
                        staging_.data() + size_t(first) * kRowBytes);
#else
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first, kRowTexels, int(kVramRows) - first, GL_RGBA_INTEGER,
                        GL_UNSIGNED_BYTE, staging_.data() + size_t(first) * kRowBytes);
#endif
    }
    if (tex || pal) stats_.vram_uploads++;
    if (tex) tex_version_ = f.tex_version;
    if (pal) pal_version_ = f.pal_version;
}

void Renderer::draw(const Frame& f) {
    stats_.frames++;
    const bool profile = profile_;
    profile_ = false;
    auto t = std::chrono::steady_clock::now();
    auto lap = [&](uint64_t& us) {
        if (!profile) return;
        glFinish();
        const auto now = std::chrono::steady_clock::now();
        us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now - t).count());
        t = now;
    };
    if (profile) stats_.profiled++;
    uint32_t dispcnt = f.dispcnt;
    if (options_ & kNoTextures) dispcnt &= ~1u;
    if (options_ & kNoEdges) dispcnt &= ~(1u << 5);
    upload(f);
    lap(stats_.upload_us);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, 256, 192);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);

    // SoftRenderer3D::ClearBuffers (not the clear bitmap)
    const uint32_t a1 = f.clear_attr1;
    const float clear_alpha = float((a1 >> 16) & 0x1F);
    glClearColor((float(widen(a1, 1)) + 0.25f) / 255.0f, (float(widen(a1, -4)) + 0.25f) / 255.0f,
                 (float(widen(a1, -9)) + 0.25f) / 255.0f, clear_alpha / 31.0f);
    const uint32_t clear_z = (f.clear_attr2 & 0x7FFF) * 0x200 + 0x1FF;
    glClearDepthf(float(clear_z) / 16777216.0f);
    // stencil 1 where the buffer's alpha is not 0: a translucent pixel there blends, elsewhere it replaces
    // (SoftRenderer3D::AlphaBlend)
    glClearStencil(clear_alpha > 0 ? 1 : 0);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFF);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    const GLuint prog = programs_[!f.polys.empty() && f.polys[0].wbuffer ? 1 : 0];
    glUseProgram(prog);
    uniform(prog, "u_dispcnt", float(dispcnt));
    uniform(prog, "u_alpha_ref", float(f.alpha_ref));
    uniform(prog, "u_pass", 0.0f);
    uniform(prog, "u_idpass", 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, vram_);

    // Every polygon as a fan of triangles, in melonDS's order (the opaque ones first), and the draws: each
    // polygon's opaque pixels, then its translucent ones. Consecutive polygons drawn the same way share a draw: the
    // opaque ones with the same depth test; the translucent ones with the same polygon ID, depth test and depth
    // writes (their stencil marks are the same, and what one draws the other's pixels would not have changed).
    verts_.clear();
    struct Draw {
        bool translucent;
        GLenum depth_func;
        bool depth_write;
        GLint mark;
        GLint first;
        GLsizei count;
    };
    std::vector<Draw> draws, id_draws;
    auto add = [](std::vector<Draw>& list, const Draw& d) {
        if (!list.empty()) {
            Draw& l = list.back();
            if (l.translucent == d.translucent && l.depth_func == d.depth_func && l.depth_write == d.depth_write &&
                l.mark == d.mark && l.first + l.count == d.first) {
                l.count += d.count;
                return;
            }
        }
        list.push_back(d);
    };
    for (const Polygon& p : f.polys) {
        const uint32_t alpha = (p.attr >> 16) & 0x1F;
        const uint32_t mode = (p.attr >> 4) & 3;
        if (p.count < 3 || p.line || alpha == 0 || mode == 3) continue;  // (not yet: lines, wireframe, shadows)
        const uint32_t id = (p.attr >> 24) & 0x3F;
        const float info[4] = {float(alpha + mode * 32 + id * 128), float(p.texparam & 0xFFFF),
                               float(p.texparam >> 16), float(p.texpal)};
        const GLint first = GLint(verts_.size());
        auto put = [&](const gpu3d::Vertex& v) {
            const float w = float(v.w ? v.w : 1);
            // (half a pixel on: GL takes a pixel at its centre, melonDS's rasteriser at its corner)
            const float x = (float(v.x) + 0.5f) / 128.0f - 1.0f, y = (float(v.y) + 0.5f) / 96.0f - 1.0f;
            const float z = float(v.z) / 8388608.0f - 1.0f;  // 24 bits to -1..1
            verts_.push_back({x * w, y * w, z * w, w, float(v.r), float(v.g), float(v.b), float(v.s), float(v.t),
                              {info[0], info[1], info[2], info[3]}});
        };
        for (uint32_t j = 1; j + 1 < p.count; j++) {
            put(f.verts[p.first]);
            put(f.verts[p.first + j]);
            put(f.verts[p.first + j + 1]);
        }
        const GLsizei count = GLsizei(verts_.size()) - first;
        const GLenum func = (p.attr & (1 << 14)) ? GL_LEQUAL : GL_LESS;  // (the "equal" test: within a margin, roughly)
        const uint32_t fmt = (dispcnt & 1) ? (p.texparam >> 26) & 7 : 0;
        stats_.polygons++;
        if (alpha == 31) {
            add(draws, {false, func, true, 1, first, count});
            add(id_draws, {false, func, true, 1, first, count});
        }
        if (alpha < 31 || fmt == 1 || fmt == 6)
            add(draws, {true, func, (p.attr & (1 << 11)) != 0, GLint((id + 1) * 2 + 1), first, count});
    }

    const char* base = reinterpret_cast<const char*>(verts_.data());
    const GLsizei stride = sizeof(Vertex);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (int i = 0; i < 4; i++) glEnableVertexAttribArray(i);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, x));
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, r));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, s));
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, info));

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_STENCIL_TEST);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    // The stencil holds what melonDS's attribute buffer says of the pixel's translucency: 0 nothing drawn there with
    // alpha (a translucent pixel replaces), 1 alpha but no translucent polygon (it blends), (id + 1) * 2 + 1 a
    // translucent polygon of that ID (it blends, unless it has the same ID: PlotTranslucentPixel).
    bool translucent_pass = false;
    for (const Draw& d : draws) {
        glDepthFunc(d.depth_func);
        glDepthMask(d.depth_write ? GL_TRUE : GL_FALSE);
        if (d.translucent != translucent_pass) {
            translucent_pass = d.translucent;
            uniform(prog, "u_pass", translucent_pass ? 1.0f : 0.0f);
        }
        if (!d.translucent) {
            // the opaque pixels (alpha 31): replace, write depth
            glDisable(GL_BLEND);
            glStencilFunc(GL_ALWAYS, 1, 0xFF);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            stats_.draws++;
            continue;
        }
        // the translucent pixels: where nothing with alpha is (bit 0 clear: every other value has it), replace
        glDisable(GL_BLEND);
        glStencilFunc(GL_NOTEQUAL, d.mark, 0x01);
        glDrawArrays(GL_TRIANGLES, d.first, d.count);
        // elsewhere, but not over its own ID: blend (those it just drew carry its ID now)
        glEnable(GL_BLEND);
        if (dispcnt & (1 << 3)) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
        else glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ONE);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
        glStencilFunc(GL_NOTEQUAL, d.mark, 0xFF);
        glDrawArrays(GL_TRIANGLES, d.first, d.count);
        glDisable(GL_BLEND);
        stats_.draws += 2;
    }
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    lap(stats_.polygons_us);

    // the opaque pixels' polygon IDs and depths, for edge marking: the opaque polygons again, in their own picture
    const uint32_t clear_id = (f.clear_attr1 >> 24) & 0x3F;
    const bool edges = dispcnt & (1 << 5);
    if (edges) {
        glBindFramebuffer(GL_FRAMEBUFFER, id_fbo_);
        glClearColor((float(clear_id) + 0.25f) / 255.0f, (float(clear_z & 0xFF) + 0.25f) / 255.0f,
                     (float((clear_z >> 8) & 0xFF) + 0.25f) / 255.0f, (float(clear_z >> 16) + 0.25f) / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        uniform(prog, "u_idpass", 1.0f);
        uniform(prog, "u_pass", 0.0f);
        for (const Draw& d : id_draws) {
            glDepthFunc(d.depth_func);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            stats_.draws++;
        }
    }
    glDisable(GL_DEPTH_TEST);
    for (int i = 0; i < 4; i++) glDisableVertexAttribArray(i);
    lap(stats_.ids_us);

    // the final pass: edge marking, and the picture in the colour buffer's format
    glBindFramebuffer(GL_FRAMEBUFFER, final_fbo_);
    glUseProgram(final_program_);
    uniform(final_program_, "u_dispcnt", float(dispcnt));
    uniform(final_program_, "u_clear_id", float(clear_id));
    uniform(final_program_, "u_clear_z", float(clear_z));
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, color_);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, id_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, vram_);
    static const float tri[] = {-1, -1, 3, -1, -1, 3};
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, tri);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(0);
    lap(stats_.final_us);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::read(std::vector<uint32_t>& out) {
    out.resize(256 * 192);
    glBindFramebuffer(GL_FRAMEBUFFER, final_fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 256, 192, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace gpu3d
