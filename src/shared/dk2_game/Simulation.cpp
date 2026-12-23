#include <chrono>
#include "dk2_game/Simulation.h"
#include "dk2_game/NeedTrace.h"
#include "dk2_game/WorkerTrace.h"
#include "dk2_game/DebugCommands.h"

#include <charconv>

#include <algorithm>

namespace dk2::game {

namespace {

data::Variables loadVariables(const data::GameDefinitions& defs, const World& world, const GameOverrides& overrides,
                              std::vector<std::string>& unknown) {
    data::Variables v;
    v.load(defs.globalVariables(), world.variables);
    for (const auto& [name, value] : overrides.variables)
        if (!v.setMisc(name, value)) unknown.push_back(name);
    return v;
}

}  // namespace

Simulation::Simulation(const data::GameDefinitions& defs, World& world, std::uint64_t seed, const GameOverrides& overrides)
    : unknownOverrides_(), defs_(defs), world_(world), rules_(defs), paths_(rules_),
      balance_(resolveBalance(defs, loadVariables(defs, world, overrides, unknownOverrides_))) {
    balance_.workerPriorities = overrides.workerPriorities;
    world_.rng = Random(seed);
    for (const auto& [terrain, tint] : terrainTints(defs, overrides)) balance_.terrainTint[terrain] = tint;
    for (const GameOverrides::NewRoom& n : overrides.newRooms) {  // a mod's room behaves as its base until its own keys say otherwise
        const data::Definition* room = defs.rooms().findByName(n.name);
        const data::Definition* base = defs.rooms().findByName(n.base);
        if (room != nullptr && base != nullptr) balance_.roomBehaviour[room->id] = balance_.behaviourOf(base->id);
        if (room != nullptr && base != nullptr && n.works && room->id < balance_.roomKind.size()) balance_.roomKind[room->id] = balance_.kindOf(base->id);
    }
    for (const GameOverrides::RoomPlacement& pl : overrides.roomPlacements) {  // objects round a room's centre
        const data::Definition* room = defs.rooms().findByName(pl.room);
        const data::Definition* object = defs.objects().findByName(pl.object);
        if (room == nullptr || object == nullptr) {
            unknownOverrides_.push_back("rooms." + pl.room + (pl.alongWalls ? ".along_walls." : ".around_centre.") + pl.object);
            continue;
        }
        (pl.alongWalls ? balance_.roomBehaviour[room->id].alongWalls : balance_.roomBehaviour[room->id].aroundCentre).push_back({object->id, pl.dx, pl.dy, pl.yaw});
    }
    for (const auto& override : overrides.policy) {
        const auto& fields = policyFields();
        const auto it = std::find_if(fields.begin(), fields.end(),
                                     [&](const PolicyField& f) { return override.first == f.key; });
        if (it == fields.end()) unknownOverrides_.push_back(override.first);
        else balance_.policy.*(it->member) = override.second;
    }
    stats_.build(defs_, balance_.variables, overrides.creatures, &unknownOverrides_);
    for (const GameOverrides::Need& n : overrides.needs) {  // mods' needs: a rule changed, or a new one (timed, at a room)
        auto it = std::find_if(balance_.needs.begin(), balance_.needs.end(), [&](const NeedRule& r) { return r.key == n.key; });
        if (it == balance_.needs.end()) {
            NeedRule fresh;
            fresh.key = n.key;
            fresh.order = 100;
            fresh.interrupts = originalNeeds().front().interrupts;
            it = balance_.needs.insert(balance_.needs.end(), fresh);
        }
        NeedRule& r = *it;
        const std::pair<const char*, std::int32_t NeedRule::*> numbers[] = {
            {"order", &NeedRule::order}, {"percent", &NeedRule::percent}, {"retry_turns", &NeedRule::retryTurns},
            {"every_seconds", &NeedRule::everySeconds}, {"stay_seconds", &NeedRule::staySeconds}, {"heal_percent", &NeedRule::healPercent},
            {"calm", &NeedRule::calm}, {"anger_per_turn", &NeedRule::angerPerTurn}, {"animation", &NeedRule::animation},
            {"interior", &NeedRule::interior}, {"centre", &NeedRule::centre}, {"drunk_percent", &NeedRule::drunkPercent},
            {"drunk_seconds", &NeedRule::drunkSeconds}};
        for (const auto& number : n.numbers) {
            const std::string& key = number.first;
            const std::int32_t value = number.second;
            const auto field = std::find_if(std::begin(numbers), std::end(numbers), [&](const auto& f) { return key == f.first; });
            if (key == "enabled") r.enabled = value != 0;
            else if (field != std::end(numbers)) r.*(field->second) = value;
            else unknownOverrides_.push_back("needs." + n.key + "." + key);
        }
        if (!n.animationName.empty()) r.animationName = n.animationName;
        if (!n.room.empty()) {
            if (const data::Definition* d = defs_.rooms().findByName(n.room)) r.room = d->id;
            else unknownOverrides_.push_back("needs." + n.key + ".room");
        }
        if (n.hasInterrupts) {
            r.interrupts = 0;
            for (const std::string& name : n.interrupts) {
                const auto job = std::find_if(std::begin(kNeedJobNames), std::end(kNeedJobNames), [&](const NeedJobName& j) { return name == j.name; });
                if (job != std::end(kNeedJobNames)) r.interrupts |= NeedRule::bit(job->kind);
                else unknownOverrides_.push_back("needs." + n.key + ".interrupts." + name);
            }
        }
        if (n.hasCreatures) {
            r.creatures.clear();
            for (const std::string& name : n.creatures) {
                if (const data::Definition* d = defs_.creatures().findByName(name)) {
                    r.creatures.push_back(d->id);
                    for (const data::Definition& made : defs_.creatures().all())  // a mod's creature made from it (the Overseer from the Mistress) too
                        if (made.origin == d->name) r.creatures.push_back(made.id);
                } else unknownOverrides_.push_back("needs." + n.key + ".creatures." + name);
            }
        }
    }
    std::stable_sort(balance_.needs.begin(), balance_.needs.end(), [](const NeedRule& a, const NeedRule& b) { return a.order < b.order; });
    for (const GameOverrides::Unique& u : overrides.uniques) {  // mods' unique creature patterns
        const data::Definition* d = defs_.creatures().findByName(u.creature);
        if (d == nullptr || u.grid.empty()) { unknownOverrides_.push_back("unique_creatures." + u.creature); continue; }
        balance_.uniques.erase(std::remove_if(balance_.uniques.begin(), balance_.uniques.end(),
                                              [&](const UniquePattern& p) { return p.creature == d->id; }),
                               balance_.uniques.end());
        balance_.uniques.push_back({d->id, u.keyRoom, u.keyTiles, u.grid});
    }
    for (const GameOverrides::RuleOverride& o : overrides.rules) {  // shots, creature spells and rooms by their names
        if (o.bank == "messages") {
            const char* end = o.name.data() + o.name.size();
            const bool hex = o.name.compare(0, 2, "0x") == 0;
            unsigned id = 0;
            const auto result = std::from_chars(o.name.data() + (hex ? 2 : 0), end, id, hex ? 16 : 10);
            if (result.ec == std::errc{} && result.ptr == end && id < 256) {
                auto rule = world_.messageRule(std::uint8_t(id));
                if (setPlayerMessageField(rule, o.key, o.value)) {
                    world_.messageOverrides_[std::uint8_t(id)] = rule;
                    continue;
                }
            }
            unknownOverrides_.push_back(o.bank + "." + o.name + "." + o.key);
            continue;
        }
        if (o.bank == "ai_checks" || o.bank == "ai_processes" || o.bank == "ai_needs") {
            AiProfile& profile = o.player == 0 ? balance_.ai : balance_.aiByPlayer.try_emplace(o.player, balance_.ai).first->second;
            if (!profile.set(o.bank, o.name, o.key, o.value)) unknownOverrides_.push_back(o.bank + "." + o.name + "." + o.key);
            continue;
        }
        if (o.bank == "rooms") {
            const data::Definition* d = defs_.rooms().findByName(o.name);
            std::int32_t value = o.value;  // an object or effect by name (ritual_object = "Bath Fountain")
            if (!o.ref.empty()) {
                const data::Definition* named = o.key == "ritual_object" ? defs_.objects().findByName(o.ref)
                                                : o.key == "ritual_effect" ? defs_.bank(data::DefinitionKind::Effects).findByName(o.ref) : nullptr;
                value = named != nullptr ? std::int32_t(named->id) : -1;
            }
            if (d == nullptr || value < 0 || !setRoomField(balance_.roomBehaviour[d->id], o.key, value))
                unknownOverrides_.push_back(o.bank + "." + o.name + "." + o.key);
            continue;
        }
        const bool shot = o.bank == "shots";
        const data::Definition* d = (shot ? defs_.bank(data::DefinitionKind::Shots) : defs_.bank(data::DefinitionKind::CreatureSpells)).findByName(o.name);
        bool known = false;
        if (d != nullptr && shot) {
            if (const auto it = balance_.shots.find(ShotRule::from(*d).id); it != balance_.shots.end()) known = setShotField(it->second, o.key, o.value);
        } else if (d != nullptr) {
            if (const auto it = balance_.creatureSpells.find(CreatureSpellRule::from(*d).id); it != balance_.creatureSpells.end()) {
                std::int32_t value = o.value;  // shot = "Ice Bolt": a Shots.kwd name
                if (!o.ref.empty())
                    if (const data::Definition* s = defs_.bank(data::DefinitionKind::Shots).findByName(o.ref)) value = ShotRule::from(*s).id;
                known = setCreatureSpellField(it->second, o.key, value);
            }
        }
        if (!known) unknownOverrides_.push_back(o.bank + "." + o.name + "." + o.key);
    }
    if (world_.creaturePool.empty()) world_.creaturePool = balance_.variables.creaturePool();
    for (const GameOverrides::NewCreature& n : overrides.newCreatures)  // its pool for every keeper
        if (const data::Definition* d = defs_.creatures().findByName(n.name); d != nullptr && n.pool > 0 && world_.tick == 0)
            for (const Player& p : world_.players)
                if (p.id >= kFirstKeeper) world_.creaturePool.push_back({d->id, std::uint32_t(n.pool), p.id});
    if (world_.availability.empty()) world_.availability = balance_.variables.availability();
    for (const GameOverrides::NewRoom& n : overrides.newRooms)  // a mod's room: every keeper may build it
        if (const data::Definition* d = defs_.rooms().findByName(n.name); d != nullptr && world_.tick == 0)
            for (const Player& p : world_.players)
                if (p.id >= kFirstKeeper) data::setAvailability(world_.availability, data::AvailabilityKind::Room, p.id, d->id, data::AvailabilityValue::Available);
    for (const GameOverrides::NewDefence& n : overrides.newDefences)  // a mod's door or trap: every keeper may make it
        if (const data::Definition* d = (n.door ? defs_.doors() : defs_.traps()).findByName(n.name); d != nullptr && world_.tick == 0)
            for (const Player& p : world_.players)
                if (p.id >= kFirstKeeper)
                    data::setAvailability(world_.availability, n.door ? data::AvailabilityKind::Door : data::AvailabilityKind::Trap, p.id, d->id,
                                          data::AvailabilityValue::Available);
    if (world_.tick == 0)
        for (const auto& chosen : overrides.playerFactions) {
            const PlayerId id = chosen.first;
            const std::string& name = chosen.second;
            const auto f = std::find_if(overrides.factions.begin(), overrides.factions.end(), [&](const auto& g) { return g.name == name; });
            if (f == overrides.factions.end() || world_.player(id) == nullptr) { unknownOverrides_.push_back("factions." + name); continue; }
            if (!f->creatures.empty()) {  // its pool instead of the level's
                world_.creaturePool.erase(std::remove_if(world_.creaturePool.begin(), world_.creaturePool.end(),
                                                         [&](const data::CreaturePoolEntry& e) { return e.player == id; }),
                                          world_.creaturePool.end());
                for (const auto& [creature, count] : f->creatures)
                    if (const data::Definition* d = defs_.creatures().findByName(creature)) world_.creaturePool.push_back({d->id, std::uint32_t(count), id});
                    else unknownOverrides_.push_back("factions." + name + ".creatures." + creature);
                world_.anyByPortal.push_back(id);
            }
            static const std::pair<const char*, std::pair<data::AvailabilityKind, data::DefinitionKind>> kinds[] = {
                {"rooms", {data::AvailabilityKind::Room, data::DefinitionKind::Rooms}},
                {"spells", {data::AvailabilityKind::Spell, data::DefinitionKind::KeeperSpells}},
                {"traps", {data::AvailabilityKind::Trap, data::DefinitionKind::Traps}},
                {"doors", {data::AvailabilityKind::Door, data::DefinitionKind::Doors}},
            };
            for (const auto& only : f->only) {
                const std::string& list = only.first;
                const std::vector<std::string>& names = only.second;
                const auto k = std::find_if(std::begin(kinds), std::end(kinds), [&](const auto& e) { return list == e.first; });
                if (k == std::end(kinds)) { unknownOverrides_.push_back("factions." + name + "." + list); continue; }
                for (const data::Definition& d : defs_.bank(k->second.second).all())
                    if (std::find(names.begin(), names.end(), d.name) == names.end()) {
                        world_.forbidden.push_back({k->second.first, id, d.id, data::AvailabilityValue::Unavailable});
                        data::setAvailability(world_.availability, k->second.first, id, d.id, data::AvailabilityValue::Unavailable);
                    }
            }
        }
    if (world_.alliances.empty())
        for (const data::AllianceEntry& e : balance_.variables.alliances()) world_.alliances.push_back({PlayerId(e.a), PlayerId(e.b)});
    // Starting gold goes into the keepers' storage rooms (what does not fit is lost).
    if (world_.tick == 0) {
        SystemContext ctx = context();
        // Heroes the level puts in a keeper's Prison or Torture Chamber are its
        // captives from the start (Level6a's Guards; NATIVE POLICY: by where
        // they stand); so is any creature placed ACT_AS_DROPPED (flag 0x40,
        // 0x50BDB1 -> 0x46F1F0's room switch) in another's - Alcatraz's armies
        // in the heroes' prisons.
        for (Creature& c : world_.creatures) {
            const int x = c.position.x / kTile, y = c.position.y / kTile;
            if (!world_.inside(x, y) || world_.tile(x, y).roomIndex < 0) continue;
            const Room& r = world_.rooms[std::size_t(world_.tile(x, y).roomIndex)];
            const bool dropped = (c.heroFlags & 0x40) && r.owner != c.owner;
            if (!dropped && (c.owner >= kFirstKeeper || r.owner < kFirstKeeper)) continue;
            if (balance_.kindOf(r.definition) == balance_.prisonRoom) c.captive = {Creature::Captivity::Place::Prison, r.owner, 0};
            else if (balance_.kindOf(r.definition) == balance_.tortureRoom) c.captive = {Creature::Captivity::Place::Torture, r.owner, 0};
        }
        for (Player& p : world_.players) {
            if (p.id < kFirstKeeper) continue;
            const std::int64_t start = p.gold;
            p.gold = 0;
            storeGold(ctx, p.id, static_cast<std::int32_t>(start));
        }
    }
}


int Simulation::advance(double seconds, int maxTicks) {
    carry_ += seconds * kTicksPerSecond;
    int ran = 0;
    bool waited = false;
    while (carry_ >= 1.0 && ran < maxTicks) {
        if (gate) {
            const int go = gate();
            if (go == 0) { waited = true; break; }
            if (go < 0) { carry_ -= 1.0; ++ran; continue; }  // the step is taken with no tick (a paused network game)
        }
        tick();
        if (ticked) ticked();
        carry_ -= 1.0;
        ++ran;
    }
    // A stall is dropped instead of fast-forwarded - but a tick that waited on the network is owed: the
    // time is kept (a few ticks of it) and made up when the others' turns come, or every late turn would
    // cost the game its pace for good.
    if (carry_ >= 1.0) carry_ = waited ? std::min(carry_, 4.0) : 0.0;
    return ran;
}

void Simulation::apply(SystemContext& ctx, const Command& command) {
    if (debug_command::is(command.kind)) {  // the debug tab's (DebugCommands.h)
        applyDebugCommand(ctx, command);
        return;
    }
    if (command.kind == Command::Kind::PlayOn) {  // won, and staying: its keeper plays again, the win kept
        if (Player* p = world_.player(command.player); p != nullptr && command.player < 8) {
            world_.script.playingOn |= std::uint8_t(1u << command.player);
            if (p->status == Player::Status::Won) p->status = Player::Status::Playing;
        }
        return;
    }
    if (command.kind == Command::Kind::PressButton) {
        raisePlayerEvent(world_, command.player, std::uint8_t(data::TriggerCondition::GuiButtonPressed), static_cast<std::uint8_t>(command.x),
                         static_cast<std::uint8_t>(command.room));
        return;
    }
    // The possessed creature's controls carry no map position (x, y are its walk).
    switch (command.kind) {
    case Command::Kind::SteerPossessed:
        if (const Player* p = world_.player(command.player); p != nullptr && p->possessing != 0) {
            const Creature::Steer steer{std::int16_t(std::clamp(command.x, -1000, 1000)), std::int16_t(std::clamp(command.y, -1000, 1000))};
            const float heading = float(command.room) * 6.283185307f / 65536.0f;
            for (Creature& c : world_.creatures)
                if (c.id == p->possessing) { c.steer = steer; c.motion.heading = heading; }
            for (Object& o : world_.objects)
                if (o.id == p->possessing && o.possessed) { o.steer = steer; o.heading = heading; }
        }
        break;
    case Command::Kind::StrikePossessed:
        if (const Player* p = world_.player(command.player); p != nullptr && p->possessing != 0)
            for (Creature& c : world_.creatures)
                if (c.id == p->possessing) possessedStrike(ctx, c);
        break;
    case Command::Kind::EndPossession:
        endPossession(ctx, command.player);
        break;
    case Command::Kind::JailBreakPossessed:
        if (const Player* p = world_.player(command.player); p != nullptr && p->possessing != 0)
            for (const Creature& c : world_.creatures)
                if (c.id == p->possessing) { releasePrisoners(ctx, prisonAhead(world_, balance_, c), true, 0); break; }
        break;
    case Command::Kind::CastPossessed:
        if (const Player* p = world_.player(command.player); p != nullptr && p->possessing != 0)
            for (Creature& c : world_.creatures)
                if (c.id == p->possessing) { possessedCast(ctx, c, command.room); break; }
        break;
    case Command::Kind::PickUpCreature:  // x is its id, no tile
        if (command.player < 8) pickUpCreature(ctx, command.player, EntityId(command.x));
        return;
    case Command::Kind::MapCastSpell:  // x is the creature under the hand: cast at its tile, on it
        if (command.player < 8) for (const Creature& c : world_.creatures) {
            if (c.id != EntityId(command.x)) continue;
            const int x = c.position.x / kTile, y = c.position.y / kTile;
            if (world_.inside(x, y) && world_.exploredBy(y * world_.width + x, command.player))
                castSpell(ctx, command.player, static_cast<std::uint8_t>(command.room), x, y, c.id);
            break;
        }
        return;
    case Command::Kind::MapPickCreature: case Command::Kind::MapSlapCreature:
        if (command.player < 8 && command.x != 0) for (const auto& c:world_.creatures) {
            if (c.id!=EntityId(command.x)) continue;
            const int x=c.position.x/kTile,y=c.position.y/kTile;
            if (!world_.inside(x,y) || !world_.exploredBy(y*world_.width+x,command.player)) return;
            if (command.kind==Command::Kind::MapSlapCreature) slap(ctx,command.player,x,y,c.id);
            else pickUp(ctx,command.player,x,y,false,c.id);
            return;
        }
        return;
    default: break;
    }
    if (command.kind == Command::Kind::SteerPossessed || command.kind == Command::Kind::StrikePossessed ||
        command.kind == Command::Kind::EndPossession || command.kind == Command::Kind::CastPossessed ||
        command.kind == Command::Kind::JailBreakPossessed)
        return;
    if (!world_.inside(command.x, command.y) || command.player >= 8) return;
    Tile& tile = world_.tile(command.x, command.y);
    // The hand acts on explored tiles only (0x59946B, 0x42D249); digging
    // orders go into the fog too (below).
    const bool seen = world_.exploredBy(command.y * world_.width + command.x, command.player);
    if (command.kind != Command::Kind::CancelCallToArms && command.kind != Command::Kind::TagDig &&
        command.kind != Command::Kind::UntagDig && !seen)
        return;
    const std::uint8_t bit = static_cast<std::uint8_t>(1u << command.player);
    switch (command.kind) {
    case Command::Kind::TagDig:
        // 0x512D20: a seen tile is tagged if it can be dug (lists 1 dig / 2
        // gold); an unseen one whatever it is (list 11) - what it is shows when
        // the fog lifts (runVisibility drops the tag then if it cannot be dug).
        if ((!seen || rules_[tile.terrain].canDig() || rules_[tile.terrain].mineable()) && !(tile.tagged & bit)) {
            tile.tagged |= bit;
            wakeWorkers(ctx, command.player);
        }
        break;
    case Command::Kind::UntagDig:
        tile.tagged &= static_cast<std::uint8_t>(~bit);
        break;
    case Command::Kind::PlaceRoom:
        placeRoom(ctx, command.player, command.x, command.y, command.room);
        break;
    case Command::Kind::SellRoom:
        sellRoomTile(ctx, command.player, command.x, command.y);
        break;
    case Command::Kind::PressButton:  // handled above
        break;
    case Command::Kind::PickUp:
    case Command::Kind::PickUpGround:
        pickUp(ctx, command.player, command.x, command.y, command.kind==Command::Kind::PickUpGround);
        break;

    case Command::Kind::Drop:
        dropFromHand(ctx, command.player, command.x, command.y);
        break;
    case Command::Kind::Slap:
        slap(ctx, command.player, command.x, command.y);
        break;
    case Command::Kind::CastSpell:
        castSpell(ctx, command.player, static_cast<std::uint8_t>(command.room), command.x, command.y);
        break;
    case Command::Kind::CancelCallToArms:
        cancelCallToArms(ctx, command.player);
        break;
    case Command::Kind::PlaceDoor:
    case Command::Kind::PlaceTrap:
        placeDefence(ctx, command.player, command.kind == Command::Kind::PlaceDoor ? DefenceKind::Door : DefenceKind::Trap,
                     static_cast<std::uint8_t>(command.room), command.x, command.y);
        wakeWorkers(ctx, command.player);  // a blueprint wants its crate
        break;
    case Command::Kind::SellDefence:
        sellDefence(ctx, command.player, command.x, command.y);
        break;
    case Command::Kind::SteerPossessed: case Command::Kind::StrikePossessed: case Command::Kind::EndPossession:
    case Command::Kind::CastPossessed: case Command::Kind::PickUpCreature: case Command::Kind::MapPickCreature: case Command::Kind::MapSlapCreature:
    case Command::Kind::PlayOn: case Command::Kind::JailBreakPossessed:  // handled above
    case Command::Kind::MapCastSpell:
        break;  // applied above
    case Command::Kind::ToggleRoomSwitch: {
        if (!world_.inside(command.x, command.y)) break;
        if (std::any_of(world_.objects.begin(), world_.objects.end(), [&](const Object& o) {  // the Hero Level Selector
                return isDefinition(o.definition, balance_.ids.heroLevelSelector) && o.position.x / kTile == command.x && o.position.y / kTile == command.y;
            })) {
            SystemContext ctx = context();
            stepToolboxLevel(ctx, +1);
            break;
        }
        const std::int32_t ri = world_.tile(command.x, command.y).roomIndex;
        if (ri < 0) break;
        Room& r = world_.rooms[std::size_t(ri)];
        const data::Definition* def = defs_.rooms().find(r.definition);
        if (r.owner != command.player || def == nullptr || !roomSwitchAt(world_, rules_, *def, r, command.y * world_.width + command.x)) break;
        if (balance_.kindOf(r.definition) == balance_.prisonRoom) {  // 0x4E3680
            r.open = !r.open;
            world_.addNotice(command.player, r.open ? PlayerMessage::kPrisonOpened : PlayerMessage::kPrisonClosed, r.definition);
            world_.addSound(data::DefinitionKind::Rooms, r.definition, r.open ? 234 : 233, World::tileCenter(command.x, command.y));  // 0xEA / 0xE9
            if (!r.open && r.doorOpen()) r.doorClosedAt = world_.tick;  // shutting it shuts an open door too
        } else {
            r.rigged = !r.rigged;  // 0x4D69D0
        }
        break;
    }
    case Command::Kind::ToggleDoorLock:
        for (Door& d : world_.doors)
            if (d.x == command.x && d.y == command.y && d.owner == command.player && !d.blueprint) {
                d.locked = !d.locked;
                world_.addSound(data::DefinitionKind::Doors, d.definition, d.locked ? SoundEvent::DoorLock : SoundEvent::DoorUnlock,
                                World::tileCenter(d.x, d.y));
            }
        break;
    }
}

std::int32_t Simulation::addGold(PlayerId player, std::int32_t amount) {
    SystemContext ctx = context();
    return storeGold(ctx, player, amount);
}

void Simulation::tick(NeedTrace* needs, WorkerTrace* workers) {
    if (needs) needs->entries.clear();
    if (workers) workers->entries.clear();
    SystemContext ctx = context();
    ctx.workerTrace = workers;
    const bool finale = world_.reaperVictory() != nullptr;
    if (!finale) for (const Command& c : pending_) {
        if (log_ != nullptr) log_->push_back({world_.tick, c});
        apply(ctx, c);
    }
    pending_.clear();
    for (Creature& c : world_.creatures) {
        c.previous = c.position;
        initHealth(ctx, c);  // before the scripts read it (CREATURE_HEALTH, PLAYER_CREATURES)
    }
    if (!finale) runTriggers(ctx);
    if (runReaperVictory(ctx)) {
        runMovement(ctx);
        ++world_.tick;
        return;
    }
    // Each system, timed when asked (systemTimes); otherwise just run.
    std::size_t slot = 0;
    const auto timed = [&](const char* name, auto&& system) {
        if (systemTimes == nullptr) { system(); return; }
        const auto start = std::chrono::steady_clock::now();
        system();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (systemTimes->names.size() <= slot) {
            systemTimes->names.push_back(name);
            systemTimes->total.push_back(0);
            systemTimes->worst.push_back(0);
            systemTimes->worstTick.push_back(0);
        }
        systemTimes->total[slot] += ms;
        if (ms > systemTimes->worst[slot]) { systemTimes->worst[slot] = ms; systemTimes->worstTick[slot] = world_.tick; }
        ++slot;
    };
    timed("ComputerKeepers", [&] { runComputerKeepers(ctx); });
    timed("Crypts", [&] { runCrypts(ctx); });
    timed("Mana", [&] { runMana(ctx); });
    timed("ReaperStomps", [&] { runReaperStomps(ctx); });
    timed("SpellEffects", [&] { runSpellEffects(ctx); });
    timed("ShotEffects", [&] { runShotEffects(ctx); });
    timed("Shots", [&] { runShots(ctx); });
    timed("Hatcheries", [&] { runHatcheries(ctx); });
    timed("Wildlife", [&] { runWildlife(ctx); });
    timed("Bridges", [&] { runBridges(ctx); });
    timed("RoomSparks", [&] { runRoomSparks(ctx); });
    timed("PetDungeon", [&] { runPetDungeon(ctx); });
    timed("Combat", [&] { runCombat(ctx); });
    timed("Battles", [&] { runBattles(ctx); });
    timed("Hearts", [&] { runHearts(ctx); });
    timed("CombatPits", [&] { runCombatPits(ctx); });
    timed("Defences", [&] { runDefences(ctx); });
    timed("Defeated", [&] { runDefeated(ctx); });
    timed("Workshop", [&] { runWorkshop(ctx); });
    timed("Portals", [&] { runPortals(ctx); });
    timed("Creatures", [&] { runCreatures(ctx, needs); });
    timed("Auras", [&] { runAuras(ctx); });
    timed("Work", [&] { runWork(ctx); });
    timed("Heroes", [&] { runHeroes(ctx); });
    timed("Workers", [&] { runWorkers(ctx); });
    timed("Wander", [&] { runWander(ctx); });
    timed("Movement", [&] { runMovement(ctx); });
    timed("Visibility", [&] { runVisibility(ctx); });
    ++world_.tick;
}

}  // namespace dk2::game
