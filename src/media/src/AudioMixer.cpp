// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/AudioMixer.hpp"

#include "canawesome/media/Denoiser.hpp"
#include "canawesome/media/SoundFx.hpp"
#include "canawesome/media/VoiceClarity.hpp"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <exception>
#include <filesystem>
#include <functional>
#include <list>
#include <mutex>
#include <sstream>
#include <utility>

namespace canawesome::media {

namespace {

// Plays sound faster or slower at its own pitch (WSOLA): windows of the input, 30 ms long, are laid down
// half a window apart in the output, overlapping and cross-fading, while the place they are taken from in
// the input moves on by half a window times the speed. Each window is taken from where, within 10 ms of
// that place, it best continues the one before (the most alike waveform), so the overlaps add up without
// beats or clicks.
class Stretcher {
public:
    // From input frame 0 (where the reader is now), the first output frame plays input time `offset`.
    void reset(int rate, int channels, double speed, double offset)
    {
        ch_ = static_cast<std::size_t>(std::max(1, channels));
        hop_ = std::max(4, static_cast<int>(std::lround(0.015 * rate)));
        search_ = std::max(2, static_cast<int>(std::lround(0.010 * rate)));
        speed_ = speed;
        pos_ = offset;
        natural_ = -1;
        in_.clear();
        inStart_ = 0;
        ready_.clear();
        readyAt_ = 0;
        tail_.assign(static_cast<std::size_t>(hop_) * ch_, 0.0f);
        window_.resize(static_cast<std::size_t>(2 * hop_));
        for (std::size_t i = 0; i < window_.size(); ++i)
            window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * 3.14159265358979 * static_cast<double>(i) / static_cast<double>(window_.size())));
    }

    // Writes the next `frames` frames (interleaved), pulling input in order with `pull(out, frames)`.
    void render(float* out, int frames, const std::function<void(float*, int)>& pull)
    {
        auto left = static_cast<std::size_t>(frames) * ch_;
        while (left > 0) {
            if (readyAt_ >= ready_.size()) step(pull);
            const std::size_t n = std::min(left, ready_.size() - readyAt_);
            std::copy_n(ready_.begin() + static_cast<std::ptrdiff_t>(readyAt_), n, out);
            out += n;
            readyAt_ += n;
            left -= n;
        }
    }

private:
    [[nodiscard]] std::int64_t inEnd() const { return inStart_ + static_cast<std::int64_t>(in_.size() / ch_); }
    [[nodiscard]] const float* at(std::int64_t frame) const { return in_.data() + static_cast<std::size_t>(frame - inStart_) * ch_; }
    void need(std::int64_t end, const std::function<void(float*, int)>& pull)
    {
        while (inEnd() < end) {
            const int n = static_cast<int>(std::max<std::int64_t>(2048, end - inEnd()));
            const std::size_t old = in_.size();
            in_.resize(old + static_cast<std::size_t>(n) * ch_);
            pull(in_.data() + old, n);
        }
    }
    // How alike the `hop_` frames from `a` and from `b` are (all channels summed): their correlation over the
    // energy at `a`, every other frame.
    [[nodiscard]] double likeness(std::int64_t a, std::int64_t b) const
    {
        double dot = 0, energy = 1e-9;
        for (int i = 0; i < hop_; i += 2) {
            const float* x = at(a + i);
            const float* y = at(b + i);
            float xs = 0, ys = 0;
            for (std::size_t c = 0; c < ch_; ++c) {
                xs += x[c];
                ys += y[c];
            }
            dot += static_cast<double>(xs) * ys;
            energy += static_cast<double>(xs) * xs;
        }
        return dot / std::sqrt(energy);
    }
    void step(const std::function<void(float*, int)>& pull)
    {
        const auto nominal = static_cast<std::int64_t>(std::llround(pos_));
        std::int64_t best = std::max<std::int64_t>(nominal, inStart_);
        if (natural_ >= 0) {
            const std::int64_t lo = std::max<std::int64_t>(nominal - search_, inStart_);
            const std::int64_t hi = std::max(lo, nominal + search_);
            need(std::max(hi, natural_) + hop_, pull);
            double bestScore = -1e300;
            for (std::int64_t c = lo; c <= hi; ++c) {
                const double score = likeness(c, natural_);
                if (score > bestScore) {
                    bestScore = score;
                    best = c;
                }
            }
        }
        need(best + 2 * hop_, pull);
        ready_.resize(static_cast<std::size_t>(hop_) * ch_);
        readyAt_ = 0;
        for (int i = 0; i < hop_; ++i) {
            const float* x = at(best + i);
            const float* x2 = at(best + hop_ + i);
            for (std::size_t c = 0; c < ch_; ++c) {
                const std::size_t k = static_cast<std::size_t>(i) * ch_ + c;
                // The first window is taken whole: nothing before it to fade in over.
                ready_[k] = natural_ < 0 ? x[c] : tail_[k] + x[c] * window_[static_cast<std::size_t>(i)];
                tail_[k] = x2[c] * window_[static_cast<std::size_t>(hop_ + i)];
            }
        }
        natural_ = best + hop_;
        pos_ += hop_ * speed_;
        // Let go of what no later window can be taken from.
        const std::int64_t keep = std::min(static_cast<std::int64_t>(std::floor(pos_)) - search_, natural_);
        if (keep - inStart_ > 8192) {
            in_.erase(in_.begin(), in_.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(keep - inStart_) * ch_));
            inStart_ = keep;
        }
    }

    std::size_t ch_ = 1;
    int hop_ = 4;
    int search_ = 2;
    double speed_ = 1;
    double pos_ = 0;              // input frame the next window nominally starts at
    std::int64_t natural_ = -1;   // where the last window would carry on; -1: no window yet
    std::vector<float> in_;       // input frames from inStart_
    std::int64_t inStart_ = 0;
    std::vector<float> tail_;     // the last window's second half, windowed, to add to the next
    std::vector<float> ready_;    // output made and not yet given, from readyAt_
    std::size_t readyAt_ = 0;
    std::vector<float> window_;
};

} // namespace

struct AudioMixer::Source {
    MixClip clip;
    std::int64_t start = 0; // timeline samples
    std::int64_t end = 0;
    std::unique_ptr<AudioReader> reader;
    std::int64_t next = -1; // the timeline sample the reader gives next; -1: it has to seek
    bool failed = false;    // the file could not be opened, or has no sound
    std::size_t index = 0;  // in the constructor's list
    bool duck = false;      // turned down while the others are heard (setDucked)
    std::vector<float> noise; // the clip's noise profile, measured once
    std::unique_ptr<Denoiser> denoiser;
    std::unique_ptr<VoiceClarity> clarity;
    // Speed other than 1: the file's frames read so far and not yet passed, from frame bufStart (counted
    // from the clip's in point).
    std::vector<float> buf;
    std::int64_t bufStart = 0;
    Stretcher stretch; // speed other than 1, keeping the pitch: reads from bufStart on
    // Effects: the clip's whole sound with them, from its first timeline sample (render()).
    std::shared_ptr<const std::vector<float>> rendered;
};

namespace {

// How much of a clip the noise profile is measured from: enough to find its pauses.
constexpr double kProfileSeconds = 10.0;

// Clips rendered with their effects, most recently used first.
struct RenderCache {
    std::mutex lock;
    std::list<std::pair<std::string, std::shared_ptr<const std::vector<float>>>> items;
    std::size_t bytes = 0;
    std::atomic<int> renders{0};

    std::shared_ptr<const std::vector<float>> find(const std::string& key)
    {
        const std::scoped_lock hold(lock);
        for (auto it = items.begin(); it != items.end(); ++it) {
            if (it->first != key) continue;
            items.splice(items.begin(), items, it);
            return items.front().second;
        }
        return nullptr;
    }
    void put(const std::string& key, std::shared_ptr<const std::vector<float>> v)
    {
        const std::scoped_lock hold(lock);
        const std::size_t size = v->size() * sizeof(float);
        if (size > AudioMixer::kRenderCacheBytes) return;
        for (auto it = items.begin(); it != items.end(); ++it) {
            if (it->first != key) continue;
            bytes -= it->second->size() * sizeof(float);
            items.erase(it);
            break;
        }
        items.emplace_front(key, std::move(v));
        bytes += size;
        while (bytes > AudioMixer::kRenderCacheBytes && items.size() > 1) {
            bytes -= items.back().second->size() * sizeof(float);
            items.pop_back();
        }
    }
    void clear()
    {
        const std::scoped_lock hold(lock);
        items.clear();
        bytes = 0;
    }
};

RenderCache& renderCache()
{
    static RenderCache cache;
    return cache;
}

// Everything a rendered clip depends on: the file (and when it last changed), the part played, how it is read,
// and its effects. Not its volume or fades, which come after.
std::string renderKey(const MixClip& c, int rate, int channels)
{
    std::ostringstream k;
    k.precision(17);
    k << c.path << '|';
    std::error_code ec;
    const std::filesystem::path path(std::u8string(c.path.begin(), c.path.end()));
    k << std::filesystem::file_size(path, ec) << '|';
    const auto when = std::filesystem::last_write_time(path, ec);
    if (!ec) k << when.time_since_epoch().count();
    k << '|' << c.inNs << '|' << c.durationNs << '|' << c.speed << '|' << c.keepPitch << '|' << c.denoise << '|' << c.clarity << '|'
      << c.skipSpeakers << '|' << rate << '|' << channels;
    for (const MixEffect& e : c.effects) {
        k << '|' << e.id;
        for (const auto& [name, v] : e.params) k << ',' << name << '=' << v;
    }
    return k.str();
}

std::int64_t toSamples(std::int64_t ns, int rate)
{
    return static_cast<std::int64_t>(std::llround(static_cast<double>(ns) * rate / 1e9));
}

} // namespace

AudioMixer::AudioMixer(std::vector<MixClip> clips, int sampleRate, int channels, Opener open)
    : rate_(std::max(1, sampleRate))
    , channels_(std::max(1, channels))
    , open_(open ? std::move(open) : Opener([](const std::string& path, int r, int c, bool skip) { return AudioReader::open(path, r, c, skip); }))
    , limiter_(rate_, channels_)
{
    std::size_t index = 0;
    for (MixClip& c : clips) {
        const std::size_t i = index++;
        if (c.durationNs <= 0) continue;
        // Only effects that keep the length and are known run on a timeline clip.
        std::erase_if(c.effects, [](const MixEffect& e) {
            const FxInfo* info = SoundFx::find(e.id);
            return info == nullptr || info->generator || info->changesLength;
        });
        Source s;
        s.index = i;
        s.start = toSamples(c.startNs, rate_);
        s.end = s.start + toSamples(c.durationNs, rate_);
        s.clip = std::move(c);
        sources_.push_back(std::move(s));
    }
}

AudioMixer::~AudioMixer() = default;

std::int64_t AudioMixer::positionNs() const
{
    return pos_ * 1'000'000'000 / rate_;
}

void AudioMixer::setDucked(const std::vector<bool>& clips)
{
    for (Source& s : sources_) s.duck = s.index < clips.size() && clips[s.index];
}

void AudioMixer::open(Source& s)
{
    if (s.reader || s.failed || s.rendered) return;
    if (!s.clip.effects.empty()) {
        s.rendered = renderCache().find(renderKey(s.clip, rate_, channels_));
        if (s.rendered) return;
    }
    try {
        s.reader = open_(s.clip.path, rate_, channels_, s.clip.skipSpeakers);
        s.failed = s.reader == nullptr || s.reader->streams() == 0;
    } catch (const std::exception&) {
        s.failed = true;
    }
    if (s.failed) s.reader.reset();
    s.next = -1;
    if (s.reader && s.clip.denoise > 0 && !s.denoiser) {
        if (s.noise.empty()) {
            const std::int64_t frames = std::min(s.end - s.start, static_cast<std::int64_t>(kProfileSeconds * rate_));
            std::vector<float> sample(static_cast<std::size_t>(frames) * static_cast<std::size_t>(channels_));
            s.reader->seek(s.clip.inNs);
            s.reader->read(sample.data(), static_cast<int>(frames));
            s.noise = Denoiser::profile(sample.data(), static_cast<std::size_t>(frames), channels_);
        }
        if (!s.noise.empty()) s.denoiser = std::make_unique<Denoiser>(channels_, s.noise, s.clip.denoise);
    }
    if (s.reader && s.clip.clarity > 0 && !s.clarity) s.clarity = std::make_unique<VoiceClarity>(rate_, channels_, s.clip.clarity);
    if (s.reader && !s.clip.effects.empty()) render(s);
}

void AudioMixer::render(Source& s)
{
    const auto ch = static_cast<std::size_t>(channels_);
    const std::int64_t frames = s.end - s.start;
    SoundBuffer sound(rate_, channels_, static_cast<std::size_t>(frames));
    seekSource(s, s.start);
    constexpr std::int64_t kChunk = 65536;
    for (std::int64_t k = s.start; k < s.end; k += kChunk) {
        const std::int64_t n = std::min(kChunk, s.end - k);
        float* dst = sound.samples.data() + static_cast<std::size_t>(k - s.start) * ch;
        if (s.clip.speed == 1.0) {
            readSource(s, dst, static_cast<int>(n));
        } else {
            part_.resize(static_cast<std::size_t>(n) * ch);
            readFaster(s, k, k + n);
            std::copy(part_.begin(), part_.end(), dst);
        }
    }
    for (const MixEffect& e : s.clip.effects) {
        try {
            SoundBuffer next = SoundFx::run(e.id, sound, e.params);
            if (next.rate != rate_ || next.channels != channels_) continue;
            // A tail (reverb, echo) past the clip's end is cut off; the clip keeps its length.
            next.samples.resize(sound.samples.size(), 0.0f);
            sound = std::move(next);
        } catch (const std::exception&) {
            // An effect that fails is left out; the others still run.
        }
    }
    auto done = std::make_shared<const std::vector<float>>(std::move(sound.samples));
    renderCache().put(renderKey(s.clip, rate_, channels_), done);
    ++renderCache().renders;
    s.rendered = std::move(done);
    s.reader.reset();
    s.denoiser.reset();
    s.clarity.reset();
    s.next = -1;
}

void AudioMixer::clearRenderCache()
{
    renderCache().clear();
}

int AudioMixer::renderCount()
{
    return renderCache().renders.load();
}

void AudioMixer::seekSource(Source& s, std::int64_t a)
{
    std::int64_t at = s.clip.inNs + (a - s.start) * 1'000'000'000 / rate_;
    if (s.clarity) s.clarity->reset();
    if (s.clip.speed != 1.0) {
        const double p = static_cast<double>(a - s.start) * s.clip.speed;
        s.bufStart = static_cast<std::int64_t>(std::floor(p));
        s.buf.clear();
        at = s.clip.inNs + s.bufStart * 1'000'000'000 / rate_;
        if (s.clip.keepPitch) s.stretch.reset(rate_, channels_, s.clip.speed, p - static_cast<double>(s.bufStart));
    }
    if (!s.denoiser) {
        s.reader->seek(at);
        return;
    }
    // The denoiser's output is late by kLatency, so the reader runs that far ahead: prime it with the
    // sound from `at` on, and what it gives next starts at `at`.
    std::vector<float> lead(static_cast<std::size_t>(Denoiser::kLatency) * static_cast<std::size_t>(channels_));
    s.reader->seek(at);
    s.reader->read(lead.data(), Denoiser::kLatency);
    s.denoiser->reset();
    s.denoiser->prime(lead.data(), static_cast<std::size_t>(Denoiser::kLatency));
}

void AudioMixer::readSource(Source& s, float* out, int frames)
{
    s.reader->read(out, frames);
    if (s.denoiser) s.denoiser->process(out, out, static_cast<std::size_t>(frames));
    if (s.clarity) s.clarity->process(out, static_cast<std::size_t>(frames));
}

void AudioMixer::readFaster(Source& s, std::int64_t from, std::int64_t to)
{
    if (s.clip.keepPitch) {
        s.stretch.render(part_.data(), static_cast<int>(to - from), [this, &s](float* out, int frames) { readSource(s, out, frames); });
        return;
    }
    // Like a tape: timeline frame k plays the file from (k - start) × speed. Faster: the average of the frames
    // it spans (a box filter, so little aliasing); slower: between the two nearest frames. Pitch follows the
    // speed.
    const auto ch = static_cast<std::size_t>(channels_);
    const double speed = s.clip.speed;
    const auto have = [&] { return s.bufStart + static_cast<std::int64_t>(s.buf.size() / ch); };
    const auto need = [&](std::int64_t last) { // makes frame `last` available
        while (have() <= last) {
            const int n = static_cast<int>(std::max<std::int64_t>(1024, last + 1 - have()));
            const std::size_t old = s.buf.size();
            s.buf.resize(old + static_cast<std::size_t>(n) * ch);
            readSource(s, s.buf.data() + old, n);
        }
    };
    for (std::int64_t k = from; k < to; ++k) {
        const double p = static_cast<double>(k - s.start) * speed;
        const auto i = static_cast<std::int64_t>(std::floor(p));
        float* dst = part_.data() + static_cast<std::size_t>(k - from) * ch;
        if (speed > 1.0) {
            const auto j = std::max(i + 1, static_cast<std::int64_t>(std::floor(p + speed)));
            need(j - 1);
            for (std::size_t c = 0; c < ch; ++c) {
                double sum = 0;
                for (std::int64_t m = i; m < j; ++m) sum += s.buf[static_cast<std::size_t>(m - s.bufStart) * ch + c];
                dst[c] = static_cast<float>(sum / static_cast<double>(j - i));
            }
        } else {
            need(i + 1);
            const auto f = static_cast<float>(p - static_cast<double>(i));
            const float* x0 = s.buf.data() + static_cast<std::size_t>(i - s.bufStart) * ch;
            for (std::size_t c = 0; c < ch; ++c) dst[c] = x0[c] + (x0[c + ch] - x0[c]) * f;
        }
        // Let go of what has been passed, now and then.
        if (i - s.bufStart > 8192) {
            s.buf.erase(s.buf.begin(), s.buf.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(i - s.bufStart) * ch));
            s.bufStart = i;
        }
    }
}

void AudioMixer::seek(std::int64_t ns)
{
    pos_ = toSamples(std::max<std::int64_t>(ns, 0), rate_);
    limiter_ = Limiter(rate_, channels_);
    duckGain_ = 1;
    duckHold_ = 0;
    for (Source& s : sources_) {
        s.next = -1;
        // Clips with effects coming up in the next minute are rendered now, so playing does not stop for them.
        if ((pos_ >= s.start && pos_ < s.end) || (!s.clip.effects.empty() && s.end > pos_ && s.start < pos_ + std::int64_t{60} * rate_))
            open(s);
    }
}

void AudioMixer::mix(float* out, int frames)
{
    if (frames <= 0) return;
    const auto ch = static_cast<std::size_t>(channels_);
    std::fill(out, out + static_cast<std::size_t>(frames) * ch, 0.0f);
    const std::int64_t s0 = pos_;
    const std::int64_t s1 = pos_ + frames;
    const bool ducking = std::any_of(sources_.begin(), sources_.end(), [](const Source& s) { return s.duck; });
    if (ducking) ducked_.assign(static_cast<std::size_t>(frames) * ch, 0.0f);
    for (Source& s : sources_) {
        const std::int64_t a = std::max(s0, s.start);
        const std::int64_t b = std::min(s1, s.end);
        if (a >= b) {
            if (s0 >= s.end) { // done with it
                s.reader.reset();
                s.denoiser.reset();
                s.rendered.reset();
            }
            continue;
        }
        open(s);
        if (!s.reader && !s.rendered) continue;
        part_.resize(static_cast<std::size_t>(b - a) * ch);
        if (s.rendered) {
            const auto from = static_cast<std::size_t>(a - s.start) * ch;
            const std::size_t count = std::min(part_.size(), s.rendered->size() > from ? s.rendered->size() - from : 0);
            std::fill(part_.begin(), part_.end(), 0.0f);
            std::copy_n(s.rendered->begin() + static_cast<std::ptrdiff_t>(from), count, part_.begin());
        } else {
            if (s.next != a) seekSource(s, a);
            if (s.clip.speed == 1.0) {
                readSource(s, part_.data(), static_cast<int>(b - a));
            } else {
                readFaster(s, a, b);
            }
            s.next = b;
        }
        const std::size_t off = static_cast<std::size_t>(a - s0) * ch;
        const double fadeIn = static_cast<double>(toSamples(s.clip.fadeInNs, rate_));
        const double fadeOut = static_cast<double>(toSamples(s.clip.fadeOutNs, rate_));
        for (std::int64_t k = a; k < b; ++k) {
            double g = s.clip.volume;
            const double sinceStart = static_cast<double>(k - s.start);
            const double toEnd = static_cast<double>(s.end - k);
            if (fadeIn > 0 && sinceStart < fadeIn) g *= sinceStart / fadeIn;
            if (fadeOut > 0 && toEnd < fadeOut) g *= toEnd / fadeOut;
            const auto from = static_cast<std::size_t>(k - a) * ch;
            float* dst = s.duck ? ducked_.data() : out;
            for (std::size_t c = 0; c < ch; ++c) dst[off + from + c] += static_cast<float>(part_[from + c] * g);
        }
    }
    if (ducking) {
        // Follow the level of what is not ducked: down quickly when it is heard, held through the gaps
        // between words, then back up slowly.
        const double attack = 1 - std::exp(-1.0 / (kDuckAttackSeconds * rate_));
        const double release = 1 - std::exp(-1.0 / (kDuckReleaseSeconds * rate_));
        const auto hold = static_cast<std::int64_t>(kDuckHoldSeconds * rate_);
        for (std::size_t k = 0; k < static_cast<std::size_t>(frames); ++k) {
            float level = 0;
            for (std::size_t c = 0; c < ch; ++c) level = std::max(level, std::abs(out[k * ch + c]));
            if (level > kDuckThreshold) {
                duckHold_ = hold;
            } else if (duckHold_ > 0) {
                --duckHold_;
            }
            const double target = duckHold_ > 0 ? kDuckGain : 1.0;
            duckGain_ += (target - duckGain_) * (target < duckGain_ ? attack : release);
            for (std::size_t c = 0; c < ch; ++c) out[k * ch + c] += static_cast<float>(ducked_[k * ch + c] * duckGain_);
        }
    }
    // Ticks at the clicks that sound in this block.
    if (!clicks_.empty()) {
        const auto length = static_cast<std::int64_t>(click_.size());
        for (auto it = std::lower_bound(clicks_.begin(), clicks_.end(), s0 - length + 1); it != clicks_.end() && *it < s1; ++it) {
            for (std::int64_t k = std::max(*it, s0); k < std::min(*it + length, s1); ++k) {
                const float v = click_[static_cast<std::size_t>(k - *it)];
                for (std::size_t c = 0; c < ch; ++c) out[static_cast<std::size_t>(k - s0) * ch + c] += v;
            }
        }
    }
    limiter_.process(out, static_cast<std::size_t>(frames));
    for (std::size_t i = 0; i < static_cast<std::size_t>(frames) * ch; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
    pos_ = s1;
}

void AudioMixer::setClicks(std::vector<std::int64_t> timelineNs)
{
    clicks_.clear();
    for (std::int64_t ns : timelineNs) clicks_.push_back(toSamples(std::max<std::int64_t>(ns, 0), rate_));
    std::sort(clicks_.begin(), clicks_.end());
    if (!clicks_.empty() && click_.empty()) click_ = clickSound(rate_);
}

std::vector<float> AudioMixer::clickSound(int sampleRate)
{
    // Two quickly dying tones, like a mouse button: a body at 1.8 kHz and a snap at 4.2 kHz.
    const auto n = static_cast<std::size_t>(kClickSeconds * sampleRate);
    std::vector<float> out(n);
    constexpr double kTau = 6.283185307179586;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const double v = std::sin(kTau * 1800 * t) * std::exp(-t / 0.002) + 0.5 * std::sin(kTau * 4200 * t) * std::exp(-t / 0.0012);
        out[i] = static_cast<float>(v / 1.25 * kClickGain);
    }
    return out;
}

} // namespace canawesome::media
