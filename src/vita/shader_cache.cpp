#include "shader_cache.hpp"

#include <vitaGL.h>
#include <vitashark.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace shader_cache {

namespace {

namespace fs = std::filesystem;

constexpr const char* kFolder = "ux0:data/phantom-vita/shaders";
constexpr const char* kTrying = "ux0:data/phantom-vita/shaders/trying";
constexpr uint32_t kMagic = 0x31485350;  // "PSH1"; to be changed if vitaGL's own form of a compiled shader does
constexpr size_t kMost = 1024 * 1024;    // (vglGetShaderBinary does not look at the room it is given)

struct Head {
    uint32_t magic, size;
    uint64_t source, data;  // hashes
};

std::atomic<bool> g_compiling{false};
bool g_looked = false, g_trying = false;
int g_taken = 0, g_compiled = 0;

uint64_t hash(const void* data, size_t size) {  // (FNV-1a)
    uint64_t h = 0xCBF29CE484222325u;
    for (size_t i = 0; i < size; i++) h = (h ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001B3u;
    return h;
}

void compiler_says(const char* msg, shark_log_level level, int line) {
    const char* what = level == SHARK_LOG_ERROR ? "error" : level == SHARK_LOG_WARNING ? "warning" : "info";
    std::fprintf(stderr, "shader compiler: %s, line %d: %s\n", what, line, msg ? msg : "");
}

// The folder made, or emptied if the last start ended while it tried what was in it.
void look() {
    g_looked = true;
    std::error_code ec;
    if (fs::exists(kTrying, ec)) {
        std::fprintf(stderr, "shaders: the last start ended before they had drawn: compiled again\n");
        std::vector<fs::path> files;
        for (fs::directory_iterator it(kFolder, ec), end; !ec && it != end; it.increment(ec)) files.push_back(it->path());
        for (const fs::path& f : files) fs::remove(f, ec);
    }
    fs::create_directories(kFolder, ec);
}

bool load(const std::string& path, uint64_t source, std::vector<uint8_t>& data) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    Head h{};
    bool ok = std::fread(&h, sizeof h, 1, f) == 1 && h.magic == kMagic && h.source == source && h.size && h.size <= kMost;
    if (ok) {
        data.resize(h.size);
        ok = std::fread(data.data(), 1, h.size, f) == h.size && hash(data.data(), h.size) == h.data;
    }
    std::fclose(f);
    return ok;
}

void keep(const std::string& path, uint64_t source, unsigned shader) {
    std::vector<uint8_t> data(kMost);
    GLsizei size = 0;
    vglGetShaderBinary(shader, GLsizei(data.size()), &size, data.data());
    if (size <= 0 || size_t(size) > kMost) return;
    const Head h = {kMagic, uint32_t(size), source, hash(data.data(), size_t(size))};
    if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
        const bool ok = std::fwrite(&h, sizeof h, 1, f) == 1 && std::fwrite(data.data(), 1, size_t(size), f) == size_t(size);
        std::fclose(f);
        if (!ok) std::remove(path.c_str());
    }
}

}  // namespace

unsigned get(bool vertex, const std::string& source) {
    if (!g_looked) look();
    // (vitaGL takes Cg only as these: a GL_VERTEX_SHADER is GLSL, put through its translator)
    const GLuint s = glCreateShader(vertex ? GL_CG_VERTEX_SHADER_EXT : GL_CG_FRAGMENT_SHADER_EXT);
    const uint64_t h = hash(source.data(), source.size());
    char name[96];
    std::snprintf(name, sizeof name, "%s/%016llx-%c.bin", kFolder, static_cast<unsigned long long>(h), vertex ? 'v' : 'f');
    GLint ok = 0;
    std::vector<uint8_t> data;
    if (load(name, h, data)) {
        if (!g_trying) {
            g_trying = true;
            if (std::FILE* f = std::fopen(kTrying, "wb")) std::fclose(f);
        }
        glShaderBinary(1, &s, 0, data.data(), GLsizei(data.size()));
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (ok) return g_taken++, s;
    }
    g_compiling = true;
    const char* p = source.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    // (the compiler's own messages: vitaGL gives glGetShaderInfoLog nothing for Cg)
    if (!g_compiled++) shark_install_log_cb(&compiler_says);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) return glDeleteShader(s), 0;
    keep(name, h, s);
    return s;
}

bool compiling() { return g_compiling; }

void good() {
    if (!g_trying) return;
    g_trying = false;
    std::remove(kTrying);
}

std::string report() {
    return std::to_string(g_taken) + " shaders from the card, " + std::to_string(g_compiled) + " compiled\n";
}

}  // namespace shader_cache
