#pragma once
// The camera's view on the minimap: the outline the screen's corners make on the ground, its lines cut
// to the map's rectangle.
#include "dk2_ui/Ui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace native_game {

// Cuts the line a-b to `r` (Liang-Barsky); false when none of it is inside.
inline bool clipLine(dk2::ui::Vec2& a, dk2::ui::Vec2& b, const dk2::ui::Rect& r) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    float from = 0, to = 1;
    const auto side = [&](float p, float q) {  // inside where p * t <= q
        if (p == 0) return q >= 0;
        const float t = q / p;
        if (p < 0) from = std::max(from, t);
        else to = std::min(to, t);
        return from <= to;
    };
    if (!side(-dx, a.x - r.x) || !side(dx, r.x + r.w - a.x) || !side(-dy, a.y - r.y) || !side(dy, r.y + r.h - a.y)) return false;
    const dk2::ui::Vec2 start = a;
    a = {start.x + dx * from, start.y + dy * from};
    b = {start.x + dx * to, start.y + dy * to};
    return true;
}

// The outline through `corners` (in order round it), the parts inside `r`.
inline void drawOutline(dk2::ui::Ui& ui, const std::array<dk2::ui::Vec2, 4>& corners, const dk2::ui::Rect& r, std::uint32_t colour,
                        float thickness) {
    for (std::size_t i = 0; i < corners.size(); ++i) {
        dk2::ui::Vec2 a = corners[i], b = corners[(i + 1) % corners.size()];
        if (!clipLine(a, b, r)) continue;
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        if (length < 0.01f) continue;
        const float nx = -(b.y - a.y) / length * thickness / 2, ny = (b.x - a.x) / length * thickness / 2;
        const dk2::ui::Vertex p{a.x - nx, a.y - ny, 0, 0, colour}, q{b.x - nx, b.y - ny, 0, 0, colour}, s{b.x + nx, b.y + ny, 0, 0, colour},
            t{a.x + nx, a.y + ny, 0, 0, colour};
        ui.triangle({{p, q, s}}, 0);
        ui.triangle({{p, s, t}}, 0);
    }
}

}  // namespace native_game
