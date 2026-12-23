#include "DebugTab.h"

#include "CreatureModels.h"
#include "HudStyle.h"
#include "dk2_game/DebugCommands.h"

#include <string>

namespace native_game {

using namespace hud_style;

namespace {

constexpr std::size_t kRoomIcon = 32;  // Rooms.kwd: its panel picture (as PanelModel.cpp)

PanelItem button(const PanelContext& c, const std::string& key, const std::string& title, std::uint32_t icon, dk2::game::Command command) {
    PanelItem item;
    item.key = "debug:" + key;
    item.title = title;
    item.icon = icon;
    item.bare = true;  // the game's small signs
    item.picks = false;
    command.player = c.keeper;
    item.commands.push_back(command);
    return item;
}

std::uint32_t iconAt(const PanelContext& c, const dk2::data::Definition& d, std::size_t at) {
    return at + 64 <= d.raw.size() && d.raw[at] != 0 ? c.models.textureId(dk2::data::fixedString(d.raw.data() + at, 64)) : 0u;
}

}  // namespace

void debugItems(const PanelContext& c, std::vector<PanelItem>& out) {
    namespace dc = dk2::game::debug_command;
    using Command = dk2::game::Command;
    std::uint32_t treasury = 0;
    if (const dk2::data::Definition* d = c.defs.rooms().find(c.sim.balance().treasuryRoom)) treasury = iconAt(c, *d, kRoomIcon);
    out.push_back(button(c, "gold", "Gold +10000", c.models.textureId("Icon-Gold"), {dc::kAddGold, 0, 10000, 0}));
    out.push_back(button(c, "fill", "Fill the treasuries", treasury, {dc::kFillStores}));
    out.push_back(button(c, "mana", "Full mana", c.models.textureId("gui\\icons\\info\\Mana"), {dc::kFullMana}));
    out.push_back(button(c, "level", "Every creature one level up", c.models.textureId("gui\\jobs\\expert\\Training"), {dc::kLevelUp}));
    out.push_back(button(c, "reveal", "Reveal the map", c.models.textureId("gui\\icons\\info\\Map_Percent"), {dc::kRevealMap}));
    // Every creature kind with a picture (the records' and the mods'), to spawn where the view looks.
    const int x = int(c.cameraX), y = int(c.cameraY);
    for (const dk2::data::Definition& d : c.defs.creatures().all()) {
        const std::uint32_t icon = iconAt(c, d, kCreatureIcon);
        if (icon == 0) continue;
        const std::uint16_t nameId = field16(d, kCreatureName);
        const std::string name = nameId < c.text.size() && !c.text[nameId].empty() ? c.text[nameId] : d.name;
        PanelItem item = button(c, "spawn:" + std::to_string(d.id), "Spawn " + name, icon, Command{dc::kSpawnCreature, 0, x, y, d.id});
        item.bare = false;     // a creature's icon: its frame painted in
        item.glow = ink::glowCreature;
        item.creature = d.id;  // one card a kind, though uniques share their kind's picture
        out.push_back(std::move(item));
    }
}

}  // namespace native_game
