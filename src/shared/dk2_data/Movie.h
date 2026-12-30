#pragma once
// One of the original's movies (Data/Movies/*.tgq), read as it plays: a file of chunks, each a four-letter
// name and its whole size - the sound's description (SCHl), a piece of sound (SCDl) and a picture (pIQT, all
// of them whole pictures). Pictures are coded as MPEG-1 codes its intra blocks (ISO 11172-2, tables B.5 and
// 2-D.15), sound as Electronic Arts' own 4-bit ADPCM, stereo at 22050 Hz. Pictures are 320 x 480 points shown
// on a 4:3 screen, 25 a second.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dk2::data {

class Movie {
public:
    static constexpr int kPicturesASecond = 25, kSoundRate = 22050;
    // False with `error`: no such file, or not a movie with a picture in it.
    bool load(const std::string& path, std::string& error);
    int width() const { return width_; }
    int height() const { return height_; }
    std::size_t pictures() const { return pictures_.size(); }
    double seconds() const { return double(pictures_.size()) / kPicturesASecond; }
    // Picture `index` as width x height bytes of B, G, R, A. False: a damaged one (what was read of it is there).
    bool picture(std::size_t index, std::vector<std::uint8_t>& bgra) const;
    // Its planes, for checks: luminance, then the two colour planes at half size both ways.
    bool planes(std::size_t index, std::vector<std::uint8_t>& yuv) const;
    // All of its sound: interleaved stereo, 16 bits at kSoundRate; empty: a silent one.
    std::vector<std::int16_t> sound() const;

private:
    struct Chunk { std::size_t at = 0, size = 0; };
    std::vector<std::uint8_t> file_;
    std::vector<Chunk> pictures_, sounds_;
    int width_ = 0, height_ = 0;
};

}  // namespace dk2::data
