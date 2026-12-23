#pragma once
// The original's dynamic shadows, as DKII.EXE draws them (shadow level 3):
//   lights   0x58EC70  up to 3 shadow lights within 2.5 tiles (3D), nearest
//                      first; past 3 the fade distance D is the first one
//                      left out, else 2.5
//   mask     0x58E080  the silhouette, viewed from the light's side tilted
//                      a = d * pi * 0.25 * 1.5 / 2.5 from vertical (d: floor
//                      distance), rasterised on 256x256 subpixels into a
//                      32x32 coverage mask (+4 per subpixel, cap 255); the
//                      bounding radius r maps to 125 subpixels
//   decal    0x583CA0  a floor quad 0.01 above the floor (here 0.05), 2r wide, from
//                      near = (h - r sin a) tan a - r cos a to
//                      far  = (h + r sin a) tan a + r cos a away from the light
//   opacity  0x58E876  s = min(0.7, 1.5 (D - dist) / D): dest * (1 - s cov)
// Shadow lights here are the app's casting lights (torches, the hand).
// NATIVE POLICY: the original leaves blended materials out of the silhouette;
// here glows are left out and materials with cut-outs cast by their textures.
// The original's shadows fall on the floor alone; here the casters take each
// other's too, in their vertices.
// Not yet: shadow levels 1-2 (one cached side view per model type), dynamic
// objects' own floor heights.
#include "CreatureModels.h"
#include "dk2_render/NativeLighting.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace native_game {

class OriginalShadows {
public:
    // The original keeps a pool of 64 masks. Our view shows more casters at
    // once (wider zoom), and with 64 the casters past the pool lost their
    // shadows, a different set as the camera moved: the floors flickered.
    // ponytail: a bigger pool, not nearest-first; rank by view distance if 256 runs out.
    static constexpr std::uint32_t kTextureBase = 97001u;
    static constexpr std::uint32_t kMasks = 256u;

    // Appends the mask uploads and decal draws for `casters` lit by the
    // casting lights among `lights`. level 0: nothing.
    // `visible(x, y)`: whether a caster centred there can be seen (skips the rest).
    // `alpha(texture, u, v)`: a texture's alpha there, for the materials with cut-outs.
    // `models`: the stream the casters' vertices were emitted into (Silhouette::spans), where
    // the shadows falling on them are written; null: on the floor only.
    // `hostMasks`: the host draws the masks of the models it poses (DK2M_COMMAND_SHADOW_MASK); the
    // rest - models posed here - are drawn here and uploaded, as without it. `outline`: a DRAW_CLIP of
    // `models` as world-space points and triangles, or points alone (dots), appended
    // (CreatureModels::poseOutline), for the outline of a model something stands in the shadow of -
    // asked once a frame for each such model.
    using Outline = std::function<bool(const std::uint8_t*, std::vector<float>&, std::vector<std::uint32_t>&, std::vector<float>&)>;
    void render(const std::vector<Silhouette>& casters, const std::vector<dk2::render::PointLight>& lights, int level,
                const std::function<bool(float, float)>& visible, const std::function<double(std::uint32_t, double, double)>& alpha,
                std::uint8_t* models, std::vector<std::uint8_t>& out, std::uint32_t& commands, bool hostMasks = false,
                const Outline& outline = nullptr);

    // Mask texture ids, for the renderer's unlit list.
    static std::uint32_t textureId(std::uint32_t mask) { return kTextureBase + mask; }
    // Last render: casters seen and shadow decals drawn.
    std::uint32_t lastCasters() const { return lastCasters_; }
    std::uint32_t lastDecals() const { return lastDecals_; }

private:
    std::vector<std::uint8_t> masks_;  // 32x32 coverage, a shadow each
    // A host-posed caster's outline this frame (`outline`), asked when first needed: its points, triangles.
    struct Posed { bool asked = false; std::vector<float> xyz, dots; std::vector<std::uint32_t> triangles; };
    std::vector<Posed> posed_;
    std::vector<std::uint8_t> bgra_;
    std::uint32_t lastCasters_ = 0, lastDecals_ = 0;
};

}  // namespace native_game
