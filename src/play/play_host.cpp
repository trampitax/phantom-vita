#include "play_host.hpp"
#include "profile.hpp"

#include <algorithm>
#include <iterator>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <thread>

#include <malloc.h>

#include "gx.hpp"
#include "ph_pad_hooks.hpp"
#include "ph_hooks.hpp"
#include "ph_warp.hpp"
#include "renderer.hpp"
#include "ui.hpp"

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/rtc.h>

#include "present_gl.hpp"
#include "sound_vita.hpp"
#endif

namespace play {

namespace {
// The courses the one camera is used in (ph::warp::current_course()): Cyclok's (the Temple of Wind's boss), the Diabolical
// Cubus Sisters' (the Ghost Ship's).
constexpr int kOneCameraCourses[] = {42, 48};
// The courses whose scene across both screens is shown as the player's layout is anyway: the salvage arm's, played on the
// touch screen alone (the top one, the ship over the chain, is fine small).
constexpr int kAsChosenCourses[] = {3};
}  // namespace

namespace {

double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

void wait_ms(double ms) {
#ifdef __vita__
    if (ms > 0.05) sceKernelDelayThread(SceUInt(ms * 1000));
#else
    std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms));
#endif
}

constexpr double kFull = 59.8261;

// "17/12 14:05", the console's clock.
std::string clock_text() {
    char buf[24];
#ifdef __vita__
    SceDateTime t{};
    sceRtcGetCurrentClockLocalTime(&t);
    std::snprintf(buf, sizeof buf, "%02d/%02d %02d:%02d", t.day, t.month, t.hour, t.minute);
#else
    const std::time_t now = std::time(nullptr);
    std::strftime(buf, sizeof buf, "%d/%m %H:%M", std::localtime(&now));
#endif
    return buf;
}

std::string time_text(double seconds) {
    const unsigned s = unsigned(seconds);
    char buf[24];
    std::snprintf(buf, sizeof buf, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    return buf;
}

// Whether the heap has these all at once (in MiB). A save state takes and loads with large blocks, and without room the program would end.
bool room(std::initializer_list<int> blocks) {
    std::vector<void*> got;
    bool ok = true;
    for (int mb : blocks) got.push_back(std::malloc(size_t(mb) << 20)), ok = ok && got.back();
    for (void* p : got) std::free(p);
#ifdef __GLIBC__
    const auto m = mallinfo2();
#else
    const auto m = mallinfo();
#endif
    std::fprintf(stderr, "play: heap: %u MiB in use, %u free in it: %s for a save state\n", unsigned(m.uordblks) >> 20, unsigned(m.fordblks) >> 20,
                 ok ? "room" : "NO ROOM");
    return ok;
}

}  // namespace

bool PlayHost::on_frame(const ntr::Frame& f) {
    if (o_.alive) o_.alive();
    const double now = now_ms();
    if (frames_ == 0) {
        start_ = last_ = second_start_ = now;
        profile::start();  // (PH_PROFILE builds only)
        ph::padhooks::set_active(true);
        ui::status("");  // (the start's last words)
        ui::play_look(shown_, menu_.view());
        played_ = keeper_.load_time();
        show_slots();
        if (!o_.state.empty()) rt_->request_load_state(std::move(o_.state));
    }
    frames_++;
    if (frames_ % 15 == 0) ui::keep_awake();
    // (a console that slept comes back after a long time: not the game's)
    if (now - last_ > 3000) pacer_.restart(), second_start_ = now, in_second_ = 0, emu_sum_ = emu_max_ = three_max_ = 0;
    time(now - last_);
    last_ = now;
    measure(now, float(f.emu_ms));
    if (keeper_.frame()) ui::play_text(3, "saved");
#ifndef __vita__
    // PH_PLAY_SHOTS=folder,from,to,step: the two screens at those refreshes, as .ppm (the checks; gpu2d=0)
    if (const char* shots = std::getenv("PH_PLAY_SHOTS")) {
        char dir[300];
        unsigned from = 0, to = 0, step = 1;
        if (std::sscanf(shots, "%299[^,],%u,%u,%u", dir, &from, &to, &step) == 4 && frames_ >= from && frames_ <= to && step &&
            (frames_ - from) % step == 0 && f.top && f.bottom) {
            if (std::FILE* o = std::fopen((std::string(dir) + "/" + std::to_string(frames_) + ".ppm").c_str(), "wb")) {
                std::fprintf(o, "P6 256 384 255\n");
                for (int i = 0; i < 2 * 256 * 192; i++) {
                    const uint32_t c = i < 256 * 192 ? f.top[i] : f.bottom[i - 256 * 192];
                    const unsigned char rgb[3] = {(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
                    std::fwrite(rgb, 1, 3, o);
                }
                std::fclose(o);
            }
        }
    }
#endif
    input();
    states();
    if (quit_ || failed_ || (o_.frames && frames_ >= o_.frames)) return keeper_.time(played_), keeper_.hurry(), false;
    if (o_.pace) {
        const double w = pacer_.next(now_ms());
        waited_ += w;
        profile::set_idle(true);
        wait_ms(w);
        profile::set_idle(false);
    }
    return true;
}

void PlayHost::input() {
    const bool message = rt_->peek32(0x027E0C6C) & 0xFF;
    Pad p = o_.pad ? o_.pad(frames_) : pad_read(shown_);
    if (frames_ % 10 == 0) {
        ph::warp::frame([this](uint32_t a) { return rt_->peek32(a); });
        course_ = ph::warp::current_course();
        // (the title is a course of its own, the choice of a file after it none)
        constexpr int kTitle = 53;
        if (course_ >= 0) main_menu_ = course_ == kTitle;
    }
    menu_.set_can_save(course_ >= 0 && !main_menu_);
    if (!menu_.open()) menu_.set_played(played());
    bool look = menu_.step(gpu2d::paused() || main_menu_, shown_, p);
    const int chosen = menu_.now().layout;
    // (not the title: its two screens are two pictures, the logo over the sea)
    const bool can_wide = o_.wide && menu_.now().wide;
    // (only where it has been tried and works: a scene whose top screen shows what the touch screen's view goes on to,
    // a boss above the floor. Elsewhere, a shop for one, the top screen has its own words, which one picture would lose.)
    const bool one_here = std::find(std::begin(kOneCameraCourses), std::end(kOneCameraCourses), course_) != std::end(kOneCameraCourses);
    const int across = menu_.now().one_camera && one_here ? (can_wide ? kOneCameraWide : kOneCamera) : kTwoScreens;
    const bool as_chosen = std::find(std::begin(kAsChosenCourses), std::end(kAsChosenCourses), course_) != std::end(kAsChosenCourses);
    const int at = kLayout[chosen].over && gpu2d::two_screens() && !as_chosen ? across : chosen;
    if (at != shown_) {
        shown_ = at, look = true;
        char buf[60];
        std::snprintf(buf, sizeof buf, "# screens %d at %.1f s\n", at, (last_ - start_) / 1000);
        keeper_.log(buf);
    }
    // The one camera: a scene across both screens as one picture (PH_SEAM=s,cy,k on the desktop, to try other framings).
    static const struct Seam {
        int k = 1;
        int32_t s = 0x2000, cy = 0x1000;
        Seam() {
            if (const char* e = std::getenv("PH_SEAM")) {
                float fs = 2, fc = 1;
                int fk = 1;
                if (std::sscanf(e, "%f,%f,%d", &fs, &fc, &fk) >= 1) s = int32_t(fs * 4096), cy = int32_t(fc * 4096), k = fk;
            }
        }
    } seam;
    gx::set_seam(one_camera(shown_) ? seam.k : -1, seam.s, seam.cy);
    profile::set_gate(one_camera(shown_));
    // (a scene across both screens draws the 3D at every refresh, not at one in three: it stays at the DS's size, as
    // one picture too)
    const bool fine = menu_.now().fine && kLayout[shown_].large;
    if (fine != menu_.view().fine) {
        menu_.set_fine(fine), look = true;
        char buf[60];
        std::snprintf(buf, sizeof buf, "# 3D at %dx at %.1f s\n", fine ? 2 : 1, (last_ - start_) / 1000);
        keeper_.log(buf);
    }
    if (look) ui::play_look(shown_, menu_.view());
    if (o_.wide) {
        // (not in salvage: its 3D is drawn for one screen at one refresh, for the other at the next, and the touch screen's
        // picture would be wide at one refresh in two)
        const bool wide = kLayout[shown_].over && shown_ != kOneCamera && menu_.now().wide && !as_chosen;  // (kOneCameraWide: yes)
        ph::set_wide_extra(wide ? gpu2d::kWideExtra : 0);
        gpu2d::wide_layout(wide, message);
    }
    const gpu2d::Hud* const hud = gpu2d::wide_hud();
    moves_.set_aim_speed(aim_speed(menu_.now().aim));
    constexpr float kE = float(gpu2d::kWideExtra), kAcross = 256 + 2 * kE;
    // The one camera in a wide picture, its scene narrowed to it (gx::seam_narrowed): the game's view is the picture's
    // middle 256 pixels, not all of it.
    const bool one = one_camera(shown_), narrowed = one && hud && gx::seam_narrowed();
    one_wide_ = one && hud ? (narrowed ? 2 : 1) : 0;
    moves_.set_wide(hud && !narrowed ? 256.0f / kAcross : 1.0f);
    // (a finger's place comes as if the 256 pixels went over the whole display)
    const float on_display = p.tx + 0.5f;                                       // (so: of 256 over the display)
    const float in_picture = hud ? on_display * kAcross / 256 - kE : on_display;  // (the DS's pixels of the picture's middle 256)
    if (p.touching && hud) p.tx = gpu2d::wide_touch(*hud, gpu2d::wide_flat(), in_picture, p.ty + 0.5f);
    // A finger on the one camera's picture: on the touch screen's buttons (the menu's bar along the bottom, the item at
    // the top right), where it is; else on the scene, at the touch screen's place in it (its middle quarter, the lower
    // half: the view seen from twice as far, moved up a screen), as it went down.
    if (one && p.touching) {
        // (the pause's buttons, a message's: where they are seen, in the middle too)
        if (on_scene_ < 0) on_scene_ = !(gpu2d::paused() || message || p.ty >= 160 || (p.tx >= 208 && p.ty < 40));
        if (on_scene_) {
            const float x = hud && !narrowed ? on_display : in_picture;  // (the game's own widened view: its 256 over all of it)
            p.tx = int(std::floor((x - kOneCameraX) * 2)), p.ty = (p.ty - kOneCameraY) * 2;
        }
    } else {
        on_scene_ = -1;
    }
    uint32_t held = p.buttons;
    uint32_t pressed = held & ~held_;
    held_ = held;

    constexpr uint32_t kLeave = ntr::KeyStart | ntr::KeySelect;
    leaving_ = (held & kLeave) == kLeave ? leaving_ + 1 : 0;
    if (leaving_ >= 120) quit_ = true;

    // The ship (sea.hpp); else what upstream's hooks do not do (moves.hpp): with an item ready, the right stick aims it.
    int mx = 0, my = 0;
    const bool select = held & ntr::KeySelect;
    bool mine = sea_.step(course_, gpu2d::bottom_sprites(), message, p, held, pressed, mx, my);
    if (!mine) mine = moves_.step(*rt_, p, held, pressed, mx, my);
    show_aim();

    // The right stick: something to hold (up, down) or to do once (left, right).
    int way = 0;
    if (moves_.aiming()) aimed_ = true;
    else if (std::hypot(p.rx, p.ry) < 0.3f) aimed_ = false;  // (back at rest after the aiming)
    if (!aimed_ && !(sea_.here() && !select) && std::hypot(p.rx, p.ry) > (right_ ? 0.5f : 0.75f))
        way = right_ ? right_ : std::fabs(p.ry) > std::fabs(p.rx) ? (p.ry < 0 ? 1 : 3) : (p.rx > 0 ? 2 : 4);
    if (way != right_) {
        if (way == 2) {
            menu_.set_layout((chosen + 1) % kLayouts);
        }
        if (way == 4) mark();
        if (way == 1 || way == 2 || way == 3) {
            char buf[80];
            std::snprintf(buf, sizeof buf, "# %s at %.1f s\n", way == 1 ? "blow" : way == 2 ? "layout" : "lid", (last_ - start_) / 1000);
            keeper_.log(buf);
        }
        right_ = way;
    }
    ntr::set_mic_blow(way == 1 || moves_.blow());
    ntr::set_mic_sample(way == 1 || moves_.blow());
    ntr::set_lid_closed(way == 3);

    // Link's moves, in the game (before Layout takes their buttons from what the game sees).
    ph::padhooks::set_stick(p.lx, p.ly);
    ph::padhooks::set_buttons(held, pressed);
    buttons_.step(held, pressed);
    // A finger comes first; then the touches of moves.hpp, and A's tap in front of Link.
    int tx = p.tx, ty = p.ty, ax = 0, ay = 0;
    bool touching = p.touching;
    if (mine && !touching) touching = true, tx = mx, ty = my;
    if (ph::padhooks::tap(ax, ay) && !touching) touching = true, tx = ax, ty = ay;
    rt_->set_buttons(held, pressed);
    if (touching) rt_->touch(std::clamp(tx, 0, 255), std::clamp(ty, 0, 191));
    else rt_->release_touch();
}

// The item's reticle, its line or path, over the bottom screen.
void PlayHost::show_aim() {
    const ntr::AimHud& h = sea_.hud().shown ? sea_.hud() : moves_.hud();
    if (!h.shown && !marks_shown_) return;
    marks_shown_ = h.shown;
    Mark m[kMostMarks];
    int n = 0;
    const bool one = one_camera(shown_);  // (the touch screen at half its size in the picture)
    const auto add = [&](float x, float y, float size, bool bright) {
        if (one) x = kOneCameraX + x / 2, y = kOneCameraY + y / 2, size /= 2;
        // (marks go on as if the 256 pixels went over the whole display: narrowed, the game's are the middle 256)
        if (one_wide_ == 2) x = (x + gpu2d::kWideExtra) * 256 / (256 + 2 * gpu2d::kWideExtra);
        if (n < kMostMarks && x >= 0 && x <= 255 && y >= 0 && y <= 191) m[n++] = {x, y, size, bright};
    };
    if (h.shown) {
        for (int i = 0; i < h.trail; i++) add(h.trail_x[i], h.trail_y[i], 2, true);
        if (h.line)
            for (int i = 1; i < 8; i++) add(h.line_x + (h.x - h.line_x) * i / 8, h.line_y + (h.y - h.line_y) * i / 8, 1.5f, true);
        if (h.mark) add(h.mark_x, h.mark_y, 4, true);
        for (int i = 0; i < 4; i++) {
            const float dx = i == 0 ? -5.0f : i == 1 ? 5.0f : 0.0f, dy = i == 2 ? -5.0f : i == 3 ? 5.0f : 0.0f;
            add(h.x + dx, h.y + dy, 4, false);
            add(h.x + dx, h.y + dy, 2.5f, true);
        }
        add(h.x, h.y, h.down ? 4 : 2, true);
    }
    ui::play_marks(m, n);
}

void PlayHost::measure(double now, float emu_ms) {
    recent_[frames_ % recent_.size()] = emu_ms;
    in_second_++;
    emu_sum_ += emu_ms;
    emu_max_ = std::max(emu_max_, emu_ms);
    if (frames_ >= 3) {  // (the game draws in one refresh of three)
        float three = 0;
        for (int i = 0; i < 3; i++) three += recent_[(frames_ - i) % recent_.size()];
        three_max_ = std::max(three_max_, three);
    }
    if (now - second_start_ >= 1000) second(now);
}

void PlayHost::second(double now) {
    const int course = course_, map = course < 0 ? -1 : ph::warp::current_map();
    const double speed = in_second_ * 1000.0 / (now - second_start_) / kFull, emu = emu_sum_ / in_second_;
    const double lost = pacer_.lost_ms() - lost_before_;
    const uint64_t polygons = gx::counts.polygons;
    const bool slow = lost > 10;
    const auto at_pos = [this](uint32_t k) { return double(int32_t(rt_->peek32(0x027E0F94 + k))) / 4096; };  // (gPlayerPos)
#ifdef __vita__
    const unsigned shown = present::shown(), missed = present::lost();  // (new pictures, the game's 20 a second; those the GPU had no time for)
#else
    const unsigned shown = 0, missed = 0;
#endif
    char buf[200];
    if (seconds_ == 0)
        keeper_.log("time_s,course,map,speed,emulation_ms,worst_ms,worst_three_ms,waited_ms,lost_ms,polygons,x,y,z,shown,scale,missed\n");
    std::snprintf(buf, sizeof buf, "%.0f,%d,%d,%.3f,%.2f,%.1f,%.1f,%.0f,%.0f,%llu,%.1f,%.1f,%.1f,%u,%d,%u\n", (now - start_) / 1000, course, map, speed,
                  emu, double(emu_max_), double(three_max_), waited_, lost,
                  (unsigned long long)((polygons - polygons_) / unsigned(in_second_)), at_pos(0), at_pos(4), at_pos(8),
                  shown - shown_before_, menu_.view().fine ? 2 : 1, missed - missed_before_);
    shown_before_ = shown, missed_before_ = missed;
    keeper_.log(buf);
    std::snprintf(buf, sizeof buf, "%.0f FPS", speed * kFull);  // (60: full speed)
    ui::play_text(0, menu_.now().fps ? buf : "");
    if (seconds_ % 4 == 3) ui::play_text(3, "");
    seconds_++, slow_seconds_ += slow;
    auto at = std::find_if(places_.begin(), places_.end(), [&](const Place& p) { return p.course == course && p.map == map; });
    if (at == places_.end()) at = places_.insert(places_.end(), Place{course, map, 0, 0, 0, 0});
    at->seconds++, at->slow += slow, at->emu += emu, at->worst = std::max(at->worst, double(three_max_));
    polygons_ = polygons, lost_before_ = pacer_.lost_ms();
    waited_ = 0, emu_sum_ = emu_max_ = three_max_ = 0, in_second_ = 0, second_start_ = now;
}

void PlayHost::mark() {
    marks_++;
    char buf[160];
    std::snprintf(buf, sizeof buf, "# mark %u at %.1f s, %s; the last refreshes, ms:\n#", marks_, (last_ - start_) / 1000,
                  ph::warp::where_text().c_str());
    std::string s = buf;
    const uint64_t n = std::min<uint64_t>(frames_, recent_.size());
    for (uint64_t i = n; i-- > 0;) {
        std::snprintf(buf, sizeof buf, " %.1f", double(recent_[(frames_ - i) % recent_.size()]));
        s += buf;
    }
    keeper_.log(s + "\n");
    std::snprintf(buf, sizeof buf, "mark %u", marks_);
    ui::play_text(3, buf);
}

void PlayHost::on_audio([[maybe_unused]] const int16_t* samples, [[maybe_unused]] size_t frames) {
#ifdef __vita__
    sound::write(samples, frames);
#endif
}

// The time of the file in play, while the game runs.
void PlayHost::time(double ms) {
    if (main_menu_) file_ = -1;
    else if (course_ >= 0) file_ = (rt_->peek32(0x027E0D68) >> 16 & 0xFF) == 1;  // (gone again while a place loads)
    if (file_ < 0 || ms > 3000 || gpu2d::paused()) return;
    played_[size_t(file_)] += ms / 1000, unsaved_ += ms / 1000;
    if (unsaved_ >= 30) unsaved_ = 0, keeper_.time(played_);
}

std::string PlayHost::played() const {
    if (file_ < 0) return {};
    return (o_.spanish ? "Jugado (partida " : "Played (file ") + std::to_string(file_ + 1) + "): " + time_text(played_[size_t(file_)]);
}

void PlayHost::show_slots() {
    std::array<std::string, kSlots> s;
    for (int i = 0; i < kSlots; i++) s[size_t(i)] = keeper_.state_line(i);
    menu_.set_slots(std::move(s));
}

// What was asked for in our window.
void PlayHost::states() {
    const bool es = o_.spanish;
    if (const int done = keeper_.state_written()) {
        show_slots();
        ui::play_text(3, done > 0 ? (es ? "estado guardado" : "state saved") : (es ? "el estado NO se pudo guardar" : "the state was NOT saved"));
    }
    const int asked = menu_.take_asked();
    if (!asked || saving_ >= 0 || loading_) return;
    const char* const full = es ? "no hay memoria para el estado" : "no memory for the state";
    if (asked == 1) {
        if (!room({24, 16, 8, 8})) return ui::play_text(3, full);
        saving_ = menu_.slot();
        rt_->request_save_state();
        ui::play_text(3, es ? "guardando el estado..." : "saving the state...");
        return;
    }
    std::vector<uint8_t> state = keeper_.load_state(menu_.slot());
    if (state.empty()) return ui::play_text(3, es ? "el estado no se pudo leer" : "the state could not be read");
    if (!room({24, 34, 18})) return ui::play_text(3, full);
    keeper_.hurry();  // (a save of the game's, before the state's takes its place)
    loading_ = true;
    rt_->request_load_state(std::move(state));
}

void PlayHost::on_state_saved(std::vector<uint8_t> state) {
    const int slot = std::exchange(saving_, -1);
    if (slot < 0) return;
    if (state.empty()) return ui::play_text(3, o_.spanish ? "el estado NO se pudo guardar" : "the state was NOT saved");
    const char* const place = ph::warp::course_label(course_);
    keeper_.state(slot, std::move(state), std::string(place ? place : "?") + ", " + clock_text() + ", " + time_text(file_ < 0 ? 0 : played_[size_t(file_)]));
}

void PlayHost::on_state_loaded(bool ok, const std::string& error) {
    if (std::exchange(loading_, false)) {
        if (ok) keeper_.state_loaded();
        const bool es = o_.spanish;
        ui::play_text(3, ok ? (es ? "estado cargado" : "state loaded") : (es ? "el estado no vale" : "the state is not valid"));
        pacer_.restart();
    } else {
        failed_ = !ok;
        if (ok) keeper_.state_loaded();
    }
    std::fprintf(stderr, "play: state %s%s\n", ok ? "loaded" : "not loaded: ", error.c_str());
}

std::string PlayHost::report() const {
    char buf[240];
    std::snprintf(buf, sizeof buf, "played %.0f s, %llu refreshes; %u seconds of %u fell behind (%.1f s lost); %u marks, %u saves\n",
                  (last_ - start_) / 1000, (unsigned long long)frames_, slow_seconds_, seconds_, pacer_.lost_ms() / 1000, marks_,
                  keeper_.saves());
    std::string s = buf;
    for (const Place& p : places_) {
        const char* name = p.course < 0 ? "no course" : ph::warp::course_label(p.course);
        std::snprintf(buf, sizeof buf, "  %-28s map %3d: %4u s, %4u slow; emulation %.1f ms a refresh, worst three %.0f ms\n",
                      name ? name : "?", p.map, p.seconds, p.slow, p.emu / p.seconds, p.worst);
        s += buf;
    }
    return s;
}

}  // namespace play
