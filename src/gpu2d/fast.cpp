#include "fast.hpp"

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

#include "compose.hpp"
#include "fast_shader.hpp"

#ifdef __vita__
#include "shader_cache.hpp"
#endif

namespace gpu2d {

namespace {

GLuint shader(bool vertex, const std::string& src) {
#ifdef __vita__
    const GLuint s = shader_cache::get(vertex, src);
    return s;
#else
    const GLuint s = glCreateShader(vertex ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
    const char* p = src.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (ok) return s;
    char log[2048] = {};
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    std::fprintf(stderr, "gpu2d fast shader: %s\n", log);
    glDeleteShader(s);
    return 0;
#endif
}

GLuint program(const char* name, const char* defines, const char* body, bool merge, const std::string& dump_prefix,
               std::string& error, std::string& notes) {
    const auto t0 = std::chrono::steady_clock::now();
#ifdef __vita__
    const std::string vertex = merge ? std::string(defines) + kMergeCgVertex : std::string(kFastCgVertex),
                      fragment = std::string(defines) + kFastCgPrelude + body + (merge ? kMergeCgMain : kFastCgMain);
#else
    const std::string vertex = merge ? std::string("#version 300 es\n") + defines + kMergeGlslVertex : std::string(kFastGlslVertex),
                      fragment = std::string(kFastGlslPrelude) + defines + body + (merge ? kMergeGlslMain : kFastGlslMain);
#endif
    const GLuint vs = shader(true, vertex), fs = vs ? shader(false, fragment) : 0;
    if (!vs || !fs) {
        error = std::string("program ") + name + " did not compile";
        if (!dump_prefix.empty())
            if (std::FILE* f = std::fopen((dump_prefix + name + ".txt").c_str(), "w")) {
                std::fputs((vs ? fragment : vertex).c_str(), f);
                std::fclose(f);
            }
        return 0;
    }
    const GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "a_pos");
    glBindAttribLocation(p, 1, "a_uv");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        error = std::string("program ") + name + " did not link";
        glDeleteProgram(p);
        return 0;
    }
    glUseProgram(p);
    static const char* const samplers[] = {"u_l0", "u_l1", "u_l2", "u_l3", "u_sprites"};
    for (int i = 0; i < 5; i++) glUniform1i(glGetUniformLocation(p, samplers[i]), i);
    char buf[96];
    std::snprintf(buf, sizeof buf, "gpu2d: program %s: %.1f s\n", name,
                  std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    notes += buf;
    return p;
}

void filter(int wrap) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

// (no glPixelStorei: rows are whole words, as GL takes them unasked, and vitaGL knows only GL_UNPACK_ROW_LENGTH: any
// other name is an error)
void image(int w, int h, const void* pixels) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

uint32_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }

// The line's display mode, as melonDS's DrawScanlineA/B take it.
uint32_t display_mode(int e, const EngineLine& l) { return (l.dispcnt >> 16) & (e == 0 ? 3 : 1); }
bool shows_layers(int e, const EngineLine& l) { return l.powered && !l.forced_blank && display_mode(e, l) == 1; }

}  // namespace

bool FastComposer::init(bool flip, int extra, const std::string& dump_prefix, std::string& error, std::string& notes) {
    if (flip) {
        error = "not with gpu2d_flip";
        return false;
    }
    extra_ = extra, width_ = 256 + 2 * extra;
    copy_ = program("fast-copy", "#define CLIP 0\n", kFastCopyBody, false, dump_prefix, error, notes);
    if (copy_) clip_ = program("fast-clip", "#define CLIP 1\n", kFastCopyBody, false, dump_prefix, error, notes);
    if (!clip_) return false;
    Merge merges[2];
    for (int one = 0; one < 2; one++) {
        Merge& m = merges[one];
        m.program = one ? program("fast-merge-one", "#define ONE 1\n", kFastMergeBody, true, dump_prefix, error, notes)
                        : program("fast-merge", "#define ONE 0\n", kFastMergeBody, true, dump_prefix, error, notes);
        if (!m.program) {
            if (!one) return false;
            notes += "gpu2d: " + error + ": every layer looked at everywhere\n";
            error.clear();
            while (glGetError() != GL_NO_ERROR) {}
            break;
        }
        auto at = [&](const char* name) { return glGetUniformLocation(m.program, name); };
        m.u_tall = at("u_tall"), m.u_on = at("u_on"), m.u_ord = at("u_ord"), m.u_t1 = at("u_t1"), m.u_t2 = at("u_t2"), m.u_is3d = at("u_is3d");
        m.u_obj = at("u_obj"), m.u_back = at("u_back"), m.u_backt = at("u_backt"), m.u_fx = at("u_fx"), m.u_ev = at("u_ev");
        m.u_master = at("u_master");
    }

    for (int i = 0; i < 4; i++) {
        glGenTextures(1, &bg_[i]);
        glBindTexture(GL_TEXTURE_2D, bg_[i]);
        image(width_, 384, nullptr);
        filter(GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &bg_fbo_[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, bg_fbo_[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bg_[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            error = "fast framebuffer incomplete";
            return false;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    obj_pixels_.assign(size_t(width_) * 384, 0);
    glGenTextures(1, &obj_);
    glBindTexture(GL_TEXTURE_2D, obj_);
    image(width_, 384, obj_pixels_.data());
    filter(GL_CLAMP_TO_EDGE);
    glGenTextures(1, &out3d_);
    glBindTexture(GL_TEXTURE_2D, out3d_);
    image(256, 192, nullptr);
    filter(GL_CLAMP_TO_EDGE);
    if (const GLenum code = glGetError(); code != GL_NO_ERROR) {
        char buf[80];
        std::snprintf(buf, sizeof buf, "GL error 0x%x while setting up the fast composition", unsigned(code));
        error = buf;
        return false;
    }
    for (auto& e : no_sprites_) std::fill(std::begin(e), std::end(e), true);
    merges_[0] = merges[0], merges_[1] = merges[1];
    return true;
}

bool FastComposer::set_scale(int scale, std::string& notes) {
    if (scale != 1 && scale != 2) return false;
    if (scale == 2 && !fine_) {
        while (glGetError() != GL_NO_ERROR) {}
        glGenTextures(1, &fine_);
        glBindTexture(GL_TEXTURE_2D, fine_);
        image(width_ * 2, 384 * 2, nullptr);
        filter(GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &fine_fbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, fine_fbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fine_, 0);
        const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (!ok) {
            notes += "gpu2d: no room for a finer picture\n";
            glDeleteFramebuffers(1, &fine_fbo_);
            glDeleteTextures(1, &fine_);
            fine_ = fine_fbo_ = 0;
            return false;
        }
    }
    scale_ = scale;
    return true;
}

void FastComposer::shutdown() {
    glDeleteFramebuffers(1, &fine_fbo_);
    glDeleteTextures(1, &fine_);
    fine_ = fine_fbo_ = 0, scale_ = 1;
    for (Picture& p : pictures_) glDeleteTextures(1, &p.texture);
    pictures_.clear();
    glDeleteFramebuffers(4, bg_fbo_);
    glDeleteTextures(4, bg_);
    glDeleteTextures(1, &obj_);
    glDeleteTextures(1, &out3d_);
    for (unsigned* p : {&copy_, &clip_, &merges_[0].program, &merges_[1].program}) {
        if (*p) glDeleteProgram(*p);
        *p = 0;
    }
}

bool FastComposer::supports(const FrameData& d) {
    for (int e = 0; e < 2; e++) {
        for (int v = 0; v < 192; v++) {
            const EngineLine& l = e == 0 ? d.lines.a[v] : d.lines.b[v];
            if (display_mode(e, l) >= 2) return false;
            if (!shows_layers(e, l)) continue;
            if (l.dispcnt & 0x8000) return false;  // the OBJ window
            if (l.bg_mosaic_w || l.bg_mosaic_h)
                for (int bg = 0; bg < 4; bg++)
                    if ((l.layer_enable & (1 << bg)) && (l.bgcnt[bg] & 0x40) && bg_kind(e, bg, l.dispcnt) != 5)
                        return false;
        }
    }
    return true;
}

// A BG's picture as a texture, drawn again if its VRAM, or a colour it uses, changed.
const FastComposer::Picture& FastComposer::picture(const FrameData& d, const BgSource& s) {
    const uint32_t vram = d.version[s.engine == 0 ? kBgA : kBgB];
    const uint32_t ext = s.ext_palette ? d.version[s.engine == 0 ? kBgExtA : kBgExtB] : 0;
    const uint8_t* pal = d.palette + s.engine * 0x400;
    Picture* p = nullptr;
    for (Picture& c : pictures_)
        if (c.source == s) p = &c;
    if (p && p->vram == vram && p->ext == ext) {
        bool same = true;
        for (int r = 0; r < 16 && same; r++)
            if (p->rows & (1u << r)) same = std::memcmp(p->palette + r * 32, pal + r * 32, 32) == 0;
        if (same) {
            p->used = stats_.frames;
            return *p;
        }
    }
    if (!p) {
        // a new one, or in place of the one not wanted for longest (never one of this frame's)
        if (pictures_.size() >= 12)
            for (Picture& c : pictures_)
                if (c.used < stats_.frames && (!p || c.used < p->used)) p = &c;
        if (!p) {
            pictures_.emplace_back();
            p = &pictures_.back();
            glGenTextures(1, &p->texture);
        }
    }
    draw_bg(d, s, pixels_, p->rows);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, p->texture);
    image(s.width, s.height, pixels_.data());
    filter(GL_REPEAT);
    p->source = s;
    p->vram = vram;
    p->ext = ext;
    std::memcpy(p->palette, pal, sizeof p->palette);
    p->used = stats_.frames;
    stats_.bgs_drawn++;
    p->blank.assign(s.height, 1);
    for (size_t y = 0; y < s.height; y++)
        for (size_t x = 0; x < s.width && p->blank[y]; x++) p->blank[y] = !(pixels_[y * s.width + x] >> 24);
    return *p;
}

void FastComposer::sprites(const FrameData& d) {
    bool changed = false;
    for (int e = 0; e < engines_; e++) {
        Sprites& h = held_[e];
        const uint32_t vram = d.version[e == 0 ? kObjA : kObjB], ext = d.version[e == 0 ? kObjExtA : kObjExtB];
        const uint8_t *oam = d.oam + e * 0x400, *pal = d.palette + e * 0x400 + 0x200;
        const ObjLine* lines = e == 0 ? d.lines.obj_a : d.lines.obj_b;
        uint8_t mosaic[192];
        for (int v = 0; v < 192; v++) mosaic[v] = (e == 0 ? d.lines.a : d.lines.b)[v].obj_mosaic_w;
        if (h.drawn && h.vram == vram && h.ext == ext && !std::memcmp(h.oam, oam, sizeof h.oam) &&
            !std::memcmp(h.palette, pal, sizeof h.palette) && !std::memcmp(h.mosaic, mosaic, sizeof mosaic) && h.wide == d.wide &&
            (e || !d.wide || !std::memcmp(h.hud.dx, d.hud.dx, sizeof h.hud.dx))) {
            bool same = true;  // (the line sprite mosaic holds counts only with mosaic: any sprite's)
            bool any_mosaic = false;
            for (int i = 0; i < 128; i++) any_mosaic |= (oam[i * 8 + 1] & 0x10) != 0;
            for (int v = 0; v < 192 && same; v++)
                same = h.lines[v].dispcnt == lines[v].dispcnt && h.lines[v].enable == lines[v].enable &&
                       h.lines[v].powered == lines[v].powered &&
                       (!any_mosaic || h.lines[v].mosaic_line == lines[v].mosaic_line);
            if (same) continue;
        }
        h.drawn = true;
        h.vram = vram;
        h.ext = ext;
        std::memcpy(h.oam, oam, sizeof h.oam);
        std::memcpy(h.palette, pal, sizeof h.palette);
        std::memcpy(h.mosaic, mosaic, sizeof mosaic);
        std::memcpy(h.lines, lines, sizeof h.lines);
        h.wide = d.wide;
        h.hud = d.hud;
        uint32_t* const px = obj_pixels_.data() + e * width_ * 192;
        draw_sprites(d, e, px, extra_);
        for (int y = 0; y < 192; y++) no_sprites_[e][y] = std::all_of(px + y * width_, px + (y + 1) * width_, [](uint32_t c) { return !(c >> 24); });
        stats_.sprites_drawn++;
        changed = true;
    }
    if (!changed) return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, obj_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width_, 384, GL_RGBA, GL_UNSIGNED_BYTE, obj_pixels_.data());
}

// Each BG on its layer: rectangles of lines placed alike (an affine BG's, a line each).
void FastComposer::backgrounds(const FrameData& d, unsigned tex3d) {
    struct Piece {
        unsigned program, texture;
        size_t first, count;
    };
    std::vector<Piece> pieces;
    std::memset(blank_, 0, sizeof blank_);
    direct_ = d.gpu3d && !d.render3d_abort && !(d.render3d_xpos & 0x1FF) ? tex3d : 0;
    for (int bg = 0; bg < 4; bg++) {
        bool any = false;  // (else its picture is nowhere looked at)
        verts_.clear();
        pieces.clear();
        // pixels x0-x1 (of the DS's 256) of lines y0-y1, and the texture's coordinates at its left top, right top and left bottom edges
        auto rect = [&](unsigned prog, unsigned tex, int e, float x0, float x1, float y0, float y1, float u0, float v0,
                        float u1, float v1, float v2) {
            auto v = [&](float x, float y, float tu, float tv) {
                verts_.push_back({(x + float(extra_)) / (0.5f * float(width_)) - 1.0f, (float(e * 192) + y) / 192.0f - 1.0f, tu, tv});
            };
            if (pieces.empty() || pieces.back().program != prog || pieces.back().texture != tex)
                pieces.push_back({prog, tex, verts_.size(), 0});
            const float dv = v2 - v0;
            v(x0, y0, u0, v0), v(x1, y0, u1, v1), v(x0, y1, u0, v2);
            v(x1, y0, u1, v1), v(x1, y1, u1, v1 + dv), v(x0, y1, u0, v2);
            pieces.back().count += 6;
        };
        for (int e = 0; e < engines_; e++) {
            const EngineLine* lines = e == 0 ? d.lines.a : d.lines.b;
            for (int y = 0; y < 192;) {
                const EngineLine& l = lines[y];
                const int kind = shows_layers(e, l) && (l.layer_enable & (1 << bg)) ? bg_kind(e, bg, l.dispcnt) : 0;
                int end = y + 1;
                if (kind == 0) {
                    y = end;
                    continue;
                }
                auto same_kind = [&](const EngineLine& o) {
                    return shows_layers(e, o) && (o.layer_enable & (1 << bg)) && bg_kind(e, bg, o.dispcnt) == kind;
                };
                if (kind == 5) {
                    while (end < 192 && same_kind(lines[end])) end++;
                    if (e == 0 && direct_) {
                        y = end;
                        continue;
                    }
                    any = true;
                    if (!(d.gpu3d && d.render3d_abort)) {
                        // (out3d comes with the 3D's X scroll applied; the GPU's picture not: 0-255 moves the line
                        // left, 256-511 right)
                        const int xpos = d.gpu3d ? int(d.render3d_xpos & 0x1FF) : 0;
                        const int left = (xpos & 0x100) ? 512 - xpos : 0, from = (xpos & 0x100) ? 0 : xpos;
                        const int all = d.gpu3d ? width_ : 256, at = d.gpu3d ? -extra_ : 0;
                        const int width = all - std::max(left, from);
                        if (width > 0)
                            rect(copy_, d.gpu3d ? tex3d : out3d_, e, float(at + left), float(at + left + width), float(y),
                                 float(end), from / float(all), y / 192.0f, (from + width) / float(all), y / 192.0f,
                                 end / 192.0f);
                    }
                } else if (kind == 1) {
                    const BgSource s = bg_source(e, bg, kind, l);
                    while (end < 192 && same_kind(lines[end]) && lines[end].bg_x[bg] == l.bg_x[bg] &&
                           lines[end].bg_y[bg] == l.bg_y[bg] && bg_source(e, bg, kind, lines[end]) == s)
                        end++;
                    const Picture& p = picture(d, s);
                    bool shows = false;
                    for (int i = y; i < end; i++) {
                        blank_[e][bg][i] = p.blank[(l.bg_y[bg] + i) & (s.height - 1)];
                        shows |= !blank_[e][bg][i];
                    }
                    if (!shows) {
                        y = end;
                        continue;
                    }
                    any = true;
                    const unsigned tex = p.texture;
                    const float w = s.width, h = s.height;
                    const float u = float(l.bg_x[bg] & (s.width - 1)), v = float((l.bg_y[bg] + y) & (s.height - 1));
                    rect(copy_, tex, e, 0, 256, float(y), float(end), u / w, v / h, (u + 256) / w, v / h,
                         (v + float(end - y)) / h);
                    if (e == 0 && d.wide) {
                        // (in the margins what it has at its edge: nothing beside a message, the pause's dark lines beside them)
                        for (const int side : {0, 1}) {
                            const float at = side ? 256.0f : float(-extra_), tu = (u + (side ? 255.5f : 0.5f)) / w;
                            rect(copy_, tex, e, at, at + float(extra_), float(y), float(end), tu, v / h, tu, v / h,
                                 (v + float(end - y)) / h);
                        }
                    }
                } else {
                    const BgSource s = bg_source(e, bg, kind, l);
                    const int i = bg - 2;
                    any = true;
                    const bool wraps = l.bgcnt[bg] & 0x2000;
                    const int w8 = s.width << 8, h8 = s.height << 8;
                    int32_t fx = l.aff_x[i], fy = l.aff_y[i];
                    if (wraps) fx &= w8 - 1, fy &= h8 - 1;
                    // (the texel of pixel x is floor((fx + x * pa) / 256): at the pixel's centre, x + 0.5, half a step
                    // back; and half a 256th on, not to sit on the texel's very edge)
                    const float u0 = (float(fx) - 0.5f * l.pa[i] + 0.5f) / float(w8);
                    const float v0 = (float(fy) - 0.5f * l.pc[i] + 0.5f) / float(h8);
                    rect(wraps ? copy_ : clip_, picture(d, s).texture, e, 0, 256, float(y), float(end), u0, v0,
                         u0 + 256.0f * l.pa[i] / float(w8), v0 + 256.0f * l.pc[i] / float(h8), v0);
                }
                y = end;
            }
        }
        if (!any) continue;
        const bool fine = bg == 0 && scale_ > 1;
        glBindFramebuffer(GL_FRAMEBUFFER, fine ? fine_fbo_ : bg_fbo_[bg]);
        glViewport(0, 0, fine ? width_ * scale_ : width_, fine ? 384 * scale_ : 384);
        glClear(GL_COLOR_BUFFER_BIT);
        if (verts_.empty()) continue;
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &verts_[0].x);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &verts_[0].u);
        for (const Piece& p : pieces) {
            glUseProgram(p.program);
            glBindTexture(GL_TEXTURE_2D, p.texture);
            glDrawArrays(GL_TRIANGLES, GLint(p.first), GLsizei(p.count));
            stats_.rectangles += p.count / 6, stats_.draws++;
        }
    }
}

namespace {

// What the merge shader is told over a rectangle (its uniforms), and the layers in the order it takes them.
struct State {
    float on[4], ord[4], t1[4], t2[4], is3d[4], obj[4], back[4], backt[2], fx[4], ev[2], master[2];
    float layer[4];  // the BG of each slot, top first
};

// GPU2D::CalculateWindowMask, for a pixel (see compose_shader.hpp's window_in).
bool window_in(int x, const uint8_t* coords, uint8_t act) {
    const int x1 = coords[0], x2 = coords[1];
    const bool off = x2 <= x, on = x1 <= x && x1 != x2;
    int h = act & 2;
    if (off && on) h = x1 > x2 ? 2 : 0;
    else if (off) h = 0;
    else if (on) h = 2;
    return ((act & 1) | h) == 3;
}
uint8_t window_mask(const EngineLine& l, int x) {
    if ((l.dispcnt & 0x2000) && window_in(x, l.win0, l.win0_active)) return l.wincnt[0];
    if ((l.dispcnt & 0x4000) && window_in(x, l.win1, l.win1_active)) return l.wincnt[1];
    return (l.dispcnt & 0x6000) ? l.wincnt[2] : 0xFF;
}

// The line's state where the window mask is `mask`.
State state(const FrameData& d, int e, const EngineLine& l, bool screens_on, uint8_t mask) {
    State s;
    std::memset(&s, 0, sizeof s);
    s.master[0] = 16;
    s.fx[0] = 16;
    for (int i = 0; i < 4; i++) s.layer[i] = float(i);
    auto back = [&](uint32_t c) {
        for (int i = 0; i < 3; i++) s.back[i] = float((c >> (8 * i)) & 0x3F);
    };
    if (!screens_on) return s;  // black
    const uint32_t mode = display_mode(e, l);
    if (mode == 0) {
        back(0x3F3F3F);
        return s;
    }
    const uint32_t factor = std::min<uint32_t>(l.master_brightness & 0x1F, 16), up = l.master_brightness >> 14;
    if (up == 1) s.master[0] = float(16 - factor), s.master[1] = float(63 * factor);
    else if (up == 2) s.master[0] = float(16 - factor);
    if (!l.powered || l.forced_blank) {
        back(!l.powered && e == 0 ? 0 : 0x3F3F3F);
        return s;
    }
    back(color6(rd16(d.palette + e * 0x400)));

    const uint32_t bld = l.blendcnt;
    const bool effects = mask & 0x20;
    const uint32_t first = effects ? bld : 0, effect = (bld >> 6) & 3;
    int order[4] = {0, 1, 2, 3};
    auto place = [&](int bg) { return int(l.bgcnt[bg] & 3) * 5 + 1 + bg; };
    std::sort(order, order + 4, [&](int a, int b) { return place(a) < place(b); });
    for (int i = 0; i < 4; i++) {
        const int bg = order[i], kind = bg_kind(e, bg, l.dispcnt);
        s.layer[i] = float(bg);
        s.on[i] = (l.layer_enable & mask & (1 << bg)) && kind ? 1 : 0;
        s.ord[i] = float(place(bg));
        s.t1[i] = effect ? float((first >> bg) & 1) : 0;
        s.t2[i] = float((bld >> (8 + bg)) & 1);
        s.is3d[i] = kind == 5 ? 1 : 0;
    }
    s.obj[0] = (l.layer_enable & mask & 0x10) ? 1 : 0;
    s.obj[1] = effect ? float((first >> 4) & 1) : 0;
    s.obj[2] = float((bld >> 12) & 1);
    s.backt[0] = effect ? float((first >> 5) & 1) : 0;
    s.backt[1] = float((bld >> 13) & 1);
    s.ev[0] = l.eva;
    s.ev[1] = l.evb;
    if (effect == 1) s.fx[0] = l.eva, s.fx[1] = l.evb, s.fx[2] = 1;
    else if (effect == 2) s.fx[0] = 16.0f - l.evy, s.fx[1] = l.evy, s.fx[3] = 1;
    else if (effect == 3) s.fx[0] = 16.0f - l.evy;
    return s;
}

}  // namespace

void FastComposer::merge(const FrameData& d, unsigned fbo) {
    struct Span {
        int x0, x1;
        State s;
    };
    struct Piece {
        State s;
        int engine;
        size_t first, count;
    };
    std::vector<Span> now, last;
    std::vector<Piece> pieces;
    verts_.clear();
    for (int e = 0; e < engines_; e++) {
        const EngineLine* lines = e == 0 ? d.lines.a : d.lines.b;
        int start = 0;
        last.clear();
        for (int y = 0; y <= 192; y++) {
            now.clear();
            if (y < 192) {
                // the line, cut where its windows begin and end
                EngineLine l = lines[y];
                if (e == 0 && d.wide) {
                    // (a window about as wide as the DS's screen, a scene's black bars above and below, is as wide as the picture)
                    for (uint8_t* w : {l.win0, l.win1})
                        if (w[0] <= 16 && w[1] >= 240) w[0] = 0, w[1] = 255;
                }
                int cuts[6] = {0, 256};
                int n = 2;
                if (l.dispcnt & 0x2000) cuts[n++] = l.win0[0], cuts[n++] = l.win0[1];
                if (l.dispcnt & 0x4000) cuts[n++] = l.win1[0], cuts[n++] = l.win1[1];
                std::sort(cuts, cuts + n);
                int mask = -1;
                for (int i = 0; i + 1 < n; i++) {
                    if (cuts[i] == cuts[i + 1]) continue;
                    const int m = window_mask(l, cuts[i]);
                    if (m == mask) {
                        now.back().x1 = cuts[i + 1];
                        continue;
                    }
                    mask = m;
                    State s = state(d, e, l, d.lines.screens_on[y] != 0, uint8_t(m));
                    // what has nothing on this line is not shown there: where one layer at most is left, the lighter shader does
                    for (int k = 0; k < 4; k++)
                        if (blank_[e][int(s.layer[k])][y]) s.on[k] = 0;
                    if (no_sprites_[e][y]) s.obj[0] = 0;
                    now.push_back({cuts[i], cuts[i + 1], s});
                }
            }
            if (y > 0 && y < 192 && now.size() == last.size() &&
                std::memcmp(now.data(), last.data(), now.size() * sizeof(Span)) == 0)
                continue;
            for (const Span& s : last) {
                if (pieces.empty() || pieces.back().engine != e || std::memcmp(&pieces.back().s, &s.s, sizeof(State)) != 0)
                    pieces.push_back({s.s, e, verts_.size(), 0});
                auto v = [&](int x, int line) {
                    x = x <= 0 ? 0 : x >= (e == 0 && d.wide ? 255 : 256) ? width_ : x + extra_;
                    const float u = x / float(width_), t = float(e * 192 + line) / 384.0f;
                    // (where it goes: engine A's lines finer, B's under them)
                    const float px = e == 0 ? u : u / float(scale_);
                    const float py = float(e == 0 ? line * scale_ : 192 * scale_ + line) / float(out_height());
                    verts_.push_back({px * 2.0f - 1.0f, py * 2.0f - 1.0f, u, t});
                };
                v(s.x0, start), v(s.x1, start), v(s.x0, y), v(s.x1, start), v(s.x1, y), v(s.x0, y);
                pieces.back().count += 6;
            }
            start = y;
            last.swap(now);
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, out_width(), out_height());
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, obj_);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &verts_[0].x);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &verts_[0].u);
    unsigned bound[4] = {};
    const Merge* in_use = nullptr;
    for (Piece& p : pieces) {
        State& s = p.s;
        int shown = 0, only = 0;
        for (int i = 0; i < 4; i++)
            if (s.on[i] > 0) shown++, only = i;
        const bool one = merges_[1].program && shown <= 1 && s.obj[0] == 0;
        if (one && only)
            for (float* f : {s.on, s.ord, s.t1, s.t2, s.is3d, s.layer}) std::swap(f[0], f[only]);
        float tall[4];
        for (int i = 0; i < (one ? 1 : 4); i++) {
            const int bg = int(s.layer[i]);
            const bool direct = direct_ && p.engine == 0 && s.is3d[i] > 0;
            tall[i] = direct ? 2 : 1;
            const unsigned t = direct ? direct_ : bg == 0 && scale_ > 1 ? fine_ : bg_[bg];
            if (bound[i] == t) continue;
            bound[i] = t;
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, t);
        }
        if (one) tall[1] = tall[2] = tall[3] = 1;
        const Merge& m = merges_[one];
        if (&m != in_use) glUseProgram(m.program), in_use = &m;
        glUniform4fv(m.u_tall, 1, tall);
        glUniform4fv(m.u_on, 1, s.on);
        glUniform4fv(m.u_t1, 1, s.t1);
        glUniform4fv(m.u_t2, 1, s.t2);
        glUniform4fv(m.u_is3d, 1, s.is3d);
        glUniform4fv(m.u_back, 1, s.back);
        glUniform2fv(m.u_backt, 1, s.backt);
        glUniform4fv(m.u_fx, 1, s.fx);
        glUniform2fv(m.u_master, 1, s.master);
        if (!one) {
            glUniform4fv(m.u_ord, 1, s.ord);
            glUniform4fv(m.u_obj, 1, s.obj);
            glUniform2fv(m.u_ev, 1, s.ev);
        }
        if (one) stats_.light += p.count / 6;
        glDrawArrays(GL_TRIANGLES, GLint(p.first), GLsizei(p.count));
        stats_.rectangles += p.count / 6, stats_.draws++;
    }
    glActiveTexture(GL_TEXTURE0);
}

void FastComposer::copy(const Strip* strips, int count, unsigned fbo, int width, int height) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, width, height);
    glUseProgram(copy_);
    glActiveTexture(GL_TEXTURE0);
    verts_.clear();
    for (int i = 0; i < count; i++) {
        const Strip& s = strips[i];
        const float t = 2.0f * s.y0 / height - 1.0f, b = 2.0f * s.y1 / height - 1.0f;
        const float r = s.x1 ? 2.0f * s.x1 / width - 1.0f : 1.0f;
        const Vertex q[6] = {{-1, t, s.u0, s.v0}, {r, t, s.u1, s.v0}, {-1, b, s.u0, s.v1},
                             {r, t, s.u1, s.v0},  {r, b, s.u1, s.v1}, {-1, b, s.u0, s.v1}};
        verts_.insert(verts_.end(), q, q + 6);
    }
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &verts_[0].x);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), &verts_[0].u);
    for (int i = 0; i < count; i++) {
        glBindTexture(GL_TEXTURE_2D, strips[i].texture);
        glDrawArrays(GL_TRIANGLES, i * 6, 6);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void FastComposer::compose(const FrameData& d, unsigned tex3d, unsigned fbo) {
    stats_.frames++;
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glClearColor(0, 0, 0, 0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    const auto t0 = std::chrono::steady_clock::now();
    sprites(d);
    if (!d.gpu3d) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, out3d_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 192, GL_RGBA, GL_UNSIGNED_BYTE, d.out3d);
    }
    glActiveTexture(GL_TEXTURE0);
    backgrounds(d, tex3d);
    stats_.layers_us += uint64_t(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    merge(d, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace gpu2d
