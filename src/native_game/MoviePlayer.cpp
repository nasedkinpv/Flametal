#include "MoviePlayer.h"
#include "Campaign.h"
#include "Hud.h"
#include "dk2_data/DataFiles.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <utility>

namespace native_game {
namespace {

constexpr std::uint32_t kMovieTexture = 98002u;  // beside the minimap's (Hud.cpp)
constexpr int kLastLevel = 20;
// From handing the sound over to hearing it: the output's three buffers of 23 ms, less a frame or so of the screen's own delay.
constexpr double kSoundLag = 0.045;

template <class T>
void put(std::vector<std::uint8_t>& out, const T& v) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof v);
}

}  // namespace

std::string movieAfter(const std::string& level) {
    const int n = campaignNumber(level);
    return n <= 0 || n > kLastLevel ? std::string() : n == kLastLevel ? "Outro" : "CutSceneLevel" + std::to_string(n);
}

std::string movieFile(const dk2::data::DataFiles& files, const std::string& name) {
    const std::string path = files.path("Data/Movies/" + name + ".tgq");
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) ? path : std::string();
}

std::vector<MovieEntry> movieEntries(const dk2::data::DataFiles& files, const std::function<bool(const std::string&)>& won) {
    std::vector<MovieEntry> all{{"Intro", "M-Intro-0.png", "Intro", true}};
    for (int n = 1; n <= kLastLevel; ++n) {
        const std::string level = "level" + std::to_string(n);
        MovieEntry e{movieAfter(level), "M-Outro-0.png", "Outro", false};
        if (n < kLastLevel) {
            // The game's pictures are numbered from nothing; the third and the tenth are each of the other's movie.
            const int picture = n == 3 ? 10 : n == 10 ? 3 : n;
            char name[24];
            std::snprintf(name, sizeof name, "M-%03d-0.png", picture - 1);
            e.picture = name;
            e.title = "Level " + std::to_string(n);
        }
        for (const char* branch : {"", "a", "b", "c"}) e.seen = e.seen || (won && won(level + branch));
        all.push_back(std::move(e));
    }
    all.erase(std::remove_if(all.begin(), all.end(), [&](const MovieEntry& e) { return movieFile(files, e.movie).empty(); }), all.end());
    return all;
}

std::unique_ptr<MoviePlayer> MoviePlayer::open(const dk2::data::DataFiles& files, const std::string& name, Audio& audio, std::string& error) {
    const std::string path = movieFile(files, name);
    if (path.empty()) { error = "no movie " + name; return nullptr; }
    std::unique_ptr<MoviePlayer> m(new MoviePlayer(audio));
    if (!m->movie_.load(path, error)) return nullptr;
    m->name_ = name;
    if (audio.running()) {
        const std::vector<std::int16_t> sound = m->movie_.sound();
        std::vector<std::uint8_t> raw(sound.size() * sizeof(std::int16_t));
        if (!raw.empty()) {
            std::memcpy(raw.data(), sound.data(), raw.size());
            m->sound_ = Audio::decode(raw, std::uint16_t(dk2::data::Movie::kSoundRate), 16, 2);
        }
    }
    return m;
}

MoviePlayer::~MoviePlayer() { audio_.stop(kChannel); }

void MoviePlayer::show(std::size_t picture) {
    movie_.picture(picture, pixels_);  // (a damaged one: as much as there is of it)
    DK2MTextureUpdateCommand up{};
    up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
    up.header.size = std::uint32_t(sizeof up + pixels_.size());
    up.texture_id = kMovieTexture;
    up.width = std::uint32_t(movie_.width());
    up.height = std::uint32_t(movie_.height());
    up.row_pitch = up.width * 4;
    up.data_size = std::uint32_t(pixels_.size());
    put(bytes_, up);
    bytes_.insert(bytes_.end(), pixels_.begin(), pixels_.end());
}

bool MoviePlayer::frame(const DK2MInputState& input, double now, std::uint32_t viewW, std::uint32_t viewH, GameSession::Frame& out) {
    const bool begin = std::exchange(ready_, true);  // the frame it was loaded in is black: the loading is not its time
    if (begin && start_ < 0) {
        start_ = now;
        press_.begin(input, now);
        if (sound_) audio_.play(sound_, 1.0f, kChannel);  // (at the master volume, as everything)
        std::fprintf(stderr, "NATIVE_MOVIE %s %.1f s\n", name_.c_str(), movie_.seconds());
    }
    const double at = start_ < 0 ? 0.0 : std::max(0.0, now - start_ - (sound_ ? kSoundLag : 0.0));
    const bool playing = start_ >= 0 && !stopped_, pressed = playing && press_.pressed(input, now);
    if (playing && (pressed || press_.ended() || at >= movie_.seconds())) {
        std::fprintf(stderr, "NATIVE_MOVIE %s %s at %.1f s\n", name_.c_str(), pressed || press_.ended() ? "ended by the player" : "over", at);
        press_.end();
        stopped_ = true;
        audio_.stop(kChannel);
    }
    if (press_.over(input, now)) return false;

    bytes_.clear();
    std::uint32_t commands = 0;
    if (start_ >= 0 && !stopped_) {
        show(std::min(std::size_t(at * dk2::data::Movie::kPicturesASecond), movie_.pictures() - 1));
        ++commands;
        // As large as fits, 4 wide to 3 high whatever the file's own points.
        const float w = float(viewW), h = float(viewH), wide = std::min(w, h * 4 / 3), high = wide * 3 / 4;
        ui_.begin({w, h}, 1, {}, {});
        ui_.image({(w - wide) / 2, (h - high) / 2, wide, high}, kMovieTexture);
        ui_.end();
        writeUi(ui_.draw(), bytes_, commands);
    }
    emptyFrame(viewW, viewH, out);
    out.bytes = bytes_.data();
    out.size = bytes_.size();
    out.commands = commands;
    return true;
}

}  // namespace native_game
