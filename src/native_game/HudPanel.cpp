#include "Hud.h"
#include "Stats.h"
#include "HudStyle.h"
#include "HudTextIds.h"
#include "CreatureModels.h"
#include "dk2_game/Defences.h"
#include "dk2_game/Spells.h"
#include "dk2_game/systems/PlayerSystems.h"

#include <algorithm>
#include <cstdio>
#include <map>

namespace native_game {

using dk2::ui::Rect;
using dk2::ui::rgba;
using namespace hud_style;

namespace {

constexpr float kCounter = 20;
// The script's FLASH_BUTTON item kinds and the selector kind each lives under (0x412260: an item
// flashed flashes the tab that holds it).
constexpr std::pair<int, const char*> kFlashKinds[] = {{1, "room"}, {2, "creature"}, {3, "door"}, {4, "trap"}, {5, "spell"}};

Rect intersect(Rect a, Rect b) {
    const float x = std::max(a.x, b.x), y = std::max(a.y, b.y);
    return {x, y, std::max(0.0f, std::min(a.x + a.w, b.x + b.w) - x), std::max(0.0f, std::min(a.y + a.h, b.y + b.h) - y)};
}

}  // namespace

void Hud::collect(const Input& in) {
    items_.clear();
    std::vector<PanelTab>& tabs = registry_.tabs();
    if (tabs.empty()) return;
    auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const PanelTab& t) { return t.key == tab_; });
    if (tab == tabs.end()) { tab = tabs.begin(); tab_ = tab->key; }  // a mod took the open one away
    registry_.collect(*tab, {in.world, in.sim, in.defs, in.keeper, *models_, text_, view_, in.cameraX, in.cameraY}, items_);
}

// The dock: the minimap and, beside it, a row of tabs over what the open tab offers. Its size comes
// from the screen alone (HudStyle.h Metrics), so the tabs stay where they are whatever a tab holds;
// what does not fit scrolls sideways. NATIVE POLICY: the layout and look are ours.
void Hud::panel(dk2::ui::Ui& ui, const Input& in, Tool& tool, const dk2::game::Player* p, Action& action) {
    const Rect safe = ui.safeArea();
    const Metrics m = Metrics::of(ui.canvas());
    // The flash: dark on every other half second (0x412FC0: tint 0x32), the counters gone every other
    // quarter.
    if (flash_.type >= 0 && flash_.until != 0 && in.world.tick >= flash_.until) flash_.type = -1;
    const bool dim = flash_.type >= 0 && (int(in.seconds * 2) & 1);
    // (An item with no flash target, flashType -1, never matches the empty slot.)
    const auto flashed = [&](int type, int id) { return flash_.type >= 0 && flash_.type == type && flash_.id == id; };
    const auto tint = [&](std::uint32_t c, bool on) { return on && dim ? rgba(50, 50, 50) : c; };

    // Gold and mana, top left. No plate behind them: the picture and the number in the game's own digits
    // and colours (0x414BC0, 0x422BC0). NATIVE POLICY: one over the other (the original: side by side on
    // plates, mana first).
    {
        const float h = kCounter + 4, x = safe.x + m.margin + kCounter + 8;
        float y = safe.y + m.margin;
        if (!(flashed(0, 0xF3) && (int(in.seconds * 4) & 1))) {
            ui.image({safe.x + m.margin, y, h, h}, goldIcon_);
            // Near pay day the number gives way, every other half second, to what the wages will take: red
            // when the gold is short of them, else blue (0x414BC0). NATIVE POLICY: in its last ten seconds
            // (the original's moment is not decoded); the wages as pay day will owe them, the keeper's
            // creatures' pay but its workers'.
            std::int64_t wages = 0;
            const bool near = in.world.nextPayDay > in.world.tick && in.world.nextPayDay - in.world.tick <= 10 * dk2::game::kTicksPerSecond;
            if (near)
                for (const dk2::game::Creature& c : in.world.creatures)
                    if (c.owner == in.keeper && !c.hero && c.definition != in.sim.balance().workerCreature) wages += in.sim.stats(c.definition, c.level).pay;
            if (wages > 0 && (int(in.seconds * 2) & 1)) digits(ui, {x, y}, "-" + std::to_string(wages), h, p->gold < wages ? rgba(255, 75, 75) : rgba(0, 178, 235));
            else digits(ui, {x, y}, std::to_string(p->gold), h, ink::gold);
        }
        y += kCounter + 8;
        if (!(flashed(0, 0xF2) && (int(in.seconds * 4) & 1))) {
            ui.image({safe.x + m.margin, y, h, h}, manaIcon_);
            const float w = digits(ui, {x, y}, std::to_string(p->mana), h, ink::mana);
            // What it gains and what it pays a second, small beside it, green and red as the original's
            // (0x422BC0: 50,255,50 and 255,50,50). NATIVE POLICY: the gain is the heart's and the land's up to
            // the most a second, the cost the imps', the armed traps' and the running spells' (the
            // simulation's own sums, Mana.cpp manaFlow); which sums the original's two numbers are is not decoded.
            const dk2::game::ManaFlow flow = dk2::game::manaFlow(in.world, in.sim.rules(), in.sim.balance(), *p);
            const std::string gain = "+" + std::to_string(std::min(flow.gain, flow.cap)), cost = "-" + std::to_string(flow.upkeep + flow.drains);
            const float gw = label(ui, {x + w + 8, y + 1}, gain, m.small, rgba(50, 255, 50));
            if (flow.upkeep + flow.drains > 0) label(ui, {x + w + 8 + gw + 6, y + 1}, cost, m.small, rgba(255, 50, 50));
        }
    }

    // The level's time limit, top centre (SET_TIME_LIMIT; red in the last minute, our choice).
    if (const std::int32_t left = in.world.script.timeLimitSeconds; left > 0) {  // seconds (Triggers.cpp)
        char clock[16];
        std::snprintf(clock, sizeof clock, "%d:%02d", left / 60, left % 60);
        digits(ui, {safe.x + (safe.w - digitsWidth(clock, kCounter + 4)) / 2, safe.y + m.margin}, clock, kCounter + 4, left <= 60 ? ink::bad : ink::number);
    }

    const float height = m.dockHeight();
    const Rect mapBox{safe.x + m.margin, safe.y + safe.h - m.margin - height, height, height};
    minimap(ui, in, mapBox, action);
    // As many columns as the screen has room for, leaving the event bar some.
    const float room = safe.w - 2 * m.margin - mapBox.w - (m.compact ? 60.0f : 170.0f);
    const int columns = std::clamp(int((room - m.pad) / (m.cell + m.pad)), 4, 9);
    const Rect dock{mapBox.x + mapBox.w, mapBox.y, float(columns) * (m.cell + m.pad) + m.pad, height};  // one panel with the map
    if (static Rect logged{}; statsOn() && (logged.x != dock.x || logged.y != dock.y || logged.w != dock.w || logged.h != dock.h)) {
        logged = dock;
        std::fprintf(stderr, "NATIVE_HUD panel %.0f %.0f %.0f %.0f canvas %.0f %.0f columns %d cell %d pad %d tab %d items %zu\n", dock.x, dock.y,
                     dock.w, dock.h, ui.canvas().x, ui.canvas().y, columns, int(m.cell), int(m.pad), int(m.tab), items_.size());
    }
    dockTop_ = dock.y;
    ui.press(dock);  // the whole dock keeps taps off the map
    plate(ui, dock);

    std::string tip;       // what the pointer is on: its name
    std::int32_t tipCost = 0;
    bool tipMana = false;

    // The tab row: the tabs from the left; from the right the sell tool and the open tab's views.
    std::vector<PanelTab>& tabs = registry_.tabs();
    const PanelTab* open = nullptr;
    const float bh = m.tab - m.pad, by = dock.y + m.pad;
    const bool views = [&] {
        for (const PanelTab& t : tabs) if (t.key == tab_) return t.tall();
        return false;
    }();
    float right = dock.x + dock.w - m.pad;
    {  // the sell tool
        const Rect r{right - bh, by, bh, bh};
        right = r.x - m.gap;
        const bool on = tool.kind == Tool::Sell;
        const dk2::ui::Ui::Press press = ui.press(r);
        if (press.tapped) { tool = on ? Tool{} : Tool{Tool::Sell, 0}; action.toolPicked = true; if (flashed(0, 0xFF)) flash_.type = -1; }
        if (press.hovered || press.longPress) tip = text_.size() > 1805 && !text_[1805].empty() ? text_[1805] : "Sell";
        Frame look;
        look.hot = on || press.hovered;
        look.glow = on ? ink::glowOther : 0;
        look.tint = tint(rgba(255, 255, 255), flashed(0, 0xFF));
        framed(ui, r, sellIcon_, !models_->modPicture(sellIcon_), look);
    }
    if (views) {
        // The creature tab's four views, as the original's own switch shows them (gui\tabs\t-creature_panel:
        // four signs one over another in one strip - all, jobs, fights, moods - each on its colour): here
        // each sign in a frame of its own in a row, the chosen one lit with its colour glowing. A sign's
        // window in the strip is taller than wide (66 by 92 of its 128 by 512 pixels), and so is its frame:
        // nothing is stretched.
        static constexpr float kTop[4] = {0.058f, 0.304f, 0.536f, 0.768f}, kFoot[4] = {0.234f, 0.469f, 0.703f, 0.945f};
        static constexpr std::uint32_t kGlow[4] = {rgba(200, 204, 212), rgba(60, 220, 90), rgba(235, 60, 60), rgba(240, 200, 40)};
        const float wide = std::round(bh * 0.74f);
        const Rect strip{right - 4 * wide - 3 * m.pad, by, 4 * wide + 3 * m.pad, bh};
        right = strip.x - m.gap;
        for (int v = 0; v < 4; ++v) {
            const Rect r{strip.x + float(v) * (wide + m.pad), by, wide, bh};
            const dk2::ui::Ui::Press press = ui.press(r);
            if (press.tapped) view_ = v;
            Frame look;
            look.hot = view_ == v || press.hovered;
            look.glow = view_ == v ? kGlow[v] : 0;
            look.tint = view_ == v ? rgba(255, 255, 255) : rgba(165, 165, 165);
            look.rivets = false;  // (a frame this narrow: its bar is 3 points)
            const Rect window = frameBar(ui, r, look);
            ui.image(window, viewSwitch_, {0.225f, kTop[v], 0.505f, kFoot[v] - kTop[v]}, look.tint);
            frameShade(ui, window, look);
            if (press.hovered || press.longPress) {
                const std::uint32_t id = kCreatureViews[v].text;
                tip = text_.size() > id && !text_[id].empty() ? text_[id] : kCreatureViews[v].fallback;
            }
        }
    }
    {
        // However many tabs mods add, they share the row.
        // A tab is as wide as what it shows: a picture's square, a name's words; too many for the row
        // and all are narrowed alike.
        const float left = dock.x + m.pad;
        float natural = 0;
        for (PanelTab& t : tabs) {
            if (t.texture == 0 && !t.icon.empty()) t.texture = models_->textureId(t.icon);
            natural += (t.texture != 0 ? bh : ui.textWidth(t.title, m.small) + 16) + m.pad;
        }
        const float fit = std::min(1.0f, (right - left) / std::max(natural, 1.0f));
        float x = left;
        for (PanelTab& t : tabs) {
            const float wide = (t.texture != 0 ? bh : ui.textWidth(t.title, m.small) + 16) * fit;
            const Rect r{x, by, wide, bh};
            x += wide + m.pad * fit;
            const bool on = t.key == tab_;
            if (on) open = &t;
            const dk2::ui::Ui::Press press = ui.press(r);
            if (press.tapped) tab_ = t.key;  // its items from the next frame
            bool flashTab = t.flashWidget >= 0 && flashed(0, t.flashWidget);
            for (const auto& [type, kind] : kFlashKinds) flashTab = flashTab || (flash_.type == type && t.has(kind));
            // A tab is its picture in the frame, lit when open (pointed at too), dimmer when not; one
            // without a picture, its name on a plate.
            if (t.texture != 0) {
                const float side = std::min(r.w, r.h);
                // The open tab glows its kind's colour (0x412260: the game's selected-creature, -room, -spell,
                // -workshop pictures over it); the workshop's tab shows what is being made as its items do.
                const bool shop = t.has("door") || t.has("trap");
                Frame look;
                look.hot = on || press.hovered;
                look.glow = !on ? 0 : t.glow != 0 ? rgba(int(t.glow >> 16 & 0xFF), int(t.glow >> 8 & 0xFF), int(t.glow & 0xFF))
                          : t.has("creature") ? ink::glowCreature : t.has("room") ? ink::glowRoom : t.has("spell") ? ink::glowSpell : ink::glowOther;
                look.tint = tint(on ? rgba(255, 255, 255) : rgba(170, 170, 170), flashTab);
                float done = 1;
                if (shop && !p->manufacture.empty() && p->manufactureProgress > 0)
                    done = std::clamp(float(p->manufactureProgress) / float(std::max(p->manufacture.front().required, 1)), 0.0f, 1.0f);
                framed(ui, {r.x + (r.w - side) / 2, r.y, side, side}, t.texture, !models_->modPicture(t.texture), look, done, ink::unmade);
                if (flashTab) sparkles(ui, {r.x + (r.w - side) / 2, r.y, side, side}, in.seconds);
            } else {
                plate(ui, r, on);
                ui.text({r.x + (r.w - std::min(ui.textWidth(t.title, m.small), r.w - 8)) / 2, r.y + (r.h - m.small) / 2}, t.title, m.small, on ? ink::text : ink::dim);
            }

            if (press.hovered || press.longPress) tip = t.titleText != 0 && text_.size() > t.titleText && !text_[t.titleText].empty() ? text_[t.titleText] : t.title;
        }
    }

    // What the tab offers: rows of squares, or tall cards (creature kinds, their portraits).
    const Rect grid{dock.x + m.pad, dock.y + m.tab + m.pad, dock.w - 2 * m.pad, m.gridHeight()};
    const bool tall = open != nullptr && open->tall();
    const float cw = tall ? grid.h / 2 : m.cell, ch = tall ? grid.h : m.cell;
    const int rows = tall ? 1 : m.rows;
    const int perRow = std::max({1, int((grid.w + m.pad) / (cw + m.pad)), int(items_.size() + std::size_t(rows) - 1) / rows});
    const float content = float(perRow) * (cw + m.pad) - m.pad;
    float& offset = ui.state(dk2::ui::Ui::id("dock:" + tab_));
    // The row is moved by a finger's drag, by a wheel, by a touchpad (two fingers along it or across
    // it - whichever way they mostly go) and, under a pointer, by the arrows at its ends: one stands
    // at an end while there is more that way, and a press takes the row a view's width on (less an
    // item, so the last one seen is the first of the next view), gliding there.
    // Under a pointer the arrows stand at both ends whenever the row does not fit (one with no more
    // its way is dim and dead: it does not go away from under a pointer that is pressing it), and the
    // items show between them.
    const float arrowWide = 20;
    const bool arrows = !hud_style::fingers() && content > grid.w;
    Rect view = grid;  // where the items show
    if (arrows) view = {grid.x + arrowWide + m.pad, grid.y, grid.w - 2 * (arrowWide + m.pad), grid.h};
    const float most = std::max(0.0f, content - view.w);
    float& glide = ui.state(dk2::ui::Ui::id("dock glide:" + tab_));  // how far a pressed arrow still has the row to go
    {
        const dk2::ui::Ui::Drag d = ui.drag(view, dk2::ui::Ui::id("dock drag"));
        if (d.active && !d.began) offset -= d.delta.x;
        const dk2::ui::Vec2 by = ui.scrolled(grid);
        const float scrolled = std::abs(by.x) > std::abs(by.y) ? by.x : by.y;
        if (scrolled != 0 || d.active) glide = 0;  // the hand took it over
        if (glide != 0) {
            const float go = std::abs(glide) < 1 ? glide : glide * 0.3f;
            offset += go;
            glide -= go;
        }
        offset = std::clamp(offset + scrolled, 0.0f, most);
        if (offset <= 0 || offset >= most) glide = 0;
    }
    if (arrows) {
        const auto arrow = [&](Rect r, bool right) {
            const bool more = right ? offset < most - 0.5f : offset > 0.5f;
            const dk2::ui::Ui::Press press = ui.press(r);
            const bool hot = more && press.hovered;
            Frame look;  // the items' own frame, lit all round under the pointer
            look.hot = hot;
            look.rivets = false;
            look.unit = m.cell / 64;
            if (!more) look.tint = rgba(120, 120, 120);
            const Rect window = frameBar(ui, r, look);
            ui.tile(window, stoneTexture(), 128, ink::stone);
            if (more) ui.gradient(window, hot ? ink::alpha(ink::emberLit, 90) : rgba(255, 255, 255, 34), hot ? ink::alpha(ink::ember, 50) : rgba(255, 255, 255, 8));
            const dk2::ui::Vec2 c = window.centre();
            const float k = std::min(window.w * 0.42f, 8.0f), tip = right ? k : -k;
            const std::uint32_t colour = !more ? ink::faint : hot ? ink::textLit : ink::text;
            ui.triangle({{{c.x - tip * 0.8f, c.y - k * 1.4f, 0, 0, colour}, {c.x + tip, c.y, 0, 0, colour}, {c.x - tip * 0.8f, c.y + k * 1.4f, 0, 0, colour}}}, 0);
            if (more && press.tapped) glide = (right ? 1.0f : -1.0f) * std::max(cw + m.pad, view.w - cw);
        };
        arrow({grid.x, grid.y, arrowWide, grid.h}, false);
        arrow({grid.x + grid.w - arrowWide, grid.y, arrowWide, grid.h}, true);
    }
    const PanelItem* chosen = nullptr;
    const PanelItem* hot = nullptr;
    ui.clip(view);
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const PanelItem& item = items_[i];
        const Rect r{view.x + float(int(i) % perRow) * (cw + m.pad) - offset, grid.y + float(int(i) / perRow) * (ch + m.pad), cw, ch};
        const Rect seen = intersect(r, view);
        if (seen.w <= 0) continue;
        const bool flashItem = flashed(item.flashType, item.flashId);
        const bool affordable = item.mana ? p->mana >= item.cost : p->gold >= item.cost;
        const bool selected = item.picks && tool == item.tool;
        if (selected) chosen = &item;
        if (!item.counts.empty()) {
            // A kind of creature: its portrait, its counts along the foot. A count tapped picks up
            // the next such creature; the portrait moves the camera to the next of the kind.
            const float strip = m.text + 8;
            const Rect top = intersect({r.x, r.y, r.w, r.h - strip}, view);
            const dk2::ui::Ui::Press press = ui.press(top);
            Frame look;
            look.hot = press.hovered;
            look.tint = tint(rgba(255, 255, 255), flashItem);
            // The counts' strip lies in the portrait's window, the frame whole round it.
            Rect foot{r.x + 2, r.y + r.h - strip - 2, r.w - 4, strip};
            if (tall && item.portrait != 0) {
                const Rect window = framed(ui, r, item.portrait, !models_->modPicture(item.portrait), look);
                foot = {window.x, window.y + window.h - strip, window.w, strip};
                ui.fill(foot, ink::veil);
            } else {
                if (item.icon != 0) framed(ui, {r.x, r.y, r.w, r.w}, item.icon, !models_->modPicture(item.icon), look);
                ui.fill(foot, ink::veil);
            }
            const float each = foot.w / float(item.counts.size());
            for (std::size_t k = 0; k < item.counts.size(); ++k) {
                const PanelItem::Count& count = item.counts[k];
                const std::string n = std::to_string(count.ids.size());
                const Rect cell{foot.x + float(k) * each, foot.y, each, strip};
                ui.text({cell.x + (cell.w - ui.textWidth(n, m.text)) / 2, cell.y + 4}, n, m.text, count.colour);
                if (ui.press(intersect(cell, view)).tapped && !count.ids.empty()) action.pickUp = count.ids[creatureCursor_++ % count.ids.size()];
            }
            if (flashItem && press.tapped) flash_.type = -1;
            if (press.tapped) {  // the next of this kind, in turn
                std::vector<dk2::game::EntityId> all;
                for (const PanelItem::Count& count : item.counts) all.insert(all.end(), count.ids.begin(), count.ids.end());
                const dk2::game::EntityId next = all.empty() ? 0 : all[creatureCursor_++ % all.size()];
                for (const dk2::game::Creature& c : in.world.creatures) {
                    if (c.id != next) continue;
                    action.focus = true;
                    action.focusX = float(c.position.x) / dk2::game::kTile;
                    action.focusY = float(c.position.y) / dk2::game::kTile;
                }
            }
            if (flashItem) sparkles(ui, r, in.seconds);
            if (press.hovered || press.longPress) hot = &item;
            continue;
        }
        const dk2::ui::Ui::Press press = ui.press(seen);
        if (flashItem && press.tapped) flash_.type = -1;  // picking it ends the flash (0x410860 ..)
        // An item is its picture in the game's frame: gold once upgraded, lit when pointed at or chosen,
        // its kind's colour glowing in it while the hand holds it.
        Frame look;
        look.metal = item.gold ? Metal::Gold : Metal::Steel;
        look.hot = selected || press.hovered;
        look.glow = selected ? item.glow : 0;
        // The original's greys (0x412FC0): 0x646464 what cannot be paid for, 0x808080 a workshop's item with no workshop.
        look.tint = tint(!affordable ? ink::unpaid : item.idle ? ink::noWorkshop
                                     : rgba(int(item.shade >> 16 & 0xFF), int(item.shade >> 8 & 0xFF), int(item.shade & 0xFF)), flashItem);
        if (item.icon != 0) {
            // Part done, as the original shows it: the picture dark (a recharging spell 0x666666, an item being
            // made 0x780078) and the done part as it is, a sector from twelve o'clock clockwise.
            const float done = item.recharge > 0 ? 1 - item.recharge : item.making >= 0 ? item.making : 1.0f;
            const Rect window = framed(ui, r, item.icon, !item.bare && !models_->modPicture(item.icon), look, done,
                                       item.recharge > 0 ? ink::undone : ink::unmade);
            if (item.upgrading >= 0) {  // researched again: its gold frame comes round (the original's Gold_Frame sector)
                Frame gold;
                gold.metal = Metal::Gold;
                gold.hot = look.hot;
                gold.sweep = item.upgrading;
                frameBar(ui, r, gold);
            }
            if (item.stock > 0) {  // crates ready
                const std::string n = std::to_string(item.stock);
                label(ui, {window.x + window.w - ui.textWidth(n, m.small) - 2, window.y + window.h - m.small - 1}, n, m.small, ink::number);
            }
        } else {  // a button with no picture: its name on a plate
            plate(ui, r, press.hovered);
            const std::vector<std::string> lines = ui.wrap(item.title, m.small, r.w - 8);
            const std::size_t shown = std::min<std::size_t>(lines.size(), std::size_t((r.h - 6) / (m.small + 1)));
            for (std::size_t l = 0; l < shown; ++l)
                ui.text({r.x + 4, r.y + (r.h - float(shown) * (m.small + 1)) / 2 + float(l) * (m.small + 1)}, lines[l], m.small, ink::text);
        }
        if (flashItem) sparkles(ui, r, in.seconds);
        if (press.tapped && !item.commands.empty()) action.commands.insert(action.commands.end(), item.commands.begin(), item.commands.end());
        else if (press.tapped && item.picks) {
            tool = selected ? Tool{} : item.tool;  // tapping the chosen one again puts it away
            action.toolPicked = true;
        }
        if (press.hovered || press.longPress) hot = &item;
    }
    ui.unclip();
    if (most > 0) {  // where it is in the row
        const float w = view.w * view.w / content;
        ui.fill({view.x + (view.w - w) * offset / most, grid.y + grid.h + 1, w, 2}, ink::alpha(ink::ember, 110));
    }

    eventBar(ui, in, dock, action);

    // What is pointed at - or, with nothing pointed at (a touch screen), what the hand holds: its
    // name and cost over the dock.
    if (hot == nullptr && tip.empty()) hot = chosen;
    if (hot != nullptr) { tip = hot->title; tipCost = hot->cost; tipMana = hot->mana; }
    if (!tip.empty()) {
        const std::string cost = tipCost > 0 ? std::to_string(tipCost) : std::string();
        // Over the dock's corner, the words alone.
        const dk2::ui::Vec2 at{dock.x + 4, dock.y - m.text - 8};
        const float x = at.x + label(ui, at, tip, m.text, ink::text);
        if (!cost.empty()) {
            const bool can = tipMana ? p->mana >= tipCost : p->gold >= tipCost;
            ui.image({x + 10, at.y - 1, m.text + 2, m.text + 2}, tipMana ? manaIcon_ : goldIcon_);
            label(ui, {x + 14 + m.text, at.y}, cost, m.text, can ? ink::accent : ink::bad);
        }
    }
}

}  // namespace native_game
