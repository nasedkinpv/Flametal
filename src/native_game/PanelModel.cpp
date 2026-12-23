#include "PanelModel.h"
#include "dk2_data/DataFiles.h"

#include "CreatureModels.h"
#include "DebugTab.h"
#include "HudStyle.h"
#include "dk2_game/Defences.h"
#include "dk2_game/Spells.h"
#include "dk2_ui/Ui.h"

#if defined(__clang__)  // toml11's literal operators, deprecated spelling (GCC has no such warning)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-literal-operator"
#endif
#include "toml.hpp"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <algorithm>
#include <cctype>
#include <map>

namespace native_game {

using dk2::ui::rgba;
using namespace hud_style;
using namespace dk2::game::creature_flag;

namespace {

constexpr std::size_t kRoomName = 886, kRoomIcon = 32, kRoomHelp = 0x37C;
constexpr std::size_t kSpellName = 230, kSpellIcon = 32, kSpellUpgradedIcon = 288;  // KeeperSpells.kwd: its ArtResources, plain and upgraded
constexpr std::size_t kTrapName = 510, kTrapIcon = 116;
constexpr std::size_t kDoorName = 572, kDoorIcon = 116;
constexpr std::size_t kCreaturePortrait = 0xD40;  // Creatures.kwd: its "-bg" picture, twice as high as wide

using dk2::data::lower;

// "kind:what": what is "*", a record id or a record name (any case).
struct Selector {
    std::string kind, what;
    bool takes(const dk2::data::Definition& d) const {
        if (what == "*") return true;
        if (!what.empty() && std::all_of(what.begin(), what.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
            return d.id == std::stoul(what);
        return lower(d.name) == what;
    }
    static Selector parse(const std::string& s) {
        const std::size_t colon = s.find(':');
        if (colon == std::string::npos) return {lower(s), "*"};
        std::string what = lower(s.substr(colon + 1));
        while (!what.empty() && what.front() == ' ') what.erase(what.begin());
        return {lower(s.substr(0, colon)), what};
    }
};

// A record the keeper's panel offers: a name and an icon of its own. The hero doors and traps, the
// spare "Magic Door" trap and the One Shot Reaper have none (their name is Text 0 "Jelly", or another
// record's icon). NATIVE POLICY: the original's own panel rule is not traced.
bool panelRecord(const dk2::data::Definition& d, std::size_t nameAt, std::size_t iconAt) {
    return d.raw.size() >= nameAt + 2 && (d.raw[nameAt] | d.raw[nameAt + 1] << 8) != 0 && d.raw.size() >= iconAt + 64 && d.raw[iconAt] != 0;
}

bool available(const PanelContext& c, dk2::data::AvailabilityKind kind, std::uint16_t id) {
    return c.world.usable(kind, c.keeper, id, c.sim.balance().everythingAvailable);
}

std::uint32_t icon(const PanelContext& c, const dk2::data::Definition& d, std::size_t at) {
    return at + 64 <= d.raw.size() && d.raw[at] != 0 ? c.models.textureId(dk2::data::fixedString(d.raw.data() + at, 64)) : 0u;
}

std::string title(const PanelContext& c, const dk2::data::Definition& d, std::size_t at) {
    const std::uint16_t id = field16(d, at);
    return id < c.text.size() && !c.text[id].empty() ? c.text[id] : d.name;
}

// Which of a creature view's columns a creature counts in: 0..2.
int viewColumn(const dk2::game::Creature& c, int view, const dk2::game::Simulation& sim) {
    using J = dk2::game::JobKind;
    const J k = c.job.kind;
    switch (view) {
    case 1: {  // jobs: idle, working (rooms, a worker's chores), other
        if (k == J::None || k == J::Explore) return 0;
        const bool chore = (k >= J::Dig && k <= J::AttackFloor) || (k >= J::CollectGold && k <= J::DeliverObject);
        return dk2::game::isRoomWork(k) || chore ? 1 : 2;
    }
    case 2: return c.inCombat() ? 0 : k == J::Guard ? 1 : 2;  // fighting, guarding, not fighting
    case 3: return std::min(c.life.mood(sim.stats(c.definition, c.level).unhappyPercent), 2);  // happy, unhappy, angry
    default: return 0;
    }
}

void rooms(const PanelContext& c, const Selector& s, std::vector<PanelItem>& out) {
    for (const dk2::data::Definition& d : c.defs.rooms().all()) {
        const dk2::game::RoomRule r = dk2::game::RoomRule::from(d);
        // The keeper's rooms carry HUD help text ids at 0x37C; the heart, portals, hero gates and
        // hero-only rooms have none. NATIVE POLICY: that field, read as "can be built from the panel".
        if (!s.takes(d) || r.cost <= 0 || field16(d, kRoomHelp) == 0 || !available(c, dk2::data::AvailabilityKind::Room, d.id)) continue;
        PanelItem item;
        item.key = "room:" + std::to_string(d.id);
        item.tool = {Tool::Room, d.id};
        item.icon = icon(c, d, kRoomIcon);
        item.shade = std::uint32_t(c.sim.balance().behaviourOf(d.id).tint) & 0xFFFFFFu;
        item.glow = ink::glowRoom;
        item.title = title(c, d, kRoomName);
        item.cost = r.cost;
        item.flashType = 1;
        item.flashId = d.id;
        out.push_back(std::move(item));
    }
}

void spells(const PanelContext& c, const Selector& s, std::vector<PanelItem>& out) {
    const dk2::game::Player* p = c.world.player(c.keeper);
    for (const dk2::data::Definition& d : c.defs.bank(dk2::data::DefinitionKind::KeeperSpells).all()) {
        if (!s.takes(d) || !available(c, dk2::data::AvailabilityKind::Spell, d.id) || !panelRecord(d, kSpellName, kSpellIcon)) continue;
        const dk2::game::KeeperSpellRule rule = dk2::game::KeeperSpellRule::from(d);
        PanelItem item;
        item.key = "spell:" + std::to_string(d.id);
        item.tool = {Tool::Spell, d.id};
        item.icon = icon(c, d, kSpellIcon);
        item.title = title(c, d, kSpellName);
        item.cost = rule.manaCost;
        item.mana = true;
        item.glow = ink::glowSpell;
        item.flashType = 5;
        item.flashId = d.id;
        if (p != nullptr) {
            const auto st = p->spells.find(std::uint8_t(d.id));
            // Researched a second time: the record's second picture (gui\spells\<name>-2, its sign in gold) in
            // a gold frame, as the game's own second picture has painted in.
            // Being researched again (the keeper's research points towards its current entry; 4: a spell).
            const auto& order = c.sim.balance().variables.researchOrder();
            if (p->researchTarget >= 0 && p->researchTarget < std::int32_t(order.size()) && order[std::size_t(p->researchTarget)].type == 4 &&
                order[std::size_t(p->researchTarget)].id == d.id && p->researchPoints > 0)
                item.upgrading = std::clamp(float(p->researchPoints) / float(std::max<std::uint32_t>(order[std::size_t(p->researchTarget)].points, 1)), 0.0f, 1.0f);
            if (st != p->spells.end() && st->second.upgraded) {
                item.gold = true;
                if (const std::uint32_t second = icon(c, d, kSpellUpgradedIcon); second != 0) item.icon = second;
            }
            const std::uint64_t span = std::uint64_t(std::max(rule.rechargeSeconds, 0)) * dk2::game::kTicksPerSecond;
            if (st != p->spells.end() && st->second.lastCast != 0 && span > 0 && c.world.tick < st->second.lastCast + span)
                item.recharge = float(st->second.lastCast + span - c.world.tick) / float(span);
        }
        out.push_back(std::move(item));
    }
}

void defences(const PanelContext& c, const Selector& s, bool doors, std::vector<PanelItem>& out) {
    const dk2::game::DefenceKind kind = doors ? dk2::game::DefenceKind::Door : dk2::game::DefenceKind::Trap;
    const std::size_t nameAt = doors ? kDoorName : kTrapName, iconAt = doors ? kDoorIcon : kTrapIcon;
    bool shop = false;  // the keeper has a workshop (0x412FC0: without one every item is grey)
    for (const dk2::game::Room& r : c.world.rooms) shop = shop || (r.owner == c.keeper && r.definition == c.sim.balance().workshopRoom);
    for (const dk2::data::Definition& d : (doors ? c.defs.doors() : c.defs.traps()).all()) {
        if (!s.takes(d) || !available(c, doors ? dk2::data::AvailabilityKind::Door : dk2::data::AvailabilityKind::Trap, d.id) ||
            !panelRecord(d, nameAt, iconAt))
            continue;
        PanelItem item;
        item.key = (doors ? "door:" : "trap:") + std::to_string(d.id);
        item.tool = {doors ? Tool::Door : Tool::Trap, d.id};
        item.icon = icon(c, d, iconAt);
        item.title = title(c, d, nameAt);
        item.cost = doors ? dk2::game::DoorRule::from(d).goldCost : dk2::game::TrapRule::from(d).goldCost;
        item.glow = doors ? ink::glowDoor : ink::glowTrap;
        item.flashType = doors ? 3 : 4;
        item.flashId = d.id;
        item.idle = !shop;
        item.stock = 0;
        for (const dk2::game::Object& o : c.world.objects)
            item.stock += o.crate.is && o.owner == c.keeper && o.crate.kind == std::uint8_t(kind) && o.crate.type == d.id;
        // What the workshops are making: the keeper's orders in turn, their points towards the first (read only).
        if (const dk2::game::Player* p = c.world.player(c.keeper)) {
            for (const dk2::game::Player::ManufactureOrder& o : p->manufacture) item.ordered += o.kind == std::uint8_t(kind) && o.type == d.id;
            if (!p->manufacture.empty() && p->manufacture.front().kind == std::uint8_t(kind) && p->manufacture.front().type == d.id)
                item.making = std::clamp(float(p->manufactureProgress) / float(std::max(p->manufacture.front().required, 1)), 0.0f, 1.0f);
        }
        out.push_back(std::move(item));
    }
}

// The kinds of creature the keeper has, each with its counts in the tab's view (Text 1959-1986): the
// total, or idle / working / other, fighting / guarding / not fighting, happy / unhappy / angry.
void creatures(const PanelContext& c, const Selector& s, std::vector<PanelItem>& out) {
    const std::uint32_t ink = rgba(255, 240, 200), grey = rgba(185, 185, 185), green = rgba(120, 230, 120), amber = rgba(240, 200, 80),
                        red = rgba(240, 90, 90), blue = rgba(120, 180, 230);
    const std::uint32_t colours[4][3] = {{ink, 0, 0}, {grey, green, blue}, {red, amber, grey}, {green, amber, red}};
    const int view = std::clamp(c.view, 0, 3), columns = view == 0 ? 1 : 3;
    std::map<std::uint16_t, PanelItem> kinds;
    for (const dk2::game::Creature& cr : c.world.creatures) {
        if (cr.owner != c.keeper || cr.life.health <= 0) continue;
        // A unique creature has no column of its own: it is counted under its kind (0x418669, 0x494360).
        std::uint16_t kind = cr.definition;
        if (const dk2::data::Definition* d = c.defs.creatures().find(kind);
            d != nullptr && d->raw.size() >= kFlagsAt + 4 && (dk2::data::le32(d->raw.data() + kFlagsAt) & kUnique) != 0 && d->raw[kBaseKind] != 0)
            kind = d->raw[kBaseKind];
        PanelItem& item = kinds[kind];
        if (item.counts.empty()) {
            item.counts.resize(std::size_t(columns));
            for (int k = 0; k < columns; ++k) item.counts[std::size_t(k)].colour = colours[view][k];
        }
        item.counts[std::size_t(viewColumn(cr, view, c.sim))].ids.push_back(cr.id);
    }
    // Columns in the records' own order (Creatures.kwd 0xCF6: Imp, Goblin, Warlock, Firefly, ...; 0x418669).
    constexpr std::size_t kPanelOrder = 0xCF6;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> order;  // order, kind
    for (const auto& [id, item] : kinds) {
        const dk2::data::Definition* d = c.defs.creatures().find(id);
        order.push_back({d != nullptr && d->raw.size() >= kPanelOrder + 2 ? std::uint16_t(d->raw[kPanelOrder] | d->raw[kPanelOrder + 1] << 8) : id, id});
    }
    std::sort(order.begin(), order.end());
    for (const auto& [rank, id] : order) {
        PanelItem& item = kinds[id];
        const dk2::data::Definition* d = c.defs.creatures().find(id);
        if (d == nullptr || !s.takes(*d)) continue;
        item.key = "creature:" + std::to_string(id);
        item.picks = false;
        item.creature = id;
        item.icon = icon(c, *d, kCreatureIcon);
        item.portrait = icon(c, *d, kCreaturePortrait);
        item.title = title(c, *d, kCreatureName);
        item.flashType = 2;
        item.flashId = id;
        out.push_back(std::move(item));
    }
}

}  // namespace

bool PanelTab::has(const std::string& kind) const {
    return std::any_of(items.begin(), items.end(), [&](const std::string& s) { return Selector::parse(s).kind == kind; });
}

PanelRegistry::PanelRegistry() {
    // The original panel (FLASH_BUTTON widgets 0xF8 creatures, 0xFB rooms, 0xFA spells, 0xF9 workshop).
    tabs_ = {
        {"creatures", "Creatures", 305, "gui\\tabs\\t-creatures", {"creature:*"}, 0xF8, {}},
        {"rooms", "Rooms", 315, "gui\\tabs\\t-rooms", {"room:*"}, 0xFB, {}},
        {"spells", "Keeper Spells", 1811, "gui\\tabs\\t-spells", {"spell:*"}, 0xFA, {}},
        {"workshop", "Workshop", 467, "gui\\tabs\\t-workshop", {"door:*", "trap:*"}, 0xF9, {}},
    };
}

void PanelRegistry::add(PanelTab tab, const std::string& after) {
    remove(tab.key);
    const auto at = std::find_if(tabs_.begin(), tabs_.end(), [&](const PanelTab& t) { return t.key == after; });
    tabs_.insert(at == tabs_.end() ? tabs_.end() : at + 1, std::move(tab));
}

void PanelRegistry::remove(const std::string& key) {
    tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(), [&](const PanelTab& t) { return t.key == key; }), tabs_.end());
}

void PanelRegistry::order(const std::vector<std::string>& keys) {
    std::stable_sort(tabs_.begin(), tabs_.end(), [&](const PanelTab& a, const PanelTab& b) {
        const auto rank = [&](const PanelTab& t) { return std::find(keys.begin(), keys.end(), t.key) - keys.begin(); };
        return rank(a) < rank(b);
    });
}

void PanelRegistry::apply(const HudConfig& config) {
    for (const HudConfig::Tab& t : config.tabs) add(t.tab, t.after);
    for (const std::string& key : config.hide) remove(key);
    if (!config.order.empty()) order(config.order);
}

void PanelRegistry::collect(const PanelTab& tab, const PanelContext& ctx, std::vector<PanelItem>& out) const {
    for (const std::string& text : tab.items) {
        const Selector s = Selector::parse(text);
        if (s.kind == "room") rooms(ctx, s, out);
        else if (s.kind == "spell") spells(ctx, s, out);
        else if (s.kind == "door") defences(ctx, s, true, out);
        else if (s.kind == "trap") defences(ctx, s, false, out);
        else if (s.kind == "creature") creatures(ctx, s, out);
        else if (s.kind == "debug") debugItems(ctx, out);
    }
    if (tab.collect) tab.collect(ctx, out);
    // One of a kind: the first with a picture stands for the rest (records sharing another's icon
    // - but not a mod's room in its own colour).
    std::vector<std::pair<std::uint32_t, std::uint32_t>> seen;
    out.erase(std::remove_if(out.begin(), out.end(),
                             [&](const PanelItem& i) {
                                 if (i.creature != 0 || i.icon == 0) return false;
                                 const std::pair<std::uint32_t, std::uint32_t> look{i.icon, i.shade};
                                 if (std::find(seen.begin(), seen.end(), look) != seen.end()) return true;
                                 seen.push_back(look);
                                 return false;
                             }),
              out.end());
}

bool loadHudConfig(const std::string& path, HudConfig& out, std::string& error) {
    try {
        const toml::value root = toml::parse(path);
        if (!root.contains("hud")) return true;
        const toml::value& hud = root.at("hud");
        const auto strings = [](const toml::value& v) {
            std::vector<std::string> list;
            for (const toml::value& s : v.as_array()) list.push_back(s.as_string());
            return list;
        };
        if (hud.contains("tab"))
            for (const toml::value& t : hud.at("tab").as_array()) {
                HudConfig::Tab tab;
                tab.tab.key = t.at("key").as_string();
                tab.tab.title = t.contains("title") ? std::string(t.at("title").as_string()) : tab.tab.key;
                if (t.contains("title_text")) tab.tab.titleText = std::uint32_t(t.at("title_text").as_integer());
                if (t.contains("icon")) tab.tab.icon = t.at("icon").as_string();
                if (t.contains("glow")) tab.tab.glow = std::uint32_t(t.at("glow").as_integer()) & 0xFFFFFFu;
                if (t.contains("items")) tab.tab.items = strings(t.at("items"));
                if (t.contains("after")) tab.after = t.at("after").as_string();
                out.tabs.push_back(std::move(tab));
            }
        if (hud.contains("tabs")) {
            const toml::value& tabs = hud.at("tabs");
            if (tabs.contains("hide"))
                for (std::string& s : strings(tabs.at("hide"))) out.hide.push_back(std::move(s));
            if (tabs.contains("order")) out.order = strings(tabs.at("order"));
        }
        if (hud.contains("colours")) {
            const toml::value& colours = hud.at("colours");
            if (colours.contains("players")) {
                out.players.clear();
                for (const toml::value& c : colours.at("players").as_array())
                    out.players.push_back({std::uint8_t(c.at(0).as_integer()), std::uint8_t(c.at(1).as_integer()), std::uint8_t(c.at(2).as_integer())});
            }
            if (colours.contains("rainbow_neutral")) out.rainbowNeutral = colours.at("rainbow_neutral").as_boolean() ? 1 : 0;
        }
        return true;
    } catch (const std::exception& e) {
        error = path + ": " + e.what();
        return false;
    }
}

}  // namespace native_game
