#pragma once
// The original's movies on the screen: one of the player's own Data/Movies files, whole and in its 4:3 shape
// between black bars, with its sound; Esc, Space, Enter or a press ends it. Which movie follows which level, and
// the movies the game's own menu had, are here too. A movie that is missing or damaged is never an error of the
// game's: open() says so and what was to follow it follows at once.
#include "Audio.h"
#include "GameSession.h"
#include "SkipPress.h"
#include "dk2_data/Movie.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace native_game {

// The movie after a campaign level is won (its file's name, no ending): the level's number says which, so the
// lands of a branch (6a and 6b) share one, and the last level has the outro. Empty: none (a secret level, a
// pet dungeon, a skirmish map).
std::string movieAfter(const std::string& level);
// A movie's file; empty: this game folder has none of that name.
std::string movieFile(const dk2::data::DataFiles& files, const std::string& name);

// The movies there are to watch again, in the original's order: the intro, a movie a campaign step, the outro.
struct MovieEntry {
    std::string movie, picture, title;
    bool seen = false;  // earned: the intro always, the others once their level is won
};
std::vector<MovieEntry> movieEntries(const dk2::data::DataFiles& files, const std::function<bool(const std::string& level)>& won);

class MoviePlayer {
public:
    static std::unique_ptr<MoviePlayer> open(const dk2::data::DataFiles& files, const std::string& name, Audio& audio, std::string& error);
    ~MoviePlayer();
    // One frame of it. False once it is over or was ended, and what ended it is let go of: that press is
    // the movie's own, not the next screen's.
    bool frame(const DK2MInputState& input, double now, std::uint32_t viewW, std::uint32_t viewH, GameSession::Frame& out);
    void skip() { press_.end(); }  // a finger

    static constexpr int kChannel = 3;  // beside Sounds' speech, music and ambience

private:
    explicit MoviePlayer(Audio& audio) : audio_(audio) {}
    void show(std::size_t picture);

    Audio& audio_;
    dk2::data::Movie movie_;
    Pcm sound_;
    std::string name_;
    double start_ = -1;  // when its first picture was shown
    bool ready_ = false, stopped_ = false;
    SkipPress press_;
    std::vector<std::uint8_t> pixels_, bytes_;
    dk2::ui::Ui ui_;
};

}  // namespace native_game
