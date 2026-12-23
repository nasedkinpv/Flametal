#pragma once
// The Options screens: a tab a settings group, a row a setting, each row's
// widget from its SettingSpec (toggle, slider, choice) - no screen is written
// by hand for a setting. A change goes to `changed` at once (the app applies
// what takes effect now and saves the file). With `mods`, a Mods tab: each
// one on or off (Settings::mods), then `changed("mods")`.
#include "Mods.h"
#include "Settings.h"
#include "dk2_ui/Screens.h"

#include <functional>
#include <memory>
#include <string>

namespace native_game::ui {

std::unique_ptr<dk2::ui::Screen> optionsScreen(Settings& settings, std::function<void(const std::string& key)> changed,
                                               std::vector<ModInfo> mods = {});

}  // namespace native_game::ui
