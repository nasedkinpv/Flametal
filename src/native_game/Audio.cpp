#include "Audio.h"

#include <algorithm>
#include <utility>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "dr_mp3.h"

// The output: AudioQueue on Apple; an SDL3 audio stream where the host is SDL3's (FLAMETAL_SDL_AUDIO,
// set by src/native_host_webgpu); else silent. The mixing is the same (Audio::mix). On Apple the decoding is
// AudioToolbox's whatever the output (the SDL3 + WebGPU player built on a Mac too).
#if defined(FLAMETAL_SDL_AUDIO)
#include <SDL3/SDL.h>
#endif
#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#endif

namespace native_game {

namespace {
[[maybe_unused]] constexpr int kFrames = 1024;  // per output buffer (23 ms)
[[maybe_unused]] constexpr int kBuffers = 3;

using dk2::data::lower;

#ifdef __APPLE__
struct Memory { const std::vector<std::uint8_t>* bytes; };
OSStatus readProc(void* data, SInt64 pos, UInt32 count, void* out, UInt32* actual) {
    const auto& b = *static_cast<Memory*>(data)->bytes;
    if (pos < 0 || std::size_t(pos) >= b.size()) { *actual = 0; return noErr; }
    *actual = UInt32(std::min<std::size_t>(count, b.size() - std::size_t(pos)));
    std::memcpy(out, b.data() + pos, *actual);
    return noErr;
}
SInt64 sizeProc(void* data) { return SInt64(static_cast<Memory*>(data)->bytes->size()); }
#endif
}  // namespace

Audio::Audio() = default;

Audio::~Audio() {
    if (file_ != nullptr) std::fclose(file_);
#if defined(FLAMETAL_SDL_AUDIO)
    if (queue_ != nullptr) SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(queue_));
#elif defined(__APPLE__)
    if (queue_ != nullptr) {
        AudioQueueStop(static_cast<AudioQueueRef>(queue_), true);
        AudioQueueDispose(static_cast<AudioQueueRef>(queue_), true);
    }
#endif
}

bool Audio::start() {
    if (const char* path = std::getenv("DK2_AUDIO_FILE")) {  // a capture's sound: to a file, by renderTo()
        if (file_ == nullptr) file_ = std::fopen(path, "wb");
        return file_ != nullptr;
    }
#if defined(FLAMETAL_SDL_AUDIO)
    if (queue_ != nullptr) return true;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kRate};
    const auto callback = [](void* self, SDL_AudioStream* stream, int additional, int) {
        if (additional <= 0) return;
        std::vector<float> out(std::size_t(additional / 8) * 2);
        static_cast<Audio*>(self)->mix(out.data(), additional / 8);
        SDL_PutAudioStreamData(stream, out.data(), int(out.size() * sizeof(float)));
    };
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, callback, this);
    if (stream == nullptr) return false;
    SDL_ResumeAudioStreamDevice(stream);
    queue_ = stream;
    return true;
#elif defined(__APPLE__)
    if (queue_ != nullptr) return true;
    AudioStreamBasicDescription f{};
    f.mSampleRate = kRate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    f.mChannelsPerFrame = 2;
    f.mBitsPerChannel = 32;
    f.mBytesPerFrame = f.mBytesPerPacket = 8;
    f.mFramesPerPacket = 1;
    AudioQueueRef q = nullptr;
    const auto callback = [](void* self, AudioQueueRef queue, AudioQueueBufferRef buffer) { fill(self, queue, buffer); };
    if (AudioQueueNewOutput(&f, callback, this, nullptr, nullptr, 0, &q) != noErr) return false;
    for (int i = 0; i < kBuffers; ++i) {
        AudioQueueBufferRef b = nullptr;
        if (AudioQueueAllocateBuffer(q, kFrames * 8, &b) != noErr) break;
        fill(this, q, b);
    }
    if (AudioQueueStart(q, nullptr) != noErr) { AudioQueueDispose(q, true); return false; }
    queue_ = q;
    return true;
#else
    return false;
#endif
}

void Audio::mix(float* out, int frames) {
    const std::size_t samples = std::size_t(frames) * 2;
    std::fill(out, out + samples, 0.0f);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Voice& v : voices_) {
            const float g = v.gain * volume_;
            for (std::size_t done = 0; done < samples;) {
                const std::vector<float>& s = *v.pcm;
                const std::size_t n = std::min<std::size_t>(samples - done, s.size() - v.at);
                for (std::size_t i = 0; i < n; ++i) out[done + i] += s[v.at + i] * g;
                v.at += n;
                done += n;
                if (v.at < s.size() || v.next.empty()) break;
                v.pcm = v.next.front();  // gapless: the next one goes on in this buffer
                v.next.erase(v.next.begin());
                v.at = 0;
            }
        }
        voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [](const Voice& v) { return v.at >= v.pcm->size(); }), voices_.end());
    }
    for (std::size_t i = 0; i < samples; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
}

void Audio::renderTo(double seconds) {
    if (file_ == nullptr) return;
    const std::uint64_t until = std::uint64_t(std::llround(seconds * kRate));
    std::vector<float> out;
    while (fileFrames_ < until) {
        const int n = int(std::min<std::uint64_t>(until - fileFrames_, 4096));
        out.resize(std::size_t(n) * 2);
        mix(out.data(), n);
        std::fwrite(out.data(), sizeof(float), out.size(), file_);
        fileFrames_ += std::uint64_t(n);
    }
}

void Audio::fill(void* self, void* queue, void* buffer) {
#if defined(__APPLE__) && !defined(FLAMETAL_SDL_AUDIO)
    auto* b = static_cast<AudioQueueBufferRef>(buffer);
    static_cast<Audio*>(self)->mix(static_cast<float*>(b->mAudioData), kFrames);
    b->mAudioDataByteSize = kFrames * 8;
    AudioQueueEnqueueBuffer(static_cast<AudioQueueRef>(queue), b, 0, nullptr);
#else
    (void)self; (void)queue; (void)buffer;
#endif
}

Pcm Audio::decode(const std::vector<std::uint8_t>& raw, std::uint16_t rate, std::uint8_t bits, int channels) {
    // MPEG audio (the banks' .mp2: speech, music) by dr_mp3 everywhere - iOS's
    // AudioToolbox has no Layer II. To kRate stereo, linearly.
    if (channels == 0 && !(raw.size() >= 4 && std::memcmp(raw.data(), "RIFF", 4) == 0)) {
        drmp3_config c{};
        drmp3_uint64 frames = 0;
        if (float* s = drmp3_open_memory_and_read_pcm_frames_f32(raw.data(), raw.size(), &c, &frames, nullptr)) {
            Pcm pcm;
            if (frames > 0 && c.channels > 0 && c.sampleRate > 0) {
                const double step = double(c.sampleRate) / kRate;
                auto out = std::make_shared<std::vector<float>>(std::size_t(double(frames) / step) * 2);
                for (std::size_t i = 0; i < out->size() / 2; ++i) {
                    const double at = double(i) * step;
                    const std::size_t a = std::min<std::size_t>(std::size_t(at), frames - 1), b = std::min<std::size_t>(a + 1, frames - 1);
                    const float t = float(at - double(a));
                    for (std::uint32_t ch = 0; ch < 2; ++ch) {
                        const std::uint32_t k = std::min(ch, c.channels - 1);
                        (*out)[i * 2 + ch] = s[a * c.channels + k] * (1 - t) + s[b * c.channels + k] * t;
                    }
                }
                if (!out->empty()) pcm = out;
            }
            drmp3_free(s, nullptr);
            if (pcm) return pcm;
        }
    }
#ifdef __APPLE__
    std::vector<std::uint8_t> wav;
    if (channels > 0 && rate > 0 && bits > 0) {  // raw PCM: a RIFF header in front
        const auto put32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) wav.push_back(std::uint8_t(v >> (8 * i))); };
        const auto put16 = [&](std::uint16_t v) { wav.push_back(std::uint8_t(v)); wav.push_back(std::uint8_t(v >> 8)); };
        const std::uint16_t align = std::uint16_t(channels * bits / 8);
        wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
        put32(std::uint32_t(36 + raw.size()));
        wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
        put32(16); put16(1); put16(std::uint16_t(channels)); put32(rate); put32(rate * align); put16(align); put16(bits);
        wav.insert(wav.end(), {'d', 'a', 't', 'a'});
        put32(std::uint32_t(raw.size()));
        wav.insert(wav.end(), raw.begin(), raw.end());
    }
    const std::vector<std::uint8_t>& bytes = wav.empty() ? raw : wav;
    Memory m{&bytes};
    AudioFileID file = nullptr;
    if (AudioFileOpenWithCallbacks(&m, readProc, nullptr, sizeProc, nullptr, 0, &file) != noErr) return nullptr;
    ExtAudioFileRef ext = nullptr;
    if (ExtAudioFileWrapAudioFileID(file, false, &ext) != noErr) { AudioFileClose(file); return nullptr; }
    AudioStreamBasicDescription f{};
    f.mSampleRate = kRate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    f.mChannelsPerFrame = 2;
    f.mBitsPerChannel = 32;
    f.mBytesPerFrame = f.mBytesPerPacket = 8;
    f.mFramesPerPacket = 1;
    auto pcm = std::make_shared<std::vector<float>>();
    if (ExtAudioFileSetProperty(ext, kExtAudioFileProperty_ClientDataFormat, sizeof f, &f) == noErr) {
        std::vector<float> chunk(4096 * 2);
        for (;;) {
            AudioBufferList list{};
            list.mNumberBuffers = 1;
            list.mBuffers[0] = {2, UInt32(chunk.size() * sizeof(float)), chunk.data()};
            UInt32 frames = 4096;
            if (ExtAudioFileRead(ext, &frames, &list) != noErr || frames == 0) break;
            pcm->insert(pcm->end(), chunk.begin(), chunk.begin() + frames * 2);
        }
    }
    ExtAudioFileDispose(ext);
    AudioFileClose(file);
    if (pcm->empty()) return nullptr;
    return pcm;
#else
    // Elsewhere (no AudioToolbox): PCM ourselves - a WAV's own format (PCM, 8 or 16 bits), or the
    // bank's raw samples as `rate`, `bits`, `channels` say - to kRate stereo, linearly.
    const std::uint8_t* data = raw.data();
    std::size_t size = raw.size();
    if (raw.size() >= 12 && std::memcmp(raw.data(), "RIFF", 4) == 0 && std::memcmp(raw.data() + 8, "WAVE", 4) == 0) {
        data = nullptr;
        for (std::size_t at = 12; at + 8 <= raw.size();) {
            const std::uint32_t chunk = std::uint32_t(raw[at + 4]) | std::uint32_t(raw[at + 5]) << 8 | std::uint32_t(raw[at + 6]) << 16 |
                                        std::uint32_t(raw[at + 7]) << 24;
            const std::size_t body = at + 8, len = std::min<std::size_t>(chunk, raw.size() - body);
            if (std::memcmp(raw.data() + at, "fmt ", 4) == 0 && len >= 16) {
                if ((raw[body] | raw[body + 1] << 8) != 1) return nullptr;  // not PCM
                channels = raw[body + 2] | raw[body + 3] << 8;
                rate = std::uint16_t(std::min<std::uint32_t>(65535u, std::uint32_t(raw[body + 4]) | std::uint32_t(raw[body + 5]) << 8 |
                                                                         std::uint32_t(raw[body + 6]) << 16));
                bits = raw[body + 14];
            } else if (std::memcmp(raw.data() + at, "data", 4) == 0) {
                data = raw.data() + body;
                size = len;
            }
            at = body + len + (len & 1);
        }
        if (data == nullptr) return nullptr;
    }
    if (channels <= 0 || rate == 0 || (bits != 8 && bits != 16)) return nullptr;
    const std::size_t frameBytes = std::size_t(channels) * (bits / 8), frames = size / frameBytes;
    if (frames == 0) return nullptr;
    const auto sample = [&](std::size_t frame, int ch) {
        const std::uint8_t* p = data + frame * frameBytes + std::size_t(std::min(ch, channels - 1)) * (bits / 8);
        return bits == 8 ? (float(p[0]) - 128.0f) / 128.0f : float(std::int16_t(p[0] | p[1] << 8)) / 32768.0f;
    };
    const double step = double(rate) / kRate;
    auto out = std::make_shared<std::vector<float>>(std::max<std::size_t>(std::size_t(double(frames) / step), 1) * 2);
    for (std::size_t i = 0; i < out->size() / 2; ++i) {
        const double at = double(i) * step;
        const std::size_t a = std::min<std::size_t>(std::size_t(at), frames - 1), b = std::min<std::size_t>(a + 1, frames - 1);
        const float t = float(at - double(a));
        for (int ch = 0; ch < 2; ++ch) (*out)[i * 2 + std::size_t(ch)] = sample(a, ch) * (1 - t) + sample(b, ch) * t;
    }
    return out;
#endif
}

void Audio::play(Pcm pcm, float gain, int channel) {
    if (!pcm || !running()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (channel >= 0)
        voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [&](const Voice& v) { return v.channel == channel; }), voices_.end());
    voices_.push_back({std::move(pcm), 0, gain, channel, {}});
}

void Audio::setGain(int channel, float gain) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Voice& v : voices_) if (v.channel == channel) v.gain = gain;
}

void Audio::stop(int channel) {
    std::lock_guard<std::mutex> lock(mutex_);
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [&](const Voice& v) { return v.channel == channel; }), voices_.end());
}

void Audio::follow(int channel, Pcm pcm, float gain) {
    if (!pcm || !running()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (Voice& v : voices_)
        if (v.channel == channel) { v.next.push_back(std::move(pcm)); v.gain = gain; return; }
    voices_.push_back({std::move(pcm), 0, gain, channel, {}});
}

std::size_t Audio::queued(int channel) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Voice& v : voices_) if (v.channel == channel) return v.next.size() + 1;
    return 0;
}

bool Audio::playing(int channel) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::any_of(voices_.begin(), voices_.end(), [&](const Voice& v) { return v.channel == channel; });
}

// --- Sounds -----------------------------------------------------------------

const dk2::data::SoundBank* Sounds::bank(const std::string& group, const std::string& name) {
    const std::string key = lower(group + "/" + name);
    if (const auto it = banks_.find(key); it != banks_.end()) return it->second.get();
    std::unique_ptr<dk2::data::SoundBank> loaded;
    const std::string dir = "Data/Sound/Sfx/" + group;
    for (const std::string& f : files_.list(dir))  // HD bank, any case (speech_level1HD.SDT)
        if (lower(f) == lower(name) + "hd.sdt") {
            auto b = std::make_unique<dk2::data::SoundBank>();
            std::string error;
            if (b->load(files_.path(dir + "/" + f), error)) loaded = std::move(b);
            else std::fprintf(stderr, "NATIVE_AUDIO %s\n", error.c_str());
            break;
        }
    return (banks_[key] = std::move(loaded)).get();
}

Pcm Sounds::decoded(const std::string& key, const dk2::data::SoundBank& b, const std::string& name) {
    if (const auto it = pcm_.find(key); it != pcm_.end()) return it->second;
    Pcm pcm;
    if (const dk2::data::SoundBank::Entry* e = b.find(name)) pcm = Audio::decode(b.bytes(*e));
    if (!pcm) std::fprintf(stderr, "NATIVE_AUDIO no sound %s\n", key.c_str());
    return pcm_[key] = pcm;
}

void Sounds::configure(const native_render_config::AudioSettings& s) {
    settings_ = s;
    audio_.setVolume(s.volume);
}

void Sounds::click() { play("GUI_BUTTON_DEFAULT", dk2::game::SoundEvent::GuiClick, settings_.interface); }

std::uint32_t Sounds::speech(const std::string& level, std::uint32_t id) {
    if (!audio_.running()) return 0;
    const std::string group = "speech_" + lower(level);
    char name[32];
    std::snprintf(name, sizeof name, "lvlspe%02u.mp2", id);
    const dk2::data::SoundBank* b = bank(group, group);
    if (b == nullptr) return 0;
    Pcm pcm = decoded(group + "/" + name, *b, name);
    if (!pcm) return 0;
    std::fprintf(stderr, "NATIVE_AUDIO speech %s %.1f s\n", name, double(pcm->size()) / 2 / Audio::kRate);
    speechQueue_.emplace_back(std::move(pcm), ++lines_);
    update();
    return lines_;
}

void Sounds::runGraph(Graph& g, int intensity, float gain) {
    const dk2::data::SfxMap* map = g.event != 0 && audio_.running() ? category(g.category) : nullptr;
    if (map == nullptr) return;
    const auto graph = map->graphs.find(g.event);
    if (graph == map->graphs.end() || graph->second.empty()) return;
    const std::vector<dk2::data::SfxMap::Block>& blocks = graph->second;
    if (g.decoding.valid() && g.decoding.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        if (Pcm pcm = g.decoding.get()) audio_.follow(g.channel, pcm, gain);
    const auto pickFrom = [&](int block) {  // a way on that fits the intensity, -1 none
        std::vector<std::uint32_t> fit;
        for (const auto& n : blocks[std::size_t(block)].next)
            if (intensity >= n.lo && intensity <= n.hi && n.block >= 1 && n.block <= blocks.size()) fit.push_back(n.block - 1);
        return fit.empty() ? -1 : int(fit[std::uniform_int_distribution<std::size_t>(0, fit.size() - 1)(rng_)]);
    };
    if (g.stopped && intensity != g.triedAt) {  // stopped: again from block 1 once something fits
        g.triedAt = intensity;
        if (pickFrom(0) >= 0) { g.stopped = false; g.block = 0; }
    }
    if (g.stopped || g.decoding.valid() || audio_.queued(g.channel) >= 2) return;
    const int next = g.block < 0 ? 0 : pickFrom(g.block);
    if (next < 0) { g.stopped = true; g.triedAt = intensity; return; }
    g.block = next;
    std::fprintf(stderr, "NATIVE_AUDIO %s block %d at %d\n", g.category, next + 1, intensity);
    const auto& samples = blocks[std::size_t(next)].samples;
    const dk2::data::SfxMap::Sample* s = samples.empty() ? nullptr : &samples.front();
    if (samples.size() > 1) {  // drawn by weight
        const std::uint32_t roll = std::uniform_int_distribution<std::uint32_t>(0, samples.back().weight)(rng_);
        for (const auto& c : samples) if (c.weight >= roll) { s = &c; break; }
    }
    const std::string archive = s && s->archive >= 1 && s->archive <= map->archives.size() ? map->archives[s->archive - 1] : "";
    const std::size_t slash = archive.find('\\');
    const dk2::data::SoundBank* b = slash != std::string::npos ? bank(archive.substr(0, slash), archive.substr(slash + 1)) : nullptr;
    if (b != nullptr && s->clip >= 1 && s->clip <= b->entries().size())
    {
#if defined(__EMSCRIPTEN__)  // no threads in the page: decoded here, a future already kept
        std::promise<Pcm> now;
        now.set_value(Audio::decode(b->bytes(b->entries()[s->clip - 1])));
        g.decoding = now.get_future();
#else
        g.decoding = std::async(std::launch::async, [bytes = b->bytes(b->entries()[s->clip - 1])] { return Audio::decode(bytes); });
#endif
    }
    else g.stopped = true;
}

void Sounds::update() {
    // While the advisor speaks, the music and effects at 4/6.
    if (const float duck = audio_.playing(kSpeechChannel) ? 4.0f / 6.0f : 1.0f; duck != speechDuck_) {
        speechDuck_ = duck;
        audio_.setGain(kMusicChannel, musicGain_ * musicDuck_ * speechDuck_);
        audio_.setGain(kAmbienceChannel, settings_.effects * speechDuck_);
    }
    if (musicOn_) runGraph(music_, musicIntensity_, musicGain_ * musicDuck_ * speechDuck_);
    runGraph(ambience_, musicIntensity_ > 0 ? 20 : 0, settings_.effects * speechDuck_);
    updateSpeech();
}

void Sounds::updateSpeech() {
    if (audio_.playing(kSpeechChannel)) return;
    if (spokenNow_ != 0) spokenDone_ = std::exchange(spokenNow_, 0u);
    if (speechQueue_.empty()) return;
    audio_.play(speechQueue_.front().first, settings_.speech, kSpeechChannel);
    spokenNow_ = speechQueue_.front().second;
    speechQueue_.erase(speechQueue_.begin());
}

void Sounds::duckMusic(float factor) {
    factor = std::clamp(factor, 0.0f, 1.0f);
    if (std::abs(factor - musicDuck_) < 0.01f) return;
    musicDuck_ = factor;
    audio_.setGain(kMusicChannel, musicGain_ * musicDuck_ * speechDuck_);
}

void Sounds::music(const std::string&, float gain) {
    musicOn_ = true;
    musicGain_ = gain;
    audio_.setGain(kMusicChannel, musicGain_ * musicDuck_);
}

void Sounds::startGraph(Graph& g, std::uint16_t event) {
    if (g.event == event) return;
    if (g.decoding.valid()) g.decoding.wait();
    g.decoding = {};
    audio_.stop(g.channel);
    g.event = event;
    g.block = g.triedAt = -1;
    g.stopped = false;
    const dk2::data::SfxMap* map = category(g.category);
    std::fprintf(stderr, "NATIVE_AUDIO %s event %u: %zu blocks\n", g.category, unsigned(event),
                 map && map->graphs.count(event) ? map->graphs.at(event).size() : std::size_t(0));
}

void Sounds::playMusic(std::uint16_t event) {
    startGraph(music_, event);
    startGraph(ambience_, 341);
}

void Sounds::clearSpeech() {
    speechQueue_.clear();
    spokenNow_ = 0;
    spokenDone_ = lines_;
    audio_.stop(kSpeechChannel);
}

void Sounds::hush() {
    clearSpeech();
    audio_.stop(kMusicChannel);
    audio_.stop(kAmbienceChannel);
}

const dk2::data::SfxMap* Sounds::category(const std::string& name) {
    const std::string lc = lower(name);
    if (const auto it = maps_.find(lc); it != maps_.end()) return it->second.get();
    std::unique_ptr<dk2::data::SfxMap> loaded;
    for (const std::string& dir : {std::string("Data/Sound/Sfx/Global"), "Data/Sound/Sfx/" + lc}) {
        std::string sfx, bankMap;
        for (const std::string& f : files_.list(dir)) {
            if (lower(f) == lc + "sfx.map") sfx = files_.path(dir + "/" + f);
            if (lower(f) == lc + "bank.map") bankMap = files_.path(dir + "/" + f);
        }
        if (sfx.empty() || bankMap.empty()) continue;
        auto m = std::make_unique<dk2::data::SfxMap>();
        std::string error;
        if (m->load(sfx, bankMap, error)) loaded = std::move(m);
        else std::fprintf(stderr, "NATIVE_AUDIO %s\n", error.c_str());
        break;
    }
    return (maps_[lc] = std::move(loaded)).get();
}

void Sounds::cues(const dk2::data::GameDefinitions& defs, const std::vector<dk2::game::World::SoundCue>& batch) {
    if (!audio_.running() || batch.empty()) return;
    std::vector<Heard> heard;
    for (const dk2::game::World::SoundCue& c : batch) {
        Heard h{{}, c.event, float(c.at.x) / dk2::game::kTile, float(c.at.y) / dk2::game::kTile, 1.0f, c.everywhere};
        if (!c.everywhere) {
            const float dx = h.x - listenerX_, dy = h.y - listenerY_;
            h.gain = 1.0f - std::sqrt(dx * dx + dy * dy) / std::max(settings_.hearTiles, 1.0f);
            if (h.gain <= 0.02f) continue;
        }
        if (const dk2::data::Definition* d = defs.bank(c.bank).find(c.id)) h.category = dk2::data::soundCategory(*d, c.bank);
        if (!h.category.empty()) heard.push_back(std::move(h));
    }
    for (const Heard& h : together(heard, settings_.sameTiles)) play(h.category, h.event, h.gain * settings_.effects * speechDuck_);
}

std::vector<Sounds::Heard> Sounds::together(const std::vector<Heard>& cues, float tiles) {
    if (tiles < 0) return cues;
    std::vector<Heard> out;                               // one of each group, in the order they began
    std::vector<std::vector<std::pair<float, float>>> at;  // where each group's cues are: the next joins by any of them
    for (const Heard& c : cues) {
        std::size_t g = 0;
        for (; g < out.size(); ++g) {
            if (out[g].event != c.event || out[g].everywhere != c.everywhere || out[g].category != c.category) continue;
            if (c.everywhere || std::any_of(at[g].begin(), at[g].end(), [&](const std::pair<float, float>& p) {
                    return (p.first - c.x) * (p.first - c.x) + (p.second - c.y) * (p.second - c.y) <= tiles * tiles; })) break;
        }
        if (g == out.size()) { out.push_back(c); at.emplace_back(); }
        else if (c.gain > out[g].gain) out[g] = c;
        at[g].emplace_back(c.x, c.y);
    }
    return out;
}

void Sounds::play(const std::string& categoryName, std::uint16_t eventId, float gain) {
    if (!audio_.running() || categoryName.empty()) return;
    if (Pcm pcm = pick(categoryName, eventId)) audio_.play(pcm, std::clamp(gain, 0.0f, 1.0f));
}

std::uint32_t Sounds::advisor(std::uint32_t index) {
    if (!audio_.running()) return 0;
    if (Pcm pcm = pick("speech_mentor", std::uint16_t(index + 1))) {
        speechQueue_.emplace_back(std::move(pcm), ++lines_);
        updateSpeech();
        return lines_;
    }
    return 0;
}

Pcm Sounds::pick(const std::string& categoryName, std::uint16_t eventId) {
    const dk2::data::SfxMap* map = category(categoryName);
    if (map == nullptr) return {};
    const auto event = map->events.find(eventId);
    if (event == map->events.end() || event->second.empty()) return {};
    const std::uint32_t roll = std::uniform_int_distribution<std::uint32_t>(0, 0xFFFF)(rng_);
    const dk2::data::SfxMap::Sample* pick = &event->second.back();
    for (const auto& s : event->second) if (s.weight >= roll) { pick = &s; break; }
    if (pick->archive == 0 || pick->archive > map->archives.size() || pick->clip == 0) return {};
    const std::string& archive = map->archives[pick->archive - 1];  // "Global\\Imp"
    const std::size_t slash = archive.find('\\');
    if (slash == std::string::npos) return {};
    const dk2::data::SoundBank* b = bank(archive.substr(0, slash), archive.substr(slash + 1));
    if (b == nullptr || pick->clip > b->entries().size()) return {};
    const dk2::data::SoundBank::Entry& e = b->entries()[pick->clip - 1];
    const std::string key = lower(archive + "#" + std::to_string(pick->clip));
    Pcm pcm;
    if (const auto it = pcm_.find(key); it != pcm_.end()) pcm = it->second;
    else {
        const bool wav = e.type == 2 || e.type == 3;
        pcm = pcm_[key] = Audio::decode(b->bytes(e), wav ? e.rate : 0, wav ? e.bits : 0, wav ? (e.type == 3 ? 2 : 1) : 0);
        std::fprintf(stderr, "NATIVE_AUDIO %s %s (%s %u, type %u): %s\n", pcm ? "sample" : "cannot decode", key.c_str(),
                     categoryName.c_str(), eventId, unsigned(e.type), e.name.c_str());
    }
    return pcm;
}

void Sounds::sample(const std::string& group, const std::string& bankName, const std::string& name, float gain) {
    if (!audio_.running()) return;
    if (const dk2::data::SoundBank* b = bank(group, bankName)) audio_.play(decoded(lower(group + "/" + bankName + "/" + name), *b, name), gain);
}

}  // namespace native_game
