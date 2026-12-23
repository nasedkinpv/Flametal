#pragma once
// The project's colours and type sizes, in one place: the control panel (native_game/HudStyle.h), the
// menus (Widgets.h Theme) and the browser's start page (native_host_webgpu/web/shell.html, whose
// :root block tools/ui/palette_css.py writes from this file) all read these. Nothing else names a
// colour of the interface's.
//
// Ember and black. Measured from the game's own art (the player's data, read only, none of it
// shipped; .cache/menus-palette/measure.py):
// - Data/FrontEnd.WAD TitleScreen: 79% of it is fire between red and orange (hue 15-40 degrees), its
//   middle (115,40,0), its brightest (224,115,21), its dark (26,9,0); a seventh is black.
// - Logo.png: the letters are oxblood black (31,7,7)-(51,11,11) in a glow of (241,127,32).
// - The front end's own windows (BG_Tiles\*) are flat colour at 30%: headings (255,96,0), a chosen
//   row (50,5,12), bodies grey or black.
// - Its controls (Tick, Confirm, Cancel, the scroll bars, Hilight_Frame) and the panel's frames are
//   polished steel, lit white; the panel's ground (gui\Windows\Panel-BG) is neutral black slate,
//   mean (35,35,33), with windows of fire let into it (gold-bg, Mana_Frame).
// So: black slate and steel carry everything, one hot colour - the fire's - marks what is chosen or
// to be pressed, oxblood lies under it, and words are bone white. Gold is kept for gold itself and
// for what the game gilds (an upgraded spell), no longer the accent.
#include "dk2_ui/Ui.h"

#include <array>
#include <cstdint>

namespace dk2::ui::palette {

// --- Grounds ---------------------------------------------------------------------------------
inline constexpr std::uint32_t
    black = rgba(9, 6, 6),            // behind everything: a screen with no world, the letterbox
    slate = rgba(22, 20, 21),         // a panel's ground where the stone is not drawn
    slateTop = rgba(34, 31, 32),      // ... its top, where it is shaded
    stone = rgba(150, 146, 146),      // the tint the slate's texture is drawn with
    well = rgba(6, 5, 6),             // let in: a slider's channel, a value's field, a check box
    veil = rgba(0, 0, 0, 170),        // over the world behind a modal screen
    outline = rgba(0, 0, 0, 160),     // a dark line that keeps a box off a bright floor
    scrim = rgba(6, 4, 4, 215);       // under words that stand on the hall or the map

// --- The fire: the one accent ------------------------------------------------------------------
inline constexpr std::uint32_t
    ember = rgba(255, 96, 0),         // the front end's headings (BG_Tiles): what is chosen, what to press
    emberLit = rgba(255, 150, 64),    // ... under the pointer, and small words in the accent (reads on black)
    emberGlow = rgba(241, 127, 32),   // the logo's glow
    emberDeep = rgba(115, 40, 0),     // the title screen's middle fire: the accent's dark end
    oxblood = rgba(50, 5, 12),        // the front end's chosen row: under what is chosen
    oxbloodLit = rgba(104, 16, 16),   // ... lit
    soot = rgba(26, 9, 0);            // the title screen's dark

// --- Words -------------------------------------------------------------------------------------
inline constexpr std::uint32_t
    bone = rgba(236, 224, 198),       // text
    boneLit = rgba(255, 244, 220),    // text under the pointer
    dim = rgba(152, 144, 134),        // a note, a thing that cannot be pressed
    faint = rgba(100, 92, 86),        // a locked thing
    number = rgba(240, 220, 160);     // a count on a picture

// --- States ------------------------------------------------------------------------------------
inline constexpr std::uint32_t
    good = rgba(0, 252, 156),         // Confirm-Over's glow (the same green as mana)
    won = rgba(150, 200, 110),        // a conquered land
    bad = rgba(236, 84, 68),          // an error, what cannot be afforded (Cancel-Over glows 255,0,0)
    gilt = rgba(230, 180, 80),        // what the game gilds: an upgraded spell's sign, a score
    healthHigh = rgba(80, 200, 70), healthMid = rgba(220, 180, 40), healthLow = rgba(220, 50, 40),
    healthBack = rgba(60, 20, 20);

// --- The original's own readouts and marks (decoded; not ours to change) -------------------------
inline constexpr std::uint32_t
    gold = rgba(238, 182, 0), mana = rgba(0, 252, 156),  // the numbers' colours (0x414BC0, 0x422BC0)
    unpaid = rgba(0x64, 0x64, 0x64),                     // what cannot be paid for (0x412FC0)
    undone = rgba(0x66, 0x66, 0x66),                     // the part of a spell not yet recharged
    unmade = rgba(0x78, 0x00, 0x78),                     // the part of an item not yet made
    noWorkshop = rgba(0x80, 0x80, 0x80);
// What glows inside a chosen item's frame, by its kind (gui\icons\selected-*).
inline constexpr std::uint32_t glowRoom = rgba(0, 177, 255), glowSpell = rgba(0, 255, 144), glowCreature = rgba(191, 255, 0),
                               glowTrap = rgba(135, 0, 255), glowDoor = rgba(255, 160, 1), glowOther = rgba(212, 90, 115);

// --- Metal ---------------------------------------------------------------------------------------
// A bar's colours across it from the rim in, where it faces the light (the upper right, as on all
// the game's interface art) and where it faces away; a rivet and its glint. Measured: steel from the
// frame painted into every icon and card, lit steel from gui\icons\hilight, gold from
// gui\icons\Gold_Frame, lit gold from gui\icons\Hilight-2.
struct Metal {
    std::array<std::array<std::uint8_t, 3>, 4> lit, dark;
    std::array<std::uint8_t, 3> rivet, glint;
};
inline constexpr Metal steel = {{{{98, 100, 106}, {68, 70, 74}, {38, 39, 41}, {22, 21, 22}}},
                                {{{18, 16, 19}, {30, 26, 29}, {50, 45, 47}, {78, 73, 75}}}, {112, 114, 120}, {176, 178, 184}},
                       steelHot = {{{{128, 131, 140}, {92, 94, 102}, {60, 60, 64}, {44, 44, 45}}},
                                   {{{42, 38, 43}, {56, 50, 53}, {78, 70, 71}, {110, 103, 104}}}, {150, 152, 158}, {214, 216, 222}},
                       goldMetal = {{{{224, 204, 140}, {198, 178, 120}, {170, 142, 90}, {145, 106, 64}}},
                                    {{{86, 67, 42}, {100, 79, 41}, {118, 93, 43}, {130, 105, 50}}}, {214, 186, 112}, {255, 240, 190}},
                       goldMetalHot = {{{{255, 255, 226}, {255, 255, 208}, {255, 251, 178}, {252, 222, 124}}},
                                       {{{166, 130, 74}, {202, 155, 74}, {232, 183, 80}, {243, 201, 88}}}, {255, 236, 150}, {255, 255, 235}};
// A thin raised lip (a plate's edge, a control's): lit outer and inner, shaded outer and inner.
struct Lip { std::uint32_t litOut, litIn, darkOut, darkIn; };
inline constexpr Lip steelLip = {rgba(140, 143, 150), rgba(64, 65, 69), rgba(12, 11, 13), rgba(54, 51, 53)},
                     steelLipHot = {rgba(206, 208, 216), rgba(104, 106, 112), rgba(30, 28, 31), rgba(84, 80, 82)},
                     emberLip = {rgba(255, 170, 90), rgba(224, 84, 8), rgba(84, 20, 4), rgba(150, 48, 4)},
                     giltLip = {rgba(255, 232, 160), rgba(196, 150, 70), rgba(110, 80, 36), rgba(168, 126, 56)};
// A steel plate's face from its top to its foot (a button), plain, under the pointer, and switched off.
inline constexpr std::uint32_t plateTop = rgba(56, 56, 60), plate = rgba(30, 29, 32), plateHotTop = rgba(82, 82, 88),
                               plateHot = rgba(44, 43, 47), plateOff = rgba(26, 25, 27);

// A colour with another alpha.
constexpr std::uint32_t alpha(std::uint32_t colour, std::uint8_t a) { return (colour & 0x00FFFFFFu) | std::uint32_t(a) << 24; }

}  // namespace dk2::ui::palette

// Type: the sizes words are set in, points (the game's own bitmap fonts, the one nearest in size).
namespace dk2::ui::type {
inline constexpr float caption = 12,   // a note under a row, a count beside a heading
                        body = 14,      // a row's words under a pointer
                        bodyTouch = 17, // ... under a finger
                        lead = 20,      // a list's rows, a short menu's buttons, a panel's heading
                        title = 28;     // a screen's heading
}
