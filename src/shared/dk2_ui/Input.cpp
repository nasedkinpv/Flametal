#include "dk2_ui/Input.h"

#include <algorithm>
#include <cmath>

namespace dk2::ui {

float Vec2::length() const { return std::sqrt(x * x + y * y); }

void GestureRecognizer::pointer(const PointerEvent& e, std::vector<Gesture>& out) {
    using T = Gesture::Type;
    const auto find = [&](std::uint32_t id) {
        return std::find_if(down_.begin(), down_.end(), [&](const Down& d) { return d.id == id; });
    };
    const auto centreSpan = [&](Vec2& centre, float& span) {
        centre = (down_[0].last + down_[1].last) * 0.5f;
        span = (down_[0].last - down_[1].last).length();
    };
    const auto middle = [&] {  // of every finger down
        Vec2 m;
        for (const Down& d : down_) m = m + d.last * (1.0f / float(down_.size()));
        return m;
    };
    switch (e.phase) {
    case Phase::Hover:
        out.push_back({T::Hover, e.at, {}, 1, e.kind, 0});
        return;
    case Phase::Began: {
        down_.push_back({e.id, e.kind, e.at, e.at, e.time, e.buttons, false, false});
        if (down_.size() == 2) {
            twoFinger_ = false;
            centreSpan(lastCentre_, lastSpan_);
            pairCentre_ = lastCentre_;
            pairSpan_ = lastSpan_;
            for (Down& d : down_)  // a second finger gives up a one-finger drag: what it was dragging out is not done
                if (d.dragging) { out.push_back({T::DragCancelled, d.last, {}, 1, d.kind, d.buttons}); d.dragging = false; }
        }
        if (down_.size() == 3) { twoFinger_ = true; lastThree_ = middle(); }  // three: a turn, never a tap
        if (down_.size() >= 2) consumed_ = true;
        return;
    }
    case Phase::Moved: {
        const auto it = find(e.id);
        if (it == down_.end()) { out.push_back({T::Hover, e.at, {}, 1, e.kind, 0}); return; }
        const Vec2 delta = e.at - it->last;
        it->last = e.at;
        if (down_.size() >= 3) {  // three fingers sideways turn the view (twisting two is too awkward)
            const Vec2 m = middle();
            if (const float dx = m.x - lastThree_.x; std::abs(dx) > 0.5f) {
                out.push_back({T::Rotate, m, {dx * kTurnPerPoint, 0}, 1, e.kind, 0});
                lastThree_ = m;
            }
            return;
        }
        if (down_.size() == 2) {
            Vec2 centre;
            float span = 0;
            centreSpan(centre, span);
            if (!twoFinger_) {  // still a tap until the pair moves past the slop (along or apart)
                if ((centre - pairCentre_).length() <= slop && std::abs(span - pairSpan_) <= slop) return;
                twoFinger_ = true;
            }
            if (lastSpan_ > 0 && span > 0 && std::abs(span - lastSpan_) > 0.5f)
                out.push_back({T::Pinch, centre, {}, span / lastSpan_, e.kind, 0});
            if ((centre - lastCentre_).length() > 0.5f)
                out.push_back({T::Pan, centre, centre - lastCentre_, 1, e.kind, 0});
            lastCentre_ = centre;
            lastSpan_ = span;
            return;
        }
        if (consumed_) return;  // the last finger of a pan or pinch
        if (!it->dragging && (e.at - it->start).length() > slop && !it->pressed &&
            (it->kind == PointerKind::Mouse || e.time - it->since >= touchDragDelay)) {
            it->dragging = true;
            out.push_back({T::DragBegan, it->start, e.at - it->start, 1, it->kind, it->buttons});
            return;
        }
        if (it->dragging) out.push_back({T::DragMoved, e.at, delta, 1, it->kind, it->buttons});
        return;
    }
    case Phase::Ended:
    case Phase::Cancelled: {
        const auto it = find(e.id);
        if (it == down_.end()) return;
        const Down d = *it;
        const bool wasPair = down_.size() == 2;
        down_.erase(it);
        const bool consumed = consumed_;
        if (down_.empty()) consumed_ = false;  // all up (or cancelled): the next touch starts afresh
        if (down_.size() >= 2) {  // one of three lifted: the rest go on without a jump, and no tap
            if (down_.size() == 2) centreSpan(lastCentre_, lastSpan_);
            else lastThree_ = middle();
            return;
        }
        if (e.phase == Phase::Cancelled) return;
        if (wasPair) {  // the first finger of a two-finger tap to lift
            if (!twoFinger_ && !d.dragging) out.push_back({T::SecondaryTap, lastCentre_, {}, 1, d.kind, 0});
            twoFinger_ = true;  // the second one lifting is not a tap
            return;
        }
        if (d.dragging) { out.push_back({T::DragEnded, e.at, {}, 1, d.kind, d.buttons}); return; }
        if (d.pressed || twoFinger_ || consumed) { twoFinger_ = false; return; }
        out.push_back({(d.buttons & 2u) ? T::SecondaryTap : T::Tap, e.at, {}, 1, d.kind, d.buttons});
        return;
    }
    }
}

void GestureRecognizer::scroll(const ScrollEvent& e, std::vector<Gesture>& out) {
    out.push_back({Gesture::Type::Scroll, e.at, e.delta, 1, PointerKind::Mouse, 0});
}

void GestureRecognizer::update(double now, std::vector<Gesture>& out) {
    if (down_.size() != 1 || consumed_) return;
    Down& d = down_.front();
    if (d.kind == PointerKind::Mouse) return;  // a mouse hovers for its tooltips instead
    if (!d.dragging && !d.pressed && (d.last - d.start).length() > slop && now - d.since >= touchDragDelay) {
        d.dragging = true;  // it moved early and stopped: the drag starts once the wait is over
        out.push_back({Gesture::Type::DragBegan, d.start, d.last - d.start, 1, d.kind, d.buttons});
        return;
    }
    if (!d.dragging && !d.pressed && now - d.since >= longPressSeconds) {
        d.pressed = true;
        out.push_back({Gesture::Type::LongPress, d.last, {}, 1, d.kind, d.buttons});
    }
}

}  // namespace dk2::ui
