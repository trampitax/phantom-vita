// What play leaves on the card: the game's save and the log, written by a thread of its own, as the card may take tens of
// milliseconds over a write.
#pragma once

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

private:
    struct Shared;
    Shared* s_;
};

}  // namespace play
