// What play leaves on the card: the game's save, the save states, the time played and the log, written by a thread of its own, as the card may take tens of
// milliseconds over a write.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace play {

class Keeper {
public:
    // The save in `dir`/azee.sav; `seed`: where it comes from the first time (the bench's). The log's file: `log`.
    Keeper(std::filesystem::path dir, std::filesystem::path seed, std::filesystem::path log);
    ~Keeper();  // (writes what it has)

    std::vector<uint8_t> load_save() const;

    // The game wrote its save memory, at `data` (which stays its own, and is written piece by piece)...
    void saving(const uint8_t* data, size_t size);
    // ...and once a refresh: when it has been still for a moment, it is copied and goes to the card. True: just now.
    bool frame();
    void hurry();  // a save not copied yet, now: the memory is about to go
    void log(const std::string& text);
    unsigned saves() const;

    // The save states: slot-N.state beside the save, and in slot-N.txt a line to tell them by.
    void state(int slot, std::vector<uint8_t> data, const std::string& what);
    std::vector<uint8_t> load_state(int slot) const;
    std::string state_line(int slot) const;  // empty: none there
    int state_written();  // once: 1 it is on the card, -1 it could not be; else 0
    // A state was loaded, and its save with it: the file of now is kept, once the game writes the next, as .before-state.
    void state_loaded();

    // Seconds played of each of the game's two files (time.txt).
    std::array<double, 2> load_time() const;
    void time(const std::array<double, 2>& seconds);

private:
    struct Shared;
    Shared* s_;
};

}  // namespace play
