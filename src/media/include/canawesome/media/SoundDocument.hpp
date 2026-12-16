// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The audio editor's sound and its undo history. Every edit is one replacement of a span of frames with other
// frames (cut, delete, paste, effects, recording, generators are all that), so undo only has to keep what was
// taken out. Qt-free and unit-tested.
#pragma once

#include "canawesome/media/SoundBuffer.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace canawesome::media {

// Min and max of each channel over a run of frames: one column of a waveform.
struct PeakPair {
    float min = 0;
    float max = 0;
};

class SoundDocument {
public:
    struct Span {
        std::size_t from = 0;
        std::size_t to = 0;
    };

    explicit SoundDocument(int rate = 48000, int channels = 2);

    [[nodiscard]] const SoundBuffer& sound() const { return sound_; }
    [[nodiscard]] int rate() const { return sound_.rate; }
    [[nodiscard]] int channels() const { return sound_.channels; }
    [[nodiscard]] std::size_t frames() const { return sound_.frames(); }
    // Goes up by one with every change, so views know when to redraw.
    [[nodiscard]] std::uint64_t revision() const { return revision_; }

    // Starts over with `sound` (a file just opened, or a new empty sound): no undo history.
    void reset(SoundBuffer sound);

    // Replaces frames [from, to) with `with`, converted to the document's rate and channels. One undo step
    // named `label`. Returns the span the new frames now take.
    Span replace(std::size_t from, std::size_t to, const SoundBuffer& with, const std::string& label);
    Span insert(std::size_t at, const SoundBuffer& what, const std::string& label) { return replace(at, at, what, label); }
    // Takes frames [from, to) out. With `crossfadeFrames`, the two sides are blended over that many frames,
    // centred on the cut, so the join makes no click; the sound still gets exactly to - from frames shorter.
    void erase(std::size_t from, std::size_t to, const std::string& label, std::size_t crossfadeFrames = 0);
    // Keeps only [from, to).
    void crop(std::size_t from, std::size_t to, const std::string& label);
    [[nodiscard]] SoundBuffer copy(std::size_t from, std::size_t to) const { return sound_.slice(from, to); }
    // Runs `fn` on frames [from, to) and puts what it returns in their place (an effect may change the
    // length). Returns the span the result takes.
    Span apply(std::size_t from, std::size_t to, const std::function<SoundBuffer(const SoundBuffer&)>& fn,
               const std::string& label);
    // Converts the whole sound to another rate or channel count. One undo step.
    void setFormat(int newRate, int newChannels, const std::string& label);

    [[nodiscard]] bool canUndo() const { return !undo_.empty(); }
    [[nodiscard]] bool canRedo() const { return !redo_.empty(); }
    [[nodiscard]] std::string undoLabel() const { return undo_.empty() ? std::string() : undo_.back().label; }
    [[nodiscard]] std::string redoLabel() const { return redo_.empty() ? std::string() : redo_.back().label; }
    // Each returns the span the restored frames take, for the selection.
    Span undo();
    Span redo();
    // Whether anything changed since the last reset() or markSaved().
    [[nodiscard]] bool modified() const { return state() != savedState_; }
    void markSaved() { savedState_ = state(); }

    // Recording into the sound as it is captured: frames appended at `at` show at once (and grow the sound),
    // and endLive() makes the whole take one undo step. With `replace`, the take writes over what is there
    // (punch-in) instead of pushing it later; past the end it grows the sound.
    void beginLive(std::size_t at, bool replace);
    void appendLive(const float* interleaved, std::size_t frames);
    Span endLive(const std::string& label);
    [[nodiscard]] bool live() const { return live_; }
    [[nodiscard]] std::size_t liveEnd() const { return liveAt_ + liveFrames_; }

    // Waveform columns: for each of `columns` equal runs of [from, to), each channel's min and max (channel
    // in column order, each column holding every channel: columns * channels pairs). Uses a summary of 256-frame blocks kept up to date with edits,
    // so a whole hour draws as fast as a second.
    void peaks(double from, double to, int columns, std::vector<PeakPair>& out) const;
    static constexpr std::size_t kBlock = 256;

    // Undo history is capped at about this many samples (all steps together); the oldest steps go first.
    void setUndoLimit(std::size_t samples) { undoLimit_ = samples; trim(); }

private:
    struct Step {
        std::string label;
        std::size_t from = 0;
        SoundBuffer removed;      // what was there
        std::size_t inserted = 0; // how many frames replaced it
        SoundBuffer redoFrames;   // what replaced it, kept while the step is undone
        bool whole = false;       // the whole sound changed format: removed is the old sound
        std::uint64_t id = 0;     // names the state this step leads to, for modified()
    };

    // The state the sound is in: the newest step's id (0: as reset), or a fresh number while recording.
    [[nodiscard]] std::uint64_t state() const { return live_ ? ~std::uint64_t(0) : undo_.empty() ? baseState_ : undo_.back().id; }

    void splice(std::size_t from, std::size_t to, const std::vector<float>& with); // raw, no undo
    void push(Step step);
    void trim();
    void changed(std::size_t from, std::size_t to); // frames [from, to) changed; to = npos: through the end
    void rebuildBlocks(std::size_t fromBlock);

    SoundBuffer sound_;
    std::deque<Step> undo_;
    std::vector<Step> redo_;
    std::size_t undoSamples_ = 0;
    std::size_t undoLimit_ = std::size_t(256) << 20; // 1 GB of floats
    std::uint64_t revision_ = 0;
    std::uint64_t savedState_ = 0;
    std::uint64_t baseState_ = 0; // the state with no steps to undo (changes when old steps are dropped)
    std::uint64_t nextId_ = 1;
    std::vector<PeakPair> blocks_; // per kBlock frames, per channel

    bool live_ = false;
    bool liveReplace_ = false;
    std::size_t liveAt_ = 0;
    std::size_t liveFrames_ = 0;
    SoundBuffer liveRemoved_; // punch-in: what the take wrote over
};

} // namespace canawesome::media
