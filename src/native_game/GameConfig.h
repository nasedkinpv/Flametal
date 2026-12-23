#pragma once
// Game overrides from TOML files (config/game.toml, mods/<name>/game.toml),
// applied in order, later files winning:
//
//   [variables]                     # names from dk2_data/VariableTypes.h
//   PAY_DAY_FREQUENCY_SECONDS = 300
//
//   [creatures.Goblin]              # Creatures.kwd name, or "*" for all
//   melee_damage = 200              # keys: dk2_game/CreatureStats.cpp statFields()
//
//   [policy]                        # numbers not in the data: dk2_game/Systems.h Policy
//   meal_seconds = 3                # keys: policyFields() in dk2_game/Balance.cpp
//
//   [creatures.Goblin]              # job tables: [[Creatures.kwd job id, chance %], ...]
//   happy_jobs = [[4, 60], [9, 40]] # also unhappy_jobs (2), angry_jobs (3)
//
//   [ai.Master]                     # skirmish difficulty presets, or [ai."*"]
//   attack_skill_level = 6          # keys: setAiField() in dk2_game/ComputerKeeperPresets.h
//
//   [text]                          # Text.str strings by id
//   2771 = "Imp"
#include "dk2_game/Simulation.h"

#include <string>

namespace native_game {

bool loadGameConfig(const std::string& path, dk2::game::GameOverrides& out, std::string& error);

}  // namespace native_game
