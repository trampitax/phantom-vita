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

#ifdef __vita__
#include "shader_cache.hpp"
#endif

namespace gpu3d {

namespace {

constexpr size_t kTexBytes = 0x80000, kPalBytes = 0x20000;
constexpr size_t kMaxTextureBytes = 8 * 1024 * 1024;  // of decoded textures held: beyond, all are dropped

GLuint shader(bool vertex, const std::string& src, std::string& error) {
#ifdef __vita__
    const GLuint s = shader_cache::get(vertex, src);
    if (!s) error = std::string("3D ") + (vertex ? "vertex" : "fragment") + " shader (see the log)";
    return s;
#else
    const GLuint s = glCreateShader(vertex ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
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
#endif
}

void dump(const std::string& prefix, const std::string& name, const std::string& src) {
    if (prefix.empty()) return;
    if (std::FILE* f = std::fopen((prefix + name + ".txt").c_str(), "w")) {
        std::fputs(src.c_str(), f);
        std::fclose(f);
    }
}

// A program: the dialect's prelude, the defines, the body, the main.
enum class Pass { Polygons, Ids, Final };
GLuint program(Pass pass, const std::string& name, const std::string& defines, const std::string& dump_prefix,
               std::string& error, std::string& notes) {
    const auto t0 = std::chrono::steady_clock::now();
    const char* body = pass == Pass::Polygons ? kPolygonBody : pass == Pass::Ids ? kIdBody : kFinalBody;
#ifdef __vita__
    const std::string vertex =
        defines + (pass == Pass::Polygons ? kCgPolygonVertex : pass == Pass::Ids ? kCgIdVertex : kCgFinalVertex);
    const std::string fragment = defines + kCgPrelude + body +
        (pass == Pass::Polygons ? kCgPolygonMain : pass == Pass::Ids ? kCgIdMain : kCgFinalMain);
#else
    const std::string vertex =
        pass == Pass::Polygons ? kGlslPolygonVertex : pass == Pass::Ids ? kGlslIdVertex
                               : "#version 300 es\n" + defines + kGlslFinalVertex;
    const std::string fragment = kGlslPrelude + defines + body +
        (pass == Pass::Polygons ? kGlslPolygonMain : pass == Pass::Ids ? kGlslIdMain : kGlslFinalMain);
#endif
    const GLuint vs = shader(true, vertex, error);
    if (!vs) {
        dump(dump_prefix, name + "-vertex", vertex);
        return 0;
    }
    const GLuint fs = shader(false, fragment, error);
    if (!fs) {
        dump(dump_prefix, name + "-fragment", fragment);
        return 0;
    }
    const GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "a_pos");
    if (pass != Pass::Final) {
        glBindAttribLocation(p, 1, "a_st");
        glBindAttribLocation(p, 2, "a_info");
        if (pass == Pass::Polygons) glBindAttribLocation(p, 3, "a_color");
    }
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        error = "3D program " + name + ": link failed";
        glDeleteProgram(p);
        return 0;
    }
    glUseProgram(p);
    // (Cg binds the samplers by their TEXUNIT; GLSL through these)
    glUniform1i(glGetUniformLocation(p, "u_tex"), 0);
    glUniform1i(glGetUniformLocation(p, "u_color"), 1);
    glUniform1i(glGetUniformLocation(p, "u_id"), 2);
    char buf[96];
    std::snprintf(buf, sizeof buf, "gpu3d: program %s: %.1f s\n", name.c_str(),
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

// An RGBA8 picture to draw into, and its framebuffer (bound when this returns).
GLuint target(GLuint& tex, int width, int height) {
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    nearest();
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return fbo;
}

GLuint depth_buffer(GLenum format, GLenum attachment, int width, int height) {
    GLuint rb = 0;
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, format, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, attachment, GL_RENDERBUFFER, rb);
    return rb;
}

// The DS's 15-bit colour as the software renderer widens it to 6 bits a channel.
uint32_t widen(uint32_t c, int shift) {
    uint32_t v = (shift >= 0 ? c << shift : c >> -shift) & 0x3E;
    return v ? v + 1 : 0;
}

// A table of the DS's 15-bit colours, as the shaders take it: three floats each, 0-63.
void colors(const uint16_t* src, int n, float* dst) {
    for (int i = 0; i < n; i++) {
        dst[i * 3] = float(widen(src[i], 1));
        dst[i * 3 + 1] = float(widen(src[i], -4));
        dst[i * 3 + 2] = float(widen(src[i], -9));
    }
}

// What a polygon's texture coordinates are moved by, in their units (a sixteenth of a texel). The pixels of its first
// line (or column) fall right on the texture's edge, and what the GPU interpolates there can come out just short of
// it: in a texture that repeats, the other end's texels, a dark line along the top of every boulder.
constexpr float kTexelIn = 0.5f;

}  // namespace

bool Renderer::init(bool flip, int extra) {
    flip_ = flip;
    width_ = 256 + 2 * extra;
    const std::string flip_define = flip ? "#define FLIP_Y 1\n" : "#define FLIP_Y 0\n";
    static const char* const modes[] = {"modulate", "decal", "toon"};
    for (int textured = 0; textured < 2; textured++) {
        for (int mode = 0; mode < 3; mode++) {
            for (int test = 0; test < 2; test++) {
                // (untextured, decal is modulate; only a texture's alpha, modulated, varies over a polygon)
                if ((!textured && (mode == 1 || test)) || (mode == 1 && test)) continue;
                Program& p = programs_[textured][mode][test];
                const std::string defines = std::string("#define TEXTURED ") + (textured ? "1" : "0") +
                                            "\n#define MODE " + std::to_string(mode) + "\n#define TEST " +
                                            (test ? "1\n" : "0\n");
                p.name = program(Pass::Polygons,
                                 std::string(textured ? "textured-" : "plain-") + modes[mode] + (test ? "-test" : ""),
                                 defines, dump_prefix_, error_, notes_);
                if (!p.name) return false;
                p.toon = glGetUniformLocation(p.name, "u_toon");
                p.highlight = glGetUniformLocation(p.name, "u_highlight");
                p.range = glGetUniformLocation(p.name, "u_range");
            }
        }
        id_programs_[textured] = program(Pass::Ids, textured ? "ids-test" : "ids",
                                         textured ? "#define TEXTURED 1\n" : "#define TEXTURED 0\n", dump_prefix_,
                                         error_, notes_);
        if (!id_programs_[textured]) return false;
    }
    // the final pass, without edge marking and with; should the compiler refuse that, simpler, or not at all (a picture
    // without outlines, rather than none)
    auto final_program = [&](const char* name, const char* edges, int inside = 0) {
        return program(Pass::Final, name, flip_define + "#define EDGES " + edges + "\n#define INSIDE " + std::to_string(inside) + "\n", dump_prefix_, error_, notes_);
    };
    final_programs_[0] = final_program("final", "0");
    if (!final_programs_[0]) return false;
    final_programs_[1] = final_program("final-edges", "2");
    if (!final_programs_[1]) {
        notes_ += "gpu3d: program final-edges failed: edge marking without anti-aliasing's blend\n";
        final_programs_[1] = final_program("final-edges-simple", "1");
        if (!final_programs_[1]) notes_ += "gpu3d: program final-edges-simple failed: no edge marking\n";
        error_.clear();
        while (glGetError() != GL_NO_ERROR) {}  // (what the refused programs left: not the set-up's)
    } else if (!(inside_program_ = final_program("final-edges-inside", "2", 1))) {
        error_.clear();
        while (glGetError() != GL_NO_ERROR) {}
    }

    return make(1);
}

bool Renderer::make(int scale) {
    Targets& t = targets_[scale - 1];
    const int width = width_ * scale, height = 192 * scale;
    while (glGetError() != GL_NO_ERROR) {}
    // the polygons' picture, with depth and stencil
    t.fbo = target(t.color, width, height);
    t.depth = depth_buffer(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, width, height);
    bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    // the polygon IDs and depths (edge marking), with a depth buffer of their own
    t.id_fbo = target(t.id, width, height);
    t.id_depth = depth_buffer(GL_DEPTH_COMPONENT24, GL_DEPTH_ATTACHMENT, width, height);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    t.final_fbo = target(t.final, width, height);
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

void Renderer::drop(int scale) {
    Targets& t = targets_[scale - 1];
    const GLuint fbos[] = {t.fbo, t.id_fbo, t.final_fbo};
    glDeleteFramebuffers(3, fbos);
    const GLuint rbs[] = {t.depth, t.id_depth};
    glDeleteRenderbuffers(2, rbs);
    const GLuint texs[] = {t.color, t.id, t.final};
    glDeleteTextures(3, texs);
    t = Targets{};
}

bool Renderer::set_scale(int scale) {
    if (scale == scale_) return true;
    if (scale < 1 || scale > kMostScale) return false;
    if (!targets_[scale - 1].fbo && !make(scale)) {
        notes_ += "gpu3d: no pictures " + std::to_string(scale) + " times the DS's: " + error_ + "\n";
        error_.clear();
        drop(scale);
        return false;
    }
    scale_ = scale;
    forget();
    return true;
}

void Renderer::shutdown() {
    drop_textures();
    for (int scale = 1; scale <= kMostScale; scale++) drop(scale);
    for (auto& textured : programs_)
        for (auto& mode : textured)
            for (Program& p : mode) {
                if (p.name) glDeleteProgram(p.name);
                p = Program{};
            }
    for (unsigned& p : id_programs_) glDeleteProgram(p), p = 0;
    for (unsigned& p : final_programs_) {
        if (p) glDeleteProgram(p);
        p = 0;
    }
    if (inside_program_) glDeleteProgram(inside_program_);
    inside_program_ = 0;
    scale_ = 1;
}

void Renderer::drop_textures() {
    for (auto& t : textures_) glDeleteTextures(1, &t.second.name);
    textures_.clear();
    texture_bytes_ = 0;
}

// The polygon's texture, decoded the first time it is asked for, and again (to see whether it changed) the first time
// after the texture VRAM or the palettes changed.
const Renderer::Texture& Renderer::texture_for(const Frame& f, uint32_t texparam, uint32_t texpal) {
    Texture& t = textures_[(uint64_t(texpal) << 32) | (texparam & 0x3FFFFFFF)];
    if (t.name && t.checked == contents_) return t;
    decode(f.tex.data(), f.texpal.data(), texparam, texpal, decoded_);
    stats_.decoded++;
    t.checked = contents_;
    if (t.name && t.hash == decoded_.hash) return t;
    glActiveTexture(GL_TEXTURE0);
    const bool fresh = !t.name;
    if (fresh) glGenTextures(1, &t.name);
    glBindTexture(GL_TEXTURE_2D, t.name);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, decoded_.width, decoded_.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 decoded_.texels.data());
    if (fresh) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        auto wrap = [&](int repeat, int mirror) {
            return !(texparam & (1u << repeat)) ? GL_CLAMP_TO_EDGE
                   : (texparam & (1u << mirror)) ? GL_MIRRORED_REPEAT : GL_REPEAT;
        };
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap(16, 18));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap(17, 19));
        texture_bytes_ += decoded_.texels.size() * 4;
    }
    t.width = decoded_.width;
    t.height = decoded_.height;
    t.alpha_min = decoded_.alpha_min;
    t.alpha_max = decoded_.alpha_max;
    t.translucent = decoded_.translucent;
    t.hash = decoded_.hash;
    stats_.uploaded++;
    return t;
}

void Renderer::draw(const Frame& f) {
    stats_.frames++;
    // The picture already drawn, with the same textures: it is still in texture().
    const bool profile = profile_;  // (this call's only, drawn or not)
    profile_ = false;
    if (keep_ && f.recorded && f.tex_version && f.pal_version && f.recorded == drawn_ && f.tex_version == tex_version_ &&
        f.pal_version == pal_version_ && options_ == drawn_options_) {
        stats_.repeated++;
        return;
    }
    drawn_ = f.recorded;
    drawn_options_ = options_;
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
    // the texture VRAM: new contents unless both versions are the last frame's
    const bool has_textures = (dispcnt & 1) && f.tex.size() == kTexBytes && f.texpal.size() == kPalBytes;
    if (!f.tex_version || !f.pal_version || f.tex_version != tex_version_ || f.pal_version != pal_version_) contents_++;
    tex_version_ = f.tex_version;
    pal_version_ = f.pal_version;
    if (texture_bytes_ > kMaxTextureBytes) drop_textures();

    const Targets& to = targets_[scale_ - 1];
    const bool fine = scale_ > 1;

    // Depth, 0-1. Z-buffering: the 24-bit depth, which runs straight across the screen. W-buffering: melonDS
    // interpolates the depth (a w) perspective-correct, so it is 1 / depth that runs straight: 1 - near / depth, in
    // the same order, needs nothing from the fragment.
    const uint32_t clear_z = (f.clear_attr2 & 0x7FFF) * 0x200 + 0x1FF;
    const bool wbuffer = !f.polys.empty() && f.polys[0].wbuffer;
    float near_w = float(clear_z);
    if (wbuffer)
        for (const gpu3d::Vertex& v : f.verts) near_w = std::min(near_w, float(std::max(v.z, 1u)));
    auto depth_of = [&](uint32_t z) {
        return wbuffer ? 1.0f - near_w / float(std::max(z, 1u)) : float(z) / 16777216.0f;
    };
    const float clear_depth = depth_of(clear_z);

    // Every polygon as a fan of triangles, in melonDS's order (the opaque ones first), and the draws: each
    // polygon's opaque pixels, then its translucent ones, only those its texture and alpha can give, and with the
    // program that tests them only if it can give others. Consecutive polygons drawn the same way share a draw (the
    // translucent ones with the same polygon ID too: their stencil marks are the same, and what one draws the
    // other's pixels would not have changed).
    verts_.clear();
    struct Draw {
        Program* program;
        GLuint texture;
        float least, most;  // the alphas drawn (when the program tests them)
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
            if (l.program == d.program && l.texture == d.texture && l.least == d.least && l.most == d.most &&
                l.translucent == d.translucent && l.depth_func == d.depth_func && l.depth_write == d.depth_write &&
                l.mark == d.mark && l.first + l.count == d.first) {
                l.count += d.count;
                return;
            }
        }
        list.push_back(d);
    };
    // (the alpha test: above the reference; without it, above 0)
    const uint32_t least = (dispcnt & 4) ? uint32_t(f.alpha_ref) + 1 : 1;
    for (const Polygon& p : f.polys) {
        const uint32_t alpha = (p.attr >> 16) & 0x1F;
        const uint32_t mode = (p.attr >> 4) & 3;
        if (p.count < 3 || p.line || alpha == 0 || mode == 3) continue;  // (not yet: lines, wireframe, shadows)
        const uint32_t id = (p.attr >> 24) & 0x3F;
        const bool textured = has_textures && ((p.texparam >> 26) & 7) != 0;
        const Texture* tex = textured ? &texture_for(f, p.texparam, p.texpal) : nullptr;
        stats_.polygons++;

        // the alphas its pixels can have
        uint32_t lo = alpha, hi = alpha;
        bool between = alpha < 31;  // any from 1 to 30
        if (tex && mode != 1) {
            lo = ((tex->alpha_min + 1) * (alpha + 1) - 1) >> 5;
            hi = ((tex->alpha_max + 1) * (alpha + 1) - 1) >> 5;
            between = alpha < 31 || tex->translucent;
        }
        const bool opaque = hi == 31 && least <= 31, translucent = between && hi >= least;
        if (!opaque && !translucent) continue;

        const float su = tex ? 1.0f / (16.0f * float(tex->width)) : 0.0f;
        const float sv = tex ? 1.0f / (16.0f * float(tex->height)) : 0.0f;
        // The "equal" depth test (what lies flat on something: Link's shadow on the ground) passes within a margin, on
        // either side (DepthTest_Equal_W, _Z): the polygon is drawn that much nearer. (Not the margin's other side:
        // further in front than it, melonDS draws nothing.)
        const uint32_t margin = !(p.attr & (1 << 14)) ? 0 : wbuffer ? 0xFF : 0x200;
        const GLint first = GLint(verts_.size());
        auto put = [&](const gpu3d::Vertex& v) {
            const float w = float(v.w ? v.w : 1);
            // (half a pixel on: GL takes a pixel at its centre, melonDS's rasteriser at its corner)
            // (finer than the DS's: from where the vertex really is. That lies half a pixel further on than the DS's whole pixel, on the
            // average, so both pictures lie over each other)
            const float px = float(v.x) + (fine ? float(v.part_x) / 256.0f : 0.5f), py = float(v.y) + (fine ? float(v.part_y) / 256.0f : 0.5f);
            const float x = px / (0.5f * float(width_)) - 1.0f, y = py / 96.0f - 1.0f;
            const float z = std::max(depth_of(v.z > margin ? v.z - margin : 0), 0.0f) * 2.0f - 1.0f;
            verts_.push_back({x * w, y * w, z * w, w, float(v.r), float(v.g), float(v.b), (float(v.s) + kTexelIn) * su,
                              (float(v.t) + kTexelIn) * sv, float(alpha), float(id)});
        };
        // (a triangle with no area, as where two corners cut at the picture's edge fall on one pixel, covers nothing; but with one among
        // them the PC's llvmpipe left out the whole polygon: a tile of the ground missing for a picture)
        auto flat = [&](const gpu3d::Vertex& a, const gpu3d::Vertex& b, const gpu3d::Vertex& c) {
            auto at = [&](int32_t pixel, uint8_t part) { return int64_t(pixel) * 256 + (fine ? part : 0); };
            const int64_t ax = at(a.x, a.part_x), ay = at(a.y, a.part_y);
            return (at(b.x, b.part_x) - ax) * (at(c.y, c.part_y) - ay) == (at(c.x, c.part_x) - ax) * (at(b.y, b.part_y) - ay);
        };
        for (uint32_t j = 1; j + 1 < p.count; j++) {
            if (flat(f.verts[p.first], f.verts[p.first + j], f.verts[p.first + j + 1])) continue;
            put(f.verts[p.first]);
            put(f.verts[p.first + j]);
            put(f.verts[p.first + j + 1]);
        }
        const GLsizei count = GLsizei(verts_.size()) - first;
        if (!count) continue;
        const GLenum func = margin ? GL_LEQUAL : GL_LESS;
        const GLuint name = tex ? tex->name : 0;
        Program* const programs = programs_[tex ? 1 : 0][!tex && mode == 1 ? 0 : mode];
        if (opaque) {
            const bool test = lo < 31;
            add(draws, {&programs[test], name, 31, 31, false, func, true, 1, first, count});
            add(id_draws, {nullptr, test ? name : 0, 31, 31, false, func, true, 1, first, count});
        }
        if (translucent) {
            const bool test = lo < least || hi == 31;
            add(draws, {&programs[test], name, float(least), 30, true, func, (p.attr & (1 << 11)) != 0,
                        GLint((id + 1) * 2 + 1), first, count});
        }
    }
    lap(stats_.textures_us);

    glBindFramebuffer(GL_FRAMEBUFFER, to.fbo);
    glViewport(0, 0, width(), height());
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);

    // SoftRenderer3D::ClearBuffers (not the clear bitmap)
    const uint32_t a1 = f.clear_attr1;
    const float clear_alpha = float((a1 >> 16) & 0x1F);
    glClearColor((float(widen(a1, 1)) + 0.25f) / 255.0f, (float(widen(a1, -4)) + 0.25f) / 255.0f,
                 (float(widen(a1, -9)) + 0.25f) / 255.0f, clear_alpha / 31.0f);
    glClearDepthf(clear_depth);
    // stencil 1 where the buffer's alpha is not 0: a translucent pixel there blends, elsewhere it replaces
    // (SoftRenderer3D::AlphaBlend)
    glClearStencil(clear_alpha > 0 ? 1 : 0);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFF);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    const char* base = reinterpret_cast<const char*>(verts_.data());
    const GLsizei stride = sizeof(Vertex);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (int i = 0; i < 4; i++) glEnableVertexAttribArray(i);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, x));
    glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, r));
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, s));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, base + offsetof(Vertex, alpha));
    glActiveTexture(GL_TEXTURE0);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_STENCIL_TEST);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    // The stencil holds what melonDS's attribute buffer says of the pixel's translucency: 0 nothing drawn there with
    // alpha (a translucent pixel replaces), 1 alpha but no translucent polygon (it blends), (id + 1) * 2 + 1 a
    // translucent polygon of that ID (it blends, unless it has the same ID: PlotTranslucentPixel).
    float toon[32 * 3];
    colors(f.toon, 32, toon);
    const Program* current = nullptr;
    for (const Draw& d : draws) {
        if (d.program != current) {
            current = d.program;
            glUseProgram(current->name);
            if (current->toon >= 0 && d.program->frame != stats_.frames) {
                d.program->frame = stats_.frames;
                glUniform3fv(current->toon, 32, toon);
                glUniform1f(current->highlight, (dispcnt & 2) ? 1.0f : 0.0f);
            }
        }
        if (current->range >= 0) glUniform2f(current->range, d.least, d.most);
        if (d.texture) glBindTexture(GL_TEXTURE_2D, d.texture);
        glDepthFunc(d.depth_func);
        glDepthMask(d.depth_write ? GL_TRUE : GL_FALSE);
        if (!d.translucent) {
            // the opaque pixels (alpha 31): replace, write depth
            glDisable(GL_BLEND);
            glStencilFunc(GL_ALWAYS, 1, 0xFF);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            stats_.draws++;
            continue;
        }
        // the translucent pixels: where nothing with alpha is (bit 0 clear: every other value has it), replace
        // (there is no such place if the clear colour has alpha)
        if (clear_alpha == 0) {
            glDisable(GL_BLEND);
            glStencilFunc(GL_NOTEQUAL, d.mark, 0x01);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            stats_.draws++;
        }
        // elsewhere, but not over its own ID: blend (those it just drew carry its ID now)
        glEnable(GL_BLEND);
        if (dispcnt & (1 << 3)) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
        else glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ONE);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
        glStencilFunc(GL_NOTEQUAL, d.mark, 0xFF);
        glDrawArrays(GL_TRIANGLES, d.first, d.count);
        glDisable(GL_BLEND);
        stats_.draws++;
    }
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    lap(stats_.polygons_us);

    // the opaque pixels' polygon IDs and depths, for edge marking: the opaque polygons again, in their own picture
    const uint32_t clear_id = (f.clear_attr1 >> 24) & 0x3F;
    const uint32_t clear_bits = uint32_t(clear_depth * 16777215.0f);
    const float clear_texel[4] = {float(clear_id), float(clear_bits >> 16), float((clear_bits >> 8) & 0xFF),
                                  float(clear_bits & 0xFF)};
    const bool edges = (dispcnt & (1 << 5)) && final_programs_[1];
    if (edges) {
        glBindFramebuffer(GL_FRAMEBUFFER, to.id_fbo);
        glClearColor((clear_texel[0] + 0.25f) / 255.0f, (clear_texel[1] + 0.25f) / 255.0f,
                     (clear_texel[2] + 0.25f) / 255.0f, (clear_texel[3] + 0.25f) / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDisableVertexAttribArray(3);  // (the colour)
        int textured = -1;
        for (const Draw& d : id_draws) {
            if (int(d.texture != 0) != textured) {
                textured = d.texture != 0;
                glUseProgram(id_programs_[textured]);
            }
            if (d.texture) glBindTexture(GL_TEXTURE_2D, d.texture);
            glDepthFunc(d.depth_func);
            glDrawArrays(GL_TRIANGLES, d.first, d.count);
            stats_.draws++;
        }
    }
    glDisable(GL_DEPTH_TEST);
    for (int i = 0; i < 4; i++) glDisableVertexAttribArray(i);
    lap(stats_.ids_us);

    // the final pass: edge marking, and the picture in the colour buffer's format
    glBindFramebuffer(GL_FRAMEBUFFER, to.final_fbo);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, to.color);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, to.id);
    glActiveTexture(GL_TEXTURE0);
    glEnableVertexAttribArray(0);
    auto finish = [&](GLuint final_program, const float* at, int count) {
        glUseProgram(final_program);
        // (an outline one pixel of the picture's thick, in a finer one thinner than the DS's: as thick as that it ate Link's ears and boots)
        glUniform2f(glGetUniformLocation(final_program, "u_size"), float(width()), float(height()));
        if (edges) {
            float edge[8 * 3];
            colors(f.edge, 8, edge);
            glUniform3fv(glGetUniformLocation(final_program, "u_edge"), 8, edge);
            const GLint clear = glGetUniformLocation(final_program, "u_clear");
            if (clear >= 0) glUniform4f(clear, clear_texel[0], clear_texel[1], clear_texel[2], clear_texel[3]);
            const GLint aa = glGetUniformLocation(final_program, "u_aa");  // (only where it is blended)
            if (aa >= 0) glUniform1f(aa, (dispcnt & (1 << 4)) ? 1.0f : 0.0f);
        }
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, at);
        glDrawArrays(GL_TRIANGLES, 0, count);
    };
    if (edges && inside_program_) {
        // all but the pixels along the picture's edge; then those, a strip on each side
        const float x = 1.0f - 2.0f / float(width()), y = 1.0f - 2.0f / float(height());
        static float inside[12], around[48];  // (held till the GPU has drawn)
        auto quad = [](float* to, float x0, float y0, float x1, float y1) {
            const float q[12] = {x0, y0, x1, y0, x0, y1, x1, y0, x1, y1, x0, y1};
            std::copy(q, q + 12, to);
        };
        quad(inside, -x, -y, x, y);
        quad(around, -1, -1, 1, -y), quad(around + 12, -1, y, 1, 1), quad(around + 24, -1, -y, -x, y), quad(around + 36, x, -y, 1, y);
        finish(inside_program_, inside, 6);
        finish(final_programs_[1], around, 24);
    } else {
        static const float tri[] = {-1, -1, 3, -1, -1, 3};
        finish(final_programs_[edges], tri, 3);
    }
    glDisableVertexAttribArray(0);
    lap(stats_.final_us);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::read(std::vector<uint32_t>& out) {
    out.resize(size_t(width()) * size_t(height()));
    glBindFramebuffer(GL_FRAMEBUFFER, targets_[scale_ - 1].final_fbo);
    glReadPixels(0, 0, width(), height(), GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace gpu3d
