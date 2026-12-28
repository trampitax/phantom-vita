// The game played: the console's controls, the DS's speed, the save on the card, and a log of how fast each place runs.
//
//   left stick, D-pad   Link walks (a little) or runs        circle   A: talk, pick up; rolls, when moving
//   cross               B: the sword                         triangle X: the spin attack     square Y: walk
//   L or R held         the item ready: the right stick aims it, the other of L and R (or circle) uses it, cross cancels
//   touch               the stylus, on the bottom screen
//   Start, Select       the DS's                             Start + Select, two seconds: leave, with the report
//   Select, paused or in the main menu (or the button then in the corner): our own options (settings.hpp), the save states
//   right stick         up: blow into the microphone; down: the DS closed while held;
//                       (the display filled by the bottom screen at first, the map over it)
//                       right: the next screen layout; left: mark this moment in the log as slow
//   at sea              the ship's own (sea.hpp); the right stick's uses above, with Select held
//
// Link's moves are upstream's hooks in the game (ph_pad_hooks.hpp), and moves.hpp: the game itself is stylus only.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "keeper.hpp"
#include "moves.hpp"
#include "ntr/runtime.hpp"
#include "pacer.hpp"
#include "pad.hpp"
#include "ph_actions.hpp"
#include "sea.hpp"
#include "settings.hpp"

namespace play {

struct Options {
    bool pace = true;
    Settings settings;                // as they were kept
    std::string settings_path;        // where they are kept (none: nowhere)
    bool spanish = false;
    bool wide = false;                // the game seen wider in the layouts that lie over the whole display (gpu2d/wide.hpp)
    uint64_t frames = 0;              // stop after so many (0: never)
    std::vector<uint8_t> state;       // a save state to begin from (the desktop's checks)
    std::function<Pad(uint64_t)> pad; // in place of the console's controls (the desktop's checks)
    std::function<void()> alive;      // called each refresh (the watchdog)
};

class PlayHost final : public ntr::Host {
public:
    PlayHost(Options o, Keeper& keeper) : o_(std::move(o)), keeper_(keeper), menu_(o_.settings, o_.settings_path, o_.spanish, o_.wide) {}
    void attach(ntr::Runtime* rt) { rt_ = rt; }

    bool on_frame(const ntr::Frame& f) override;
    void on_audio(const int16_t* samples, size_t frames) override;
    void on_save(const uint8_t* data, size_t size) override { keeper_.saving(data, size); }
    void on_state_saved(std::vector<uint8_t> state) override;
    void on_state_loaded(bool ok, const std::string& error) override;

    bool ok() const { return frames_ > 0 && !failed_; }
    std::string report() const;

private:
    void input();
    void show_aim();
    void measure(double now, float emu_ms);
    void second(double now);
    void mark();
    void states();
    void time(double ms);
    void show_slots();
    std::string played() const;

    Options o_;
    Keeper& keeper_;
    ntr::Runtime* rt_ = nullptr;
    ph::actions::Layout buttons_;
    Moves moves_;
    Sea sea_;
    bool aimed_ = false;  // the right stick was an item's, and is not back at rest
    bool marks_shown_ = false;
    int on_scene_ = -1;
    int one_wide_ = 0;   // the one camera wide: the game's view widened (1), narrowed to the picture's middle (2), else 0  // the one camera: the finger down is on the scene (1), on a button (0), none (-1)
    Pacer pacer_;
    Menu menu_;
    bool main_menu_ = false;
    int course_ = -1;  // where the game is: -1 none
    int shown_ = o_.settings.layout;  // the one on the display: kTwoScreens in its place, at times
    int saving_ = -1;        // the slot a save state is being taken for
    bool loading_ = false;   // one of the slots', not the one to begin from
    std::array<double, 2> played_{};  // seconds, of the game's two files
    double unsaved_ = 0;     // of them, those not on the card yet
    int file_ = -1;          // the one played now (-1: none)
    bool failed_ = false, quit_ = false;
    uint64_t frames_ = 0;
    uint32_t held_ = 0;
    int right_ = 0;      // the right stick's way last refresh: 0 at rest, 1 up, 2 right, 3 down, 4 left
    int leaving_ = 0;    // refreshes Start and Select have been held

    // the log: a line a second, and at a mark the last refreshes one by one
    double start_ = 0, last_ = 0, second_start_ = 0, waited_ = 0, lost_before_ = 0;
    std::array<float, 600> recent_{};
    float emu_sum_ = 0, emu_max_ = 0, three_max_ = 0;
    int in_second_ = 0;
    uint64_t polygons_ = 0;
    unsigned marks_ = 0, slow_seconds_ = 0, seconds_ = 0, shown_before_ = 0, missed_before_ = 0;
    struct Place {
        int course, map;
        unsigned seconds, slow;
        double emu, worst;
    };
    std::vector<Place> places_;
};

}  // namespace play
