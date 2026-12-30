#include "dk2_data/Level.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <dirent.h>

namespace dk2::data {
namespace {

std::int32_t s32(const std::vector<std::uint8_t>& r, std::size_t o) { return les32(r.data() + o); }
std::uint16_t u16(const std::vector<std::uint8_t>& r, std::size_t o) { return le16(r.data() + o); }

bool expect(const LevelThing& t, std::size_t size, std::string& error) {
    if (t.raw.size() == size) return true;
    error = "thing tag " + std::to_string(static_cast<std::uint32_t>(t.tag)) + " has " +
            std::to_string(t.raw.size()) + " bytes, expected " + std::to_string(size);
    return false;
}

bool decodeThing(LevelData& level, const LevelThing& t, std::string& error) {
    const auto& r = t.raw;
    switch (t.tag) {
    case ThingTag::Object: {  // 24: pos, keeper spell, money, trigger, object id, player
        if (!expect(t, 24, error)) return false;
        ObjectPlacement o;
        o.x = s32(r, 0); o.y = s32(r, 4); o.z = s32(r, 8);
        o.keeperSpellId = s32(r, 12); o.money = s32(r, 16);
        o.triggerId = u16(r, 20); o.objectId = r[22]; o.player = r[23];
        level.objects.push_back(o);
        return true;
    }
    case ThingTag::Trap: {  // 16: pos, unknown, shots, trap id, player, unknown
        if (!expect(t, 16, error)) return false;
        TrapPlacement p;
        p.x = s32(r, 0); p.y = s32(r, 4); p.shots = r[12]; p.trapId = r[13]; p.player = r[14];
        level.traps.push_back(p);
        return true;
    }
    case ThingTag::Door: {  // 20: pos, unknown, trigger, door id, player, flags, pad
        if (!expect(t, 20, error)) return false;
        DoorPlacement p;
        p.x = s32(r, 0); p.y = s32(r, 4); p.triggerId = u16(r, 12); p.doorId = r[14]; p.player = r[15]; p.flags = r[16];
        level.doors.push_back(p);
        return true;
    }
    case ThingTag::ActionPoint: {  // 56: rect, ..., id, ..., name[32]
        if (!expect(t, 56, error)) return false;
        ActionPoint a;
        a.x1 = s32(r, 0); a.y1 = s32(r, 4); a.x2 = s32(r, 8); a.y2 = s32(r, 12);
        a.triggerId = u16(r, 20);
        a.flags = u16(r, 18);
        a.waitDelay = u16(r, 16);
        a.id = r[22];
        a.nextWaypoint = r[23];
        a.name = fixedString(r.data() + 24, 32);
        level.actionPoints.push_back(a);
        return true;
    }
    case ThingTag::NeutralCreature:
    case ThingTag::GoodCreature:
    case ThingTag::KeeperCreature: {
        CreaturePlacement c;
        c.tag = t.tag;
        const std::size_t size = t.tag == ThingTag::NeutralCreature ? 24 : t.tag == ThingTag::GoodCreature ? 32 : 28;
        if (!expect(t, size, error)) return false;
        c.x = s32(r, 0); c.y = s32(r, 4); c.z = s32(r, 8);
        c.gold = u16(r, 12); c.level = r[14]; c.flags = r[15];
        if (t.tag == ThingTag::NeutralCreature) {  // health, trigger, id
            c.initialHealth = s32(r, 16); c.triggerId = u16(r, 20); c.creatureId = r[22];
            c.player = 2;  // the Neutral player: it can join a keeper whose creature it sees (0x4790A0)
        } else if (t.tag == ThingTag::GoodCreature) {  // objective AP, health, trigger, target player, objective, id
            c.objectiveActionPoint = s32(r, 16); c.initialHealth = s32(r, 20); c.triggerId = u16(r, 24);
            c.objectivePlayer = r[26]; c.objective = r[27]; c.creatureId = r[28]; c.player = 1; c.flags2 = r[31];
        } else {  // health, objective AP, trigger, id, player
            c.initialHealth = s32(r, 16); c.objectiveActionPoint = s32(r, 20); c.triggerId = u16(r, 24);
            c.creatureId = r[26]; c.player = r[27];
        }
        level.creatures.push_back(c);
        return true;
    }
    case ThingTag::Room: {  // 20: pos, ..., terrain id, player
        if (!expect(t, 20, error)) return false;
        RoomPlacement p;
        p.x = s32(r, 0); p.y = s32(r, 4); p.terrain = r[18]; p.player = r[19];
        level.rooms.push_back(p);
        return true;
    }
    case ThingTag::HeroParty: {  // 555: name[32], trigger, id, 2 words, 16 members of 32 bytes
        if (!expect(t, 555, error)) return false;
        HeroParty party;
        party.name = fixedString(r.data(), 32);
        party.triggerId = u16(r, 32);
        party.id = r[34];
        for (std::size_t m = 0; m < 16; ++m) {
            const std::size_t o = 43 + 32 * m;  // pos x,y,z, gold, level, flags, objective AP, health, trigger, target player, objective, id
            CreaturePlacement c;
            c.tag = ThingTag::GoodCreature;
            c.x = s32(r, o); c.y = s32(r, o + 4); c.z = s32(r, o + 8);
            c.gold = u16(r, o + 12); c.level = r[o + 14]; c.flags = r[o + 15];
            c.objectiveActionPoint = s32(r, o + 16); c.initialHealth = s32(r, o + 20);
            c.triggerId = u16(r, o + 24); c.objectivePlayer = r[o + 26]; c.objective = r[o + 27]; c.creatureId = r[o + 28];
            c.flags2 = r[o + 31];  // as a placed hero's byte 31 (the member's offset is inferred)
            c.player = 1;
            if (c.creatureId != 0) party.members.push_back(c);
        }
        level.heroParties.push_back(std::move(party));
        return true;
    }
    case ThingTag::EffectGenerator:  // 36, kept raw
    case ThingTag::Camera:
    case ThingTag::DeadBody:
        return true;
    }
    error = "unknown thing tag " + std::to_string(static_cast<std::uint32_t>(t.tag));
    return false;
}

}  // namespace

bool LevelData::load(const std::string& mapsDir, const std::string& levelName, std::string& error) {
    return loadFrom([&](const std::string& file) { return findFile(mapsDir, file); }, levelName, error);
}

bool LevelData::load(const DataFiles& files, const std::string& levelName, std::string& error) {
    return loadFrom([&](const std::string& file) { return files.path("Data/editor/maps/" + file); }, levelName, error);
}

bool LevelData::loadFrom(const std::function<std::string(const std::string&)>& pathOf, const std::string& levelName,
                         std::string& error) {
    *this = LevelData{};
    name = levelName;

    KwdFile map;
    if (!map.load(pathOf(levelName + "Map.kld"), error)) return false;
    const KwdSection* ms = map.section(100);
    if (ms == nullptr || ms->header.size() < 8) { error = levelName + ": no map section"; return false; }
    width = static_cast<int>(le32(ms->header.data()));
    height = static_cast<int>(le32(ms->header.data() + 4));
    if (width <= 0 || height <= 0 || width > 1024 || height > 1024 ||
        ms->data.size() != std::size_t(width) * height * 4) {
        error = levelName + ": map size does not match its tile data"; return false;
    }
    tiles.resize(std::size_t(width) * height);
    for (std::size_t i = 0; i < tiles.size(); ++i)
        tiles[i] = {ms->data[4 * i], ms->data[4 * i + 1], ms->data[4 * i + 2], ms->data[4 * i + 3]};

    if (map.section(terrainNamesTag)) {
        std::vector<const std::uint8_t*> rows;
        if (!map.records(terrainNamesTag, 33, rows) || rows.size() > 256) {
            error = levelName + ": malformed terrain name table"; return false;
        }
        std::array<bool, 256> seen{};
        for (const auto* row : rows) {
            if (seen[row[0]] || !row[1]) { error = levelName + ": duplicate or empty terrain name binding"; return false; }
            seen[row[0]] = true;
            terrainNames.emplace_back(row[0], fixedString(row + 1, 32));
        }
    }

    KwdFile playersFile;
    std::vector<const std::uint8_t*> raw;
    if (!playersFile.load(pathOf(levelName + "Players.kld"), error)) return false;
    if (!playersFile.records(180, 205, raw)) { error = levelName + ": bad players section"; return false; }
    for (std::size_t i = 0; i < raw.size(); ++i) {
        LevelPlayer p;
        p.id = static_cast<std::uint8_t>(i + 1);
        p.raw.assign(raw[i], raw[i] + 205);
        p.startingGold = les32(raw[i]);
        p.name = fixedString(raw[i] + 0xad, 32);
        p.triggerId = le16(raw[i] + 0xa6);
        players.push_back(std::move(p));
    }

    KwdFile vars;
    if (!vars.load(pathOf(levelName + "Variables.kld"), error)) return false;
    if (!vars.records(230, 16, raw, true)) { error = levelName + ": bad variables section"; return false; }
    for (const std::uint8_t* r : raw) {
        VariableRecord v;
        for (int i = 0; i < 4; ++i) v.w[i] = le32(r + 4 * i);
        variables.push_back(v);
    }

    KwdFile thingsFile;
    std::vector<KwdRecord> records;
    if (!thingsFile.load(pathOf(levelName + "Things.kld"), error)) return false;
    if (!thingsFile.taggedRecords(190, records)) { error = levelName + ": bad things section"; return false; }
    for (KwdRecord& r : records) {
        LevelThing t{static_cast<ThingTag>(r.tag), std::move(r.bytes)};
        if (!decodeThing(*this, t, error)) { error = levelName + ": " + error; return false; }
        things.push_back(std::move(t));
    }

    KwdFile triggerFile;
    if (!triggerFile.load(pathOf(levelName + "Triggers.kld"), error)) return false;
    const KwdSection* ts = triggerFile.section(210);
    if (ts == nullptr || ts->header.size() < 8 ||
        !triggerFile.taggedRecords(210, triggers, std::int64_t(le32(ts->header.data())) + le32(ts->header.data() + 4))) {
        error = levelName + ": bad triggers section";
        return false;
    }

    globalsPath = pathOf(levelName + "Globals.kld");
    hasGlobals = static_cast<bool>(std::ifstream(globalsPath));

    KwdFile infoFile;
    if (!infoFile.load(pathOf(levelName + ".kwd"), error)) return false;
    if (const KwdSection* s = infoFile.section(220)) info = s->data;
    if (info.size() >= 0x1184) {
        triggerId = le16(info.data() + 0x1180);
        ticksPerSecond = le16(info.data() + 0x1182);
    }
    introductions.clear();
    if (info.size() >= 0x63E3)
        for (std::size_t i = 0; i < 8; ++i)
            if (const std::uint8_t type = info[0x63CB + i]; type != 0)
                if (const std::uint16_t line = le16(info.data() + 0x63D3 + 2 * i); line != 0) introductions.push_back({type, line});
    return true;
}

bool LevelData::definitions(const std::string& mapsDir, const GameDefinitions& base, GameDefinitions& out,
                            std::string& error) const {
    out = base;
    if (!hasGlobals) return true;
    KwdFile globals;
    if (!globals.load(globalsPath.empty() ? mapsDir + "/" + name + "Globals.kld" : globalsPath, error)) return false;
    return out.overlay(globals, error);
}

std::vector<std::string> listLevels(const std::string& mapsDir) {
    std::vector<std::string> names;
    if (DIR* d = opendir(mapsDir.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string f = e->d_name;
            if (f.size() > 7 && f.compare(f.size() - 7, 7, "Map.kld") == 0) names.push_back(f.substr(0, f.size() - 7));
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    return names;
}

}  // namespace dk2::data
