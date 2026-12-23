#include "dk2_ui/Ui.h"

#include "dk2_data/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace dk2::ui {

void DrawList::clear() {
    vertices_.clear();
    indices_.clear();
    batches_.clear();
    clip_ = {};
}

Batch& DrawList::batch(std::uint32_t texture, unsigned vertexCount) {
    const auto sameClip = [&](const Batch& b) {
        return b.clip.x == clip_.x && b.clip.y == clip_.y && b.clip.w == clip_.w && b.clip.h == clip_.h;
    };
    // A batch's indices are 16-bit from its first vertex.
    if (batches_.empty() || batches_.back().texture != texture || !sameClip(batches_.back()) ||
        batches_.back().vertexCount + vertexCount > 0xFFFF) {
        batches_.push_back({texture, clip_, std::uint32_t(vertices_.size()), 0, std::uint32_t(indices_.size()), 0});
    }
    return batches_.back();
}

void DrawList::quad(Rect r, std::uint32_t color, std::uint32_t texture, Rect uv) {
    Batch& b = batch(texture, 4);
    const std::uint16_t i = std::uint16_t(b.vertexCount);
    vertices_.push_back({r.x, r.y, uv.x, uv.y, color});
    vertices_.push_back({r.x + r.w, r.y, uv.x + uv.w, uv.y, color});
    vertices_.push_back({r.x + r.w, r.y + r.h, uv.x + uv.w, uv.y + uv.h, color});
    vertices_.push_back({r.x, r.y + r.h, uv.x, uv.y + uv.h, color});
    for (const std::uint16_t k : {0, 1, 2, 0, 2, 3}) indices_.push_back(std::uint16_t(i + k));
    b.vertexCount += 4;
    b.indexCount += 6;
}

void DrawList::triangle(const std::array<Vertex, 3>& px, std::uint32_t texture) {
    Batch& b = batch(texture, 3);
    vertices_.insert(vertices_.end(), px.begin(), px.end());
    for (unsigned i = 0; i < 3; ++i) indices_.push_back(std::uint16_t(b.vertexCount + i));
    b.vertexCount += 3;
    b.indexCount += 3;
}

void Ui::begin(Vec2 canvas, float pixelsPerPoint, Insets safe, const std::vector<Gesture>& gestures) {
    canvas_ = canvas;
    scale_ = pixelsPerPoint;
    safe_ = safe;
    frame_ = gestures;
    hits_.clear();
    passed_.clear();
    draw_.clear();
    clip_ = {};
    keys_.clear();
    bool pointed = false;
    for (const Gesture& g : gestures) {
        if (g.type == Gesture::Type::Hover || g.type == Gesture::Type::DragMoved || g.type == Gesture::Type::DragBegan)
            pointer_ = g.at;
        if (g.type == Gesture::Type::Key) keys_.push_back(g.key);
        else pointed = true;
    }
    if (pointed) keyboard_ = false;  // the pointer moved, tapped or scrolled: it leads again
    navigate();
}

// The focus for this frame, from its keys and last frame's controls.
void Ui::navigate() {
    prev_.swap(focusables_);
    focusables_.clear();
    prevPreferred_ = std::exchange(preferred_, 0);
    focusRow_ = 0;
    focusMoved_ = focusSeen_ = false;
    step_ = 0;
    const auto find = [&](std::uint64_t id) {
        for (std::size_t i = 0; i < prev_.size(); ++i)
            if (prev_[i].id == id) return int(i);
        return -1;
    };
    const bool moves = std::any_of(keys_.begin(), keys_.end(), [](NavKey k) { return k >= NavKey::Up && k <= NavKey::Activate; });
    if (!keyboard_ && !moves) return;
    int at = focus_ ? find(focus_) : -1;
    bool landed = false;  // the focus was nowhere: the key that found it a place does no more
    if (at < 0 && !prev_.empty()) {
        // A screen that has just come up (or the first key on this one). Back on a screen the focus
        // left: where it was. Else what the pointer rests on, the screen's own choice, its first control.
        const std::uint64_t left = focus_;
        for (std::size_t k = trail_.size(); k-- > 0 && at < 0;)
            if ((at = find(trail_[k])) >= 0) trail_.resize(k);
        if (at < 0 && left) {
            trail_.push_back(left);
            if (trail_.size() > 8) trail_.erase(trail_.begin());
        }
        if (at < 0 && !keyboard_)
            for (std::size_t i = 0; i < prev_.size() && at < 0; ++i)
                if (prev_[i].seen.contains(pointer_)) at = int(i);
        if (at < 0 && prevPreferred_) at = find(prevPreferred_);
        if (at < 0) at = 0;
        landed = focusMoved_ = true;
    }
    if (moves) keyboard_ = true;
    if (at < 0) { hot_ = {-1, -1}; return; }
    for (const NavKey key : keys_) {
        if (landed) { landed = false; if (key >= NavKey::Up && key <= NavKey::Activate) continue; }
        const Focusable& f = prev_[std::size_t(at)];
        int to = at;
        switch (key) {
        case NavKey::Left: case NavKey::Right:
            if (f.adjusts) { step_ += key == NavKey::Left ? -1 : 1; break; }
            [[fallthrough]];
        case NavKey::Up: case NavKey::Down: to = neighbour(at, key); break;
        case NavKey::Next: to = (at + 1) % int(prev_.size()); break;
        case NavKey::Prev: to = (at + int(prev_.size()) - 1) % int(prev_.size()); break;
        case NavKey::Activate:
            if (!f.adjusts) {  // a tap in its middle (never passed on to the world: end())
                Gesture tap;
                tap.type = Gesture::Type::Tap;
                tap.at = f.seen.centre();
                tap.buttons = 1;
                tap.key = NavKey::Activate;
                frame_.push_back(tap);
            }
            break;
        default: break;
        }
        if (to >= 0 && to != at) { at = to; focusMoved_ = true; step_ = 0; }
    }
    focus_ = prev_[std::size_t(at)].id;
    hot_ = prev_[std::size_t(at)].seen.centre();
}

// The control an arrow leads to from `from`: the nearest that way among those in line with it
// (their extents across the way overlap); none in line, the nearest within 45 degrees of the way.
int Ui::neighbour(int from, NavKey way) const {
    const Rect a = prev_[std::size_t(from)].seen;
    const bool vertical = way == NavKey::Up || way == NavKey::Down;
    const float sign = way == NavKey::Up || way == NavKey::Left ? -1.0f : 1.0f;
    int best = -1;
    float bestScore = 0;
    bool bestInLine = false;
    for (std::size_t i = 0; i < prev_.size(); ++i) {
        if (int(i) == from) continue;
        const Rect b = prev_[i].seen;
        const Vec2 d = b.centre() - a.centre();
        const float along = (vertical ? d.y : d.x) * sign, across = std::abs(vertical ? d.x : d.y);
        if (along <= 1) continue;
        const float overlap = vertical ? std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x) : std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
        const bool inLine = overlap > 1;
        if (!inLine && (bestInLine || -overlap > along)) continue;  // (-overlap: the gap between them across the way)
        const float score = inLine ? along + across * 0.01f : along + 2 * -overlap;
        if (best < 0 || (inLine && !bestInLine) || (inLine == bestInLine && score < bestScore)) {
            best = int(i);
            bestScore = score;
            bestInLine = inLine;
        }
    }
    return best;
}

Ui::Focus Ui::focus(Rect r, std::uint64_t id, bool adjusts) {
    id = mixed(id);
    for (const Focusable& f : focusables_)
        if (f.id == id) id = id * 0x9E3779B97F4A7C15ull + 1;  // another of the same name: told apart by their order
    Rect seen = r;
    if (clip_.w > 0) {
        const float x0 = std::max(r.x, clip_.x), y0 = std::max(r.y, clip_.y), x1 = std::min(r.x + r.w, clip_.x + clip_.w), y1 = std::min(r.y + r.h, clip_.y + clip_.h);
        if (x1 <= x0 || y1 <= y0) return {};  // wholly out of sight: not to be walked to
        seen = {x0, y0, x1 - x0, y1 - y0};
    }
    focusables_.push_back({id, r, seen, adjusts});
    if (!keyboard_) {  // a control the pointer pressed is where the keys start from
        for (const Gesture& g : frame_)
            if (g.type == Gesture::Type::Tap && seen.contains(g.at)) focus_ = id;
        return {};
    }
    if (id != focus_) return {};
    hot_ = seen.centre();
    focusRect_ = r;
    focusIndex_ = focusables_.size() - 1;
    focusSeen_ = true;
    return {true, step_};
}

int Ui::pressed(NavKey key) const { return int(std::count(keys_.begin(), keys_.end(), key)); }

bool Ui::focusMovedSince(std::size_t mark, Rect& r) const {
    if (!focusMoved_ || !focusSeen_ || focusIndex_ < mark) return false;
    r = focusRect_;
    return true;
}

Rect Ui::safeArea() const {
    return {safe_.left, safe_.top, canvas_.x - safe_.left - safe_.right, canvas_.y - safe_.top - safe_.bottom};
}

Ui::Press Ui::press(Rect r) {
    hits_.push_back(r);
    Press p;
    p.hovered = r.contains(keyboard_ ? hot_ : pointer_);
    for (const Gesture& g : frame_) {
        if (!r.contains(g.at)) continue;
        using T = Gesture::Type;
        p.tapped |= g.type == T::Tap;
        p.secondary |= g.type == T::SecondaryTap;
        p.longPress |= g.type == T::LongPress;
    }
    return p;
}

Ui::Drag Ui::drag(Rect r, std::uint64_t id) {
    hits_.push_back(r);
    Drag d;
    // A pointer held still sends nothing: the drag is still its owner's and still where it was (it
    // was reported at 0, 0 on such a frame - a slider went to its minimum under a resting finger).
    if (dragOwner_ == id) d.at = dragAt_;
    for (const Gesture& g : frame_) {
        using T = Gesture::Type;
        if (g.type == T::DragBegan && r.contains(g.at)) {  // `at` is where it went down
            dragOwner_ = id;
            d.began = true;
            d.at = dragAt_ = g.at + g.delta;
        } else if (dragOwner_ == id && (g.type == T::DragMoved || g.type == T::DragEnded || g.type == T::DragCancelled)) {
            d.at = dragAt_ = g.at;
            d.delta = d.delta + g.delta;
            if (g.type != T::DragMoved) { d.ended = true; dragOwner_ = 0; }  // a widget keeps where a cancelled drag left it
        }
    }
    d.active = d.began || d.ended || dragOwner_ == id;
    return d;
}

Vec2 Ui::scrolled(Rect r) {
    Vec2 by;
    for (const Gesture& g : frame_)
        if (g.type == Gesture::Type::Scroll && r.contains(g.at)) by = by + g.delta;
    return by;
}

void Ui::end() {
    const auto onUi = [&](Vec2 at) {
        return std::any_of(hits_.begin(), hits_.end(), [&](const Rect& r) { return r.contains(at); });
    };
    hovering_ = onUi(pointer_);
    for (const Gesture& g : frame_) {
        using T = Gesture::Type;
        if (g.type == T::Key || g.key != NavKey::None) continue;  // a menu's keys, and the tap Enter made: never the world's
        switch (g.type) {
        case T::DragBegan: dragOnUi_ = onUi(g.at); break;
        case T::DragMoved: case T::DragEnded: case T::DragCancelled: break;
        case T::Hover: case T::Pinch: case T::Pan: case T::Rotate: passed_.push_back(g); continue;  // the camera's, wherever they are
        default: if (!onUi(g.at)) passed_.push_back(g); continue;
        }
        if (!dragOnUi_) passed_.push_back(g);
    }
}

void Ui::fill(Rect r, std::uint32_t color) { draw_.quad(px(r), color); }

void Ui::image(Rect r, std::uint32_t texture, Rect uv, std::uint32_t tint) { draw_.quad(px(r), tint, texture, uv); }
void Ui::triangle(std::array<Vertex, 3> points, std::uint32_t texture) {
    for (auto& v : points) { v.x *= scale_; v.y *= scale_; }
    draw_.triangle(points, texture);
}

void Ui::frame(Rect r, std::uint32_t color, float t) {
    fill({r.x, r.y, r.w, t}, color);
    fill({r.x, r.y + r.h - t, r.w, t}, color);
    fill({r.x, r.y + t, t, r.h - 2 * t}, color);
    fill({r.x + r.w - t, r.y + t, t, r.h - 2 * t}, color);
}

void Ui::gradient(Rect r, std::uint32_t top, std::uint32_t bottom) {
    const Vertex a{r.x, r.y, 0, 0, top}, b{r.x + r.w, r.y, 0, 0, top}, c{r.x + r.w, r.y + r.h, 0, 0, bottom}, d{r.x, r.y + r.h, 0, 0, bottom};
    triangle({{a, b, c}}, 0);
    triangle({{a, c, d}}, 0);
}

void Ui::gradientAcross(Rect r, std::uint32_t left, std::uint32_t right) {
    const Vertex a{r.x, r.y, 0, 0, left}, b{r.x + r.w, r.y, 0, 0, right}, c{r.x + r.w, r.y + r.h, 0, 0, right}, d{r.x, r.y + r.h, 0, 0, left};
    triangle({{a, b, c}}, 0);
    triangle({{a, c, d}}, 0);
}

void Ui::needPictures(const std::vector<std::string>& names) {
    std::vector<std::string> missing;
    for (const std::string& n : names)
        if (pictures_.find(n) == pictures_.end() && std::find(missing.begin(), missing.end(), n) == missing.end()) missing.push_back(n);
    if (missing.empty()) return;
    const std::vector<Picture> got = loadPictures ? loadPictures(missing) : std::vector<Picture>{};
    for (std::size_t i = 0; i < missing.size(); ++i) pictures_[missing[i]] = i < got.size() ? got[i] : Picture{};
}

namespace {
constexpr int kArc = 6;  // segments a corner
// The corner centres of `r` cut by `radius`, and where each arc starts (quarter turns, clockwise from the top left).
struct Corners { Vec2 c[4]; float radius; };
Corners corners(Rect r, float radius) {
    const float q = std::max(0.0f, std::min(radius, std::min(r.w, r.h) / 2));
    return {{{r.x + q, r.y + q}, {r.x + r.w - q, r.y + q}, {r.x + r.w - q, r.y + r.h - q}, {r.x + q, r.y + r.h - q}}, q};
}
Vec2 arcPoint(Vec2 c, float radius, int corner, int step) {
    const float a = (float(corner) + 2.0f + float(step) / float(kArc)) * 1.5707963f;  // the top left arc runs from west to north
    return {c.x + std::cos(a) * radius, c.y + std::sin(a) * radius};
}
}  // namespace

void Ui::roundFill(Rect r, float radius, std::uint32_t color) { roundImage(r, radius, 0, {0, 0, 1, 1}, color); }

void Ui::roundImage(Rect r, float radius, std::uint32_t texture, Rect uv, std::uint32_t color) {
    const Corners k = corners(r, radius);
    const float q = k.radius;
    if (q < 0.5f || r.w <= 0 || r.h <= 0) { image(r, texture, uv, color); return; }
    const auto part = [&](Rect p) {  // a piece of `r` with its piece of the picture
        image(p, texture, {uv.x + (p.x - r.x) / r.w * uv.w, uv.y + (p.y - r.y) / r.h * uv.h, p.w / r.w * uv.w, p.h / r.h * uv.h}, color);
    };
    part({r.x + q, r.y, r.w - 2 * q, r.h});
    part({r.x, r.y + q, q, r.h - 2 * q});
    part({r.x + r.w - q, r.y + q, q, r.h - 2 * q});
    const auto vertex = [&](Vec2 p) { return Vertex{p.x, p.y, uv.x + (p.x - r.x) / r.w * uv.w, uv.y + (p.y - r.y) / r.h * uv.h, color}; };
    for (int c = 0; c < 4; ++c)
        for (int s = 0; s < kArc; ++s)
            triangle({{vertex(k.c[c]), vertex(arcPoint(k.c[c], q, c, s)), vertex(arcPoint(k.c[c], q, c, s + 1))}}, texture);
}

void Ui::roundFrame(Rect r, float radius, std::uint32_t color, float t) {
    const Corners k = corners(r, radius);
    const float q = k.radius;
    if (q < 0.5f) { frame(r, color, t); return; }
    fill({r.x + q, r.y, r.w - 2 * q, t}, color);
    fill({r.x + q, r.y + r.h - t, r.w - 2 * q, t}, color);
    fill({r.x, r.y + q, t, r.h - 2 * q}, color);
    fill({r.x + r.w - t, r.y + q, t, r.h - 2 * q}, color);
    const float inner = std::max(q - t, 0.0f);
    for (int c = 0; c < 4; ++c)
        for (int s = 0; s < kArc; ++s) {
            const Vec2 a = arcPoint(k.c[c], q, c, s), b = arcPoint(k.c[c], q, c, s + 1);
            const Vec2 ai = arcPoint(k.c[c], inner, c, s), bi = arcPoint(k.c[c], inner, c, s + 1);
            triangle({{{a.x, a.y, 0, 0, color}, {b.x, b.y, 0, 0, color}, {bi.x, bi.y, 0, 0, color}}}, 0);
            triangle({{{a.x, a.y, 0, 0, color}, {bi.x, bi.y, 0, 0, color}, {ai.x, ai.y, 0, 0, color}}}, 0);
        }
}

void Ui::bevel(Rect r, float radius, float width, const std::vector<std::uint32_t>& lit, const std::vector<std::uint32_t>& dark, Vec2 light,
               float sheen, float band, float sweep) {
    const std::size_t n = std::min(lit.size(), dark.size());
    const float length = std::hypot(light.x, light.y);
    if (n < 2 || width <= 0 || length <= 0) return;
    light = {light.x / length, light.y / length};
    const auto mix = [](std::uint32_t a, std::uint32_t b, float t) {
        std::uint32_t c = 0;
        for (int s = 0; s < 32; s += 8)
            c |= std::uint32_t(std::lround(float(a >> s & 0xFF) + (float(b >> s & 0xFF) - float(a >> s & 0xFF)) * t)) << s;
        return c;
    };
    const bool banded = sheen != 0 && band > 0;
    const Vec2 centre{r.x + r.w / 2, r.y + r.h / 2};
    const float reach = (std::abs(light.x) * r.w + std::abs(light.y) * r.h) / 2;  // the lit corner's distance along the light
    const int arc = std::min(radius, std::min(r.w, r.h) / 2) < 0.5f ? 1 : kArc;   // a square corner: its two sides' points
    // A side's pieces: a band is a wave, drawn with some eight vertices.
    const auto pieces = [&](float side) { return banded ? std::clamp(int(std::ceil(side * 8 / band)), 1, 48) : 1; };
    const int across = pieces(r.w), down = pieces(r.h);
    // Stop k's contour: `r` inset by its share of the width, each corner's arc and each side's pieces with the
    // way they face.
    const auto contour = [&](std::size_t k) {
        const float in = width * float(k) / float(n - 1);
        const Corners c = corners({r.x + in, r.y + in, r.w - 2 * in, r.h - 2 * in}, std::max(radius - in, 0.0f));
        std::vector<Vertex> points;
        const auto add = [&](Vec2 p, Vec2 out) {
            std::uint32_t colour = mix(dark[k], lit[k], std::clamp(0.5f + 0.7071f * (out.x * light.x + out.y * light.y), 0.0f, 1.0f));
            if (banded) {
                const float from = reach - ((p.x - centre.x) * light.x + (p.y - centre.y) * light.y);  // from the lit corner
                const float gain = 1 + sheen * std::cos(6.2831853f * from / band);
                for (int ch = 0; ch < 24; ch += 8)
                    colour = (colour & ~(0xFFu << ch)) | std::uint32_t(std::clamp(float(colour >> ch & 0xFF) * gain, 0.0f, 255.0f) + 0.5f) << ch;
            }
            points.push_back({p.x, p.y, 0, 0, colour});
        };
        for (int corner = 0; corner < 4; ++corner) {
            for (int s = 0; s <= arc; ++s) add(arcPoint(c.c[corner], c.radius, corner, s * kArc / arc), arcPoint({0, 0}, 1, corner, s * kArc / arc));
            const Vec2 a = arcPoint(c.c[corner], c.radius, corner, kArc), b = arcPoint(c.c[(corner + 1) % 4], c.radius, (corner + 1) % 4, 0);
            const Vec2 out = arcPoint({0, 0}, 1, corner, kArc);
            const int m = corner % 2 == 0 ? across : down;  // the top left corner's arc ends on the top side
            for (int i = 1; i < m; ++i) add({a.x + (b.x - a.x) * float(i) / float(m), a.y + (b.y - a.y) * float(i) / float(m)}, out);
        }
        return points;
    };
    std::vector<Vertex> outer = contour(0);
    for (std::size_t k = 1; k < n; ++k) {
        const std::vector<Vertex> inner = contour(k);
        for (std::size_t i = 0; i < outer.size(); ++i) {
            const std::size_t j = (i + 1) % outer.size();
            if (sweep < 1 && !inSweep(r, {(outer[i].x + outer[j].x) / 2, (outer[i].y + outer[j].y) / 2}, sweep)) continue;
            triangle({outer[i], outer[j], inner[j]}, 0);
            triangle({outer[i], inner[j], inner[i]}, 0);
        }
        outer = inner;
    }
}

bool Ui::inSweep(Rect r, Vec2 p, float share) {
    if (share >= 1) return true;
    if (share <= 0) return false;
    float turn = std::atan2(p.x - (r.x + r.w / 2), -(p.y - (r.y + r.h / 2))) / 6.2831853f;  // 0 at twelve, clockwise
    if (turn < 0) turn += 1;
    return turn <= share;
}

void Ui::pie(Rect r, float share, std::uint32_t texture, Rect uv, std::uint32_t tint) {
    share = std::clamp(share, 0.0f, 1.0f);
    if (share <= 0 || r.w <= 0 || r.h <= 0) return;
    if (share >= 1) { image(r, texture, uv, tint); return; }
    const Vec2 c{r.x + r.w / 2, r.y + r.h / 2};
    const auto vertex = [&](Vec2 p) { return Vertex{p.x, p.y, uv.x + (p.x - r.x) / r.w * uv.w, uv.y + (p.y - r.y) / r.h * uv.h, tint}; };
    // Where the hand at `turn` (0 at twelve, clockwise) meets the edge of `r`.
    const auto edge = [&](float turn) {
        const float a = turn * 6.2831853f, dx = std::sin(a), dy = -std::cos(a);
        const float k = std::min(std::abs(dx) > 1e-6f ? r.w / 2 / std::abs(dx) : 1e9f, std::abs(dy) > 1e-6f ? r.h / 2 / std::abs(dy) : 1e9f);
        return Vec2{c.x + dx * k, c.y + dy * k};
    };
    // The corners' turns, in order: top right, bottom right, bottom left, top left.
    const float first = std::atan2(r.w, r.h) / 6.2831853f;
    const float corners[4] = {first, 0.5f - first, 0.5f + first, 1 - first};
    Vec2 last = edge(0);
    for (int i = 0; i <= 4; ++i) {
        const float stop = i < 4 ? corners[i] : 1.0f;
        const Vec2 next = edge(std::min(stop, share));
        triangle({{vertex(c), vertex(last), vertex(next)}}, texture);
        last = next;
        if (share <= stop) break;
    }
}

void Ui::tile(Rect r, std::uint32_t texture, float tilePoints, std::uint32_t tint) {
    if (texture == 0 || tilePoints <= 0) { fill(r, tint); return; }
    for (float y = 0; y < r.h; y += tilePoints)
        for (float x = 0; x < r.w; x += tilePoints) {
            const float w = std::min(tilePoints, r.w - x), h = std::min(tilePoints, r.h - y);
            image({r.x + x, r.y + y, w, h}, texture, {0, 0, w / tilePoints, h / tilePoints}, tint);
        }
}

std::vector<std::uint8_t> Ui::slate(int size, std::uint32_t base) {
    // A layer: a lattice of px by py random heights across the square, wrapped, smoothed between.
    struct Layer { int px, py; float amp; };
    static constexpr Layer kLayers[] = {{2, 5, 1.0f}, {4, 11, 0.55f}, {7, 23, 0.32f}, {13, 47, 0.18f}, {29, 97, 0.10f}, {64, 128, 0.05f}};
    const auto lattice = [](int layer, int x, int y) {
        std::uint32_t h = std::uint32_t(layer) * 0x9E3779B1u ^ std::uint32_t(x) * 0x85EBCA6Bu ^ std::uint32_t(y) * 0xC2B2AE35u;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
        return float(h & 0xFFFFFFu) / float(0xFFFFFF);
    };
    std::vector<float> height(std::size_t(size) * std::size_t(size), 0.0f);
    int index = 0;
    for (const Layer& l : kLayers) {
        for (int y = 0; y < size; ++y) {
            const float v = float(y) / float(size) * float(l.py);
            const int y0 = int(v), y1 = (y0 + 1) % l.py;
            float fy = v - float(y0);
            fy = fy * fy * (3 - 2 * fy);
            for (int x = 0; x < size; ++x) {
                const float u = float(x) / float(size) * float(l.px);
                const int x0 = int(u), x1 = (x0 + 1) % l.px;
                float fx = u - float(x0);
                fx = fx * fx * (3 - 2 * fx);
                const float top = lattice(index, x0, y0) * (1 - fx) + lattice(index, x1, y0) * fx,
                            low = lattice(index, x0, y1) * (1 - fx) + lattice(index, x1, y1) * fx;
                height[std::size_t(y) * std::size_t(size) + std::size_t(x)] += l.amp * (top * (1 - fy) + low * fy);
            }
        }
        ++index;
    }
    float mean = 0;
    for (const float h : height) mean += h;
    mean /= float(height.size());
    std::vector<std::uint8_t> bgra(height.size() * 4);
    const float scale = 256.0f / float(size);  // the slopes of a 256-pixel square, whatever its size
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const auto at = [&](int yy) { return height[std::size_t((yy + size) % size) * std::size_t(size) + std::size_t(x)]; };
            // Lit from above: a face that rises towards the top is light, one that falls dark.
            const float light = 1 + (at(y - 1) - at(y + 1)) / scale * 5.6f + (at(y) - mean) * 0.3f;
            std::uint8_t* p = &bgra[(std::size_t(y) * std::size_t(size) + std::size_t(x)) * 4];
            p[0] = std::uint8_t(std::clamp(float(base >> 16 & 0xFF) * light, 0.0f, 255.0f));
            p[1] = std::uint8_t(std::clamp(float(base >> 8 & 0xFF) * light, 0.0f, 255.0f));
            p[2] = std::uint8_t(std::clamp(float(base & 0xFF) * light, 0.0f, 255.0f));
            p[3] = 255;
        }
    return bgra;
}

void Ui::disc(Vec2 centre, float radius, std::uint32_t color) {
    constexpr int kSides = 8;
    Vec2 last{centre.x + radius, centre.y};
    for (int i = 1; i <= kSides; ++i) {
        const float a = 6.2831853f * float(i) / float(kSides);
        const Vec2 next{centre.x + std::cos(a) * radius, centre.y + std::sin(a) * radius};
        triangle({{{centre.x, centre.y, 0, 0, color}, {last.x, last.y, 0, 0, color}, {next.x, next.y, 0, 0, color}}}, 0);
        last = next;
    }
}

FontFace FontFace::pack(const dk2::data::Font& font, std::vector<std::uint8_t>& bgra, std::uint16_t& w, std::uint16_t& h) {
    FontFace face;
    face.lineHeight = float(font.lineHeight());
    // Shelf packing in code order, one pixel apart, 256 wide (wider for big sizes).
    std::vector<std::pair<char32_t, const dk2::data::Glyph*>> order;
    int widest = 1;
    for (const auto& [code, g] : font.glyphs()) { order.push_back({code, &g}); widest = std::max<int>(widest, g.width); }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    int width = 256;
    while (width < widest * 8) width *= 2;
    int x = 1, y = 1, shelf = 0;
    std::vector<std::array<int, 2>> at;
    for (const auto& [code, g] : order) {
        if (x + g->width + 1 > width) { x = 1; y += shelf + 1; shelf = 0; }
        at.push_back({x, y});
        x += g->width + 1;
        shelf = std::max<int>(shelf, g->height);
    }
    int height = 8;
    while (height < y + shelf + 1) height *= 2;
    w = std::uint16_t(width);
    h = std::uint16_t(height);
    bgra.assign(std::size_t(width) * height * 4, 0);
    for (std::size_t i = 0; i < order.size(); ++i) {
        const dk2::data::Glyph& g = *order[i].second;
        for (int gy = 0; gy < g.height; ++gy)
            for (int gx = 0; gx < g.width; ++gx) {
                std::uint8_t* p = &bgra[(std::size_t(at[i][1] + gy) * width + at[i][0] + gx) * 4];
                p[0] = p[1] = p[2] = 255;
                p[3] = g.alpha[std::size_t(gy) * g.width + gx];
            }
        face.glyphs[order[i].first] = {{float(at[i][0]) / width, float(at[i][1]) / height, float(g.width) / width, float(g.height) / height},
                                       float(g.width), float(g.height), float(g.x), float(g.y), float(g.advance)};
    }
    return face;
}

const FontFace* Ui::font(float pixels) const {
    const FontFace* best = nullptr;  // the smallest at least this tall, else the tallest
    for (const FontFace& f : fonts_)
        if (best == nullptr || (f.lineHeight >= pixels ? best->lineHeight < pixels || f.lineHeight < best->lineHeight
                                                       : best->lineHeight < pixels && f.lineHeight > best->lineHeight))
            best = &f;
    return best;
}

float Ui::text(Vec2 at, const std::string& s, float height, std::uint32_t color) {
    const FontFace* f = font(height * scale_ * textDensity_);
    if (f == nullptr) return 0;
    const float k = height * scale_ / f->lineHeight;  // 1 when the size matches
    float x = std::round(at.x * scale_);
    const float y = std::round(at.y * scale_);
    for (std::size_t i = 0; i < s.size();) {
        const auto it = f->glyphs.find(dk2::data::nextCodePoint(s, i));
        if (it == f->glyphs.end()) continue;
        const FontFace::Box& b = it->second;
        if (b.width > 0) draw_.quad({x + b.x * k, y + b.y * k, b.width * k, b.height * k}, color, f->texture, b.uv);
        x += b.advance * k;
    }
    return x / scale_ - at.x;
}

float Ui::textWidth(const std::string& s, float height) const {
    const FontFace* f = font(height * scale_ * textDensity_);
    if (f == nullptr) return 0;
    float x = 0;
    for (std::size_t i = 0; i < s.size();) {
        const auto it = f->glyphs.find(dk2::data::nextCodePoint(s, i));
        if (it != f->glyphs.end()) x += it->second.advance;
    }
    return x * height * scale_ / f->lineHeight / scale_;
}

std::vector<std::string> Ui::wrap(const std::string& s, float height, float width) const {
    std::vector<std::string> lines;
    std::string line;
    std::size_t i = 0;
    while (i < s.size()) {
        const std::size_t start = s.find_first_not_of(' ', i);
        if (start == std::string::npos) break;
        const std::size_t end = std::min(s.find(' ', start), s.size());
        const std::string word = s.substr(start, end - start);
        const std::string joined = line.empty() ? word : line + " " + word;
        if (!line.empty() && textWidth(joined, height) > width) {
            lines.push_back(line);
            line = word;
        } else {
            line = joined;
        }
        i = end;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

}  // namespace dk2::ui
