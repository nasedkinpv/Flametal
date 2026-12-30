#pragma once
// Sound out: the original's samples (dk2_data/Sound banks, MPEG Layer II or
// WAV) decoded to PCM and mixed into one output. Two halves on purpose: what
// to play is decided by the game side (Sounds, below: banks, names, speech);
// Audio only decodes and mixes, so a modern mixer (3D positions, reverb,
// streaming) replaces it without touching what plays.
// macOS: AudioToolbox decodes (AudioFile + ExtAudioFile) and an AudioQueue
// plays a software mix; elsewhere it is silent.
#include "dk2_data/DataFiles.h"
#include "dk2_data/Definitions.h"
#include "dk2_data/Sound.h"
#include "dk2_game/World.h"
#include "../native_frontend/NativeRenderConfig.h"

#include <cstdint>
#include <cstdio>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

namespace native_game {

// Decoded audio: interleaved stereo float at Audio::kRate.
using Pcm = std::shared_ptr<const std::vector<float>>;

class Audio {
public:
    static constexpr int kRate = 44100;
    Audio();
    ~Audio();
    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;
    bool start();             // opens the output; false: silent from then on
    bool running() const { return queue_ != nullptr || file_ != nullptr; }
    // Captures (DK2_AUDIO_FILE=path, read by start()): no device is opened; the mix goes to that file as raw
    // 32-bit float stereo at kRate, as much of it as brings the file to `seconds` - called by the player each
    // frame of a fixed clock (DK2_FIXED_FRAME_MS), so the sound is in step with the pictures.
    void renderTo(double seconds);
    // MPEG Layer II or WAV; raw PCM (bank types 2/3) gets its RIFF header from `rate`, `bits`, `channels`.
    static Pcm decode(const std::vector<std::uint8_t>& bytes, std::uint16_t rate = 0, std::uint8_t bits = 0, int channels = 0);
    // Plays `pcm`; a channel >= 0 holds one sound (a new one replaces it: speech).
    void play(Pcm pcm, float gain, int channel = -1);
    void stop(int channel);
    void setGain(int channel, float gain);  // a channel's playing voice
    // Plays `pcm` right after what the channel plays now (gapless), or at once if it is quiet.
    void follow(int channel, Pcm pcm, float gain);
    std::size_t queued(int channel) const;
    bool playing(int channel) const;
    void setVolume(float v) { volume_ = v; }

private:
    struct Voice { Pcm pcm; std::size_t at = 0; float gain = 1; int channel = -1; std::vector<Pcm> next; };
    static void fill(void* self, void* queue, void* buffer);
    void mix(float* out, int frames);  // the voices into `frames` stereo frames, clipped (either output)
    std::FILE* file_ = nullptr;        // DK2_AUDIO_FILE: the mix written, not played
    std::uint64_t fileFrames_ = 0;
    void* queue_ = nullptr;  // AudioQueueRef, or the SDL3 audio stream (FLAMETAL_SDL_AUDIO)
    mutable std::mutex mutex_;
    std::vector<Voice> voices_;
    float volume_ = 1.0f;
};

// What plays: samples by bank and name, decoded once and kept.
class Sounds {
public:
    Sounds(Audio& audio, const dk2::data::DataFiles& files) : audio_(audio), files_(files) {}
    // The script's speech `id` for a level (speech_<level>, lvlspe<id>.mp2):
    // queued behind the one speaking. NATIVE POLICY: one after another.
    // Both give the line's number (from 1, for spokenNow()), 0 when nothing will be heard.
    std::uint32_t speech(const std::string& level, std::uint32_t id);
    // The Mentor's line `index` of Speech.str (its event index + 1 in speech_mentor), queued as speech.
    std::uint32_t advisor(std::uint32_t index);
    // The line being spoken, 0 none, and the last one over: what the subtitles follow.
    std::uint32_t spokenNow() const { return spokenNow_; }
    std::uint32_t spokenDone() const { return spokenDone_; }
    void update();  // each frame: the next queued speech once the last ends
    void updateSpeech();  // ... that alone, where no music plays (the unlocks)
    void clearSpeech();  // a new level
    void hush();         // speech, music and ambience off (a movie); the music goes on from its next segment with update()
    // A sample `name` of the Sfx bank `group/bank` (Global/Imp, ...).
    void sample(const std::string& group, const std::string& bank, const std::string& name, float gain = 1.0f);
    // The simulation's sound cues (World::sounds) as one frame drained them: each its record's
    // category, the event's samples (one drawn by weight), quieter with distance from the
    // listener. NATIVE POLICY: heard within settings' hear_tiles, falling linearly.
    void cues(const dk2::data::GameDefinitions& defs, const std::vector<dk2::game::World::SoundCue>& batch);
    // One sound for what happens at once in one place. NATIVE POLICY: cues of the same category and
    // event in one batch, each within `tiles` of another of them (settings' same_tiles; a dragged
    // room's tiles, a sold room's, tiles claimed or dug in one tick), are one cue, where the loudest
    // of them is - N voices of one sample begun on the same frame are that sample N times as loud,
    // not N sounds. Other sounds, and the same one further off than `tiles`, stay their own; below
    // 0 nothing is joined. The original has no such batch to join: it builds a dragged area a
    // diagonal of tiles a tick (0x4C7380), each tile's sound in its own tick (0x4C5C30); what its
    // sound system does with equal sounds in one tick is not decoded.
    struct Heard { std::string category; std::uint16_t event = 0; float x = 0, y = 0, gain = 1; bool everywhere = false; };
    static std::vector<Heard> together(const std::vector<Heard>& cues, float tiles);
    // native-render.toml [audio]: volumes per kind, hearing distance, music track.
    void configure(const native_render_config::AudioSettings& s);
    void click();  // the panel's own click (GUI_BUTTON_DEFAULT 260)
    void interface(const std::string& category, std::uint16_t event) { play(category, event, settings_.interface); }  // GUI_MESSAGE_BAR 800 ...
    // A category's event by name (the interface's: GUI_BUTTON_DEFAULT 260 a click).
    void play(const std::string& category, std::uint16_t event, float gain = 1.0f);
    void setListener(float x, float y) { listenerX_ = x; listenerY_ = y; }

    static constexpr int kSpeechChannel = 0, kMusicChannel = 1, kAmbienceChannel = 2;
    // The interactive music (musicSFX.map; the sound manager 0x5674F0, the segment engine 0x616560):
    // a graph of 13 s (Track 1, event 343) or 11 s (Track 3, 345) segments; at each one's end the
    // next is drawn among its ways on whose [lo, hi] holds the intensity; with none it stops, and
    // starts again from block 1 once an intensity fits. Never cut: a change steers the next pick.
    // The ambience (ambienceSFX.map 341, Track_Zero) runs the same way beside it, at 20 while the music
    // is on at all, its blocks taking only 0-39. While the advisor speaks, music and effects are at
    // 4/6 (0x568490).
    void music(const std::string& track, float gain);  // on or off at `gain` (track: unused, the level's own)
    void playMusic(std::uint16_t event);  // a level's (343 or 345): from block 1, with the ambience
    void musicIntensity(int intensity) { musicIntensity_ = intensity; }  // 0, 20, 40, 60, 80
    // The music under a nearby sound (a casino's party, 0x4D6270: max x min(distance, 45) / 45): 1 full.
    void duckMusic(float factor);

private:
    const dk2::data::SoundBank* bank(const std::string& group, const std::string& bank);
    Pcm decoded(const std::string& key, const dk2::data::SoundBank& b, const std::string& name);
    Audio& audio_;
    const dk2::data::DataFiles& files_;
    std::map<std::string, std::unique_ptr<dk2::data::SoundBank>> banks_;  // nullptr: tried, missing
    std::map<std::string, Pcm> pcm_;
    std::vector<std::pair<Pcm, std::uint32_t>> speechQueue_;  // a line and its number
    std::uint32_t lines_ = 0, spokenNow_ = 0, spokenDone_ = 0;
    bool musicOn_ = false;
    int musicIntensity_ = 0;
    // A segment graph playing on its channel: the block queued last (0-based, -1 none), stopped when no
    // way on fit, the next segment decoding off the frame (not kept: music is big).
    struct Graph {
        Graph(const char* c, int ch) : category(c), channel(ch) {}
        const char* category;
        int channel;
        std::uint16_t event = 0;
        int block = -1, triedAt = -1;
        bool stopped = false;
        std::future<Pcm> decoding;
    };
    Graph music_{"music", kMusicChannel};
    Graph ambience_{"ambience", kAmbienceChannel};
    void runGraph(Graph& g, int intensity, float gain);
    void startGraph(Graph& g, std::uint16_t event);
    float musicGain_ = 0, musicDuck_ = 1, speechDuck_ = 1;
    const dk2::data::SfxMap* category(const std::string& name);
    Pcm pick(const std::string& categoryName, std::uint16_t eventId);  // one of an event's samples, decoded
    std::map<std::string, std::unique_ptr<dk2::data::SfxMap>> maps_;  // nullptr: tried, missing
    std::minstd_rand rng_{2026};  // which sample: presentation only, not the game's
    float listenerX_ = 0, listenerY_ = 0;
    native_render_config::AudioSettings settings_;
};

}  // namespace native_game
