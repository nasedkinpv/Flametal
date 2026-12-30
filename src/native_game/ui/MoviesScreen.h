#pragma once
// The movies to watch again, as the original's own menu had them: the game's film-strip pictures
// (FrontEnd.WAD, Mov_Shots), a question mark for one not earned yet. A picture pressed is played.
#include "MoviePlayer.h"
#include "dk2_ui/Screens.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace native_game::ui {

struct MovieWords { std::string title = "View Movies", unavailable = "Unavailable"; };  // (the game's own, Text.str)

// Every picture the screen shows, for the menu to load with its own.
std::vector<std::string> moviePictures(const std::vector<MovieEntry>& movies);
std::unique_ptr<dk2::ui::Screen> moviesScreen(std::vector<MovieEntry> movies, MovieWords words, std::function<void(const std::string& movie)> play);

}  // namespace native_game::ui
