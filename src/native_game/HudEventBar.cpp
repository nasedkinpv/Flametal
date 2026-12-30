#include "Hud.h"
#include "CreatureModels.h"
#include "HudStyle.h"
#include "HudTextIds.h"

#include <algorithm>

namespace native_game {

using dk2::ui::Rect;
using dk2::ui::rgba;
using namespace hud_style;

namespace {
constexpr std::size_t kMessages = 3;
constexpr float kSubtitle = 12;  // the letters' height: small, as the original's
constexpr double kBattleDelay = 2.0, kBattleHz = 60.0;
constexpr int kBattleFrames = 32;
}  // namespace

const dk2::game::Trap* nextActiveAlarm(const dk2::game::World& w, const dk2::game::Balance& balance,
                                      dk2::game::PlayerId keeper, dk2::game::EntityId after) {
    constexpr std::uint8_t kAlarmShot = 13;  // Traps.kwd shot byte, original definition +0xBB
    const dk2::game::Trap* first = nullptr;
    const dk2::game::Trap* next = nullptr;
    for (const auto& trap : w.traps) {
        if (trap.owner != keeper || trap.blueprint || trap.health <= 0 || trap.rechargedAt == 0 || w.tick > trap.rechargedAt)
            continue;  // trap +0xFF compared inclusively, 0x4AA2F0
        const auto rule = balance.traps.find(trap.definition);
        if (rule == balance.traps.end() || rule->second.shot != kAlarmShot) continue;
        if (first == nullptr || trap.id < first->id) first = &trap;
        if (trap.id > after && (next == nullptr || trap.id < next->id)) next = &trap;
    }
    return next != nullptr ? next : first;
}

void Hud::beginBattleCue(double seconds) {
    if (battleCueAt_ >= 0.0) return;  // only one flying tablet (0x42C0D0)
    battleCueAt_ = seconds + kBattleDelay;
    if (uiSound) uiSound("GUI_BUTTON_TAB_NEW_COMBAT", 811);
}

// The ids count the level's lines from one, its .str from nothing: id 2 of level 3 is LEVEL3.str 1, "Lord
// Avaricious hides within his fortress proud...", what lvlspe02.mp2 says (over all levels the clips' lengths
// go with the line before: r 0.97, against 0.58 for the line of the id itself).
void Hud::scriptEvent(const dk2::game::ScriptEvent& e, std::uint64_t tick, std::uint32_t voice) {
    using A = dk2::data::TriggerAction;
    if (e.action == A::FlashButton) {
        if ((e.a >> 16) & 1) flash_ = {int(e.a & 0xFF), int((e.a >> 8) & 0xFF), e.b ? tick + std::uint64_t(e.b) * dk2::game::kTicksPerSecond : 0};
        else flash_.type = -1;
        return;
    }
    if (e.action == A::ShowHealthFlower) {  // e.a the creature, e.b seconds (0x49AF08)
        indicators_.force(e.a, tick + std::uint64_t(e.b) * dk2::game::kTicksPerSecond);
        return;
    }
    if (e.action != A::PlaySpeech && e.action != A::DisplayObjective && e.action != A::DisplayTextString) return;
    if (e.a == 0) return;
    const std::string& text = levelText_[e.a - 1];
    if (text.empty() || text == "Placefiller") return;  // a line that was never written
    if (e.action == A::DisplayObjective) { objective_ = text; return; }  // stays shown, not a message
    subtitles_.push_back({text, voice});
}

void Hud::message(const dk2::game::World::Notice& n, const dk2::game::PlayerMessageRule& rule,
                  const std::string& text, std::uint64_t tick) {
    if (text.empty()) return;
    if (!rule.allowsDuplicates() && std::any_of(events_.begin(), events_.end(), [&](const Event& e) {
        return e.until > tick && e.id == n.message && (!rule.perSubject() || e.subject == n.subject);
    })) return;
    Event e;
    e.id = n.message;
    e.subject = n.subject;
    e.text = text;
    e.icon = rule.icon == 2 ? 1 : rule.icon == 3 ? 2 : 0;
    e.tile = n.tile;
    e.until = tick + std::uint64_t(std::min(rule.seconds, 50u)) * dk2::game::kTicksPerSecond;
    e.serial = ++eventSerial_;
    events_.push_back(std::move(e));
}

void Hud::eventBar(dk2::ui::Ui& ui, const Input& in, const dk2::ui::Rect& panel, Action& action) {
    const dk2::game::World& w = in.world;
    events_.erase(std::remove_if(events_.begin(), events_.end(), [&](const Event& e) { return w.tick >= e.until; }), events_.end());
    if (std::none_of(events_.begin(), events_.end(), [&](const Event& e) { return e.serial == openEvent_; })) openEvent_ = 0;
    constexpr float kIconW = 44, kIconH = 64, kButton = 56;
    // Its buttons run right from the dock as far as the corner's own (objectives, the keepers), then
    // start a row above.
    const float start = panel.x + panel.w + kPad, limit = ui.safeArea().x + ui.safeArea().w - kMargin - 44 - kPad;
    float x = start, bottom = panel.y + panel.h;
    const auto place = [&](float w, float h) {
        if (x + w > limit && x > start) { x = start; bottom -= kIconH + 4; }
        const Rect r{x, bottom - h, w, h};
        x += w + 4;
        return r;
    };
    const Rect fightRect{x, bottom - kButton, kButton, kButton};
    // The battle button: a battle holding one of the keeper's creatures.
    const auto mine = [&](const dk2::game::World::Battle& b) {
        for (const dk2::game::EntityId id : b.members)
            for (const dk2::game::Creature& c : w.creatures)
                if (c.id == id) { if (c.owner == in.keeper) return true; break; }
        return false;
    };
    if (std::any_of(w.battles.begin(), w.battles.end(), mine)) {
        const Rect r = place(kButton, kButton);
        ui.image(r, fightIcons_[int(in.seconds / 0.15) % 4]);
        const dk2::ui::Ui::Press p = ui.press(r);
        if (p.tapped || p.secondary) {  // the next battle with its creatures, round from the last (0x505250)
            for (int k = 1; k <= int(w.battles.size()); ++k) {
                const int s = (battleCursor_ + k + int(w.battles.size())) % int(w.battles.size());
                if (w.battles[std::size_t(s)].members.empty() || !mine(w.battles[std::size_t(s)])) continue;
                battleCursor_ = s;
                action.focus = true;
                action.focusX = float(w.battles[std::size_t(s)].centre.x) / dk2::game::kTile;
                action.focusY = float(w.battles[std::size_t(s)].centre.y) / dk2::game::kTile;
                break;
            }
        }
        if (p.hovered && text_.size() > HudText::kBattleTooltip) ui.text({r.x, r.y - kText - 6}, text_[HudText::kBattleTooltip], kText, ink::textLit);
    }
    // The Call To Arms button while the banner is up.
    if (const dk2::game::Player* me = w.player(in.keeper); me != nullptr && me->callToArmsTile >= 0) {
        const Rect r = place(kButton, kButton);
        ui.image(r, ctaIcons_[int(in.seconds / 0.3) % 2]);
        const dk2::ui::Ui::Press p = ui.press(r);
        if (p.tapped) action.cancelCallToArms = true;
        if (p.secondary || p.longPress) {
            action.focus = true;
            action.focusX = float(me->callToArmsTile % w.width) + 0.5f;
            action.focusY = float(me->callToArmsTile / w.width) + 0.5f;
        }
    }
    if (const auto* alarm = nextActiveAlarm(w, in.sim.balance(), in.keeper, alarmCursor_)) {
        const Rect r = place(kButton, kButton);
        ui.image(r, alarmIcons_[int(in.seconds / 0.15) % 4]);
        const auto press = ui.press(r);
        if (press.secondary || (in.touch && press.tapped)) {
            alarmCursor_ = alarm->id;
            action.focus = true;
            action.focusX = alarm->x + 0.5f;
            action.focusY = alarm->y + 0.5f;
        }
        if (press.hovered && text_.size() > HudText::kAlarmTooltip)
            ui.text({r.x, r.y - kText - 6}, text_[HudText::kAlarmTooltip], kText, ink::textLit);
    } else alarmCursor_ = 0;
    if (battleCueAt_ >= 0.0 && in.seconds >= battleCueAt_) {
        const double age = (in.seconds - battleCueAt_) * kBattleHz;
        if (age >= kBattleFrames) {
            battleCueAt_ = -1.0;
            if (uiSound) uiSound("GUI_BUTTON_TAB_NEW_COMBAT", 812);
        } else if (models_ != nullptr) {
            const int frame = int(age);
            const auto canvas = ui.canvas(), end = fightRect.centre();
            const dk2::ui::Vec2 start{canvas.x * (1840.0f / 2560.0f), canvas.y * (240.0f / 1920.0f)};
            const auto pos = [&](int k) {
                const float t = float(k) / kBattleFrames;  // recurrence (end - pos) / (32 - k)
                return dk2::ui::Vec2{start.x + (end.x - start.x) * t, start.y + (end.y - start.y) * t};
            };
            if (battleSparkle_ == 0) battleSparkle_ = models_->textureId("TabletSparkle");
            if (battleSparkle_ != 0)
                for (int k = 7; k > 0; --k) {
                    if (frame < k) continue;
                    const auto p = pos(frame - k);
                    const float radius = 2.0f + k * 0.7f;
                    ui.image({p.x - radius, p.y - radius, radius * 2, radius * 2}, battleSparkle_, {0, 0, 1, 1},
                             rgba(255, 230, 185, std::uint8_t(208 - k * 25)));
                }
            const auto p = pos(frame);
            const float scale = 0.15f * (1.0f - float(frame) / kBattleFrames);
            models_->emitHudMesh(ui, "Tablet", p.x, p.y, 2.0f * canvas.y * scale, frame * (6.2831853f * 64 / 4096),
                                 fightIcons_[0]);
        }
    }
    // The messages, oldest first.
    const Event* tip = nullptr;
    for (std::size_t i = 0; i < events_.size() && i < 8; ++i) {
        Event& e = events_[i];
        if (e.born < 0) {
            e.born = in.seconds;
            if (uiSound) uiSound("GUI_MESSAGE_BAR", 800);
        }
        const double age = in.seconds - e.born;
        if (!e.landed && age >= 0.64) {
            e.landed = true;
            if (uiSound) uiSound("GUI_MESSAGE_BAR", 802);
        }
        const float slide = age < 0.64 ? float(1.0 - age / 0.64) * ui.canvas().x * 0.4f : 0.0f;  // in from the right
        Rect r = place(kIconW, kIconH);
        r.x += slide;
        const dk2::ui::Ui::Press p = ui.press(r);
        const int frame = p.hovered ? 1 : !e.read && dk2::game::ticksToTurns(w.tick) % 2 ? 2 : 0;  // unread: blinking each turn
        ui.image(r, eventIcons_[e.icon][frame]);
        if (p.tapped) {
            e.read = true;
            openEvent_ = openEvent_ == e.serial ? 0 : e.serial;
        }
        if (p.secondary) { e.until = 0; if (openEvent_ == e.serial) openEvent_ = 0; }  // dismissed (0x424220)
        if (p.hovered && openEvent_ != e.serial) tip = &e;
    }
    // Its text, over the bar: goto (when it has a place) and dismiss.
    const Event* open = nullptr;
    for (const Event& e : events_) if (e.serial == openEvent_) open = &e;
    const Event* shown = open != nullptr ? open : tip;
    if (shown != nullptr) {
        const Rect safe = ui.safeArea();
        const float bw = std::clamp(safe.x + safe.w - kMargin - 76 - start, 200.0f, 440.0f);  // clear of the right-hand buttons
        const std::vector<std::string> lines = ui.wrap(shown->text, kText, bw - 20);
        const float h = 20 + float(lines.size()) * (kText + 4) + (open != nullptr ? 44 : 0);
        const Rect box{std::min(start, safe.x + safe.w - kMargin - bw), bottom - kIconH - kPad - h, bw, h};
        ui.press(box);
        plate(ui, box);
        for (std::size_t k = 0; k < lines.size(); ++k) ui.text({box.x + 10, box.y + 10 + float(k) * (kText + 4)}, lines[k], kText, rgba(235, 225, 205));
        if (open != nullptr) {
            const Rect exit{box.x + 10, box.y + box.h - 42, 36, 36};
            ui.image(exit, exitIcon_);
            if (ui.press(exit).tapped) {
                for (Event& e : events_) if (e.serial == openEvent_) e.until = 0;
                openEvent_ = 0;
            }
            if (open->tile >= 0 && open->tile < std::int32_t(w.tiles.size())) {
                const Rect go{box.x + 54, box.y + box.h - 42, 36, 36};
                ui.image(go, gotoIcon_);
                if (ui.press(go).tapped) {
                    action.focus = true;
                    action.focusX = float(open->tile % w.width) + 0.5f;
                    action.focusY = float(open->tile / w.width) + 0.5f;
                }
            }
        }
    }
}

void Hud::notice(const std::string& text, std::uint64_t tick) {
    messages_.push_back({text, tick + 4ull * dk2::game::kTicksPerSecond});
    if (messages_.size() > kMessages) messages_.erase(messages_.begin());
}

// What is being said, as long as it is said: in a scene in the lower bar, as the original has it. In play the
// original shows no words but the message bar's by the panel; ours stand at the foot of the map, just over
// the panel. NATIVE POLICY: that, and a line with no voice to follow stands for a time by its length.
void Hud::subtitle(dk2::ui::Ui& ui, const Input& in) {
    const auto over = [&](const Subtitle& s) {
        return s.voice != 0 ? s.voice <= in.spokenDone : s.from >= 0 && in.seconds - s.from > 2.0 + 0.06 * double(s.text.size());
    };
    subtitles_.erase(std::remove_if(subtitles_.begin(), subtitles_.end(), over), subtitles_.end());
    auto now = std::find_if(subtitles_.begin(), subtitles_.end(), [&](const Subtitle& s) { return s.voice != 0 && s.voice == in.spokenNow; });
    if (now == subtitles_.end()) now = std::find_if(subtitles_.begin(), subtitles_.end(), [](const Subtitle& s) { return s.voice == 0; });
    if (now == subtitles_.end()) return;
    if (now->from < 0) now->from = in.seconds;
    const dk2::ui::Vec2 c = ui.canvas();
    const Rect safe = ui.safeArea();
    const bool cinema = in.cinema && in.outcome == Input::Outcome::None;
    constexpr float kLine = kSubtitle + 4;
    const std::vector<std::string> lines = ui.wrap(now->text, kSubtitle, cinema ? safe.w * 0.94f : std::min(620.0f, safe.w - 2 * kMargin));
    const float height = float(lines.size()) * kLine;
    const float foot = in.possessing ? safe.y + safe.h - kMargin - 64 - kText - 34 : dockTop_ > 0 ? dockTop_ - 10 : safe.y + safe.h - 200;
    float y = cinema ? c.y * 0.88f + std::max(4.0f, (c.y * 0.12f - height) / 2) : foot - height;
    for (const std::string& line : lines) {
        label(ui, {safe.x + (safe.w - ui.textWidth(line, kSubtitle)) / 2, y}, line, kSubtitle, rgba(245, 240, 230));
        y += kLine;
    }
}

void Hud::messages(dk2::ui::Ui& ui, const Input& in) {
    messages_.erase(std::remove_if(messages_.begin(), messages_.end(), [&](const Message& m) { return in.world.tick >= m.until; }),
                    messages_.end());
    const Rect safe = ui.safeArea();
    // Top centre, between the gold and mana on the left and the cards on the right: on a narrow
    // screen as wide as that leaves, and moved off the centre rather than under a card.
    const float left = safe.x + kMargin + 150, right = safe.x + safe.w - kMargin - 320 - 8;
    const float width = std::min(560.0f, std::max(right - left, std::min(280.0f, safe.w - 2 * kMargin)));
    const float x0 = std::max(safe.x + kMargin, std::min(safe.x + (safe.w - width) / 2, right - width));
    float y = safe.y + kMargin;
    const auto block = [&](const std::string& text, std::uint32_t colour, std::uint8_t alpha) {
        const std::vector<std::string> lines = ui.wrap(text, kText, width - 20);
        const Rect box{x0, y, width, float(lines.size()) * (kText + 4) + 12};
        // No box behind it: the words alone, edged dark, on the map.
        for (std::size_t i = 0; i < lines.size(); ++i)
            label(ui, {box.x + 10, box.y + 6 + float(i) * (kText + 4)}, lines[i], kText, (colour & 0xFFFFFFu) | std::uint32_t(std::min(255, alpha * 255 / 236)) << 24);
        y += box.h + 4;
    };
    if (!objective_.empty()) block(objective_, rgba(255, 210, 120), 120);
    for (const Message& m : messages_) block(m.text, rgba(235, 230, 220), 170);
}

}  // namespace native_game
