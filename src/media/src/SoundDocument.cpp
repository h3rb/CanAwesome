// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/SoundDocument.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace canawesome::media {

namespace {
constexpr std::size_t npos = std::numeric_limits<std::size_t>::max();
}

SoundDocument::SoundDocument(int rate, int channels)
    : sound_(rate, channels)
{
}

void SoundDocument::reset(SoundBuffer sound)
{
    if (sound.channels <= 0) sound.channels = 2;
    if (sound.rate <= 0) sound.rate = 48000;
    sound_ = std::move(sound);
    undo_.clear();
    redo_.clear();
    undoSamples_ = 0;
    live_ = false;
    blocks_.clear();
    rebuildBlocks(0);
    ++revision_;
    baseState_ = nextId_++;
    savedState_ = baseState_;
}

void SoundDocument::splice(std::size_t from, std::size_t to, const std::vector<float>& with)
{
    const auto ch = static_cast<std::size_t>(sound_.channels);
    from = (std::min)(from, frames());
    to = std::clamp(to, from, frames());
    auto& s = sound_.samples;
    const std::size_t oldLen = to - from;
    const std::size_t newLen = with.size() / ch;
    if (oldLen == newLen) {
        std::copy(with.begin(), with.end(), s.begin() + static_cast<std::ptrdiff_t>(from * ch));
        changed(from, to);
        return;
    }
    s.erase(s.begin() + static_cast<std::ptrdiff_t>(from * ch), s.begin() + static_cast<std::ptrdiff_t>(to * ch));
    s.insert(s.begin() + static_cast<std::ptrdiff_t>(from * ch), with.begin(), with.end());
    changed(from, npos);
}

void SoundDocument::changed(std::size_t from, std::size_t to)
{
    ++revision_;
    const std::size_t b0 = from / kBlock;
    if (to == npos) {
        rebuildBlocks(b0);
        return;
    }
    const auto ch = static_cast<std::size_t>(sound_.channels);
    const std::size_t total = frames();
    const std::size_t b1 = (std::min)((to + kBlock - 1) / kBlock, (total + kBlock - 1) / kBlock);
    for (std::size_t b = b0; b < b1; ++b) {
        const std::size_t f0 = b * kBlock;
        const std::size_t f1 = (std::min)(total, f0 + kBlock);
        for (std::size_t c = 0; c < ch; ++c) {
            PeakPair p{std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
            for (std::size_t f = f0; f < f1; ++f) {
                const float v = sound_.samples[f * ch + c];
                p.min = (std::min)(p.min, v);
                p.max = (std::max)(p.max, v);
            }
            blocks_[b * ch + c] = p;
        }
    }
}

void SoundDocument::rebuildBlocks(std::size_t fromBlock)
{
    const auto ch = static_cast<std::size_t>(sound_.channels);
    const std::size_t total = frames();
    const std::size_t count = (total + kBlock - 1) / kBlock;
    blocks_.resize(count * ch);
    for (std::size_t b = fromBlock; b < count; ++b) {
        const std::size_t f0 = b * kBlock;
        const std::size_t f1 = (std::min)(total, f0 + kBlock);
        for (std::size_t c = 0; c < ch; ++c) {
            PeakPair p{std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
            for (std::size_t f = f0; f < f1; ++f) {
                const float v = sound_.samples[f * ch + c];
                p.min = (std::min)(p.min, v);
                p.max = (std::max)(p.max, v);
            }
            blocks_[b * ch + c] = p;
        }
    }
}

void SoundDocument::push(Step step)
{
    redo_.clear();
    undoSamples_ += step.removed.samples.size();
    step.id = nextId_++;
    undo_.push_back(std::move(step));
    trim();
}

void SoundDocument::trim()
{
    // Always keep the newest step, however big: losing the undo of what was just done would surprise.
    while (undo_.size() > 1 && undoSamples_ > undoLimit_) {
        undoSamples_ -= undo_.front().removed.samples.size();
        baseState_ = undo_.front().id; // undoing everything left now ends in the state after this step
        undo_.pop_front();
    }
}

SoundDocument::Span SoundDocument::replace(std::size_t from, std::size_t to, const SoundBuffer& with, const std::string& label)
{
    from = (std::min)(from, frames());
    to = std::clamp(to, from, frames());
    const SoundBuffer conformed = (with.rate == rate() && with.channels == channels()) ? with : conform(with, rate(), channels());
    Step step;
    step.label = label;
    step.from = from;
    step.removed = sound_.slice(from, to);
    step.inserted = conformed.frames();
    splice(from, to, conformed.samples);
    push(std::move(step));
    return {from, from + conformed.frames()};
}

void SoundDocument::erase(std::size_t from, std::size_t to, const std::string& label, std::size_t crossfadeFrames)
{
    from = (std::min)(from, frames());
    to = std::clamp(to, from, frames());
    if (from == to) return;
    // Half the fade each side of each edge, limited by what is there.
    std::size_t h = crossfadeFrames / 2;
    h = (std::min)({h, from, frames() - to, (to - from)});
    if (h == 0) {
        replace(from, to, SoundBuffer(rate(), channels()), label);
        return;
    }
    // [from - h, to + h) becomes 2h frames: the sound before the cut fading out over the sound after it fading
    // in (equal power). The result is to - from frames shorter, as a plain cut would be.
    const auto ch = static_cast<std::size_t>(channels());
    SoundBuffer join(rate(), channels(), 2 * h);
    for (std::size_t i = 0; i < 2 * h; ++i) {
        const double t = (static_cast<double>(i) + 0.5) / static_cast<double>(2 * h);
        const auto out = static_cast<float>(std::cos(t * 1.5707963267948966));
        const auto in = static_cast<float>(std::sin(t * 1.5707963267948966));
        const float* a = sound_.frame(from - h + i);
        const float* b = sound_.frame(to - h + i);
        float* d = join.frame(i);
        for (std::size_t c = 0; c < ch; ++c) d[c] = a[c] * out + b[c] * in;
    }
    replace(from - h, to + h, join, label);
}

void SoundDocument::crop(std::size_t from, std::size_t to, const std::string& label)
{
    from = (std::min)(from, frames());
    to = std::clamp(to, from, frames());
    // One step: the whole sound replaced by the kept part.
    SoundBuffer kept = sound_.slice(from, to);
    replace(0, frames(), kept, label);
}

SoundDocument::Span SoundDocument::apply(std::size_t from, std::size_t to,
                                         const std::function<SoundBuffer(const SoundBuffer&)>& fn, const std::string& label)
{
    from = (std::min)(from, frames());
    to = std::clamp(to, from, frames());
    SoundBuffer result = fn(sound_.slice(from, to));
    return replace(from, to, result, label);
}

void SoundDocument::setFormat(int newRate, int newChannels, const std::string& label)
{
    if (newRate == rate() && newChannels == channels()) return;
    Step step;
    step.label = label;
    step.whole = true;
    step.removed = sound_;
    SoundBuffer next = conform(sound_, newRate, newChannels);
    sound_ = std::move(next);
    step.inserted = frames();
    blocks_.clear();
    rebuildBlocks(0);
    ++revision_;
    push(std::move(step));
}

SoundDocument::Span SoundDocument::undo()
{
    if (undo_.empty() || live_) return {};
    Step step = std::move(undo_.back());
    undo_.pop_back();
    undoSamples_ -= step.removed.samples.size();
    Span span;
    if (step.whole) {
        step.redoFrames = std::move(sound_);
        sound_ = step.removed;
        blocks_.clear();
        rebuildBlocks(0);
        ++revision_;
        span = {0, frames()};
    } else {
        step.redoFrames = sound_.slice(step.from, step.from + step.inserted);
        splice(step.from, step.from + step.inserted, step.removed.samples);
        span = {step.from, step.from + step.removed.frames()};
    }
    redo_.push_back(std::move(step));
    return span;
}

SoundDocument::Span SoundDocument::redo()
{
    if (redo_.empty() || live_) return {};
    Step step = std::move(redo_.back());
    redo_.pop_back();
    Span span;
    if (step.whole) {
        sound_ = std::move(step.redoFrames);
        blocks_.clear();
        rebuildBlocks(0);
        ++revision_;
        span = {0, frames()};
    } else {
        splice(step.from, step.from + step.removed.frames(), step.redoFrames.samples);
        span = {step.from, step.from + step.inserted};
    }
    step.redoFrames = SoundBuffer();
    undoSamples_ += step.removed.samples.size();
    undo_.push_back(std::move(step));
    trim();
    return span;
}

void SoundDocument::beginLive(std::size_t at, bool replace)
{
    live_ = true;
    liveReplace_ = replace;
    liveAt_ = (std::min)(at, frames());
    liveFrames_ = 0;
    liveRemoved_ = SoundBuffer(rate(), channels());
}

void SoundDocument::appendLive(const float* interleaved, std::size_t n)
{
    if (!live_ || n == 0) return;
    const auto ch = static_cast<std::size_t>(channels());
    const std::size_t at = liveAt_ + liveFrames_;
    if (liveReplace_) {
        // Over what is there, then past the end.
        const std::size_t over = at < frames() ? (std::min)(n, frames() - at) : 0;
        if (over > 0) {
            const SoundBuffer was = sound_.slice(at, at + over);
            liveRemoved_.samples.insert(liveRemoved_.samples.end(), was.samples.begin(), was.samples.end());
        }
        splice(at, at + over, std::vector<float>(interleaved, interleaved + n * ch));
    } else {
        splice(at, at, std::vector<float>(interleaved, interleaved + n * ch));
    }
    liveFrames_ += n;
}

SoundDocument::Span SoundDocument::endLive(const std::string& label)
{
    if (!live_) return {};
    live_ = false;
    if (liveFrames_ == 0) return {liveAt_, liveAt_};
    Step step;
    step.label = label;
    step.from = liveAt_;
    step.removed = std::move(liveRemoved_);
    step.inserted = liveFrames_;
    push(std::move(step));
    return {liveAt_, liveAt_ + liveFrames_};
}

void SoundDocument::peaks(double from, double to, int columns, std::vector<PeakPair>& out) const
{
    const auto ch = static_cast<std::size_t>(channels());
    out.assign(static_cast<std::size_t>((std::max)(0, columns)) * ch, PeakPair{});
    const std::size_t total = frames();
    if (columns <= 0 || total == 0 || to <= from) return;
    const double per = (to - from) / columns;
    for (int col = 0; col < columns; ++col) {
        const double a = from + per * col;
        const double b = a + per;
        if (b <= 0 || a >= static_cast<double>(total)) continue;
        auto f0 = static_cast<std::size_t>((std::max)(0.0, std::floor(a)));
        auto f1 = static_cast<std::size_t>((std::min)(static_cast<double>(total), std::ceil(b)));
        if (f1 <= f0) f1 = (std::min)(total, f0 + 1);
        for (std::size_t c = 0; c < ch; ++c) {
            PeakPair p{std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
            std::size_t f = f0;
            while (f < f1) {
                // Whole blocks from the summary, the ragged ends sample by sample.
                if (f % kBlock == 0 && f + kBlock <= f1) {
                    const PeakPair& bp = blocks_[(f / kBlock) * ch + c];
                    p.min = (std::min)(p.min, bp.min);
                    p.max = (std::max)(p.max, bp.max);
                    f += kBlock;
                } else {
                    const float v = sound_.samples[f * ch + c];
                    p.min = (std::min)(p.min, v);
                    p.max = (std::max)(p.max, v);
                    ++f;
                }
            }
            out[static_cast<std::size_t>(col) * ch + c] = p;
        }
    }
}

} // namespace canawesome::media
