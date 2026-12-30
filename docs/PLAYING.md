# Your first dungeon

[Download a pre-release](https://github.com/nasedkinpv/Flametal/releases) · [Play in Chrome](https://nasedkinpv.github.io/Flametal/) · [Make a mod](../mods/README.md)

Flametal reads a local installation of **Dungeon Keeper II**. GOG 1.7 is the
reference data set. The original installer alone is not enough. Select the
folder that contains `Data` and `DK2TextureCache`, not the executable.

## Choose a build

| System | What to open |
|---|---|
| macOS 26, Apple silicon | Unpack the macOS zip and open `Flametal.app`. Development builds may not be notarized. |
| Linux, Vulkan | Choose the archive for x86-64 or arm64. Extract it and run `./flametal` in that folder. |
| Windows x86-64 | Extract the full zip and run `Flametal.exe` beside its DLLs. This build needs testers. |
| Browser | Open the web player in Chrome with WebGPU and choose the installed game folder. No desktop download needed. |

Keep the desktop package together. On first start it looks for an existing installation
or asks for the folder. To change it later, launch the desktop binary with `--choose-game`.
The web player keeps a separate copy in the browser's site storage. The iPad project
is a [source target](BUILDING.md), not a download here.

## Three ways in

- **Campaign:** start with Level1. Tag a wall to dig, then watch the imps claim the floor.
  Levels 1–3 have automated win tests; later levels need playtesting.
- **Skirmish:** for a custom dungeon, open Options → Mods, enable
  [The Velvet Aqueduct](../mods/velvet-aqueduct/README.md), then pick `VelvetAqueduct`.
  Its room dependencies turn on with it. Your baths are beside the heart; the lost
  club is behind rock. Mod availability varies by build.
- **Network:** on desktop, use **Host a game** in skirmish setup. Other players choose
  **Join a game** and enter the host address. There is no lobby. Use matching builds,
  game data and gameplay mods. The host leaving ends the session.

## Movies

The game plays the original's movies from your own `Data/Movies` folder: the logo and the
intro at the start (Options → Interface turns them off), and a level's own after you win it.
Before it, as in the original, you see what the level unlocked: each new room, trap or door in
turn, with the narrator's line on it. **View Movies** in the menu shows the ones you have earned.
Esc, Space, Enter or a click ends one. A folder without them plays as before.

## Controls

| In a level | Action |
|---|---|
| WASD / arrows, wheel over the dungeon | Move the camera, zoom |
| F5 / F9 | Quick save / quick load |
| H | Hide or restore the interface for a screenshot |
| F2 / Esc | Keeper table / pause menu |
| F11 or Alt+Enter | Full screen on Linux and Windows |

In menus, use arrows or Tab to move, Enter or Space to choose, Q and E to switch
tabs, and Esc to go back. If the wheel scrolls a panel instead of zooming, move
the pointer back over the dungeon.

## Where your files go

| Desktop | Player data folder |
|---|---|
| Mac | `~/Library/Application Support/Dungeon Keeper II` |
| Linux | `$XDG_DATA_HOME/Dungeon Keeper II` or `~/.local/share/Dungeon Keeper II` |
| Windows | `%APPDATA%\Dungeon Keeper II` |

Keep custom mods in `Mods/` there, outside both the game installation and the
downloaded package. New rules apply to new games. Saves remember which mods they
used, not the files themselves. Keep those versions available and back up player
data before testing a new build. Clearing browser site data can remove progress.

## Something looks wrong?

- **Folder rejected:** check for `Data/editor/Rooms.kwd` inside the folder you selected.
- **Different from a screenshot:** development captures can include an HD pack
  that is not in the download. Shadow detail also [depends on the host](ARCHITECTURE.md#rendering).
- **Unexpected behavior:** start a new game with mods off, then add them back in order.
  If it still happens, [record the first difference](../CONTRIBUTING.md#what-to-share).
  A small reproducible sequence is more useful than an entire save folder.
