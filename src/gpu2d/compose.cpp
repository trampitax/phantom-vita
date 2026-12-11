// The GPU composition of a frame's 2D (see compose.hpp).
#include "compose.hpp"

#include <GLES3/gl3.h>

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
    def("SZ_LINE", sizeof(EngineLine));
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

}  // namespace

bool Composer::init() {
    const std::string head = "#version 300 es\n";
    const GLuint vs = shader(GL_VERTEX_SHADER, head + kComposeVertex, error_);
    if (!vs) return false;
    const GLuint fs = shader(GL_FRAGMENT_SHADER, head + defines() + kComposeFragment, error_);
    if (!fs) return false;
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096] = {};
        glGetProgramInfoLog(program_, sizeof log, nullptr, log);
        error_ = std::string("link: ") + log;
        return false;
    }
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "u_mem"), 0);

    tex_rows_ = int((sizeof(FrameData) + kRowBytes - 1) / kRowBytes);
    staging_.assign(size_t(tex_rows_) * kRowBytes, 0);
    glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, kRowBytes, tex_rows_, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, nullptr);

    glGenTextures(1, &color_);
    glBindTexture(GL_TEXTURE_2D, color_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 384, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        error_ = "framebuffer incomplete";
        return false;
    }
    glGenVertexArrays(1, &vao_);
    if (glGetError() != GL_NO_ERROR) {
        error_ = "GL error while setting up";
        return false;
    }
    return true;
}

void Composer::shutdown() {
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (fbo_) glDeleteFramebuffers(1, &fbo_);
    if (color_) glDeleteTextures(1, &color_);
    if (tex_) glDeleteTextures(1, &tex_);
    if (program_) glDeleteProgram(program_);
    vao_ = fbo_ = color_ = tex_ = program_ = 0;
}

void Composer::compose(const FrameData& d) {
    std::memcpy(staging_.data(), &d, sizeof d);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kRowBytes, tex_rows_, GL_RED_INTEGER, GL_UNSIGNED_BYTE, staging_.data());
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, 256, 384);
    glUseProgram(program_);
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
            if (l.layer_enable & 0x10) u.sprites++;
            if (l.dispcnt & 0x8000) u.obj_window++;
            const uint32_t mode = l.dispcnt & 7;
            bool other = false;
            for (int bg = 2; bg < 4; bg++) {
                if (!(l.layer_enable & (1 << bg))) continue;
                if (bg == 3 && mode >= 1 && mode <= 5) other = true;
                if (bg == 2 && (mode == 2 || mode == 4 || mode == 5 || mode == 6)) other = true;
            }
            if (other) u.bg_modes++;
        }
    }
    return u;
}

}  // namespace gpu2d
