#include "keeper.hpp"

#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#endif

namespace play {

namespace fs = std::filesystem;

struct Keeper::Shared {
    fs::path save, seed, log;
    std::mutex mutex;
    std::vector<uint8_t> pending;  // a save to write
    std::string text;              // of the log
    std::atomic<bool> quit{false};
    std::atomic<unsigned> saves{0};
    pthread_t thread{};
    bool running = false;
    // the emulation thread's
    const uint8_t* data = nullptr;
    size_t size = 0;
    int still = -1;  // refreshes since the last write; -1: nothing new

    static fs::path with(const fs::path& p, const char* ext) { return p.string() + ext; }

    // Beside the old one, which is kept as .bak: whenever the console stops, one of them is whole. (The Vita's rename does
    // not replace a file.)
    void write_save(const std::vector<uint8_t>& d) {
        std::error_code ec;
        const fs::path tmp = with(save, ".tmp"), bak = with(save, ".bak");
        std::FILE* f = std::fopen(tmp.string().c_str(), "wb");
        bool ok = f && std::fwrite(d.data(), 1, d.size(), f) == d.size();
        if (f) ok = std::fclose(f) == 0 && ok;
        if (ok) {
            if (fs::exists(save, ec)) {
                fs::remove(bak, ec);
                fs::rename(save, bak, ec);
            }
            fs::rename(tmp, save, ec);
            ok = !ec;
        }
        if (ok) saves++;
        std::fprintf(stderr, "play: the save %s\n", ok ? "written" : "COULD NOT BE WRITTEN");
    }

    void work() {
        std::vector<uint8_t> d;
        std::string t;
        {
            std::lock_guard<std::mutex> lock(mutex);
            d.swap(pending);
            t.swap(text);
        }
        if (!d.empty()) write_save(d);
        if (!t.empty())
            if (std::FILE* f = std::fopen(log.string().c_str(), "a")) {
                std::fwrite(t.data(), 1, t.size(), f);
                std::fclose(f);
            }
    }

    static void* main(void* p) {
        Shared& s = *static_cast<Shared*>(p);
#ifdef __vita__
        sceKernelChangeThreadPriority(sceKernelGetThreadId(), 0x10000100 + 24);  // (behind everything else)
#endif
        while (!s.quit) {
            usleep(200 * 1000);
            s.work();
        }
        return nullptr;
    }
};

Keeper::Keeper(fs::path dir, fs::path seed, fs::path log) : s_(new Shared) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    s_->save = dir / "azee.sav", s_->seed = std::move(seed), s_->log = std::move(log);
    s_->running = pthread_create(&s_->thread, nullptr, &Shared::main, s_) == 0;
}

Keeper::~Keeper() {
    s_->quit = true;
    if (s_->running) pthread_join(s_->thread, nullptr);
    s_->work();
    delete s_;
}

std::vector<uint8_t> Keeper::load_save() const {
    for (const fs::path& p : {s_->save, Shared::with(s_->save, ".bak"), s_->seed}) {
        std::ifstream f(p, std::ios::binary);
        if (!f) continue;
        std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (d.empty()) continue;
        std::fprintf(stderr, "play: the save comes from %s (%u bytes)\n", p.string().c_str(), unsigned(d.size()));
        return d;
    }
    std::fprintf(stderr, "play: no save yet\n");
    return {};
}

void Keeper::saving(const uint8_t* data, size_t size) { s_->data = data, s_->size = size, s_->still = 0; }

bool Keeper::frame() {
    if (s_->still < 0 || ++s_->still < 12) return false;
    hurry();
    return true;
}

void Keeper::hurry() {
    if (s_->still < 0) return;
    s_->still = -1;
    std::lock_guard<std::mutex> lock(s_->mutex);
    s_->pending.assign(s_->data, s_->data + s_->size);
}

void Keeper::log(const std::string& text) {
    std::lock_guard<std::mutex> lock(s_->mutex);
    s_->text += text;
}

unsigned Keeper::saves() const { return s_->saves; }

}  // namespace play
