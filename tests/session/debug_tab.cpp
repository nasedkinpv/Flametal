// The debug tab (mods/debug): with the mod's [hud] the panel has a Debug tab whose buttons, tapped by
// the scripted pointer, reach the simulation as commands - gold, full stores, full mana, a level for
// every creature, the whole map; a creature's card (a mod's creature too) spawns it where the view
// looks. The commands are in the save's log and a replay of it ends in the same world. Without the
// mod there is no such tab and the same taps change none of it.
//   debug_tab_check <game dir> <render config> [scratch dir]
#include "CreatureModels.h"
#include "GameConfig.h"
#include "GameSession.h"
#include "PanelModel.h"
#include "SaveGame.h"
#include "dk2_game/DebugCommands.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s <game dir> <render config> [scratch dir]\n", argv[0]); return 2; }
    namespace fs = std::filesystem;
    const std::string scratch = argc > 3 ? argv[3] : "/tmp";
    const std::string mod = (fs::path(__FILE__).parent_path().parent_path().parent_path() / "mods/debug/game.toml").string();
    const std::string creature = scratch + "/debug_tab_creature.toml";  // a mod's creature, to be spawned from the tab
    // ... and an existing creature's cards changed by a mod ([creatures.*] icon, mods/modern-mistress): its Debug card shows them
    std::ofstream(creature) << "[new_creatures.\"Debug Goblin\"]\nbase = \"Goblin\"\ntitle = \"Debug Goblin\"\n"
                               "[creatures.\"Mistress\"]\nicon = \"gui\\\\creatures\\\\evil\\\\warlock\"\n";
    std::string error;

    {  // the tab comes from the mod's [hud], as any mod's tab
        native_game::HudConfig config;
        CHECK(native_game::loadHudConfig(mod, config, error));
        native_game::PanelRegistry with, without;
        with.apply(config);
        const auto debugTab = [](const native_game::PanelRegistry& r) {
            return std::any_of(r.tabs().begin(), r.tabs().end(), [](const native_game::PanelTab& t) { return t.key == "debug" && t.has("debug"); });
        };
        CHECK(debugTab(with) && !debugTab(without) && with.tabs().size() == without.tabs().size() + 1);
    }

    dk2::data::DataFiles files(argv[1]);
    native_game::Audio audio;  // never started: silent
    native_game::Sounds sounds(audio, files);
    native_game::CampaignProgress campaign(scratch + "/debug_tab_campaign.txt");
    native_render_layer::Options layer;
    layer.lighting = true;
    layer.streamDrawsTerrain = false;
    layer.configs.push_back(argv[2]);
    // The pointer (1280x960, the panel as session_check has it): the fifth tab, then the first five
    // items of its first row - gold, fill, mana, level, map.
    const std::string script = scratch + "/debug_tab_input.txt";
    {
        std::ofstream f(script);
        const auto tap = [&](double t, double x, double y) { f << t << ' ' << x << ' ' << y << " 0\n" << t + 0.15 << ' ' << x << ' ' << y << " 1\n" << t + 0.3 << ' ' << x << ' ' << y << " 0\n"; };
        tap(0.2, 0.5, 0.4);  // Level1 opens under cinema bars with the panel away: a tap ends them, as a player's would
        // An 853x640 canvas under a pointer (HudStyle.h Metrics: margin 8, pad 3, tab 40, cell 48): the dock
        // stands at 153, 487 beside the 145-point map; its four pictured tabs are 37 wide and 3 apart from 156,
        // the fifth (a name) after them; the items' first row is 48-point cells 51 apart from 156, 530 down.
        tap(1.0, 336.0 / 853.0, 508.0 / 640.0);
        for (int i = 0; i < 5; ++i) tap(1.6 + 0.6 * i, (180.0 + 51.0 * i) / 853.0, 554.0 / 640.0);
    }
    const native_game::SessionHost host{files, sounds, campaign, layer, 1280, 960, 3, false, script, nullptr, {}, {}, {}};
    const native_game::SessionHost plain{files, sounds, campaign, layer, 1280, 960, 3, false, {}, nullptr, {}, {}, {}};

    struct Seen { std::int64_t gold = 0, mana = 0; std::size_t creatures = 0, explored = 0; std::map<dk2::game::EntityId, int> levels; };
    const auto look = [](native_game::GameSession& s) {
        const dk2::game::World& w = s.world();
        Seen seen;
        const dk2::game::Player* p = w.player(w.localKeeper);
        seen.gold = p->gold;
        seen.mana = p->mana;
        seen.creatures = w.creatures.size();
        for (const std::uint8_t e : w.explored) seen.explored += (e >> w.localKeeper) & 1u;
        for (const dk2::game::Creature& c : w.creatures)
            if (c.owner == w.localKeeper && !c.hero && c.life.health > 0) seen.levels[c.id] = c.level;
        return seen;
    };
    const auto play = [&](native_game::GameSession& s, int from, int frames) {
        DK2MInputState input{};
        input.flags = DK2M_INPUT_ACTIVE;
        for (int i = from; i < from + frames; ++i) {
            input.sequence = std::uint32_t(2 * i + 2);
            if (s.input(input, 1, i / 60.0).flow != native_game::GameSession::Flow::Running) return false;
            native_game::GameSession::Frame out;
            if (!s.frame(1, i / 60.0, out, error)) return false;
        }
        return true;
    };

    native_game::SessionSetup setup;
    setup.level = "Level1";
    setup.lookX = 16;
    setup.lookY = 28;
    setup.seed = 7;
    setup.gameConfigs = {mod, creature};
    auto s = native_game::GameSession::start(host, setup, std::nullopt, error);
    if (!s) { std::fprintf(stderr, "FAIL start: %s\n", error.c_str()); return 1; }
    CHECK(play(*s, 0, 50));  // up to the first tap
    const Seen before = look(*s);
    CHECK(play(*s, 50, 5 * 60));
    const Seen after = look(*s);
    const dk2::game::World& w = s->world();
    CHECK(after.gold > before.gold);
    const std::int64_t maxMana = s->simulation().balance().maxMana;  // filled at the tap; upkeep may take a little since
    CHECK(before.mana < maxMana * 9 / 10 && after.mana >= maxMana * 9 / 10);
    CHECK(after.explored == w.tiles.size() && before.explored < w.tiles.size());
    CHECK(!before.levels.empty());
    for (const auto& [id, level] : before.levels) CHECK(after.levels.count(id) && after.levels.at(id) == std::min(level + 1, 10));
    std::printf("debug tab: taps gave gold %lld -> %lld, mana %lld -> %lld, the map %zu -> %zu tiles, %zu creatures a level\n",
                static_cast<long long>(before.gold), static_cast<long long>(after.gold), static_cast<long long>(before.mana),
                static_cast<long long>(after.mana), before.explored, after.explored, before.levels.size());

    {  // the tab's own cards: every creature kind, the mod's too; its command spawns one by the view
        native_game::CreatureModels models;
        const auto bytes = [&](const char* asset) {
            std::ifstream in(files.path(asset), std::ios::binary);
            return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
        };
        CHECK(models.init(bytes("Data/Meshes.WAD"), bytes("DK2TextureCache/EngineTextures.dir"), bytes("DK2TextureCache/EngineTextures.dat"), error));
        native_game::HudConfig config;
        CHECK(native_game::loadHudConfig(mod, config, error));
        native_game::PanelRegistry registry;
        registry.apply(config);
        const dk2::data::StringTable text;
        const native_game::PanelContext ctx{w, s->simulation(), s->definitions(), w.localKeeper, models, text, 0, 16.5f, 28.5f};
        std::vector<native_game::PanelItem> items;
        for (const native_game::PanelTab& t : registry.tabs()) if (t.key == "debug") registry.collect(t, ctx, items);
        CHECK(items.size() > 5 && items[0].key == "debug:gold" && items[4].key == "debug:reveal");
        const dk2::data::Definition* goblin = s->definitions().creatures().findByName("Debug Goblin");
        CHECK(goblin != nullptr);
        const auto card = std::find_if(items.begin(), items.end(), [&](const native_game::PanelItem& i) { return i.key == "debug:spawn:" + std::to_string(goblin->id); });
        CHECK(card != items.end() && card->commands.size() == 1 && !card->picks && card->title == "Spawn Debug Goblin");
        CHECK(card->commands[0].kind == dk2::game::debug_command::kSpawnCreature && card->commands[0].player == w.localKeeper);
        s->simulation().submit(card->commands[0]);  // what tapping the card submits
        CHECK(play(*s, 50 + 5 * 60, 10));
        const auto made = std::find_if(w.creatures.begin(), w.creatures.end(), [&](const dk2::game::Creature& c) { return c.definition == goblin->id; });
        CHECK(made != w.creatures.end() && made->owner == w.localKeeper && made->life.health > 0);
        const int dx = made->position.x / dk2::game::kTile - 16, dy = made->position.y / dk2::game::kTile - 28;
        CHECK(dx * dx + dy * dy <= 12 * 12);
        std::printf("debug tab: %zu items; the mod's Debug Goblin spawned at (%d, %d)\n", items.size(), 16 + dx, 28 + dy);
        const dk2::data::Definition* mistress = s->definitions().creatures().findByName("Mistress");
        CHECK(mistress != nullptr);
        const auto mcard = std::find_if(items.begin(), items.end(), [&](const native_game::PanelItem& i) { return i.key == "debug:spawn:" + std::to_string(mistress->id); });
        CHECK(mcard != items.end() && mcard->icon == models.textureId("gui\\creatures\\evil\\warlock") && mcard->icon != models.textureId("gui\\creatures\\evil\\mistress"));
        std::printf("debug tab: the Mistress's card (item %td of %zu) shows the icon a mod gave her\n", mcard - items.begin(), items.size());
    }

    {  // the save keeps the commands; replaying its log from the start ends in the same world
        const std::string path = scratch + "/debug_tab.save";
        CHECK(s->save(path, error));
        native_game::SaveGame loaded;
        CHECK(loaded.read(path, error));
        const auto debugCommands = std::count_if(loaded.commands.begin(), loaded.commands.end(),
                                                 [](const auto& c) { return dk2::game::debug_command::is(c.command.kind); });
        CHECK(debugCommands == 6);
        loaded.snapshot.clear();  // a replay of the log rather than the snapshot
        native_game::SessionSetup again;
        again.restore(loaded.setup);
        again.level = loaded.level;
        auto r = native_game::GameSession::start(plain, again, std::move(loaded), error);
        CHECK(r != nullptr && r->world().tick == w.tick);
        const Seen live = look(*s), replayed = look(*r);
        CHECK(live.gold == replayed.gold && live.mana == replayed.mana && live.creatures == replayed.creatures &&
              live.explored == replayed.explored && live.levels == replayed.levels);
        std::printf("debug tab: %lld debug commands saved; the replay matches at tick %llu\n", static_cast<long long>(debugCommands),
                    static_cast<unsigned long long>(w.tick));
    }

    {  // without the mod: no tab, and the same taps give none of it
        native_game::SessionSetup bare = setup;
        bare.gameConfigs.clear();
        auto b = native_game::GameSession::start(host, bare, std::nullopt, error);
        CHECK(b != nullptr && play(*b, 0, 50));
        const Seen first = look(*b);
        CHECK(play(*b, 50, 5 * 60));
        const Seen last = look(*b);
        CHECK(last.explored < b->world().tiles.size());
        for (const auto& [id, level] : first.levels) CHECK(!last.levels.count(id) || last.levels.at(id) == level);
        std::printf("debug tab: without the mod the taps leave the map at %zu of %zu tiles and every level as it was\n", last.explored,
                    b->world().tiles.size());
    }
    return 0;
}
