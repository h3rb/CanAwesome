// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/media/AudioReader.hpp"
#include "canawesome/media/Limiter.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace canawesome::media {

// A sound effect from SoundFx (the audio editor's list) on a timeline clip. Params left out take their defaults.
struct MixEffect {
    std::string id;
    std::map<std::string, double> params;
};

// One clip's sound on the timeline. Times in nanoseconds.
struct MixClip {
    std::string path;
    std::int64_t startNs = 0;    // on the timeline
    std::int64_t inNs = 0;       // in the file
    std::int64_t durationNs = 0;
    double volume = 1.0;         // gain, times linear fades from silence at the start and to silence at the end
    std::int64_t fadeInNs = 0;
    std::int64_t fadeOutNs = 0;
    double clarity = 0;          // voice clarity, 0 (off) to 1 (VoiceClarity)
    double denoise = 0;          // noise removal strength, 0 (off) to 1 (Denoiser)
    double speed = 1.0;          // 2 plays the file twice as fast
    bool keepPitch = true;       // at another speed, voices keep their pitch (false: higher or lower, like a tape)
    bool skipSpeakers = false;   // the file's speakers stream plays from a file of its own (AudioReader::open)
    // Sound effects, in order, on the clip's whole sound after noise removal, clarity and speed, before volume
    // and fades. A clip with effects is rendered whole when it is first heard (kept in a shared cache, so
    // the next mixer of the same clip does not render it again). Generators, effects that change the length
    // and unknown ids are skipped.
    std::vector<MixEffect> effects = {};
};

// Mixes the timeline's sound: every clip's audio at its place, with its noise removed if asked, its volume
// and fades, summed, run
// through the limiter and kept in [-1, 1]. Reads forward from where it was last put with seek(); used by
// the export (which reads every sample once) and by preview playback (which seeks on every play and jump).
class AudioMixer {
public:
    using Opener = std::function<std::unique_ptr<AudioReader>(const std::string& path, int sampleRate, int channels, bool skipSpeakers)>;

    // `open` makes a reader for a file (default AudioReader::open). A file that cannot be opened is silent.
    explicit AudioMixer(std::vector<MixClip> clips, int sampleRate = 48000, int channels = 2, Opener open = {});
    ~AudioMixer();
    AudioMixer(const AudioMixer&) = delete;
    AudioMixer& operator=(const AudioMixer&) = delete;

    // The next mix() starts at timeline time `ns`. Opens the files of the clips playing there, so the first
    // mix() after a seek does not have to.
    void seek(std::int64_t ns);
    // Writes the next `frames` frames of the mix (interleaved) and moves on.
    void mix(float* out, int frames);

    [[nodiscard]] int sampleRate() const { return rate_; }
    [[nodiscard]] int channels() const { return channels_; }
    // Timeline time of the next sample mix() writes.
    [[nodiscard]] std::int64_t positionNs() const;

    // Ducking: the clips marked true (by their index in the list given to the constructor) are turned down
    // to kDuckGain while the others are heard above kDuckThreshold, and come back up kDuckHoldSeconds after
    // they go quiet. For music under a voice-over.
    void setDucked(const std::vector<bool>& clips);
    static constexpr double kDuckThreshold = 0.02;  // about -34 dBFS, summed over the clips not ducked
    static constexpr double kDuckGain = 0.25;       // -12 dB
    static constexpr double kDuckAttackSeconds = 0.05;
    static constexpr double kDuckReleaseSeconds = 0.5;
    static constexpr double kDuckHoldSeconds = 0.35;

    // Click sounds: a short tick at each of these timeline times (a recording's mouse clicks), mixed over
    // everything and not ducked.
    void setClicks(std::vector<std::int64_t> timelineNs);
    static constexpr double kClickSeconds = 0.015;
    static constexpr float kClickGain = 0.5f;
    // The tick's samples at `sampleRate` (one channel), loudest about kClickGain.
    static std::vector<float> clickSound(int sampleRate);

    // Clips rendered with their effects are kept, most recently used first, up to this many bytes in all.
    static constexpr std::size_t kRenderCacheBytes = std::size_t{768} << 20;
    // Forgets every rendered clip (tests).
    static void clearRenderCache();
    // How many renders were done (not found in the cache) since the program started (tests).
    static int renderCount();

private:
    struct Source;
    void open(Source& s);
    void seekSource(Source& s, std::int64_t timelineSample);
    void readSource(Source& s, float* out, int frames);
    void readFaster(Source& s, std::int64_t from, std::int64_t to); // speed != 1, into part_
    void render(Source& s); // the clip's effects: its whole sound, into s.rendered

    int rate_;
    int channels_;
    Opener open_;
    std::vector<Source> sources_;
    std::int64_t pos_ = 0; // in samples on the timeline
    Limiter limiter_;
    std::vector<float> part_;
    std::vector<float> ducked_;     // this block's ducked clips, mixed apart
    double duckGain_ = 1;           // what they are turned to now
    std::int64_t duckHold_ = 0;     // samples to stay down after the others go quiet
    std::vector<std::int64_t> clicks_; // where each tick starts, in samples on the timeline, in order
    std::vector<float> click_;      // the tick
};

} // namespace canawesome::media
