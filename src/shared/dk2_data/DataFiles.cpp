#include "dk2_data/DataFiles.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace dk2::data {
namespace {

bool isFile(const std::string& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

bool sameIgnoringCase(const std::string& a, const std::string& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); });
}

// `relative` under `root`, its letters' case as the files have them: the
// game was made for Windows, where "Level3" and "level3Map.kld" are one -
// iPadOS (and a case-sensitive Mac volume) tell them apart. Empty when there
// is no such file in any case.
std::string existing(const std::string& root, const std::string& relative, bool directory = false) {
    std::error_code fec;
    if (const std::string p = root + "/" + relative; directory ? std::filesystem::is_directory(p, fec) : isFile(p)) return p;
    std::string at = root;
    std::size_t from = 0;
    while (from <= relative.size()) {
        const std::size_t end = std::min(relative.find('/', from), relative.size());
        const std::string part = relative.substr(from, end - from);
        std::string found;
        std::error_code ec;
        if (std::filesystem::exists(at + "/" + part, ec)) found = part;
        else
            for (const auto& e : std::filesystem::directory_iterator(at, ec))
                if (sameIgnoringCase(e.path().filename().string(), part)) { found = e.path().filename().string(); break; }
        if (found.empty()) return {};
        at += "/" + found;
        from = end + 1;
    }
    std::error_code dec;
    return (directory ? std::filesystem::is_directory(at, dec) : isFile(at)) ? at : std::string();
}

}  // namespace

std::string findFile(const std::string& root, const std::string& relative) {
    const std::string p = existing(root, relative);
    return p.empty() ? root + "/" + relative : p;
}

std::string DataFiles::path(const std::string& relative) const {
    for (auto it = folders_.rbegin(); it != folders_.rend(); ++it)  // a folder standing for the file's directory
        if (relative.size() > it->first.size() + 1 && relative.compare(0, it->first.size(), it->first) == 0 && relative[it->first.size()] == '/')
            if (const std::string p = existing(it->second, relative.substr(it->first.size() + 1)); !p.empty()) return p;
    for (auto it = mods_.rbegin(); it != mods_.rend(); ++it)
        if (const std::string p = existing(*it, relative); !p.empty()) return p;
    const std::string p = existing(game_, relative);
    return p.empty() ? game_ + "/" + relative : p;
}

bool DataFiles::modded(const std::string& relative) const {
    return path(relative) != game_ + "/" + relative;
}

std::vector<std::string> DataFiles::list(const std::string& relativeDir) const {
    std::vector<std::string> names;
    const auto scan = [&](const std::string& root) {
        std::error_code ec;
        const std::string dir = existing(root, relativeDir, true);  // the directory in whatever case it has
        if (dir.empty()) return;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec))
            if (e.is_regular_file(ec)) names.push_back(e.path().filename().string());
    };
    scan(game_);
    for (const std::string& m : mods_) scan(m);
    for (const auto& [dir, folder] : folders_) {
        if (dir != relativeDir) continue;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(folder, ec))
            if (e.is_regular_file(ec)) names.push_back(e.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

}  // namespace dk2::data
