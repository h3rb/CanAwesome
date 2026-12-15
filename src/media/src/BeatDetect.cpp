// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/media/BeatDetect.hpp"

#include "canawesome/media/Denoiser.hpp" // fft()

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

namespace canawesome::media {

namespace {

constexpr std::size_t kSize = 2048;
constexpr std::size_t kHop = 441; // about 10 ms at 44.1 kHz; scaled to the rate below

} // namespace

BeatResult detectBeats(const SoundBuffer& sound, const BeatOptions& options)
{
    BeatResult result;
    const std::size_t n = sound.frames();
    if (n < kSize * 2 || sound.rate <= 0) return result;
    const auto ch = static_cast<std::size_t>(sound.channels);

    // Work on mono at the file's rate, with a hop of about 10 ms whatever the rate.
    const std::size_t hop = std::max<std::size_t>(64, static_cast<std::size_t>(std::lround(static_cast<double>(kHop) * sound.rate / 44100.0)));
    const double hopS = static_cast<double>(hop) / sound.rate;
    // Silence in front, so a hit at the very start still has a quiet frame before it.
    std::vector<float> mono(n + kSize, 0.0f);
    for (std::size_t f = 0; f < n; ++f) {
        float s = 0;
        for (std::size_t c = 0; c < ch; ++c) s += sound.samples[f * ch + c];
        mono[kSize + f] = s / static_cast<float>(ch);
    }

    // Spectral flux on a log-compressed magnitude spectrum: how much louder each band got since the last
    // frame, summed. Bands above about 11 kHz carry little rhythm and much noise; they are left out.
    std::vector<float> window(kSize);
    for (std::size_t i = 0; i < kSize; ++i) window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * 3.141592653589793 * static_cast<double>(i) / static_cast<double>(kSize)));
    const std::size_t bins = (std::min)(kSize / 2 + 1, static_cast<std::size_t>(11025.0 / sound.rate * kSize) + 1);
    std::vector<float> prev(bins, 0.0f), cur(bins);
    std::vector<std::complex<float>> buf(kSize);
    const std::size_t frames = (mono.size() - kSize) / hop + 1;
    std::vector<double> flux(frames, 0.0);
    for (std::size_t i = 0; i < frames; ++i) {
        const float* x = mono.data() + i * hop;
        for (std::size_t k = 0; k < kSize; ++k) buf[k] = {x[k] * window[k], 0.0f};
        fft(buf, false);
        double sum = 0;
        for (std::size_t b = 0; b < bins; ++b) {
            cur[b] = std::log1p(100.0f * std::abs(buf[b]));
            if (i > 0) sum += (std::max)(0.0f, cur[b] - prev[b]);
        }
        flux[i] = sum;
        std::swap(prev, cur);
    }

    // The onset envelope: flux above its own moving average (about 1 s), scaled to unit spread.
    const std::size_t avgHalf = static_cast<std::size_t>(0.5 / hopS);
    std::vector<double> env(frames, 0.0);
    {
        std::vector<double> pre(frames + 1, 0.0);
        for (std::size_t i = 0; i < frames; ++i) pre[i + 1] = pre[i] + flux[i];
        for (std::size_t i = 0; i < frames; ++i) {
            const std::size_t a = i > avgHalf ? i - avgHalf : 0, b = (std::min)(frames, i + avgHalf + 1);
            const double mean = (pre[b] - pre[a]) / static_cast<double>(b - a);
            env[i] = (std::max)(0.0, flux[i] - mean);
        }
        double sq = 0;
        for (double v : env) sq += v * v;
        const double sd = std::sqrt(sq / static_cast<double>(frames));
        if (sd <= 1e-12) return result;
        for (double& v : env) v /= sd;
    }

    // Onsets: local peaks of the envelope over a threshold set by the sensitivity, at least 50 ms apart.
    const double threshold = 0.4 + (1.0 - std::clamp(options.sensitivity, 0.0, 1.0)) * 2.6;
    const auto gap = std::max<std::size_t>(1, static_cast<std::size_t>(0.05 / hopS));
    // Frame i starts at i * hop in the padded sound. On the log-compressed spectrum the flux already peaks when
    // a hit is 86% of the way into the window (measured on clicks), so that is where an onset is placed.
    const double offset = (0.86 * static_cast<double>(kSize) - static_cast<double>(kSize)) / sound.rate;
    double maxEnv = *std::max_element(env.begin(), env.end());
    std::size_t lastOnset = 0;
    bool any = false;
    for (std::size_t i = 1; i + 1 < frames; ++i) {
        if (env[i] < threshold || env[i] < env[i - 1] || env[i] < env[i + 1]) continue;
        const std::size_t a = i > 3 ? i - 3 : 0, b = (std::min)(frames, i + 4);
        if (*std::max_element(env.begin() + static_cast<std::ptrdiff_t>(a), env.begin() + static_cast<std::ptrdiff_t>(b)) > env[i]) continue;
        if (any && i - lastOnset < gap) continue;
        result.onsets.push_back(static_cast<double>(i) * hopS + offset);
        result.strengths.push_back(maxEnv > 0 ? env[i] / maxEnv : 0);
        lastOnset = i;
        any = true;
    }

    // Tempo: the autocorrelation of the envelope over the lags of minBpm..maxBpm, weighted toward 120 BPM
    // (a log-Gaussian an octave and a half wide) so half and double tempos lose to the likelier one.
    const double minLag = 60.0 / options.maxBpm / hopS, maxLag = 60.0 / options.minBpm / hopS;
    const auto lo = static_cast<std::size_t>((std::max)(1.0, std::floor(minLag)));
    const auto hi = (std::min)(frames / 2, static_cast<std::size_t>(std::ceil(maxLag)));
    if (hi <= lo + 2) return result;
    // Around its mean, so a busy but unrhythmic sound (noise, speech) shows no false period.
    const double envMean = std::accumulate(env.begin(), env.end(), 0.0) / static_cast<double>(frames);
    std::vector<double> centred(frames);
    for (std::size_t i = 0; i < frames; ++i) centred[i] = env[i] - envMean;
    const double zero = std::inner_product(centred.begin(), centred.end(), centred.begin(), 0.0);
    std::vector<double> ac(hi + 2, 0.0);
    for (std::size_t lag = lo; lag <= hi + 1 && lag < frames; ++lag) {
        double s = 0;
        for (std::size_t i = lag; i < frames; ++i) s += centred[i] * centred[i - lag];
        ac[lag] = s / static_cast<double>(frames - lag) * static_cast<double>(frames);
    }
    double best = -1;
    std::size_t bestLag = 0;
    const double centre = 60.0 / 120.0 / hopS;
    for (std::size_t lag = lo; lag <= hi; ++lag) {
        const double oct = std::log2(static_cast<double>(lag) / centre);
        const double w = std::exp(-0.5 * (oct / 0.75) * (oct / 0.75));
        // A beat period also lines up at twice the lag: count that too, so the true period beats its own half.
        const double twice = 2 * lag < ac.size() ? ac[2 * lag] : 0.0;
        const double score = w * (ac[lag] + 0.5 * twice);
        if (score > best) {
            best = score;
            bestLag = lag;
        }
    }
    if (bestLag == 0 || ac[bestLag] < 0.2 * zero) return result; // nothing repeats: no steady beat
    // Between lags, from the parabola through the best and its neighbours.
    double period = static_cast<double>(bestLag);
    if (bestLag > lo && bestLag < hi) {
        const double a = ac[bestLag - 1], b = ac[bestLag], c = ac[bestLag + 1];
        const double den = a - 2 * b + c;
        if (std::abs(den) > 1e-12) period += std::clamp(0.5 * (a - c) / den, -0.5, 0.5);
    }
    result.bpm = 60.0 / (period * hopS);

    // Beats: the best path through the envelope that steps about one period at a time.
    std::vector<double> score(frames, 0.0);
    std::vector<std::ptrdiff_t> back(frames, -1);
    const auto pMin = static_cast<std::ptrdiff_t>(std::round(period / 2)), pMax = static_cast<std::ptrdiff_t>(std::round(period * 2));
    for (std::size_t i = 0; i < frames; ++i) {
        double bestPrev = 0;
        std::ptrdiff_t from = -1;
        const auto ii = static_cast<std::ptrdiff_t>(i);
        for (std::ptrdiff_t j = ii - pMax; j <= ii - pMin; ++j) {
            if (j < 0) continue;
            const double l = std::log(static_cast<double>(ii - j) / period);
            const double s = score[static_cast<std::size_t>(j)] - options.tightness * l * l;
            if (from < 0 || s > bestPrev) {
                bestPrev = s;
                from = j;
            }
        }
        score[i] = env[i] + (from >= 0 ? (std::max)(0.0, bestPrev) : 0.0);
        back[i] = from >= 0 && bestPrev > 0 ? from : -1;
    }
    // Start from the best score within the last period, then follow the links back.
    const auto lastStart = frames > static_cast<std::size_t>(period) ? frames - static_cast<std::size_t>(period) : 0;
    std::size_t end = lastStart;
    for (std::size_t i = lastStart; i < frames; ++i)
        if (score[i] > score[end]) end = i;
    std::vector<double> beats;
    for (auto i = static_cast<std::ptrdiff_t>(end); i >= 0; i = back[static_cast<std::size_t>(i)]) beats.push_back(static_cast<double>(i) * hopS + offset);
    std::reverse(beats.begin(), beats.end());
    // The path may start late (no link before a quiet intro): the beat carries on back to the start.
    if (!beats.empty()) {
        const double step = period * hopS;
        std::vector<double> lead;
        for (double t = beats.front() - step; t >= 0; t -= step) lead.push_back(t);
        std::reverse(lead.begin(), lead.end());
        beats.insert(beats.begin(), lead.begin(), lead.end());
    }
    result.beats = std::move(beats);
    return result;
}

} // namespace canawesome::media
