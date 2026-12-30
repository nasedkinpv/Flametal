#pragma once
// What a won campaign level gives, as the original shows it before the level's movie: on black, one after
// another, the picture of each new room, trap or door as a block that comes tumbling out of the distance in
// green sparks, and the narrator's sentence on it ("Devise new spells in the Library"). The pictures, the voice and the words are the game's own files'.
#include "Audio.h"
#include "CreatureModels.h"
#include "GameSession.h"
#include "SkipPress.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace native_game {

struct Unlock {
    const char* name;
    const char* picture;  // EngineTextures, by name
    int line;             // Speech.str's, from nothing, as the mentor speaks it (Sounds::advisor)
};
// The level's own record of it (its .kwd, info +0x63B3: up to four numbers), for a campaign's level; none for any other.
std::vector<Unlock> unlocksOf(const dk2::data::DataFiles& files, const std::string& level);
const Unlock* unlockOf(std::uint8_t number);  // nullptr: no such number

class UnlockScene {
public:
    // nullptr where the level gives nothing, or a file of the game's cannot be read (`error` says which).
    static std::unique_ptr<UnlockScene> open(const dk2::data::DataFiles& files, const std::string& level, Sounds& sounds, const Settings* settings, std::string& error);
    // One frame. False once every one was shown or a press ended it, and that press is let go of.
    bool frame(const DK2MInputState& input, double now, std::uint32_t viewW, std::uint32_t viewH, float density, GameSession::Frame& out);
    void skip() { press_.end(); }

    // Measured on the original (Level 1's two): the tumble, and each one's whole time where no voice sets it.
    static constexpr double kTumble = 0.56, kEach = 3.05, kLast = 4.4;
    static constexpr double kPause = 0.25, kLongest = 12;  // after the narrator; a line that never ends

private:
    UnlockScene(Sounds& sounds, const Settings* settings) : sounds_(sounds), settings_(settings) {}
    void block(std::uint32_t texture, double t, float x, float y, float side);
    void sparks(double t, std::uint32_t seed, float x, float y, float side);

    Sounds& sounds_;
    const Settings* settings_;
    CreatureModels models_;
    Hud hud_;  // the fonts
    dk2::ui::Ui ui_;
    std::vector<Unlock> unlocks_;
    std::vector<std::uint32_t> textures_;
    std::string level_, foot_;
    SkipPress press_;
    bool sent_ = false, ready_ = false;
    int shown_ = -1;         // the one on
    double began_ = 0;       // since when
    bool named_ = false;     // the narrator was asked for his line
    std::uint32_t said_ = 0; // ... this one (Sounds::spokenDone); 0: none is heard
    double spokenAt_ = -1;   // when it ended
    std::vector<std::uint8_t> bytes_;
};

}  // namespace native_game
