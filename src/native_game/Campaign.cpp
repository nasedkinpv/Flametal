#include "Campaign.h"
#include "dk2_data/DataFiles.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace native_game {
namespace {

using dk2::data::lower;

// Play order; a step lists the levels open together (a branch).
const std::vector<std::vector<std::string>>& steps() {
    static const std::vector<std::vector<std::string>> kSteps = {
        {"level1"}, {"level2"}, {"level3"}, {"level4"}, {"level5"}, {"Level6a", "Level6b"}, {"level7"}, {"level8"},
        {"Level9"}, {"Level10"}, {"level11A", "level11B", "level11C"}, {"level12"}, {"Level13"}, {"Level14"},
        {"Level15a", "level15b"}, {"Level16"}, {"Level17"}, {"level18"}, {"Level19"}, {"Level20"},
    };
    return kSteps;
}

}  // namespace

int campaignNumber(const std::string& level) {
    const std::string l = lower(level);
    if (l.rfind("level", 0) != 0) return 0;
    std::size_t i = 5;
    while (i < l.size() && std::isdigit(static_cast<unsigned char>(l[i]))) ++i;
    const bool branch = i + 1 == l.size() && l[i] >= 'a' && l[i] <= 'c';
    return i > 5 && i <= 7 && (i == l.size() || branch) ? std::atoi(l.c_str() + 5) : 0;
}

bool CampaignProgress::inCampaign(const std::string& level) const {
    for (const auto& step : steps())
        for (const std::string& l : step)
            if (lower(l) == lower(level)) return true;
    return false;
}

bool CampaignProgress::won(const std::string& level) const {
    return std::find(won_.begin(), won_.end(), lower(level)) != won_.end();
}

bool CampaignProgress::open(const std::string& level) const {
    if (lower(level).rfind("secret", 0) == 0) return won("open " + level);  // found with Locate Hidden Land
    const auto& s = steps();
    for (std::size_t i = 0; i < s.size(); ++i)
        for (const std::string& l : s[i]) {
            if (lower(l) != lower(level)) continue;
            if (i == 0 || won(level)) return true;
            return std::any_of(s[i - 1].begin(), s[i - 1].end(), [&](const std::string& before) { return won(before); });
        }
    return true;  // outside the campaign
}

bool CampaignProgress::ahead(const std::string& level) const {
    for (const auto& step : steps())
        for (const std::string& l : step)
            if (lower(l) == lower(level))
                return open(level) && std::none_of(step.begin(), step.end(), [&](const std::string& way) { return won(way); });
    return false;
}

void CampaignProgress::win(const std::string& level) {
    if (won(level)) return;
    won_.push_back(lower(level));
    save();
}

// Locate Hidden Land (0x4a4f70): level5, 7, 10, 13 hide Secret1..4.
void CampaignProgress::unlockSecretFrom(const std::string& campaignLevel) {
    static const char* kHides[][2] = {{"level5", "secret1"}, {"level7", "secret2"}, {"level10", "secret3"}, {"level13", "secret4"}};
    for (const auto& h : kHides)
        if (lower(campaignLevel) == h[0]) win(std::string("open ") + h[1]);
}

void CampaignProgress::setTransfer(std::uint16_t definition, int level) {
    transferDef_ = definition;
    transferLevel_ = level;
    save();
}

std::pair<std::uint16_t, int> CampaignProgress::takeTransfer() {
    const std::pair<std::uint16_t, int> t{transferDef_, transferLevel_};
    if (transferDef_ != 0) { transferDef_ = 0; transferLevel_ = 0; save(); }
    return t;
}

void CampaignProgress::save() const {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path_).parent_path(), ec);
    std::ofstream f(path_, std::ios::trunc);
    for (const std::string& l : won_) f << l << "\n";
    if (transferDef_ != 0) f << "transfer " << transferDef_ << ' ' << transferLevel_ << "\n";
}

void CampaignProgress::load() {
    std::ifstream f(path_);
    for (std::string line; std::getline(f, line);) {
        if (line.rfind("transfer ", 0) == 0) {
            std::istringstream in(line.substr(9));
            in >> transferDef_ >> transferLevel_;
        } else if (!line.empty()) {
            won_.push_back(lower(line));
        }
    }
}

std::vector<std::string> nextCampaignLevels(const std::string& level) {
    const auto& s = steps();
    for (std::size_t i = 0; i + 1 < s.size(); ++i)
        for (const std::string& l : s[i])
            if (lower(l) == lower(level)) return s[i + 1];
    return {};
}

}  // namespace native_game
