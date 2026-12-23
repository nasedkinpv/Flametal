#include "Checks.h"

namespace core_check {

int checkMusicData(Context& ctx) {
    [[maybe_unused]] auto& game = ctx.game;
    [[maybe_unused]] auto& error = ctx.error;
    // The interactive music's segment graph (musicSFX.map): Track 1 (343) 135 blocks, Track 3 (345)
    // 156, every way on within its graph, block 1 going on at the calm intensity 20.
    {
        data::SfxMap music;
        const std::string global = game + "/Data/Sound/Sfx/Global/";
        CHECK(music.load(global + "musicSFX.map", global + "musicBANK.map", error));
        bool sound = music.graphs.count(343) && music.graphs.count(345);
        for (const auto& [event, blocks] : music.graphs)
            for (const auto& b : blocks)
                for (const auto& n : b.next) sound &= n.block >= 1 && n.block <= blocks.size() && n.lo <= n.hi;
        const auto calm = [&](std::uint16_t e) {
            for (const auto& n : music.graphs[e].front().next) if (n.lo <= 20 && n.hi >= 20) return true;
            return false;
        };
        std::printf("music: track 1 %zu blocks, track 3 %zu, ways sound %d, calm from block 1 %d / %d\n", music.graphs[343].size(),
                    music.graphs[345].size(), int(sound), int(calm(343)), int(calm(345)));
        CHECK(sound && music.graphs[343].size() == 135 && music.graphs[345].size() == 156 && calm(343) && calm(345));
    }
    return 0;
}

}  // namespace core_check
