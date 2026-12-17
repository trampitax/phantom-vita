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
    std::vector<uint8_t> state;    // a save state to write
    int state_slot = 0;
    std::string state_what, time;
    std::atomic<int> state_done{0};
    std::atomic<bool> after_state{false};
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
                const fs::path to = after_state.exchange(false) ? with(save, ".before-state") : bak;
                fs::remove(to, ec);
                fs::rename(save, to, ec);
            }
            fs::rename(tmp, save, ec);
            ok = !ec;
        }
        if (ok) saves++;
        std::fprintf(stderr, "play: the save %s\n", ok ? "written" : "COULD NOT BE WRITTEN");
    }

    fs::path slot(int n, const char* ext) const { return save.parent_path() / ("slot-" + std::to_string(n + 1) + ext); }

    // Written whole under another name, then put in the old one's place.
    static bool write_file(const fs::path& to, const void* data, size_t size) {
        std::error_code ec;
        const fs::path tmp = with(to, ".tmp");
        std::FILE* f = std::fopen(tmp.string().c_str(), "wb");
        bool ok = f && std::fwrite(data, 1, size, f) == size;
        if (f) ok = std::fclose(f) == 0 && ok;
        if (!ok) return fs::remove(tmp, ec), false;
        fs::remove(to, ec);
        fs::rename(tmp, to, ec);
        return !ec;
    }

    void work() {
        std::vector<uint8_t> d, st;
        std::string t, what, secs;
        int n = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            d.swap(pending);
            t.swap(text);
            st.swap(state), what.swap(state_what), secs.swap(time), n = state_slot;
        }
        if (!d.empty()) write_save(d);
        if (!secs.empty()) write_file(save.parent_path() / "time.txt", secs.data(), secs.size());
        if (!st.empty()) {
            const bool ok = write_file(slot(n, ".state"), st.data(), st.size()) && write_file(slot(n, ".txt"), what.data(), what.size());
            std::fprintf(stderr, "play: the save state %d (%u KiB) %s\n", n + 1, unsigned(st.size() / 1024), ok ? "written" : "COULD NOT BE WRITTEN");
            state_done = ok ? 1 : -1;
        }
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

void Keeper::state(int slot, std::vector<uint8_t> data, const std::string& what) {
    std::lock_guard<std::mutex> lock(s_->mutex);
    s_->state = std::move(data), s_->state_slot = slot, s_->state_what = what + "\n";
}

std::vector<uint8_t> Keeper::load_state(int slot) const {
    std::vector<uint8_t> d;
    std::error_code ec;
    const fs::path p = s_->slot(slot, ".state");
    const auto size = fs::file_size(p, ec);
    std::FILE* f = ec ? nullptr : std::fopen(p.string().c_str(), "rb");
    if (!f) return d;
    d.resize(size_t(size));
    if (std::fread(d.data(), 1, d.size(), f) != d.size()) d.clear();
    std::fclose(f);
    return d;
}

std::string Keeper::state_line(int slot) const {
    std::error_code ec;
    if (!fs::exists(s_->slot(slot, ".state"), ec)) return {};
    std::ifstream f(s_->slot(slot, ".txt"));
    std::string l;
    std::getline(f, l);
    return l.empty() ? "?" : l;
}

int Keeper::state_written() { return s_->state_done.exchange(0); }
void Keeper::state_loaded() { s_->after_state = true; }

std::array<double, 2> Keeper::load_time() const {
    std::array<double, 2> t{};
    std::ifstream f(s_->save.parent_path() / "time.txt");
    for (std::string l; std::getline(f, l);) {
        int file = 0;
        double s = 0;
        if (std::sscanf(l.c_str(), "file%d=%lf", &file, &s) == 2 && file >= 1 && file <= 2 && s >= 0) t[size_t(file - 1)] = s;
    }
    return t;
}

void Keeper::time(const std::array<double, 2>& t) {
    char buf[80];
    std::snprintf(buf, sizeof buf, "file1=%.0f\nfile2=%.0f\n", t[0], t[1]);
    std::lock_guard<std::mutex> lock(s_->mutex);
    s_->time = buf;
}

}  // namespace play
