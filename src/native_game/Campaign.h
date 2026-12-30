#pragma once
// The single-player campaign as DKII-DX.exe runs it (level table 0x6b83ec,
// unlocks on a win in CPlayer_4BE630 at 0x4bec30): level1..level5, then a
// choice of 6a or 6b, 7..10, a choice of 11a/11b/11c, 12..14, a choice of
// 15a or 15b, 16..20. The player picks a branch (on the original's land
// map); wins do not decide it.
// Levels are picked on the front-end hall's land map (GameSession). NATIVE POLICY:
// progress is a list of won levels (and "open <level>" for found secret levels) in a text file.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace native_game {

// The levels open after winning `level` (one, or the branches to choose
// from); empty after level20 or for a level outside the campaign. Names are
// as Data/editor/maps has them.
std::vector<std::string> nextCampaignLevels(const std::string& level);

// "Level11a" -> 11; 0 for anything but a campaign level's name.
int campaignNumber(const std::string& level);

// The player's campaign so far: the levels won. A level is open when it is
// the first, when any level of the step before it was won (both or all three
// branches open together), or when it was won itself.
class CampaignProgress {
public:
    explicit CampaignProgress(std::string path) : path_(std::move(path)) { load(); }
    bool open(const std::string& level) const;
    bool won(const std::string& level) const;
    // A land to go on to: open, and nothing of its step won yet (a branch not taken stays open, but is not ahead).
    bool ahead(const std::string& level) const;
    void win(const std::string& level);  // remembered at once
    bool inCampaign(const std::string& level) const;
    // A secret level found (Locate Hidden Land on the campaign level that hides it).
    void unlockSecretFrom(const std::string& campaignLevel);
    // A creature taken along to the next level (Transfer Creature): definition and level, 0 none.
    void setTransfer(std::uint16_t definition, int level);
    std::pair<std::uint16_t, int> takeTransfer();

private:
    void load();
    std::string path_;
    void save() const;
    std::vector<std::string> won_;  // lower case; "open <level>" for found secret levels
    std::uint16_t transferDef_ = 0;
    int transferLevel_ = 0;
};

}  // namespace native_game
