#include "GameConfig.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

#if defined(__clang__)  // toml11's literal operators, deprecated spelling (GCC has no such warning)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-literal-operator"
#endif
#include "toml.hpp"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace native_game {

namespace {
dk2::game::WorkerPriorities::Order workerOrder(const std::string& phase, const toml::value& value) {
    using T = dk2::game::WorkerTask;
    static constexpr std::pair<const char*, T> names[] = {
        {"rescue", T::Rescue}, {"corpse", T::Corpse}, {"dig", T::Dig}, {"claim", T::Claim},
        {"convert_room", T::ConvertRoom}, {"attack_floor", T::AttackFloor}, {"crate", T::Crate},
        {"reinforce", T::Reinforce}, {"repair", T::Repair}, {"collect_gold", T::Gold},
        {"loose_object", T::LooseObject}, {"fog_dig", T::FogDig},
    };
    const std::string where = "workers." + phase + ": ";
    if (!value.is_array()) throw std::runtime_error(where + "expected an array of task names");
    dk2::game::WorkerPriorities::Order order;
    for (const auto& item : value.as_array()) {
        if (!item.is_string()) throw std::runtime_error(where + "expected a task name");
        const std::string& name = item.as_string();
        const auto it = std::find_if(std::begin(names), std::end(names), [&](const auto& entry) { return name == entry.first; });
        if (it == std::end(names)) throw std::runtime_error(where + "unknown task '" + name + "'");
        if (std::find(order.begin(), order.end(), it->second) != order.end()) throw std::runtime_error(where + "duplicate task '" + name + "'");
        order.push_back(it->second);
    }
    return order;
}
} // namespace

bool loadGameConfig(const std::string& path, dk2::game::GameOverrides& out, std::string& error) {
    try {
        const toml::value root = toml::parse(path);
        // A number, or a name the game resolves (spell1 = "Ice Blast", shot = "Ice Bolt").
        const auto stat = [&](const std::string& creature, const std::string& key, const toml::value& value) {
            if (value.is_string()) out.creatures.push_back({creature, key, 0, value.as_string()});
            else out.creatures.push_back({creature, key, static_cast<std::int32_t>(value.as_integer()), {}});
        };
        const auto rule = [&](const std::string& bank, const std::string& name, const std::string& key, const toml::value& value) {
            if (value.is_string()) out.rules.push_back({bank, name, key, 0, value.as_string()});
            else out.rules.push_back({bank, name, key, static_cast<std::int32_t>(value.as_integer()), {}});
        };
        if (root.contains("variables"))
            for (const auto& [name, value] : root.at("variables").as_table())
                out.variables.emplace_back(name, static_cast<std::int32_t>(value.as_integer()));
        // A creature's key: a number or a name, or a whole job table - happy_jobs = [[job, chance], ...]
        // ([job, chance, mood]: [policy] job_mood_scale), the rest of the table emptied.
        const auto creatureKey = [&](const std::string& creature, const std::string& key, const toml::value& value) {
            if (key == "model" && value.is_string()) {  // its skinned model: Data/Models/<model>.glb
                out.creatureModels.emplace_back(creature, value.as_string());
                return;
            }
            if ((key == "portrait" || key == "icon") && value.is_string()) {  // its cards (a new creature's: below)
                out.creatureCards.push_back({creature, key == "portrait", value.as_string()});
                return;
            }
            if (!value.is_array()) return stat(creature, key, value);
            if (key == "attraction") {  // [[room, tiles], ...]: what brings it through a portal (two at most; the first its favourite)
                const auto& rooms = value.as_array();
                for (std::size_t i = 0; i < 2; ++i) {
                    const std::string slot = "attraction" + std::to_string(i + 1);
                    const bool has = i < rooms.size();
                    out.creatures.push_back({creature, slot + "_room", 0, has ? rooms[i].at(0).as_string() : std::string()});
                    out.creatures.push_back({creature, slot + "_tiles", has ? std::int32_t(rooms[i].at(1).as_integer()) : 0, {}});
                }
                return;
            }
            const std::string prefix = key.size() > 5 && key.compare(key.size() - 5, 5, "_jobs") == 0 ? key.substr(0, key.size() - 1) : key;
            const auto& jobs = value.as_array();
            for (std::size_t i = 0; i < 3; ++i) {
                const bool has = i < jobs.size();
                const std::string slot = prefix + std::to_string(i + 1);
                out.creatures.push_back({creature, slot + "_type", has ? std::int32_t(jobs[i].at(0).as_integer()) : 0, {}});
                out.creatures.push_back({creature, slot + "_chance", has ? std::int32_t(jobs[i].at(1).as_integer()) : 0, {}});
                if (has && jobs[i].as_array().size() > 2)
                    out.creatures.push_back({creature, slot + "_mood", std::int32_t(jobs[i].at(2).as_integer()), {}});
            }
        };
        if (root.contains("creatures"))
            for (const auto& [creature, fields] : root.at("creatures").as_table())
                for (const auto& [key, value] : fields.as_table()) creatureKey(creature, key, value);
        if (root.contains("ai"))  // [ai.Master], [ai."*"]: skirmish difficulty presets
            for (const auto& [level, fields] : root.at("ai").as_table())
                for (const auto& [key, value] : fields.as_table())
                    out.ai.push_back({level, key, value.is_boolean() ? std::int32_t(value.as_boolean()) : std::int32_t(value.as_integer())});
        if (root.contains("text"))  // [text] 2771 = "Imp": Text.str strings by id
            for (const auto& [id, value] : root.at("text").as_table())
                out.text.emplace_back(std::uint32_t(std::stoul(id)), value.as_string());
        if (root.contains("new_creatures"))  // [new_creatures."Fire Goblin"] base = "Goblin", pool = 3, stat keys
            for (const auto& [name, fields] : root.at("new_creatures").as_table()) {
                dk2::game::GameOverrides::NewCreature n{name, {}, 0, {}, {}, 0, {}, {}, {}};
                for (const auto& [key, value] : fields.as_table()) {
                    if (key == "base") n.base = value.as_string();
                    else if (key == "pool") n.pool = static_cast<std::int32_t>(value.as_integer());
                    else if (key == "art_from") n.artFrom = value.as_string();
                    else if (key == "art_to") n.artTo = value.as_string();
                    else if (key == "icon") n.icon = value.as_string();
                    else if (key == "portrait") n.portrait = value.as_string();
                    else if (key == "sound") n.sound = value.as_string();  // its voice: a sound category ("CREATURE_WIZARD")
                    else if (key == "title") {  // its own name: a mod string id past the game's (0xF000..)
                        n.titleText = 0xF000u + std::uint32_t(out.newCreatures.size());
                        out.text.emplace_back(n.titleText, value.as_string());
                    }
                    else creatureKey(name, key, value);
                }
                out.newCreatures.push_back(n);
            }
        // A room's key: a number, a name (ritual_object = "Bath Fountain"), or its objects around the
        // centre: around_centre = [["Bar Counter", dx, dy, yaw], ...].
        const auto roomKey = [&](const std::string& room, const std::string& key, const toml::value& value) {
            if (key == "along_walls") {  // [["Club Table", every], ...]
                for (const toml::value& e : value.as_array())
                    out.roomPlacements.push_back({room, e.as_array().at(0).as_string(), float(e.as_array().size() > 1 ? e.as_array()[1].as_integer() : 2), 0, 0, true});
                return;
            }
            if (key != "around_centre") return rule("rooms", room, key, value);
            for (const toml::value& e : value.as_array()) {
                const auto& a = e.as_array();
                const auto num = [&](std::size_t i) { return i < a.size() ? float(a[i].is_floating() ? a[i].as_floating() : double(a[i].as_integer())) : 0.0f; };
                out.roomPlacements.push_back({room, a.at(0).as_string(), num(1), num(2), num(3)});
            }
        };
        if (root.contains("new_objects"))  // [new_objects."Bath Fountain"] base = "Temple Hand", mesh = "BATH_FOUNTAIN"
            for (const auto& [name, fields] : root.at("new_objects").as_table()) {
                dk2::game::GameOverrides::NewObject n{name, {}, {}};
                for (const auto& [key, value] : fields.as_table()) {
                    if (key == "base") n.base = value.as_string();
                    else if (key == "mesh") n.mesh = value.as_string();
                    else std::fprintf(stderr, "NATIVE_GAME_CONFIG unknown name new_objects.%s.%s\n", name.c_str(), key.c_str());
                }
                out.newObjects.push_back(n);
            }
        for (const bool door : {true, false}) {  // [new_traps."Frost Trap"] base = "Freeze", title, icon, art_from/art_to, keys
            const char* table = door ? "new_doors" : "new_traps";
            if (!root.contains(table)) continue;
            for (const auto& [name, fields] : root.at(table).as_table()) {
                dk2::game::GameOverrides::NewDefence n;
                n.door = door;
                n.name = name;
                for (const auto& [key, value] : fields.as_table()) {
                    if (key == "base") n.base = value.as_string();
                    else if (key == "icon") n.icon = value.as_string();
                    else if (key == "art_from") n.artFrom = value.as_string();
                    else if (key == "art_to") n.artTo = value.as_string();
                    else if (key == "title") {  // mod string ids past the rooms' (0xFC00.. doors, 0xFE00.. traps)
                        std::size_t same = 0;
                        for (const auto& d : out.newDefences) same += d.door == door;
                        n.titleText = (door ? 0xFC00u : 0xFE00u) + std::uint32_t(same);
                        out.text.emplace_back(n.titleText, value.as_string());
                    } else
                        n.keys.emplace_back(key, value.is_string() ? value.as_string()
                                                                   : std::to_string(value.is_floating() ? std::int64_t(value.as_floating()) : value.as_integer()));
                }
                out.newDefences.push_back(n);
            }
        }
        if (root.contains("new_rooms"))  // [new_rooms.Bathhouse] base = "Temple", title, cost, icon; the rest are [rooms.*] keys (tint ...)
            for (const auto& [name, fields] : root.at("new_rooms").as_table()) {
                dk2::game::GameOverrides::NewRoom n;
                n.name = name;
                for (const auto& [key, value] : fields.as_table()) {
                    if (key == "base") n.base = value.as_string();
                    else if (key == "cost") n.cost = static_cast<std::int32_t>(value.as_integer());
                    else if (key == "icon") n.icon = value.as_string();
                    else if (key == "art_from") n.artFrom = value.as_string();
                    else if (key == "art_to") n.artTo = value.as_string();
                    else if (key == "works") n.works = value.as_boolean();
                    else if (key == "title") {  // a mod string id past the game's and the new creatures' (0xF800..)
                        n.titleText = 0xF800u + std::uint32_t(out.newRooms.size());
                        out.text.emplace_back(n.titleText, value.as_string());
                    }
                    else roomKey(name, key, value);  // the room behaviour keys of [rooms.*]
                }
                out.newRooms.push_back(n);
            }
        if (root.contains("factions"))  // [factions.Heroes] title, creatures = [["Knight", 4], ...], rooms/spells/traps/doors = [names]
            for (const auto& [name, fields] : root.at("factions").as_table()) {
                dk2::game::GameOverrides::Faction f{name, name, {}, {}};
                for (const auto& [key, value] : fields.as_table()) {
                    if (key == "title") f.title = value.as_string();
                    else if (key == "creatures")
                        for (const toml::value& e : value.as_array())
                            f.creatures.emplace_back(e.as_array().at(0).as_string(), std::int32_t(e.as_array().at(1).as_integer()));
                    else {
                        std::vector<std::string> names;
                        for (const toml::value& e : value.as_array()) names.push_back(e.as_string());
                        f.only.emplace_back(key, std::move(names));  // an unknown list is named by the simulation
                    }
                }
                out.factions.push_back(std::move(f));
            }
        // Terrain: [new_terrain.<name>] base, id, and keys; [terrain.<name>] keys of any terrain
        // (ModDefinitions.h terrainKeyNames()): a number, [r, g, b], or a name.
        const auto terrainKey = [&](const std::string& terrain, const std::string& key, const toml::value& value) {
            dk2::game::GameOverrides::TerrainKey k{terrain, key, {}, {}};
            if (value.is_string()) k.text = value.as_string();
            else if (value.is_array()) for (const toml::value& n : value.as_array()) k.numbers.push_back(std::int32_t(n.as_integer()));
            else if (value.is_boolean()) k.numbers.push_back(value.as_boolean() ? 1 : 0);
            else k.numbers.push_back(std::int32_t(value.as_integer()));
            out.terrainKeys.push_back(std::move(k));
        };
        if (root.contains("new_terrain"))
            for (const auto& [name, fields] : root.at("new_terrain").as_table()) {
                dk2::game::GameOverrides::NewTerrain n{name, {}, 0};
                for (const auto& [key, value] : fields.as_table()) {
                    if (key == "base") n.base = value.as_string();
                    else if (key == "id") n.id = std::int32_t(value.as_integer());
                    else terrainKey(name, key, value);
                }
                out.newTerrains.push_back(n);
            }
        if (root.contains("terrain"))
            for (const auto& [name, fields] : root.at("terrain").as_table())
                for (const auto& [key, value] : fields.as_table()) terrainKey(name, key, value);
        for (const char* table : {"ai_checks", "ai_processes", "ai_needs"})  // [ai_checks.defend] every = 2, [ai_processes.gold] weight = 350
            if (root.contains(table))
                for (const auto& [name, fields] : root.at(table).as_table())
                    for (const auto& [key, value] : fields.as_table()) rule(table, name, key, value);
        if (root.contains("rooms"))  // [rooms.Library] drop = 2, drop_job = 3 (RoomBehaviour)
            for (const auto& [name, fields] : root.at("rooms").as_table())
                for (const auto& [key, value] : fields.as_table()) roomKey(name, key, value);
        if (root.contains("messages"))  // [messages."0x2e"] speech = 1152, repeat_gap = 30
            for (const auto& [id, fields] : root.at("messages").as_table())
                for (const auto& [key, value] : fields.as_table())
                    out.rules.emplace_back("messages", id, key, value.is_boolean() ? std::int32_t(value.as_boolean()) : value.as_integer());
        for (const char* bank : {"shots", "creature_spells"}) {  // [shots.Fireball] speed_x4096 = 4096
            if (root.contains(bank))
                for (const auto& [name, fields] : root.at(bank).as_table())
                    for (const auto& [key, value] : fields.as_table()) rule(bank, name, key, value);
            const std::string fresh = std::string("new_") + bank;  // [new_shots."Ice Bolt"] base = "Fireball", keys
            if (root.contains(fresh))
                for (const auto& [name, fields] : root.at(fresh).as_table())
                    for (const auto& [key, value] : fields.as_table()) {
                        if (key == "base") out.newRecords.push_back({bank, name, value.as_string()});
                        else rule(bank, name, key, value);
                    }
        }
        if (root.contains("unique_creatures"))  // [unique_creatures."Fire Goblin"] key_room, key_tiles, grid = [[..], ..]
            for (const auto& [name, fields] : root.at("unique_creatures").as_table()) {
                dk2::game::GameOverrides::Unique u{name, 0, 0, {}};
                for (const auto& [key, value] : fields.as_table()) {
                    if (key == "key_room") u.keyRoom = std::uint16_t(value.as_integer());
                    else if (key == "key_tiles") u.keyTiles = std::uint32_t(value.as_integer());
                    else if (key == "grid")
                        for (const auto& row : value.as_array()) {
                            u.grid.emplace_back();
                            for (const auto& cell : row.as_array()) u.grid.back().push_back(std::uint8_t(cell.as_integer()));
                        }
                }
                out.uniques.push_back(std::move(u));
            }
        if (root.contains("creature_animations"))  // [creature_animations.Mistress] pole_dance = "MIS_PoleDance"
            for (const auto& [creature, fields] : root.at("creature_animations").as_table())
                for (const auto& [key, value] : fields.as_table()) {
                    dk2::game::GameOverrides::CreatureClip clip{creature, key, {}, 20};
                    if (value.is_string()) clip.mesh = value.as_string();
                    else {
                        clip.mesh = value.at("mesh").as_string();
                        if (value.contains("fps")) clip.fps = std::int32_t(value.at("fps").as_integer());
                    }
                    out.creatureClips.push_back(clip);
                }
        if (root.contains("needs"))  // [needs.hunger] percent = 150 ; [needs.bath] every_seconds = 600, room = "Hatchery", ...
            for (const auto& [key, fields] : root.at("needs").as_table()) {
                dk2::game::GameOverrides::Need n;
                n.key = key;
                for (const auto& [name, value] : fields.as_table()) {
                    if (name == "room") n.room = value.as_string();
                    else if (name == "clip" || (name == "animation" && value.is_string())) n.animationName = value.as_string();  // a mod's clip by key
                    else if (name == "interrupts") { n.hasInterrupts = true; for (const auto& v : value.as_array()) n.interrupts.push_back(v.as_string()); }
                    else if (name == "creatures") { n.hasCreatures = true; for (const auto& v : value.as_array()) n.creatures.push_back(v.as_string()); }
                    else n.numbers.emplace_back(name, value.is_boolean() ? std::int32_t(value.as_boolean()) : std::int32_t(value.as_integer()));
                }
                out.needs.push_back(std::move(n));
            }
        if (root.contains("policy"))
            for (const auto& [name, value] : root.at("policy").as_table())
                out.policy.emplace_back(name, static_cast<std::int32_t>(value.as_integer()));
        if (root.contains("workers")) {
            auto orders = out.workerPriorities; // later files replace only the contexts they name
            for (const auto& [phase, value] : root.at("workers").as_table()) {
                if (phase == "idle") orders.idle = workerOrder(phase, value);
                else if (phase == "drop") orders.drop = workerOrder(phase, value);
                else throw std::runtime_error("workers." + phase + ": expected idle or drop");
            }
            out.workerPriorities = std::move(orders);
        }
        static const char* const kTables[] = {"variables", "creatures", "new_creatures", "rooms", "new_rooms", "new_objects", "new_doors", "new_traps", "terrain",
                                               "new_terrain", "policy", "ai", "ai_checks", "ai_processes", "ai_needs", "text", "messages",
                                               "shots", "new_shots", "creature_spells", "new_creature_spells", "unique_creatures", "needs",
                                               "creature_animations", "factions", "workers", "hud"};
        for (const auto& entry : root.as_table()) {  // a misspelt table would do nothing: say so
            const std::string& table = entry.first;
            if (std::none_of(std::begin(kTables), std::end(kTables), [&](const char* t) { return table == t; }))
                std::fprintf(stderr, "NATIVE_GAME_CONFIG unknown table [%s] in %s\n", table.c_str(), path.c_str());
        }
        return true;
    } catch (const std::exception& e) {
        error = path + ": " + e.what();
        return false;
    }
}

}  // namespace native_game
