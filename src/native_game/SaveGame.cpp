#include "SaveGame.h"
#include "UserPaths.h"

#include "dk2_game/DebugCommands.h"
#include "lodepng.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace native_game {
namespace {
constexpr const char* kLegacyMagic = "dk2-native-save 1";
constexpr const char* kMagic = "dk2-native-save 2";
constexpr std::uint32_t kMaxSnapshot = 32 * 1024 * 1024;
unsigned checksum(const std::string& bytes) {
    return lodepng_crc32(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
}
}

bool SaveGame::write(const std::string& path, std::string& error) const {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (snapshot.empty() || snapshot.size() > kMaxSnapshot) { error = "invalid snapshot size"; return false; }
    const std::filesystem::path temporary = path + ".tmp";
    std::ofstream f(temporary, std::ios::binary | std::ios::trunc);
    if (!f) { error = "cannot write " + path; return false; }
    f << kMagic << "\nlevel " << level << "\n";
    for (const std::string& s : setup) f << "setup " << s << "\n";
    for (const std::string& v : view) f << "view " << v << "\n";
    f << "tick " << tick << "\nsimulation " << simulationVersion << "\nsnapshot " << snapshot.size() << ' ' << checksum(snapshot) << "\n";
    f.write(snapshot.data(), std::streamsize(snapshot.size()));
    f << '\n';
    for (const auto& c : commands)
        f << "cmd " << c.tick << ' ' << int(c.command.kind) << ' ' << int(c.command.player) << ' ' << c.command.x << ' '
          << c.command.y << ' ' << c.command.room << "\n";
    f.close();
    if (f) {
        std::filesystem::rename(temporary, path, ec);
        if (!ec) return true;
    }
    error = "cannot finish writing " + path;
    std::filesystem::remove(temporary, ec);
    return false;
}

bool SaveGame::read(const std::string& path, std::string& error, bool headerOnly) {
    *this = SaveGame{};
    simulationVersion = 0;  // legacy files were unversioned
    std::ifstream f(path, std::ios::binary);
    std::string line;
    if (!std::getline(f, line) || (line != kMagic && line != kLegacyMagic)) { error = path + ": not a save"; return false; }
    const bool legacy = line == kLegacyMagic;
    const auto invalid = [&] { error = path + ": invalid or incomplete save"; return false; };
    bool sawTick = false, sawSnapshot = false;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string key;
        in >> key;
        std::string rest;
        std::getline(in >> std::ws, rest);
        if (key == "level") level = rest;
        else if (key == "setup") setup.push_back(rest);
        else if (key == "view") view.push_back(rest);
        else if (key == "tick") {
            std::istringstream value(rest);
            if (sawTick || !(value >> tick)) return invalid();
            sawTick = true;
            if (legacy && headerOnly) break;
        } else if (key == "simulation") {
            std::istringstream value(rest);
            if (legacy || simulationVersion != 0 || !(value >> simulationVersion) || simulationVersion == 0) return invalid();
        } else if (key == "snapshot") {
            std::istringstream value(rest);
            std::uint32_t size = 0;
            unsigned crc = 0;
            if (legacy || sawSnapshot || !(value >> size >> crc) || size == 0 || size > kMaxSnapshot) return invalid();
            sawSnapshot = true;
            if (headerOnly) break;
            snapshot.resize(size);
            if (!f.read(snapshot.data(), size) || f.get() != '\n' || checksum(snapshot) != crc) return invalid();
        }
        else if (key == "cmd") {
            if (!legacy && !sawSnapshot) return invalid();
            std::istringstream c(rest);
            dk2::game::Simulation::LoggedCommand lc;
            int kind = 0, player = 0, room = 0;
            if (!(c >> lc.tick >> kind >> player >> lc.command.x >> lc.command.y >> room) || kind < 0 ||
                (kind > int(dk2::game::Command::Kind::JailBreakPossessed) &&  // the player's, or the debug tab's
                 !(kind <= 255 && dk2::game::debug_command::is(dk2::game::Command::Kind(kind)))) || player < 0 || player >= 8 || room < 0 || room > 65535 ||
                lc.tick >= tick || (!commands.empty() && lc.tick < commands.back().tick)) return invalid();
            lc.command.kind = dk2::game::Command::Kind(kind);
            lc.command.player = dk2::game::PlayerId(player);
            lc.command.room = std::uint16_t(room);
            commands.push_back(lc);
        }
    }
    if (level.empty() || !sawTick || (!legacy && (!sawSnapshot || simulationVersion == 0)) || f.bad()) return invalid();
    return true;
}

std::string userMapsDir() {
    return userDataDir() + "/Maps";
}

std::string userPath(const std::string& file) {
    return userDataDir() + "/native-saves/" + file;
}

}  // namespace native_game
