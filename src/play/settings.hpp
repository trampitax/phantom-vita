// What the player chooses of ours, not the game's (the map, the screens), kept on the card; and the window to change it in, over the game
// while it is paused (Start) and in its main menu: a button in a corner, or Select, opens it. The save states are asked for there too.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>

#include "pad.hpp"

namespace play {

struct Settings {
    bool map = true;       // the top screen, in the corner of the layout over the whole display
    int map_opacity = 60;  // per cent
    int layout = 0;        // kLayout
    bool wide = true;      // that layout wide; else the DS's picture stretched
    bool one_camera = true;  // that layout: a scene across both screens (a boss) as one picture (kOneCamera), else the two
    bool fine = true;      // the 3D at twice the DS's size, where that is worth it (kLayout's `large`)
    bool fps = true;
    int aim = 4;           // how fast a stick moves an item's aim, 1 to kAimSteps

    bool operator==(const Settings&) const = default;

    // "name=value" a line; what is not there, or makes no sense, stays as it is.
    void load(const std::string& path);
    bool save(const std::string& path) const;
};

constexpr Rect kWindow = {200, 16, 504, 512};
constexpr int kSlots = 3;  // of save states
constexpr int kAimSteps = 10;
// Settings::aim as DS pixels a refresh, the stick all the way.
inline float aim_speed(int aim) { return 0.6f * float(aim); }

// What is shown of it, for the display's side to draw.
struct MenuView {
    bool button = false, open = false, spanish = false, can_wide = true;
    int row = 0;
    Settings now;
    bool fine = false;  // the 3D is to be at twice the DS's size now: chosen, and no scene across both screens
    int slot = 0;       // the save state chosen
    bool can_save = false;  // in the game, not in its menus
    bool sure = false;      // the row chosen asks whether it is meant
    std::array<std::string, kSlots> slots;  // what each holds (empty: nothing)
    std::string played;                     // how long

    bool operator==(const MenuView&) const = default;
};
// Into a 960x544 picture (0xAABBGGRR): the button at its place for the layout, the window.
Rect menu_button(int layout);
void draw_menu(uint32_t* picture, const MenuView& v, int layout);

class Menu {
public:
    Menu(Settings s, std::string path, bool spanish, bool can_wide) : path_(std::move(path)) {
        view_.now = s, view_.spanish = spanish, view_.can_wide = can_wide;
    }
    // A refresh. offered: the button may be there (the pause, the main menu). Takes from `p` what is for the window, or what went down on it
    // and is still down. True if what is shown or chosen changed.
    bool step(bool offered, int layout, Pad& p);
    const MenuView& view() const { return view_; }
    const Settings& now() const { return view_.now; }
    void set_layout(int layout) { view_.now.layout = layout; }
    void set_fine(bool on) { view_.fine = on; }
    void set_slots(std::array<std::string, kSlots> s) { view_.slots = std::move(s); }
    void set_played(std::string s) { view_.played = std::move(s); }
    void set_can_save(bool on) { view_.can_save = on; }
    // What was asked of the save states, once: nothing (0), to save (1) or to load (2) the slot chosen.
    int take_asked() { return std::exchange(asked_, 0); }
    int slot() const { return view_.slot; }
    bool open() const { return view_.open; }

private:
    void change(int row, int by);
    void press(int row);
    void close();

    MenuView view_;
    std::string path_;
    bool finger_ = false, ours_ = false;  // a finger was down; it is the window's
    uint32_t held_ = 0, taken_ = 0;       // the buttons last time; those kept from the game until let go
    int stick_ = 0, asked_ = 0;
};

}  // namespace play
