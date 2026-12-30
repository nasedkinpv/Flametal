// Possession by touch, as on an iPad: one finger holds the stick while another taps to strike and
// presses the ability bar. The fingers on the view belong to the possession alone; before that the
// second finger's tap was taken for a two-finger tap and left the body.
//   possess_touch_check <game dir> <render config> [scratch dir]
#include "GameSession.h"

#include <cstdio>
#include <string>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s <game dir> <render config> [scratch dir]\n", argv[0]); return 2; }
    dk2::data::DataFiles files(argv[1]);
    native_game::Audio audio;  // never started: silent
    native_game::Sounds sounds(audio, files);
    native_game::CampaignProgress campaign(std::string(argc > 3 ? argv[3] : "/tmp") + "/possess_touch_campaign.txt");
    native_render_layer::Options layer;
    layer.lighting = true;
    layer.streamDrawsTerrain = false;
    layer.configs.push_back(argv[2]);
    native_game::SessionSetup setup;
    setup.level = "Small";
    setup.fog = false;
    setup.startMana = 100000;
    setup.possessAtStart = true;
    setup.spawns.push_back({"Warlock", 3, 9, 12});
    const std::uint32_t W = 2732, H = 2048;  // an iPad Pro
    const native_game::SessionHost host{files, sounds, campaign, layer, W, H, 3, false, {}, nullptr, {}, {}, {}};
    std::string error;
    auto s = native_game::GameSession::start(host, setup, std::nullopt, error);
    if (!s) { std::fprintf(stderr, "FAIL start: %s\n", error.c_str()); return 1; }
    DK2MInputState none{};
    none.flags = DK2M_INPUT_ACTIVE;
    using P = dk2::ui::Phase;
    const auto body = [&]() -> const dk2::game::Creature* {
        const dk2::game::Player* p = s->world().player(s->world().localKeeper);
        for (const dk2::game::Creature& c : s->world().creatures) if (p && c.id == p->possessing) return &c;
        return nullptr;
    };
    int frame = 0;
    const auto run = [&](int frames) {
        for (int i = 0; i < frames; ++i, ++frame) {
            none.sequence += 2;
            s->input(none, 1, frame / 60.0);
            native_game::GameSession::Frame out;
            s->frame(1, frame / 60.0, out, error);
        }
    };
    run(60 * 6);
    CHECK(body() != nullptr);
    const dk2::game::CreatureStats& st = s->simulation().stats(body()->definition, body()->level);
    int spells = 0;
    for (int k = 0; k < 3; ++k) spells += st.spells[k].spell != 0 && st.spells[k].minLevel <= body()->level;
    CHECK(spells == 1);  // a Warlock's fireball
    const float scale = native_game::interfaceScale(H, nullptr), cw = W / scale, ch = H / scale;
    // The ability bar (Hud::possessionBar): 64-point buttons 6 apart, centred, 12 over the bottom.
    const float x0 = (cw - (float(1 + spells) * 70 - 6)) / 2, barY = (ch - 12 - 32) / ch;
    const auto tap = [&](std::uint32_t finger, float x, float y) {
        s->touch(finger, P::Began, x, y);
        run(4);
        s->touch(finger, P::Ended, x, y);
        run(300);  // past any recharge
    };
    std::uint64_t swing = body()->life.lastMeleeTurn, cast = body()->fight.lastCastTurn[0];
    const auto struck = [&] { const bool yes = body() != nullptr && body()->life.lastMeleeTurn != swing; if (body()) swing = body()->life.lastMeleeTurn; return yes; };
    const auto casts = [&] { const bool yes = body() != nullptr && body()->fight.lastCastTurn[0] != cast; if (body()) cast = body()->fight.lastCastTurn[0]; return yes; };
    tap(1, 0.75f, 0.5f);
    CHECK(struck());  // one finger taps the view
    s->touch(1, P::Began, 0.2f, 0.6f);  // the stick, held from here on
    run(20);
    s->touch(1, P::Moved, 0.2f, 0.56f);
    run(20);
    tap(2, 0.75f, 0.5f);
    CHECK(body() != nullptr && struck());  // another finger taps the view: a blow, and still in the body
    tap(2, (x0 + 32) / cw, barY);
    CHECK(struck() && !casts());  // the blow's button
    tap(2, (x0 + 70 + 32) / cw, barY);
    CHECK(casts());  // the spell's button, with nobody to aim at: it flies ahead
    s->touch(1, P::Ended, 0.2f, 0.56f);
    run(10);
    tap(2, (x0 + 70 + 32) / cw, barY);
    CHECK(casts() && body() != nullptr);
    std::printf("possess touch check: ok\n");
    return 0;
}
