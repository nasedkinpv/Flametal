#include "Hud.h"
#include "HudStyle.h"
#include "HudTextIds.h"
#include "CreatureModels.h"
#include "dk2_game/RoomFurniture.h"

#include <cctype>
#include <map>

namespace native_game {

using dk2::ui::Rect;
using dk2::ui::rgba;
using namespace hud_style;

namespace {
}  // namespace

// The Player Information table (0x423450 / 0x423460 / 0x423A80): a row a keeper, its values 1-10
// (0x4C2C30); what the viewer has not learnt (under torture, 0x4F2370) shows "-", its own always.
// Kills and deaths are shown for all [inferred: nothing teaches them]. Over 999 as "NK".
void Hud::playerInfo(dk2::ui::Ui& ui, const Input& in) {
    const Rect safe = ui.safeArea();
    const Rect button{safe.x + safe.w - kMargin - 44, safe.y + safe.h - kMargin - 88 - 52, 44, 44};
    if (ui.press(button).tapped) {
        infoOpen_ = !infoOpen_;
        briefingOpen_ = false;  // the two stand in one place
    }
    plate(ui, button, infoOpen_);
    ui.text({button.x + 17, button.y + 9}, "i", 26, infoOpen_ ? ink::accentLit : ink::text);
    if (!infoOpen_) return;
    const dk2::game::World& w = in.world;
    const auto value = [&](const dk2::game::Player& p, int info) -> std::int64_t {
        std::int64_t n = 0, levels = 0, anger = 0;
        for (const dk2::game::Creature& c : w.creatures) {
            if (c.owner != p.id || c.captive.place != dk2::game::Creature::Captivity::Place::None) continue;
            const bool imp = c.definition == in.sim.balance().workerCreature;
            if (info == 5) n += !imp;
            if (info == 6) n += imp;
            if (info == 8 || info == 10) { ++n; levels += c.level; std::int64_t a = 0; for (const std::int32_t v : c.life.anger) a += v; anger += a / 6; }
        }
        switch (info) {
        case 1: return p.creaturesKilled;
        case 2: return p.creaturesLost;
        case 3: return p.gold + p.goldSpent;
        case 4: return in.sim.balance().maxMana;
        case 5: case 6: return n;
        case 7: return std::count_if(w.traps.begin(), w.traps.end(), [&](const dk2::game::Trap& t) { return t.owner == p.id; });
        case 8: return n ? levels / n : 0;
        case 9: return p.researchDone;
        case 10: return n ? 100 - (anger / n) * 100 / 0xFFFE : 100;
        default: return 0;
        }
    };
    static const char* kHeads[10] = {"Kills", "Deaths", "Value", "Mana", "Creatures", "Imps", "Traps", "Training", "Research", "Happy"};
    std::vector<const dk2::game::Player*> rows;
    for (const dk2::game::Player& p : w.players)
        if (p.id >= dk2::game::kFirstKeeper && (p.heartSet || p.id == in.keeper)) rows.push_back(&p);
    // Over the dock and the button, its right edge on the button's: never across the dock's items.
    const hud_style::Metrics m = hud_style::Metrics::of(ui.canvas());
    const float col = std::min(70.0f, (safe.w - 2 * kMargin - 110) / 10), width = 110 + 10 * col, height = 50 + float(rows.size()) * 26;
    const float bottom = std::min(button.y, safe.y + safe.h - m.margin - m.dockHeight()) - m.gap;
    const Rect box{button.x + button.w - width, bottom - height, width, height};
    ui.press(box);
    plate(ui, box);
    for (int k = 0; k < 10; ++k) {
        const std::string head = text_.size() > std::size_t(HudText::kPlayerInfoFirstColumn + k) && !text_[std::uint32_t(HudText::kPlayerInfoFirstColumn + k)].empty() ? text_[std::uint32_t(HudText::kPlayerInfoFirstColumn + k)] : kHeads[k];
        const std::vector<std::string> lines = ui.wrap(head, 13, col - 6);
        for (std::size_t l = 0; l < lines.size() && l < 2; ++l)
            ui.text({box.x + 110 + k * col, box.y + 8 + float(l) * 15}, lines[l], 13, ink::accentLit);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const dk2::game::Player& p = *rows[i];
        const float y = box.y + 48 + float(i) * 26;
        // "Keeper" and its number (0x423460); the strings after it are a dialog's buttons, not more keepers.
        const std::string& word = text_[HudText::kKeeperLabel];
        ui.text({box.x + 10, y}, (word.empty() ? std::string("Keeper") : word) + " " + std::to_string(p.id - 2), kText,
                p.id == in.keeper ? rgba(255, 240, 210) : rgba(225, 220, 210));
        for (int k = 1; k <= 10; ++k) {
            const bool known = p.id == in.keeper || k <= 2 ||
                               (in.keeper < w.knows.size() && p.id < w.knows.size() && ((w.knows[in.keeper][p.id] >> k) & 1u));
            const std::int64_t v = known ? value(p, k) : 0;
            const std::string s = !known ? "-" : v < 1000 ? std::to_string(v) : std::to_string(v / 1000) + "K";
            ui.text({box.x + 110 + (k - 1) * col, y}, s, kText, rgba(230, 225, 215));
        }
    }
}

// What a creature is doing, in the original's words (Text.str 2596-2676, the state table's
// "%32"; 2787 "engaging in battle."). NATIVE POLICY: our jobs mapped to the nearest state's word;
// walking to its work reads as the way there where the original has one (going to bed, going for food).
static std::uint32_t activityText(const dk2::game::Creature& c, std::uint64_t now, const dk2::game::World& w) {
    using J = dk2::game::JobKind;
    using P = dk2::game::Creature::Captivity::Place;
    if (c.captive.place == P::Torture) return HudText::kBeingTortured;  // being tortured
    if (c.captive.place == P::Prison) return HudText::kHeldCaptive;   // being held captive
    if (c.down(now)) return HudText::kOutOfAction;                    // out of action
    if (c.frozen(now)) return HudText::kFrozen;
    if (c.stunned(now)) return HudText::kStunned;
    if (c.chickened(now)) return HudText::kIncapacitated;  // incapacitated
    if (c.departingSince != 0) return HudText::kLeaving;
    const bool walking = c.motion.activity == dk2::game::Activity::Walking;
    switch (c.job.kind) {
    case J::TollBell: return walking ? HudText::kAdvancing : 2920; // Crypt
    case J::CryptDance: return 2641; // dancing
    case J::Dig: return c.job.tile >= 0 && w.tiles[std::size_t(c.job.tile)].gold > 0 ? HudText::kMining : HudText::kDigging;  // mining, digging
    case J::Claim: case J::ConvertRoom: case J::AttackFloor: return HudText::kClaiming;  // claiming territory
    case J::Reinforce: return HudText::kReinforcing;
    case J::RepairWall: return HudText::kRepairing;
    case J::Deposit: return HudText::kBankingGold;      // banking Gold in Treasury
    case J::CollectGold: return HudText::kCollectingGold;
    case J::ClaimLair: return walking ? HudText::kLookingForLair : HudText::kMakingHome;  // looking for the Lair, making a home
    case J::Sleep: return walking ? HudText::kGoingToBed : HudText::kSleeping;      // going to bed, sleeping
    case J::Eat: return walking ? HudText::kGoingForFood : HudText::kEating;        // going for food, eating
    case J::Leave: return HudText::kLeaving;
    case J::Sulk: return HudText::kSulking;
    case J::AttackRoom: return HudText::kAttackingRoom;
    case J::AttackWall: return HudText::kAttackingWall;
    case J::Steal: return HudText::kStealing;
    case J::Escape: return HudText::kEscaping;
    case J::HeroMove: return HudText::kAdvancing;  // advancing
    case J::Fight: return c.job.heart != 0 ? HudText::kAttackingHeart : walking ? HudText::kLookingForBattle : HudText::kEngagingInBattle;  // attacking Dungeon Heart, looking for battle, engaging
    case J::AttackTrap: return HudText::kEngagingInBattle;
    case J::Celebrate: return HudText::kCelebrating;
    case J::Cheer: return HudText::kCheering;
    case J::ReportDanger: return HudText::kReportingDanger;
    case J::StompChicken: return walking ? HudText::kWandering : HudText::kIdle;
    case J::ReaperVictory: return HudText::kCelebrating;
    case J::Flee: return HudText::kFleeing;
    case J::Disarm: return HudText::kDisarming;
    case J::Train: return HudText::kTraining;
    case J::Research: return HudText::kResearching;
    case J::Manufacture: return HudText::kManufacturing;
    case J::Pray: return HudText::kPraying;
    case J::Gamble: return HudText::kGambling;
    case J::CollectPay: return HudText::kCollectingPay;
    case J::Rescue: return HudText::kFreeingComrades;  // freeing comrades
    case J::Guard: return walking ? HudText::kPatrolling : HudText::kGuarding;  // on patrol to a Guard Post, guarding
    case J::Torture: return HudText::kTorturing;
    case J::Explore: return HudText::kExploring;
    case J::CallToArms: return HudText::kCallToArms;
    case J::FetchCaptive: return HudText::kFetchingCaptive;   // snatching fallen enemies
    case J::DeliverCaptive: return HudText::kDeliveringCaptive; // dragging an enemy to Prison
    case J::FetchBody: case J::DeliverBody: return HudText::kCollectingBodies;  // collecting corpses
    case J::FetchCrate: return HudText::kFetchingCrate;
    case J::DeliverCrate: return HudText::kDeliveringCrate;
    case J::FetchObject: case J::DeliverObject: return HudText::kCollectingItem;  // collecting an item
    case J::Need: return walking ? HudText::kAdvancing : 0;  // a mod's need: on its way, then no word of the original's
    case J::None: break;
    }
    return c.pitTile >= 0 ? HudText::kPitFighting : walking ? HudText::kWandering : HudText::kIdle;  // pit-fighting, wandering, idle
}

// The creature under the pointer, top right: icon, name and level, health, what it does.
void Hud::creatureCard(dk2::ui::Ui& ui, const Input& in) {
    if (in.pointed == 0) return;
    const auto it = std::find_if(in.world.creatures.begin(), in.world.creatures.end(),
                                 [&](const dk2::game::Creature& c) { return c.id == in.pointed; });
    if (it == in.world.creatures.end()) return;
    const dk2::game::Creature& c = *it;
    const dk2::data::Definition* d = in.defs.creatures().find(c.definition);
    if (d == nullptr) return;
    const Rect safe = ui.safeArea();
    const Rect card{safe.x + safe.w - kMargin - 260, safe.y + kMargin, 260, 76};
    plate(ui, card);
    // Its side's colour, as over its head: an even line all round its picture (not a strip down one side).
    const Colour o = flowerColour(c.owner, in.seconds);
    const Rect picture{card.x + 14, card.y + 10, 56, 56};
    ui.frame({picture.x - 3, picture.y - 3, picture.w + 6, picture.h + 6}, rgba(0, 0, 0), 3);
    ui.frame({picture.x - 2, picture.y - 2, picture.w + 4, picture.h + 4}, rgba(o.r, o.g, o.b), 2);
    if (kCreatureIcon + 64 <= d->raw.size()) {
        const std::uint32_t icon = models_->textureId(dk2::data::fixedString(d->raw.data() + kCreatureIcon, 64));
        framed(ui, picture, icon, !models_->modPicture(icon));
    }
    const float x = card.x + 78;
    ui.text({x, card.y + 8}, text_[creatureNameText(*d)] + "  level " + std::to_string(c.level), kText,
            rgba(255, 235, 190));
    const std::int32_t hp = std::max(in.sim.stats(c.definition, c.level).hp, 1);
    const float share = std::clamp(float(c.life.health) / float(hp), 0.0f, 1.0f);
    healthBar(ui, {x, card.y + 32, 170, 8}, share);
    std::string doing = text_.size() > HudText::kEngagingInBattle ? text_[activityText(c, in.world.tick, in.world)] : std::string();
    if (!doing.empty() && doing.back() == '.') doing.pop_back();
    if (!doing.empty()) doing[0] = char(std::toupper(static_cast<unsigned char>(doing[0])));
    ui.text({x, card.y + 48}, doing, kText, rgba(220, 215, 205));
}

std::pair<std::int64_t, std::int64_t> roomCardCapacity(const dk2::game::World& w, const dk2::game::Balance& b,
                                                     const dk2::game::TerrainRules& rules, const dk2::data::Definition& def,
                                                     std::int32_t roomIndex) {
    using Place = dk2::game::Creature::Captivity::Place;
    using dk2::game::kTile;
    const auto& r = w.rooms[roomIndex];
    const auto has = [&](std::int32_t tile) {
        return tile >= 0 && std::size_t(tile) < w.tiles.size() && w.tiles[tile].roomIndex == roomIndex;
    };
    const auto in = [&](const dk2::game::Fixed3& p) {
        return w.inside(p.x / kTile, p.y / kTile) && has((p.y / kTile) * w.width + p.x / kTile);
    };
    std::int64_t used = 0;
    if (r.definition == b.treasuryRoom) {
        for (const int t : r.tiles) used += w.tiles[t].gold;
        return {used, std::int64_t(r.tiles.size()) * b.treasuryPerTile};
    }
    if (r.definition == b.hatcheryRoom) {
        for (const auto& o : w.objects) used += o.definition == b.chickenObject && in(o.position);
    } else if (r.definition == b.graveyardRoom) {
        for (const auto& body : w.bodies) used += body.carriedBy == 0 && in(body.position);
    } else {
        for (const auto& c : w.creatures) {
            if (c.carriedBy != 0 || c.life.health <= 0) continue;
            if (r.definition == b.lairRoom) used += c.owner == r.owner && has(c.life.lairTile);
            else if (r.definition == b.prisonRoom) used += c.captive.place == Place::Prison && in(c.position);
            else if (r.definition == b.tortureRoom) used += c.captive.place == Place::Torture && in(c.position);
            else if (r.definition == b.combatPitRoom) used += has(c.pitTile);
            else used += c.owner == r.owner && dk2::game::isRoomWork(c.job.kind) && has(c.job.tile);
        }
        if (r.definition == b.lairRoom)
            if (const auto* p = w.player(r.owner)) for (const auto& c : p->hand) used += has(c.life.lairTile);
    }
    return {used, dk2::game::roomCapacity(w, rules, def, r, b.behaviourOf(r.definition))};
}

// The original's info line for the pointed tile (Rooms.kwd 0x374, Terrain.kwd 0x1A0).
void Hud::tileCard(dk2::ui::Ui& ui, const Input& in) {
    const dk2::game::World& w = in.world;
    if (in.hoverTile < 0 || in.hoverTile >= std::int32_t(w.tiles.size())) return;
    const dk2::game::Tile& tile = w.tiles[std::size_t(in.hoverTile)];
    const dk2::game::TerrainRule& rule = in.sim.rules()[tile.terrain];
    std::uint16_t line = 0;
    std::map<int, std::string> value;
    if (tile.roomIndex >= 0) {
        const dk2::game::Room& room = w.rooms[std::size_t(tile.roomIndex)];
        const dk2::data::Definition* d = in.defs.rooms().find(room.definition);
        if (d == nullptr || d->raw.size() < 0x376) return;
        line = field16(*d, 0x374);
        const std::int64_t full = std::max<std::int64_t>(std::int64_t(rule.startingHealth) * std::int64_t(room.tiles.size()), 1);
        value[37] = std::to_string(std::clamp<std::int64_t>(100 - std::int64_t(room.captureDamage) * 100 / full, 0, 100));
        const auto& balance = in.sim.balance();
        if (dk2::game::isDefinition(room.definition, balance.ids.cryptRoom)) {
            for (const auto& c : w.creatures) {
                if (c.job.kind != dk2::game::JobKind::TollBell || c.owner != room.owner ||
                    c.job.tile < 0 || std::size_t(c.job.tile) >= w.tiles.size() ||
                    w.tiles[c.job.tile].roomIndex != tile.roomIndex) continue;
                const auto* cd = in.defs.creatures().find(c.definition);
                if (!cd || cd->raw.size() < kCreaturePersonalName + 2) break;
                const auto kind = field16(*cd, kCreatureName), personal = field16(*cd, kCreaturePersonalName);
                if (kind < text_.size()) value[30] = text_[kind];
                value[90] = personal && personal < text_.size() ? text_[personal] : ("#" + std::to_string(c.id));
                break;
            }
        }
        const auto [used, max] = roomCardCapacity(w, balance, in.sim.rules(), *d, tile.roomIndex);
        value[38] = std::to_string(used);
        value[39] = max == 0xFFFF ? "—" : std::to_string(max);
        const auto isPortal = [&](const dk2::game::Room& r) { return balance.kindOf(r.definition) == balance.portalRoom || balance.kindOf(r.definition) == balance.heroPortalRoom; };
        if (isPortal(room)) {
            const int portals = int(std::count_if(w.rooms.begin(), w.rooms.end(), [&](const auto& r) { return r.owner == in.keeper && isPortal(r); }));
            value[42] = std::to_string(std::count_if(w.creatures.begin(), w.creatures.end(), [&](const auto& c) { return c.owner == in.keeper && c.fromPortal; }));
            value[43] = std::to_string(balance.portalCreatureLimit(portals));
            value[44] = std::to_string(portals);
        }
        if (balance.kindOf(room.definition) == balance.casinoRoom) value[87] = room.rigged ? "Rigged" : "Generous";
        if (room.definition == in.sim.balance().heartRoom) {  // its record's line is not its own (913): "Dungeon Heart.  Health:
            line = HudText::kDungeonHeartDescription;                                     //  %37%.  Mana held: %40 / %41." - its heart's health and mana
            if (const dk2::game::Player* p = w.player(room.owner)) {
                value[37] = std::to_string(std::clamp<std::int64_t>(std::int64_t(p->heartHealth) * 100 / std::max(in.sim.balance().heartHealth, 1), 0, 100));
                value[40] = std::to_string(p->mana);
                value[41] = std::to_string(in.sim.balance().maxMana);
            }
        }
        const auto owned = std::to_string(std::count_if(w.rooms.begin(), w.rooms.end(),
                                                       [&](const auto& r) { return r.owner == in.keeper && r.definition == room.definition; }));
        for (int field : {45, 46, 47, 48, 49, 50, 51, 53, 54, 58, 61, 62, 63}) value[field] = owned;
    } else {
        const dk2::data::Definition* d = in.defs.terrain().find(tile.terrain);
        if (d == nullptr || d->raw.size() < 0x1A2) return;
        line = field16(*d, 0x1A0);
        if (rule.startingHealth > 0) value[37] = std::to_string(std::clamp(tile.health * 100 / rule.startingHealth, 0, 100));
    }
    value[66] = std::to_string(rule.manaGain);
    if (line == 0 || line >= text_.size() || text_[line].empty()) return;
    // Fill the values; drop each sentence ("  "-separated) still holding an unknown one.
    std::string shown, raw = text_[line];
    if (tile.roomIndex >= 0) {  // a mod's room shares its base's line: put its own name there ("Temples owned" too)
        const std::uint16_t own = w.rooms[std::size_t(tile.roomIndex)].definition;
        const auto name = [&](const dk2::data::Definition& d) {  // Rooms.kwd 886: a Text.str id
            const std::uint16_t id = d.raw.size() >= 888 ? field16(d, 886) : std::uint16_t(0);
            return id != 0 && id < text_.size() ? text_[id] : std::string();
        };
        const std::string to = name(*in.defs.rooms().find(own));
        if (!to.empty() && raw.find(to) == std::string::npos)
            for (const dk2::data::Definition& d : in.defs.rooms().all()) {
                const std::string from = name(d);
                if (d.id == own || d.raw.size() < 0x376 || field16(d, 0x374) != line || from.empty() || raw.find(from) == std::string::npos) continue;
                for (std::size_t at = 0; (at = raw.find(from, at)) != std::string::npos; at += to.size()) raw.replace(at, from.size(), to);
                break;
            }
    }
    for (std::size_t at = 0; at < raw.size();) {
        std::size_t end = raw.find(".  ", at);
        end = end == std::string::npos ? raw.size() : end + 1;
        std::string sentence = raw.substr(at, end - at), out;
        bool known = true;
        for (std::size_t k = 0; k < sentence.size(); ++k) {
            if (sentence[k] == '%' && k + 1 < sentence.size() && std::isdigit(static_cast<unsigned char>(sentence[k + 1]))) {
                std::size_t e = k + 1;
                while (e < sentence.size() && std::isdigit(static_cast<unsigned char>(sentence[e]))) ++e;
                const auto it = value.find(std::stoi(sentence.substr(k + 1, e - k - 1)));
                if (it == value.end()) { known = false; break; }
                out += it->second;
                k = e - 1;
            } else out += sentence[k];
        }
        if (known) shown += (shown.empty() ? "" : "  ") + out;
        at = end;
        while (at < raw.size() && raw[at] == ' ') ++at;
    }
    if (shown.empty()) return;
    const Rect safe = ui.safeArea();
    const std::vector<std::string> lines = ui.wrap(shown, kText, 300);
    // No plate behind it: the words on the map, edged dark, its side's colour a small square before them.
    const Rect card{safe.x + safe.w - kMargin - 320, safe.y + kMargin, 320, 16 + float(lines.size()) * (kText + 4)};
    const Colour o = owner(tile.owner);
    const Rect swatch{card.x, card.y + 8 + (kText - 9) / 2, 9, 9};
    ui.fill({swatch.x - 1, swatch.y - 1, swatch.w + 2, swatch.h + 2}, rgba(0, 0, 0, 200));
    ui.fill(swatch, rgba(o.r, o.g, o.b));
    for (std::size_t k = 0; k < lines.size(); ++k) label(ui, {card.x + 16, card.y + 8 + float(k) * (kText + 4)}, lines[k], kText, ink::text);
}

}  // namespace native_game
