// The GPU composition of a frame's 2D (see compose.hpp).
#include "compose.hpp"

#include <GLES3/gl3.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "compose_shader.hpp"

namespace gpu2d {

namespace {

constexpr int kRowBytes = 1024;  // the block of bytes, as a texture: 1024 a row

// Where each field is, for the shader.
std::string defines() {
    std::string s;
    char buf[96];
    auto def = [&](const char* name, size_t value) {
        std::snprintf(buf, sizeof buf, "#define %s %zuu\n", name, value);
        s += buf;
    };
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
    def("O_POWERED", offsetof(ObjLine, powered));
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
    def("L_DISPCNT", offsetof(EngineLine, dispcnt));
    def("L_BGCNT", offsetof(EngineLine, bgcnt));
    def("L_BG_X", offsetof(EngineLine, bg_x));
    def("L_BG_Y", offsetof(EngineLine, bg_y));
    def("L_AFF_X", offsetof(EngineLine, aff_x));
    def("L_AFF_Y", offsetof(EngineLine, aff_y));
    def("L_PA", offsetof(EngineLine, pa));
    def("L_PC", offsetof(EngineLine, pc));
    def("L_OBJ_MOSAIC_W", offsetof(EngineLine, obj_mosaic_w));
    def("L_WIN0", offsetof(EngineLine, win0));
    def("L_WIN1", offsetof(EngineLine, win1));
    def("L_WINCNT", offsetof(EngineLine, wincnt));
    def("L_WIN0_ACTIVE", offsetof(EngineLine, win0_active));
    def("L_WIN1_ACTIVE", offsetof(EngineLine, win1_active));
    def("L_LAYER_ENABLE", offsetof(EngineLine, layer_enable));
    def("L_FORCED_BLANK", offsetof(EngineLine, forced_blank));
    def("L_POWERED", offsetof(EngineLine, powered));
    def("L_BG_MOSAIC_W", offsetof(EngineLine, bg_mosaic_w));
    def("L_BG_MOSAIC_LINE", offsetof(EngineLine, bg_mosaic_line));
    def("L_EVA", offsetof(EngineLine, eva));
    def("L_EVB", offsetof(EngineLine, evb));
    def("L_EVY", offsetof(EngineLine, evy));
    def("L_BLENDCNT", offsetof(EngineLine, blendcnt));
    def("L_MASTER_BRIGHTNESS", offsetof(EngineLine, master_brightness));
    return s;
}

GLuint shader(GLenum type, const std::string& src, std::string& error) {
    const GLuint s = glCreateShader(type);
    const char* p = src.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096] = {};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        error = std::string(type == GL_VERTEX_SHADER ? "vertex" : "fragment") + " shader: " + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint program(const char* vertex, const char* fragment, std::string& error) {
    const std::string head = "#version 300 es\n" + defines() + kComposeCommon;
    const GLuint vs = shader(GL_VERTEX_SHADER, std::string("#version 300 es\n") + vertex, error);
    if (!vs) return 0;
    const GLuint fs = shader(GL_FRAGMENT_SHADER, head + fragment, error);
    if (!fs) return 0;
    const GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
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
    glUniform1i(glGetUniformLocation(p, "u_mem"), 0);
    return p;
}

GLuint target(GLuint tex) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 384, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return fbo;
}

constexpr uint8_t kSpriteWidth[16] = {8, 16, 8, 8, 16, 32, 8, 8, 32, 32, 16, 8, 64, 64, 32, 8};
constexpr uint8_t kSpriteHeight[16] = {8, 8, 16, 8, 16, 8, 32, 8, 32, 16, 32, 8, 64, 32, 64, 8};

// Each sprite's quads (the lines it is on wrap at 256: two quads when it crosses the bottom), as DrawSprites picks
// the sprites of a line: OBJ-window sprites into `window`, the others into `normal`.
void sprite_quads(const FrameData& d, std::vector<Composer::Vertex>& normal, std::vector<Composer::Vertex>& window) {
    normal.clear();
    window.clear();
    for (uint32_t e = 0; e < 2; e++) {
        for (uint32_t num = 0; num < 128; num++) {
            const uint8_t* a = &d.oam[e * 0x400 + num * 8];
            const uint32_t attr0 = a[0] | (a[1] << 8), attr1 = a[2] | (a[3] << 8), attr2 = a[4] | (a[5] << 8);
            const uint32_t sprtype = (attr0 >> 8) & 3;
            if (sprtype == 2) continue;
            const uint32_t sizeparam = (attr0 >> 14) | ((attr1 & 0xC000) >> 12);
            int bw = kSpriteWidth[sizeparam], bh = kSpriteHeight[sizeparam];
            if (sprtype == 3) bw <<= 1, bh <<= 1;
            const int xpos = int(attr1 & 0x1FF) - ((attr1 & 0x100) ? 512 : 0);
            if (xpos <= -bw) continue;
            const float x0 = float(std::max(xpos, 0)), x1 = float(std::min(xpos + bw, 256));
            if (x0 >= x1) continue;
            const float z = (float(((attr2 >> 10) & 3) * 128 + num) + 0.5f) / 512.0f;
            const uint32_t id = e * 128 + num;
            std::vector<Composer::Vertex>& out = ((attr0 >> 10) & 3) == 2 ? window : normal;
            const int ypos = int(attr0 & 0xFF);
            for (int base : {ypos, ypos - 256}) {
                const int y0 = std::max(base, 0), y1 = std::min(base + bh, 192);
                if (y0 >= y1) continue;
                const float r0 = float(int(e) * 192 + y0), r1 = float(int(e) * 192 + y1);
                const Composer::Vertex q[6] = {{x0, r0, z, id}, {x1, r0, z, id}, {x0, r1, z, id},
                                               {x1, r0, z, id}, {x1, r1, z, id}, {x0, r1, z, id}};
                out.insert(out.end(), q, q + 6);
            }
        }
    }
}

}  // namespace

bool Composer::init() {
    program_ = program(kComposeVertex, kComposeFragment, error_);
    if (!program_) return false;
    glUniform1i(glGetUniformLocation(program_, "u_obj"), 1);
    glUniform1i(glGetUniformLocation(program_, "u_objwin"), 2);
    sprite_program_ = program(kSpriteVertex, kSpriteFragment, error_);
    if (!sprite_program_) return false;
    window_uniform_ = glGetUniformLocation(sprite_program_, "u_window");

    tex_rows_ = int((sizeof(FrameData) + kRowBytes - 1) / kRowBytes);
    staging_.assign(size_t(tex_rows_) * kRowBytes, 0);
    glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, kRowBytes, tex_rows_, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, nullptr);

    glGenTextures(1, &color_);
    fbo_ = target(color_);
    bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glGenTextures(1, &obj_);
    obj_fbo_ = target(obj_);
    glGenRenderbuffers(1, &depth_);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, 256, 384);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glGenTextures(1, &objwin_);
    objwin_fbo_ = target(objwin_);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!complete) {
        error_ = "framebuffer incomplete";
        return false;
    }
    glGenVertexArrays(1, &vao_);
    glGenVertexArrays(1, &sprite_vao_);
    glGenBuffers(1, &sprite_vbo_);
    glBindVertexArray(sprite_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, sprite_vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribIPointer(1, 1, GL_UNSIGNED_INT, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, id)));
    glBindVertexArray(0);
    if (glGetError() != GL_NO_ERROR) {
        error_ = "GL error while setting up";
        return false;
    }
    return true;
}

void Composer::shutdown() {
    const GLuint vaos[] = {vao_, sprite_vao_};
    glDeleteVertexArrays(2, vaos);
    glDeleteBuffers(1, &sprite_vbo_);
    const GLuint fbos[] = {fbo_, obj_fbo_, objwin_fbo_};
    glDeleteFramebuffers(3, fbos);
    glDeleteRenderbuffers(1, &depth_);
    const GLuint texs[] = {color_, obj_, objwin_, tex_};
    glDeleteTextures(4, texs);
    glDeleteProgram(program_);
    glDeleteProgram(sprite_program_);
    vao_ = sprite_vao_ = sprite_vbo_ = fbo_ = obj_fbo_ = objwin_fbo_ = depth_ = 0;
    color_ = obj_ = objwin_ = tex_ = program_ = sprite_program_ = 0;
}

void Composer::compose(const FrameData& d) {
    std::memcpy(staging_.data(), &d, sizeof d);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kRowBytes, tex_rows_, GL_RED_INTEGER, GL_UNSIGNED_BYTE, staging_.data());
    glViewport(0, 0, 256, 384);

    // the sprites: OBJLine (with the depth test), then OBJWindow
    sprite_quads(d, quads_, window_quads_);
    glUseProgram(sprite_program_);
    glBindVertexArray(sprite_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, sprite_vbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, obj_fbo_);
    glClearColor(0, 0, 0, 0);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (!quads_.empty()) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glUniform1ui(window_uniform_, 0);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(quads_.size() * sizeof(Vertex)), quads_.data(), GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(quads_.size()));
        glDisable(GL_DEPTH_TEST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, objwin_fbo_);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!window_quads_.empty()) {
        glUniform1ui(window_uniform_, 1);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(window_quads_.size() * sizeof(Vertex)), window_quads_.data(),
                     GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(window_quads_.size()));
    }

    // the composition
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, obj_);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, objwin_);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Composer::read(std::vector<uint32_t>& out) {
    out.resize(256 * 384);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 256, 384, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    // RGBA bytes to melonDS's 0xAARRGGBB
    for (uint32_t& p : out) {
        const uint32_t r = p & 0xFF, g = (p >> 8) & 0xFF, b = (p >> 16) & 0xFF;
        p = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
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
