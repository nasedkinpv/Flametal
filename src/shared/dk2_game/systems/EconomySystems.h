#pragma once

#include "dk2_game/SystemContext.h"

#include <functional>

namespace dk2::game {

// Economy (systems/Economy.cpp). Gold is stored in the keeper's Treasury and
// Dungeon Heart tiles and spent evenly from its storage rooms. Workers carry
// mined gold to the nearest tile with space.
std::int32_t tileGoldCapacity(const SystemContext& ctx, std::int32_t tile);  // 0: the tile stores no gold

std::int32_t storeGold(SystemContext& ctx, PlayerId owner, std::int32_t amount);  // returns what did not fit

// Gold with no room left, set out as piles of MAX_GOLD_PILE_OUTSIDE_TREASURY on the keeper's own open
// floor nearest its heart, one a tile, round again once each has one (NATIVE POLICY: for our skirmish starting gold; the original
// drops what does not fit, 0x4DB700).
void spillGold(SystemContext& ctx, PlayerId owner, std::int32_t amount);

std::int32_t spendGold(SystemContext& ctx, PlayerId owner, std::int32_t amount);  // returns what was taken

bool placeRoom(SystemContext& ctx, PlayerId owner, int x, int y, std::uint16_t room);

bool sellRoomTile(SystemContext& ctx, PlayerId owner, int x, int y);

void runBridges(SystemContext& ctx);  // wooden bridges over lava burn away (systems/Economy.cpp)

void runRoomSparks(SystemContext& ctx);  // the flame round each room's outline (systems/Economy.cpp)

void runWork(SystemContext& ctx);      // training and research in rooms

// A research book `was` no longer holds: without another copy its entry is
// Researchable again (systems/Work.cpp, 0x4e1590). Call after the book left.
void loseBook(SystemContext& ctx, PlayerId was, const Object::Book& b);

std::int32_t libraryShelf(SystemContext& ctx, PlayerId keeper, const Creature* carrier = nullptr);
bool canFetchLibraryObject(SystemContext& ctx, const Creature& carrier);
bool canShelveHere(const SystemContext& ctx, PlayerId owner, int tile);

std::int32_t looseCrateDestination(const SystemContext& ctx, const Object& crate, PlayerId keeper, int x, int y, bool& blueprint);

// A keeper creature with nothing urgent looks for work it likes (Work.cpp).
bool startWork(SystemContext& ctx, Creature& c);

// Off to the keeper's casino with the wages it carries (after pay day, 0x472740 -> 0x4560F0).
bool startGambling(SystemContext& ctx, Creature& c);

// A job by its Creatures.kwd job id (room jobs and exploring); false when it cannot.
bool startJobOfType(SystemContext& ctx, Creature& c, std::int32_t type);

bool startJobAt(SystemContext& ctx, Creature& c, std::int32_t type, std::int32_t tile);  // there if free, else in another of its rooms

// Experience; at the threshold the creature levels up (Work.cpp).
void addExperience(SystemContext& ctx, Creature& c, std::int32_t amount);

void levelUp(SystemContext& ctx, Creature& c);  // one level, health keeps its share (0x48b120)

void runWorkers(SystemContext& ctx);   // imps: dig tagged tiles, claim, carry gold
void droppedWorker(SystemContext& ctx, Creature& worker, int tile);

// One dig step's damage to a tile (gold, an owned wall, rock), as imps dig (Workers.cpp).
std::int32_t digRate(const SystemContext& ctx, const Tile& tile, const TerrainRule& r, PlayerId digger, bool imp);

void runWorkshop(SystemContext& ctx);  // crates follow their carriers, idle progress decays (systems/Workshop.cpp)

// Doors and traps (systems/Workshop.cpp): a paid blueprint and its order, a
// sale, whether the keeper has orders, points into the first order.
bool placeDefence(SystemContext& ctx, PlayerId keeper, DefenceKind kind, std::uint8_t type, int x, int y);

bool sellDefence(SystemContext& ctx, PlayerId keeper, int x, int y);

bool hasManufactureWork(const SystemContext& ctx, PlayerId keeper);

void manufactureStep(SystemContext& ctx, Player& keeper, std::int32_t points);

// Gold left on the ground (systems/Workers.cpp): merged into a pile on the tile, else a new pile.
void dropGoldPile(SystemContext& ctx, Fixed3 at, std::int32_t gold, PlayerId owner);

std::vector<std::int32_t> findCrateTiles(SystemContext& ctx, const Creature& worker);

void workFetchCrate(SystemContext& ctx, Creature& worker);

void workDeliverCrate(SystemContext& ctx, Creature& worker);
// A crate on an unarmed blueprint's tile of its type and keeper arms it (and is erased); true if so.
bool armWithCrate(SystemContext& ctx, const Object& crate, int x, int y);

bool assignWorker(SystemContext& ctx, Creature& worker, JobKind kind, std::int32_t tile, std::int32_t stand);

void stopWorker(Creature& worker);

void wakeWorkers(SystemContext& ctx, PlayerId keeper);  // a new order: idle workers look again (policy wakeWorkersOnOrder)

void finishWorker(Creature& worker);  // done: the next search starts nearby

}  // namespace dk2::game
