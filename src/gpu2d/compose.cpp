// The GPU composition of a frame's 2D (see compose.hpp): GLES 3.0 on the desktop, vitaGL (Cg) on the Vita.
#include "compose.hpp"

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

#include "compose_shader.hpp"

#ifdef __vita__
#include "shader_cache.hpp"
#endif

namespace gpu2d {

// What a line's BG mode makes each BG (as the shaders' bg_kind): 0 nothing, 1 text, 2 affine, 3 extended, 4 large,
// 5 the 3D.
int bg_kind(int e, int bg, uint32_t dispcnt) {
    const uint32_t mode = dispcnt & 7;
    if (bg == 3) return mode == 0 ? 1 : mode <= 2 ? 2 : mode <= 5 ? 3 : 0;
    if (bg == 2) return (mode == 0 || mode == 1 || mode == 3) ? 1 : (mode == 2 || mode == 4) ? 2 : mode == 5 ? 3
                        : mode == 6 ? 4 : 0;
    if (bg == 1) return mode == 6 ? 0 : 1;
    if (e == 0 && (dispcnt & 8)) return 5;
    return mode == 6 ? 0 : 1;
}

namespace {

constexpr int kRowTexels = 512, kRowBytes = kRowTexels * 4;  // the block of bytes, as a texture
constexpr int kMemRows = int((sizeof(FrameData) + kRowBytes - 1) / kRowBytes);

#define CHECK_WORD(type, field) static_assert(offsetof(type, field) % 4 == 0, #field " must be word-aligned")
CHECK_WORD(FrameData, lines);
CHECK_WORD(FrameData, palette);
CHECK_WORD(FrameData, oam);
CHECK_WORD(FrameData, bg_a);
CHECK_WORD(FrameData, bg_b);
CHECK_WORD(FrameData, obj_a);
CHECK_WORD(FrameData, obj_b);
CHECK_WORD(FrameData, bg_ext_a);
CHECK_WORD(FrameData, bg_ext_b);
CHECK_WORD(FrameData, obj_ext_a);
CHECK_WORD(FrameData, obj_ext_b);
CHECK_WORD(FrameData, out3d);
CHECK_WORD(FrameData, gpu3d);
CHECK_WORD(FrameLines, a);
CHECK_WORD(FrameLines, b);
CHECK_WORD(FrameLines, screens_on);
CHECK_WORD(FrameLines, obj_a);
CHECK_WORD(FrameLines, obj_b);
#undef CHECK_WORD

// Where each field is, for the shaders.
std::string defines(bool flip) {
    std::string s;
    char buf[96];
    s += flip ? "#define FLIP_Y 1\n" : "#define FLIP_Y 0\n";
    auto def = [&](const char* name, size_t value) {
        // (%lu: newlib on the Vita has no %zu, and printed "zuu": run 20, second try)
        std::snprintf(buf, sizeof buf, "#define %s %luu\n", name, static_cast<unsigned long>(value));
        s += buf;
    };
    std::snprintf(buf, sizeof buf, "#define MEM_ROWS %d.0\n", kMemRows);
    s += buf;
    const size_t lines = offsetof(FrameData, lines);
    def("OFF_LINES_A", lines + offsetof(FrameLines, a));
    def("OFF_LINES_B", lines + offsetof(FrameLines, b));
    def("OFF_SCREENS_ON", lines + offsetof(FrameLines, screens_on));
    def("OFF_OBJ_LINES_A", lines + offsetof(FrameLines, obj_a));
    def("OFF_OBJ_LINES_B", lines + offsetof(FrameLines, obj_b));
    def("SZ_LINE", sizeof(EngineLine));
    def("SZ_OBJ_LINE", sizeof(ObjLine));
    def("O_DISPCNT", offsetof(ObjLine, dispcnt));
    def("O_MOSAIC_LINE", offsetof(ObjLine, mosaic_line));
    def("O_ENABLE", offsetof(ObjLine, enable));
    def("OFF_PALETTE", offsetof(FrameData, palette));
    def("OFF_OAM", offsetof(FrameData, oam));
    def("OFF_BG_A", offsetof(FrameData, bg_a));
    def("OFF_BG_B", offsetof(FrameData, bg_b));
    def("OFF_OBJ_A", offsetof(FrameData, obj_a));
    def("OFF_OBJ_B", offsetof(FrameData, obj_b));
    def("OFF_BG_EXT_A", offsetof(FrameData, bg_ext_a));
    def("OFF_BG_EXT_B", offsetof(FrameData, bg_ext_b));
    def("OFF_OBJ_EXT_A", offsetof(FrameData, obj_ext_a));
    def("OFF_OBJ_EXT_B", offsetof(FrameData, obj_ext_b));
    def("OFF_OUT3D", offsetof(FrameData, out3d));
    def("OFF_GPU3D", offsetof(FrameData, gpu3d));
    def("OFF_3D_XPOS", offsetof(FrameData, render3d_xpos));
    def("OFF_3D_ABORT", offsetof(FrameData, render3d_abort));
    def("L_DISPCNT", offsetof(EngineLine, dispcnt));
    def("L_BGCNT", offsetof(EngineLine, bgcnt));
    def("L_BG_X", offsetof(EngineLine, bg_x));
    def("L_BG_Y", offsetof(EngineLine, bg_y));
    def("L_AFF_X", offsetof(EngineLine, aff_x));
    def("L_AFF_Y", offsetof(EngineLine, aff_y));
    def("L_PA", offsetof(EngineLine, pa));
    def("L_PC", offsetof(EngineLine, pc));
    def("L_WIN0", offsetof(EngineLine, win0));
    def("L_WIN1", offsetof(EngineLine, win1));
    def("L_WINCNT", offsetof(EngineLine, wincnt));
    def("L_WIN0_ACTIVE", offsetof(EngineLine, win0_active));
    def("L_LAYER_ENABLE", offsetof(EngineLine, layer_enable));
    def("L_BG_MOSAIC_W", offsetof(EngineLine, bg_mosaic_w));
    def("L_OBJ_MOSAIC_W", offsetof(EngineLine, obj_mosaic_w));
    def("L_BG_MOSAIC_LINE", offsetof(EngineLine, bg_mosaic_line));
    def("L_BLEND_WORD", offsetof(EngineLine, eva));
    def("L_BLENDCNT", offsetof(EngineLine, blendcnt));
    def("L_MASTER_BRIGHTNESS", offsetof(EngineLine, master_brightness));
    return s;
}

GLuint shader(bool vertex, const std::string& src, std::string& error) {
#ifdef __vita__
    const GLuint s = shader_cache::get(vertex, src);
    if (!s) error = std::string(vertex ? "vertex" : "fragment") + " shader (see the log)";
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
        error = std::string(vertex ? "vertex" : "fragment") + " shader: " + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
#endif
}

void dump(const std::string& prefix, const char* name, const std::string& src) {
    if (prefix.empty()) return;
    if (std::FILE* f = std::fopen((prefix + name + ".txt").c_str(), "w")) {
        std::fputs(src.c_str(), f);
        std::fclose(f);
    }
}

// A pass's program: `body` and `main` after the dialect's prelude, the offsets and the common code.
GLuint program(const char* name, const std::string& body, const char* glsl_main, const char* cg_main, bool flip,
               const std::string& dump_prefix, std::string& error, std::string& notes) {
    const auto t0 = std::chrono::steady_clock::now();
    struct Note {
        const char* name;
        std::chrono::steady_clock::time_point t0;
        std::string& notes;
        ~Note() {
            char buf[96];
            std::snprintf(buf, sizeof buf, "gpu2d: program %s: %.1f s\n", name,
                          std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            notes += buf;
        }
    } note{name, t0, notes};
#ifdef __vita__
    const std::string vertex = kCgVertex;
    const std::string fragment = defines(flip) + kCgPrelude + kComposeCommon + body + cg_main;
    (void)glsl_main;
#else
    const std::string vertex = kGlslVertex;
    const std::string fragment = std::string(kGlslPrelude) + defines(flip) + kComposeCommon + body + glsl_main;
    (void)cg_main;
#endif
    const GLuint vs = shader(true, vertex, error);
    if (!vs) {
        dump(dump_prefix, (std::string(name) + "-vertex").c_str(), vertex);
        return 0;
    }
    const GLuint fs = shader(false, fragment, error);
    if (!fs) {
        dump(dump_prefix, (std::string(name) + "-fragment").c_str(), fragment);
        return 0;
    }
    const GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "a_pos");
    glBindAttribLocation(p, 1, "a_pix");
    glBindAttribLocation(p, 2, "a_id");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096] = {};
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        error = std::string("link: ") + log;
        glDeleteProgram(p);
        return 0;
    }
    glUseProgram(p);
    // (Cg binds the samplers by their TEXUNIT; GLSL through these)
    glUniform1i(glGetUniformLocation(p, "u_mem"), 0);
    glUniform1i(glGetUniformLocation(p, "u_obj"), 1);
    glUniform1i(glGetUniformLocation(p, "u_objwin"), 2);
    for (int i = 0; i < 4; i++) glUniform1i(glGetUniformLocation(p, ("u_bg" + std::to_string(i)).c_str()), 3 + i);
    glUniform1i(glGetUniformLocation(p, "u_3d"), 7);
    return p;
}

void nearest() {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// A 256x384 RGBA8 texture to draw into, and its framebuffer (bound when this returns).
GLuint target(GLuint& tex) {
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
#ifdef __vita__
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 384, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
#else
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 384, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
#endif
    nearest();
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return fbo;
}

constexpr uint8_t kSpriteWidth[16] = {8, 16, 8, 8, 16, 32, 8, 8, 32, 32, 16, 8, 64, 64, 32, 8};
constexpr uint8_t kSpriteHeight[16] = {8, 8, 16, 8, 16, 8, 32, 8, 32, 16, 32, 8, 64, 32, 64, 8};

// A rectangle of the target: pixels x0-x1 of lines y0-y1 of an engine, at a depth; id as the shaders take it.
void rect(std::vector<Composer::Vertex>& out, float x0, float x1, int engine, float y0, float y1, float depth,
          float id) {
    auto v = [&](float x, float y) {
        Composer::Vertex r;
        r.x = x / 128.0f - 1.0f;
        r.y = (float(engine * 192) + y) / 192.0f - 1.0f;
        r.z = depth * 2.0f - 1.0f;
        r.px = x;
        r.py = y;
        r.id = id;
        return r;
    };
    const Composer::Vertex q[6] = {v(x0, y0), v(x1, y0), v(x0, y1), v(x1, y0), v(x1, y1), v(x0, y1)};
    out.insert(out.end(), q, q + 6);
}

// Each sprite's quads (the lines it is on wrap at 256: two quads when it crosses the bottom), as DrawSprites picks
// the sprites of a line: OBJ-window sprites into `window`, the others into `normal`, back to front: the pixel
// DrawSpritePixel keeps is that of the sprite of lowest BG priority, then lowest number, which is drawn last so.
// (A depth test did this before; on the Vita its buffer kept the last frame's depths, run 22.2: sprites with holes in
// them, and pixels that stayed.)
void sprite_quads(const FrameData& d, std::vector<Composer::Vertex>& normal, std::vector<Composer::Vertex>& window) {
    normal.clear();
    window.clear();
    // the sprites in drawing order: BG priority * 128 + number, highest first
    uint16_t order[2 * 128];
    int n = 0;
    for (int e = 0; e < 2; e++)
        for (int num = 0; num < 128; num++) order[n++] = uint16_t(e << 7 | num);
    auto key = [&](uint16_t s) {
        const uint8_t* a = &d.oam[(s >> 7) * 0x400 + (s & 127) * 8];
        return ((a[5] >> 2) & 3) * 128 + (s & 127);
    };
    std::stable_sort(order, order + n, [&](uint16_t a, uint16_t b) { return key(a) > key(b); });
    for (const uint16_t s : order) {
        const int e = s >> 7, num = s & 127;
        const uint8_t* a = &d.oam[e * 0x400 + num * 8];
        const uint32_t attr0 = a[0] | (a[1] << 8), attr1 = a[2] | (a[3] << 8);
        const uint32_t sprtype = (attr0 >> 8) & 3;
        if (sprtype == 2) continue;
        const uint32_t sizeparam = (attr0 >> 14) | ((attr1 & 0xC000) >> 12);
        int bw = kSpriteWidth[sizeparam], bh = kSpriteHeight[sizeparam];
        if (sprtype == 3) bw <<= 1, bh <<= 1;
        const int xpos = int(attr1 & 0x1FF) - ((attr1 & 0x100) ? 512 : 0);
        if (xpos <= -bw) continue;
        const float x0 = float(std::max(xpos, 0)), x1 = float(std::min(xpos + bw, 256));
        if (x0 >= x1) continue;
        const float id = float(e * 128 + num);
        std::vector<Composer::Vertex>& out = ((attr0 >> 10) & 3) == 2 ? window : normal;
        const int ypos = int(attr0 & 0xFF);
        for (int base : {ypos, ypos - 256}) {
            const int y0 = std::max(base, 0), y1 = std::min(base + bh, 192);
            if (y0 < y1) rect(out, x0, x1, e, float(y0), float(y1), 0.5f, id);
        }
    }
}

// The BG passes' rectangles: for each BG, its runs of lines drawn with the same program (text; affine; extended and
// large), where the line shows the BG at all.
void bg_quads(const FrameData& d, std::vector<Composer::Vertex> (&out)[3][4]) {
    for (auto& k : out)
        for (auto& v : k) v.clear();
    for (int e = 0; e < 2; e++) {
        for (int bg = 0; bg < 4; bg++) {
            int run_kind = -1, run_start = 0;
            for (int v = 0; v <= 192; v++) {
                int k = -1;
                if (v < 192) {
                    const EngineLine& l = e == 0 ? d.lines.a[v] : d.lines.b[v];
                    const uint32_t dmode = (l.dispcnt >> 16) & (e == 0 ? 3 : 1);
                    if (l.powered && !l.forced_blank && dmode == 1 && (l.layer_enable & (1 << bg))) {
                        const int kind = bg_kind(e, bg, l.dispcnt);
                        if (kind >= 1 && kind <= 4) k = kind == 4 ? 2 : kind - 1;
                    }
                }
                if (k == run_kind) continue;
                if (run_kind >= 0) rect(out[run_kind][bg], 0, 256, e, float(run_start), float(v), 0.5f, float(e * 4 + bg));
                run_kind = k;
                run_start = v;
            }
        }
    }
}

void draw(const std::vector<Composer::Vertex>& v) {
    if (v.empty()) return;
    const char* base = reinterpret_cast<const char*>(v.data());
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Composer::Vertex), base + offsetof(Composer::Vertex, x));
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Composer::Vertex), base + offsetof(Composer::Vertex, px));
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(Composer::Vertex), base + offsetof(Composer::Vertex, id));
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(v.size()));
}

}  // namespace

bool Composer::init(bool flip, bool in_place, bool fast, int extra) {
    extra_ = fast ? extra : 0;
    if (fast) {
        std::string why;
        if (!fast_.init(flip, extra_, dump_prefix_, why, notes_)) {
            fast_.shutdown();
            notes_ += "gpu2d: the fast composition is not to be had (" + why + "): the first way\n";
            extra_ = 0;
            while (glGetError() != GL_NO_ERROR) {}
        }
    }
    const std::string line = kLineCommon;
    program_ = program("merge", line + kMergeBody, kGlslComposeMain, kCgComposeMain, flip, dump_prefix_, error_,
                       notes_);
    if (!program_) return false;
    sprite_program_ = program("sprite", kSpriteBody, kGlslSpriteMain, kCgSpriteMain, flip, dump_prefix_, error_,
                              notes_);
    if (!sprite_program_) return false;
    const char* bg_names[3] = {"bg-text", "bg-affine", "bg-extended"};
    const char* bg_bodies[3] = {kBgText, kBgAffine, kBgExtended};
    for (int k = 0; k < 3; k++) {
        bg_programs_[k] = program(bg_names[k], line + bg_bodies[k] + kBgPixel, kGlslBgMain, kCgBgMain, flip,
                                  dump_prefix_, error_, notes_);
        if (!bg_programs_[k]) return false;
    }
    window_uniform_ = glGetUniformLocation(sprite_program_, "u_window");

    // the block of bytes
    glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
#ifdef __vita__
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kRowTexels, kMemRows, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    nearest();
    // written in place when its layout is linear (as present_gl.cpp's textures)
    if (const SceGxmTexture* g = vglGetGxmTexture(GL_TEXTURE_2D)) {
        const SceGxmTextureType type = sceGxmTextureGetType(g);
        if (type == SCE_GXM_TEXTURE_LINEAR) mem_stride_ = unsigned(kRowBytes);
        else if (type == SCE_GXM_TEXTURE_LINEAR_STRIDED) mem_stride_ = sceGxmTextureGetStride(g);
        if (mem_stride_ && in_place) mem_ = static_cast<uint8_t*>(sceGxmTextureGetData(g));
    }
#else
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, kRowTexels, kMemRows, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, nullptr);
    nearest();
#endif
    if (!mem_) staging_.assign(size_t(kMemRows) * kRowBytes, 0);

    fbo_ = target(color_);
    bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    obj_fbo_ = target(obj_);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    objwin_fbo_ = target(objwin_);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    for (int i = 0; i < 4; i++) {
        bg_fbo_[i] = target(bg_[i]);
        complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete) {
        error_ = "framebuffer incomplete";
        return false;
    }

    // the composition: one rectangle per engine
    screen_quads_.clear();
    rect(screen_quads_, 0, 256, 0, 0, 192, 0.5f, 0.0f);
    rect(screen_quads_, 0, 256, 1, 0, 192, 0.5f, 1.0f);
    if (glGetError() != GL_NO_ERROR) {
        error_ = "GL error while setting up";
        return false;
    }
    return true;
}

void Composer::shutdown() {
    if (fast_.ready()) fast_.shutdown();
    const GLuint fbos[] = {fbo_, obj_fbo_, objwin_fbo_};
    glDeleteFramebuffers(3, fbos);
    glDeleteFramebuffers(4, bg_fbo_);
    const GLuint texs[] = {color_, obj_, objwin_, tex_};
    glDeleteTextures(4, texs);
    glDeleteTextures(4, bg_);
    glDeleteFramebuffers(2, kept_fbo_);
    glDeleteTextures(2, kept_);
    for (Picture* p : {&out_[0], &out_[1], &both_[0], &both_[1]}) {
        glDeleteFramebuffers(1, &p->fbo);
        glDeleteTextures(1, &p->texture);
        *p = Picture{};
    }
    glDeleteFramebuffers(1, &middle_fbo_);
    glDeleteTextures(1, &middle_);
    middle_ = middle_fbo_ = 0, scale_ = last_ = 1;
    for (int i = 0; i < 2; i++) kept_[i] = kept_fbo_[i] = 0, kept_frame_[i] = 0;
    glDeleteProgram(program_);
    glDeleteProgram(sprite_program_);
    for (unsigned& p : bg_programs_) glDeleteProgram(p), p = 0;
    for (int i = 0; i < 4; i++) bg_[i] = bg_fbo_[i] = 0;
    fbo_ = obj_fbo_ = objwin_fbo_ = 0;
    color_ = obj_ = objwin_ = tex_ = program_ = sprite_program_ = 0;
    mem_ = nullptr;
}

void Composer::upload(const FrameData& d) {
    const uint8_t* src = reinterpret_cast<const uint8_t*>(&d);
    if (mem_) {
        // (in place: the GPU must no longer be reading it, which the caller sees to)
        size_t left = sizeof d;
        for (int y = 0; left > 0; y++) {
            const size_t n = std::min(left, size_t(kRowBytes));
            std::memcpy(mem_ + size_t(y) * mem_stride_, src, n);
            src += n;
            left -= n;
        }
        return;
    }
    std::memcpy(staging_.data(), src, sizeof d);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_);
#ifdef __vita__
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kRowTexels, kMemRows, GL_RGBA, GL_UNSIGNED_BYTE, staging_.data());
#else
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kRowTexels, kMemRows, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, staging_.data());
#endif
}

namespace {
void make(unsigned& texture, unsigned& fbo, int width, int height) {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    nearest();
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
}
}  // namespace

// The two screens' 3D (FrameData::captured). What is shown of engine B is the last of A's pictures made for that screen: the one
// captured the frame before, or an older one if that frame was never composed. (It has A's master brightness, not B's: in a fade
// a step behind.)
void Composer::captures(const FrameData& d) {
    if (!d.captured) return;
    const int screen = d.lines.screen_swap[0] ? 1 : 0;
    const int width = 256 + 2 * extra_;
    const unsigned whole = plain() ? color_ : out_[last_ - 1].texture;
    const float a = float(192 * last_) / float(height());  // (engine A's part of it)
    if (!kept_[0])
        for (int i = 0; i < 2; i++) make(kept_[i], kept_fbo_[i], width, 192);
    const FastComposer::Strip keep = {whole, 0.0f, a, 0, 192};
    fast_.copy(&keep, 1, kept_fbo_[screen], width, 192);
    kept_frame_[screen] = d.frame;
    const uint64_t other = kept_frame_[1 - screen];
    if (d.shows_capture && other && other < d.frame && d.frame - other < 60) {
        Picture& both = both_[last_ - 1];
        if (!both.texture) make(both.texture, both.fbo, this->width(), height());
        const FastComposer::Strip strips[2] = {{whole, 0.0f, a, 0, 192 * last_},
                                               {kept_[1 - screen], 0.0f, 1.0f, 192 * last_, height(), 0.0f, 1.0f, width}};
        fast_.copy(strips, 2, both.fbo, this->width(), height());
        shown_both_ = true;
    }
}

bool Composer::set_scale(int scale) {
    if (scale == scale_) return true;
    if (!fast_.ready() || !fast_.set_scale(scale, notes_)) return false;
    scale_ = scale;
    return true;
}

void Composer::compose(const FrameData& d, unsigned tex3d) {
    shown_both_ = false;
    if (fast_.ready() && FastComposer::supports(d)) {
        slow_ = false, last_ = scale_;
        Picture& out = out_[last_ - 1];
        if (!plain() && !out.texture) make(out.texture, out.fbo, width(), height());
        fast_.compose(d, tex3d, plain() ? fbo_ : out.fbo);
        captures(d);
        return;
    }
    slow_ = true, last_ = 1;
    slow_frames_++;
    if ((extra_ || scale_ > 1) && d.gpu3d) {
        if (!middle_) make(middle_, middle_fbo_, 256, 192);
        const float edge = float(extra_) / float(fast_.width());
        const FastComposer::Strip strip = {tex3d, 0.0f, 1.0f, 0, 192, edge, 1.0f - edge};
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        fast_.copy(&strip, 1, middle_fbo_, 256, 192);
        tex3d = middle_;
    }
    upload(d);
    glViewport(0, 0, 256, 384);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);

    // the sprites: OBJLine (back to front: sprite_quads), then OBJWindow
    sprite_quads(d, quads_, window_quads_);
    glUseProgram(sprite_program_);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, obj_fbo_);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUniform1f(window_uniform_, 0.0f);
    draw(quads_);
    glBindFramebuffer(GL_FRAMEBUFFER, objwin_fbo_);
    glClear(GL_COLOR_BUFFER_BIT);
    glUniform1f(window_uniform_, 1.0f);
    draw(window_quads_);

    // the BGs, each into its own picture (they read OBJWindow, for the windows)
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, objwin_);
    glActiveTexture(GL_TEXTURE0);
    bg_quads(d, bg_quads_);
    for (int bg = 0; bg < 4; bg++) {
        glBindFramebuffer(GL_FRAMEBUFFER, bg_fbo_[bg]);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    for (int k = 0; k < 3; k++) {
        glUseProgram(bg_programs_[k]);
        for (int bg = 0; bg < 4; bg++) {
            if (bg_quads_[k][bg].empty()) continue;
            glBindFramebuffer(GL_FRAMEBUFFER, bg_fbo_[bg]);
            draw(bg_quads_[k][bg]);
        }
    }

    // the merge
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, obj_);
    for (int i = 0; i < 4; i++) {
        glActiveTexture(GL_TEXTURE3 + i);
        glBindTexture(GL_TEXTURE_2D, bg_[i]);
    }
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, tex3d);
    glActiveTexture(GL_TEXTURE0);
    draw(screen_quads_);
    glDisableVertexAttribArray(2);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Composer::read(std::vector<uint32_t>& out) {
    out.resize(size_t(width()) * size_t(height()));
    glBindFramebuffer(GL_FRAMEBUFFER, shown_both_ ? both_[last_ - 1].fbo : plain() ? fbo_ : out_[last_ - 1].fbo);
    glReadPixels(0, 0, width(), height(), GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    // RGBA bytes to melonDS's 0xAARRGGBB
    for (uint32_t& p : out) {
        const uint32_t r = p & 0xFF, g = (p >> 8) & 0xFF, b = (p >> 16) & 0xFF;
        p = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

void Composer::read_targets(std::vector<uint8_t>& out) {
    const size_t size = 256 * 384 * 4;
    out.resize(kTargets * size);
    const unsigned fbos[kTargets] = {fbo_, obj_fbo_, objwin_fbo_, bg_fbo_[0], bg_fbo_[1], bg_fbo_[2], bg_fbo_[3]};
    for (int i = 0; i < kTargets; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbos[i]);
        glReadPixels(0, 0, 256, 384, GL_RGBA, GL_UNSIGNED_BYTE, out.data() + i * size);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

Composer::Unsupported Composer::unsupported(const FrameData& d) {
    Unsupported u;
    for (int e = 0; e < 2; e++) {
        for (int v = 0; v < 192; v++) {
            const EngineLine& l = e == 0 ? d.lines.a[v] : d.lines.b[v];
            if (!l.powered || l.forced_blank) continue;
            const uint32_t dmode = (l.dispcnt >> 16) & (e == 0 ? 3 : 1);
            if (dmode == 0) continue;
            if (dmode >= 2) u.display_mode++;
            if ((l.layer_enable & 0x10) && l.obj_mosaic_w) u.obj_mosaic++;
        }
    }
    return u;
}

}  // namespace gpu2d
