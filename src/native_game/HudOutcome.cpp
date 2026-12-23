#include "Hud.h"
#include "HudStyle.h"
#include "HudTextIds.h"

#include "dk2_ui/Widgets.h"

#include <cmath>
#include <cstdio>

namespace native_game {

using dk2::ui::Rect;
using dk2::ui::rgba;
using namespace hud_style;

std::pair<std::int32_t, std::int32_t> levelSpecials(const dk2::game::World& w, const dk2::game::Player& keeper) {
    const auto unclaimed = [&](const dk2::game::Object& o) {
        return o.definition >= 117 && o.definition <= 129 && o.owner == keeper.id && o.id != keeper.pendingSpecial;
    };
    const auto missed = std::count_if(w.objects.begin(), w.objects.end(), unclaimed) +
                        std::count_if(keeper.heldObjects.begin(), keeper.heldObjects.end(), unclaimed);
    return {keeper.specialsFound, keeper.specialsFound + std::int32_t(missed)};
}

// The level is over for this keeper: the screen dims and a panel says how,
// with a button on. NATIVE POLICY: our words until the original's outcome
// screens are ported.
void Hud::outcome(dk2::ui::Ui& ui, const Input& in, Action& action) {
    if (in.outcome == Input::Outcome::None) return;
    const bool won = in.outcome == Input::Outcome::Won;
    const Rect all{0, 0, ui.canvas().x, ui.canvas().y};
    ui.press(all);  // the map takes nothing meanwhile
    ui.fill(all, rgba(0, 0, 0, 120));
    const std::uint16_t said = won ? wonSpeech_ : lostSpeech_;
    const std::vector<std::string> lines = said ? ui.wrap(speech_[said], kText, 460) : std::vector<std::string>{};
    // The level's statistics and Evil Rating (0x53C520, 0x4BF211, 0x4C0280), counted as the original.
    const dk2::game::World& w = in.world;
    const dk2::game::Player* me = w.player(in.keeper);
    std::vector<std::pair<std::string, std::string>> stats;
    std::string rating;
    if (me != nullptr) {
        std::int64_t land = 0, commanded = 0, levels = 0, captives = 0;
        for (const dk2::game::Tile& t : w.tiles) land += t.owner == in.keeper;
        for (const dk2::game::Creature& c : w.creatures) {
            if (c.owner == in.keeper && c.captive.place == dk2::game::Creature::Captivity::Place::None) { ++commanded; levels += c.level; }
            if (c.captive.jailer == in.keeper && c.captive.place != dk2::game::Creature::Captivity::Place::None && c.owner != in.keeper) ++captives;
        }
        const std::int64_t kills = me->creaturesKilled - me->heroesDestroyed + captives, heroes = me->heroesDestroyed;
        const double training = commanded ? double(levels) / double(commanded) : 0.0;
        const std::uint64_t seconds = w.tick / dk2::game::kTicksPerSecond;
        const auto label = [&](std::uint32_t id, const char* fallback) { return text_.size() > id && !text_[id].empty() ? text_[id] : std::string(fallback); };
        const auto [found, total] = levelSpecials(w, *me);
        char clock[32], train[16];
        std::snprintf(clock, sizeof clock, "%llu:%02llu", static_cast<unsigned long long>(seconds / 60), static_cast<unsigned long long>(seconds % 60));
        std::snprintf(train, sizeof train, "%.1f", training);
        stats = {{label(HudText::kTimeTaken, "Time Taken"), clock},
                 {label(HudText::kKeepersVanquished, "Enemy Keepers Vanquished"), std::to_string(me->heartsDestroyed)},
                 {label(HudText::kEnemyCreaturesKilled, "Enemy Creatures Killed"), std::to_string(kills)},
                 {label(HudText::kHeroesDestroyed, "Heroes Destroyed"), std::to_string(heroes)},
                 {label(HudText::kRoomsCaptured, "Rooms Captured"), std::to_string(me->roomsTakenOver)},
                 {label(HudText::kLandOwned, "Land Owned"), std::to_string(land)},
                 {label(HudText::kGoldMined, "Gold Mined"), std::to_string(me->goldMined)},
                 {label(HudText::kManaStored, "Mana Stored"), std::to_string(me->mana)},
                 {label(HudText::kItemsManufactured, "Items Manufactured"), std::to_string(me->itemsManufactured)},
                 {label(HudText::kCreaturesCommanded, "Creatures Commanded"), std::to_string(commanded)},
                 {label(HudText::kCreaturesConverted, "Creatures Converted"), std::to_string(me->creaturesConverted)},
                 {label(HudText::kCreatureTraining, "Creature Training"), train},
                 {label(HudText::kSpecialsFound, "Specials Found"), std::to_string(found) + " / " + std::to_string(total)}};
        const std::int64_t score = 1000 * me->heartsDestroyed + 40 * kills + 50 * heroes + 5 * me->roomsTakenOver + me->roomExtraPoints + 5 * land +
                                   me->goldMined + 2 * me->mana + 5 * me->itemsManufactured + 20 * commanded + 40 * me->creaturesConverted +
                                   std::int64_t(training * 50);
        // The rank (0x4C0280): its percentage from these, x LEVEL_RATING / 4096, to 100.
        static constexpr int kHearts[5] = {0, 6, 8, 9, 10};
        double p = 40 + (me->heartsDestroyed <= 4 ? kHearts[me->heartsDestroyed] : 0) + std::floor((training - 1) * 10 / 9) -
                   std::floor(133 / (double(kills + heroes) + 13.3)) + std::floor(-83 / (double(commanded) + 8.3)) -
                   std::floor(33 / (double(me->roomsTakenOver) + 3.3)) - std::floor(67 / (double(me->itemsManufactured) + 6.7)) + (won ? 10 : 0) +
                   std::floor(90 / (double(me->creaturesLost) + 9)) - std::floor(33 / (double(me->creaturesConverted) + 3.3)) + 10;
        const double average = 60.0 * in.sim.balance().variables.misc(dk2::data::Misc::AVERAGE_TIME, 30), taken = double(seconds);
        p += taken <= average / 3 ? 10 : taken < 2 * average ? 12 - 6 * taken / average : 0;
        p = std::floor(p * in.sim.balance().variables.misc(dk2::data::Misc::LEVEL_RATING, 4096) / 4096);
        if (p >= 100 || p < 0) p = 100;
        const std::uint32_t rank = p < 18 ? HudText::kRankFirst : p < 34 ? HudText::kRank2 : p < 51 ? HudText::kRank3 : p < 68 ? HudText::kRank4 : p < 83 ? HudText::kRank5 : HudText::kRank6;
        static const char* kRanks[6] = {"Sniveller", "Underling", "Apprentice", "Deviant", "Master Keeper", "Immortal"};
        stats.push_back({label(HudText::kEvilRating, "Total Evil Rating For Level"), std::to_string(score)});
        rating = label(rank, kRanks[rank - HudText::kRankFirst]);
    }
    const float h = 160 + float(lines.size()) * (kText + 4) + float(stats.size()) * (kText + 3) + (rating.empty() ? 0 : 34);
    const Rect box{all.w / 2 - 250, all.h / 2 - h / 2, 500, h};
    dk2::ui::Theme theme;  // the menus' panel and buttons
    if (!won) theme.edge = rgba(150, 60, 48);
    dk2::ui::panel(ui, theme, box);
    const std::string title = won ? "Victory" : "Defeat";
    ui.text({box.x + (box.w - ui.textWidth(title, 36)) / 2, box.y + 18}, title, 36, won ? ink::gilt : rgba(230, 80, 60));
    dk2::ui::rule(ui, theme, {box.x + 30, box.y + 62, box.w - 60, 1});
    for (std::size_t i = 0; i < lines.size(); ++i)
        ui.text({box.x + 20, box.y + 70 + float(i) * (kText + 4)}, lines[i], kText, rgba(230, 220, 200));
    float sy = box.y + 76 + float(lines.size()) * (kText + 4);
    for (const auto& [name, value] : stats) {
        ui.text({box.x + 30, sy}, name, kText, rgba(210, 190, 150));
        ui.text({box.x + box.w - 30 - ui.textWidth(value, kText), sy}, value, kText, rgba(255, 235, 190));
        sy += kText + 3;
    }
    if (!rating.empty()) ui.text({box.x + (box.w - ui.textWidth(rating, 26)) / 2, sy + 4}, rating, 26, ink::gilt);
    // A button per way on: the next level, each branch to choose from, or again.
    std::vector<std::string> labels;
    if (!won) labels.push_back("Try again");
    else if (in.next.size() <= 1) labels.push_back("Continue");
    else
        for (const std::string& l : in.next) {  // a branch: each way by its number and land ("11a - Sparklydell")
            const std::string t = levelTitle(*files_, l);
            labels.push_back(t.empty() ? l : t.rfind("Level ", 0) == 0 ? t.substr(6) : t);
        }
    if (won) labels.push_back("Play on");  // stay in the level, endless (NATIVE: the original ends it)
    const float bw = std::min(200.0f, (box.w - 20) / float(labels.size()) - 10);
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const Rect button{box.x + (box.w - float(labels.size()) * (bw + 10) + 10) / 2 + float(i) * (bw + 10), box.y + box.h - 58, bw, 40};
        theme.text = ui.textWidth(labels[i], 20) <= button.w - 12 ? 20.0f : 14.0f;  // a long name: the smaller font
        if (!dk2::ui::button(ui, theme, button, labels[i])) continue;
        if (won && i + 1 == labels.size()) { action.playOn = true; continue; }
        (won ? action.continueGame : action.retry) = true;
        action.choice = int(i);
    }
}

}  // namespace native_game
