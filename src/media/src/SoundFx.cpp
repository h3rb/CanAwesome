// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// The built-in effects. Filters follow Robert Bristow-Johnson's "Audio EQ Cookbook"; the reverb is a
// Schroeder-Moorer design with the comb and all-pass lengths of Jezar's public-domain Freeverb; time and pitch
// changes are WSOLA (waveform-similarity overlap-add). Every effect works on any rate and channel count.
#include "canawesome/media/SoundFx.hpp"

#include "canawesome/media/Denoiser.hpp"
#include "canawesome/media/Limiter.hpp"
#include "canawesome/media/Loudness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <random>
#include <stdexcept>

namespace canawesome::media {

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

double dbToGain(double db) { return std::pow(10.0, db / 20.0); }
double gainToDb(double g) { return g > 1e-12 ? 20.0 * std::log10(g) : -240.0; }

std::size_t channelsOf(const SoundBuffer& b) { return static_cast<std::size_t>((std::max)(1, b.channels)); }

// ---- Building blocks --------------------------------------------------------------------------------------

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    enum class Kind { LowPass, HighPass, BandPass, Notch, Peak, LowShelf, HighShelf, AllPass };

    static Biquad make(Kind kind, double rate, double freq, double q, double gainDb = 0)
    {
        freq = std::clamp(freq, 1.0, rate * 0.49);
        q = (std::max)(q, 0.01);
        const double w0 = kTwoPi * freq / rate;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / (2 * q);
        const double A = std::pow(10.0, gainDb / 40.0);
        double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
        switch (kind) {
        case Kind::LowPass: b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Kind::HighPass: b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Kind::BandPass: b0 = alpha; b1 = 0; b2 = -alpha; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Kind::Notch: b0 = 1; b1 = -2 * cw; b2 = 1; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Kind::AllPass: b0 = 1 - alpha; b1 = -2 * cw; b2 = 1 + alpha; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Kind::Peak:
            b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A; a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
            break;
        case Kind::LowShelf: {
            const double s = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) - (A - 1) * cw + s); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - s);
            a0 = (A + 1) + (A - 1) * cw + s; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - s;
            break;
        }
        case Kind::HighShelf: {
            const double s = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) + (A - 1) * cw + s); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - s);
            a0 = (A + 1) - (A - 1) * cw + s; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - s;
            break;
        }
        }
        return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
    }
};

// One biquad's memory per channel (transposed direct form II).
struct BiquadState {
    double z1 = 0, z2 = 0;
    double run(const Biquad& f, double x)
    {
        const double y = f.b0 * x + z1;
        z1 = f.b1 * x - f.a1 * y + z2;
        z2 = f.b2 * x - f.a2 * y;
        return y;
    }
};

// A chain of filters on every channel of `buf`, in place.
void filterChain(SoundBuffer& buf, const std::vector<Biquad>& chain)
{
    const std::size_t ch = channelsOf(buf);
    std::vector<BiquadState> st(chain.size() * ch);
    const std::size_t n = buf.frames();
    for (std::size_t f = 0; f < n; ++f) {
        float* fr = buf.frame(f);
        for (std::size_t c = 0; c < ch; ++c) {
            double v = fr[c];
            for (std::size_t i = 0; i < chain.size(); ++i) v = st[i * ch + c].run(chain[i], v);
            fr[c] = static_cast<float>(v);
        }
    }
}

// Butterworth sections for a low- or high-pass of 12 dB/octave per section.
std::vector<Biquad> butterworth(Biquad::Kind kind, double rate, double freq, int sections)
{
    std::vector<Biquad> out;
    const int order = 2 * sections;
    for (int k = 0; k < sections; ++k) {
        const double q = 1.0 / (2.0 * std::cos(kPi * (2.0 * k + 1) / (2.0 * order)));
        out.push_back(Biquad::make(kind, rate, freq, q));
    }
    return out;
}

// A delay line read at fractional positions (linear interpolation), for chorus, flanger, vibrato and delays.
struct DelayLine {
    std::vector<float> buf;
    std::size_t w = 0;
    explicit DelayLine(std::size_t len = 1) : buf(std::max<std::size_t>(len, 2), 0.0f) {}
    void push(float v)
    {
        buf[w] = v;
        w = (w + 1) % buf.size();
    }
    // `d` frames ago (1 = the last pushed).
    [[nodiscard]] float read(double d) const
    {
        d = std::clamp(d, 1.0, static_cast<double>(buf.size() - 1));
        const double pos = static_cast<double>(w) - d + static_cast<double>(buf.size());
        const auto i = static_cast<std::size_t>(pos);
        const double fr = pos - static_cast<double>(i);
        const float a = buf[i % buf.size()];
        const float b = buf[(i + 1) % buf.size()];
        return static_cast<float>(a + (b - a) * fr);
    }
};

double lfo(int shape, double phase) // phase in cycles; returns -1..1
{
    phase -= std::floor(phase);
    switch (shape) {
    case 1: return 1.0 - 4.0 * std::abs(phase - 0.5);        // triangle
    case 2: return phase < 0.5 ? 1.0 : -1.0;                   // square
    case 3: return 2.0 * phase - 1.0;                          // sawtooth
    default: return std::sin(kTwoPi * phase);                  // sine
    }
}

SoundBuffer withTail(const SoundBuffer& in, const FxParams& p, double tailSeconds)
{
    SoundBuffer out = in;
    if (p.count("tail") && p.at("tail") >= 0.5) out.resize(in.frames() + static_cast<std::size_t>(tailSeconds * in.rate));
    return out;
}


// ---- WSOLA time stretch ---------------------------------------------------------------------------------

// The same sound `1 / tempo` times as long, pitch unchanged: 40 ms windows overlap-added at half a window
// apart, each taken from within 15 ms of where it should come from, at the spot that best continues the last.
SoundBuffer stretch(const SoundBuffer& in, double tempo)
{
    const std::size_t ch = channelsOf(in);
    const std::size_t n = in.frames();
    if (n == 0 || std::abs(tempo - 1.0) < 1e-6) return in;
    const auto N = static_cast<std::size_t>((std::max)(64, static_cast<int>(in.rate * 0.04)) & ~1);
    const std::size_t Hs = N / 2;
    const double Ha = static_cast<double>(Hs) * tempo;
    const auto S = static_cast<std::ptrdiff_t>(in.rate * 0.015);
    const auto outLen = static_cast<std::size_t>(std::llround(static_cast<double>(n) / tempo));

    // A mono copy, padded with silence past the end, for matching.
    std::vector<float> mono(n + 2 * N, 0.0f);
    for (std::size_t f = 0; f < n; ++f) {
        float s = 0;
        for (std::size_t c = 0; c < ch; ++c) s += in.samples[f * ch + c];
        mono[f] = s;
    }
    auto sample = [&](std::size_t f, std::size_t c) { return f < n ? in.samples[f * ch + c] : 0.0f; };

    std::vector<float> window(N);
    for (std::size_t i = 0; i < N; ++i) window[i] = static_cast<float>(0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(N))); // periodic Hann: sums to 1 at N/2

    SoundBuffer out(in.rate, in.channels, outLen + N);
    std::size_t prev = 0;
    const auto maxPos = static_cast<std::ptrdiff_t>(n);
    for (std::size_t k = 0; k * Hs < outLen; ++k) {
        std::size_t pos = 0;
        if (k > 0) {
            const auto nominal = static_cast<std::ptrdiff_t>(std::llround(static_cast<double>(k) * Ha));
            const std::size_t target = prev + Hs; // where the last window's sound would naturally go on
            const std::ptrdiff_t lo = std::max<std::ptrdiff_t>(0, nominal - S);
            const std::ptrdiff_t hi = (std::min)(maxPos, nominal + S);
            // Coarse search every 4th offset on every 4th sample, then fine around the best.
            auto score = [&](std::ptrdiff_t cand, std::size_t stride) {
                double s = 0;
                for (std::size_t i = 0; i < Hs; i += stride) s += static_cast<double>(mono[target + i]) * mono[static_cast<std::size_t>(cand) + i];
                return s;
            };
            std::ptrdiff_t best = std::clamp(nominal, lo, (std::max)(lo, hi));
            double bestScore = -1e300;
            for (std::ptrdiff_t c = lo; c <= hi; c += 4) {
                const double s = score(c, 4);
                if (s > bestScore) { bestScore = s; best = c; }
            }
            const std::ptrdiff_t flo = (std::max)(lo, best - 3), fhi = (std::min)(hi, best + 3);
            bestScore = -1e300;
            for (std::ptrdiff_t c = flo; c <= fhi; ++c) {
                const double s = score(c, 1);
                if (s > bestScore) { bestScore = s; best = c; }
            }
            pos = static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, best));
        }
        const std::size_t o = k * Hs;
        for (std::size_t i = 0; i < N && o + i < out.frames(); ++i) {
            float* d = out.frame(o + i);
            for (std::size_t c = 0; c < ch; ++c) d[c] += window[i] * sample(pos + i, c);
        }
        prev = pos;
    }
    // The first half-window had no window before it to overlap: bring it back to full level.
    for (std::size_t i = 0; i < Hs && i < out.frames(); ++i) {
        float* d = out.frame(i);
        const float w = window[i];
        for (std::size_t c = 0; c < ch; ++c) d[c] = w > 1e-3f ? d[c] / w : sample(i, c);
    }
    out.resize(outLen);
    return out;
}

// ---- Reverb ---------------------------------------------------------------------------------------------

struct Comb {
    std::vector<float> buf;
    std::size_t i = 0;
    float store = 0;
    float process(float in, float feedback, float damp)
    {
        const float out = buf[i];
        store = out * (1 - damp) + store * damp;
        buf[i] = in + store * feedback;
        if (++i >= buf.size()) i = 0;
        return out;
    }
};

struct AllPass {
    std::vector<float> buf;
    std::size_t i = 0;
    float process(float in)
    {
        const float b = buf[i];
        const float out = b - in;
        buf[i] = in + b * 0.5f;
        if (++i >= buf.size()) i = 0;
        return out;
    }
};

SoundBuffer reverb(const SoundBuffer& in, const FxParams& p)
{
    const std::size_t ch = channelsOf(in);
    const double size = p.at("room") / 100.0;
    const double damp = p.at("damping") / 100.0;
    const double wet = dbToGain(p.at("wet"));
    const double dry = dbToGain(p.at("dry"));
    const double width = p.at("width") / 100.0;
    const auto pre = static_cast<std::size_t>(p.at("predelay") / 1000.0 * in.rate);
    SoundBuffer out = withTail(in, p, 1.0 + size * 5.0 + p.at("predelay") / 1000.0);
    const double scale = in.rate / 44100.0;
    static constexpr int combLen[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static constexpr int apLen[4] = {556, 441, 341, 225};
    constexpr int spread = 23;
    const auto feedback = static_cast<float>(size * 0.28 + 0.7);
    const auto damping = static_cast<float>(damp * 0.4);
    // Two reverb "sides" (left, right); mono sound uses the left one, more channels alternate.
    std::vector<std::vector<Comb>> combs(2, std::vector<Comb>(8));
    std::vector<std::vector<AllPass>> aps(2, std::vector<AllPass>(4));
    for (int s = 0; s < 2; ++s) {
        for (int k = 0; k < 8; ++k) combs[static_cast<std::size_t>(s)][static_cast<std::size_t>(k)].buf.assign(static_cast<std::size_t>((combLen[k] + s * spread) * scale) + 1, 0.0f);
        for (int k = 0; k < 4; ++k) aps[static_cast<std::size_t>(s)][static_cast<std::size_t>(k)].buf.assign(static_cast<std::size_t>((apLen[k] + s * spread) * scale) + 1, 0.0f);
    }
    DelayLine preLine(pre + 2);
    const double wet1 = wet * (width / 2 + 0.5), wet2 = wet * ((1 - width) / 2);
    const std::size_t n = out.frames();
    for (std::size_t f = 0; f < n; ++f) {
        float* fr = out.frame(f);
        float mono = 0;
        for (std::size_t c = 0; c < ch; ++c) mono += fr[c];
        mono = mono / static_cast<float>(ch) * 0.015f * 2; // Freeverb's fixed input gain, both inputs summed
        preLine.push(mono);
        const float x = pre > 0 ? preLine.read(static_cast<double>(pre)) : mono;
        float side[2] = {0, 0};
        for (std::size_t s = 0; s < 2; ++s) {
            float acc = 0;
            for (auto& cb : combs[s]) acc += cb.process(x, feedback, damping);
            for (auto& ap : aps[s]) acc = ap.process(acc);
            side[s] = acc * 3.0f; // Freeverb's wet scale
        }
        for (std::size_t c = 0; c < ch; ++c) {
            const float a = side[c % 2], b = side[(c + 1) % 2];
            const float r = ch == 1 ? (a + b) * 0.5f * static_cast<float>(wet) : static_cast<float>(a * wet1 + b * wet2);
            fr[c] = static_cast<float>(fr[c] * dry) + r;
        }
    }
    return out;
}

// ---- Registry -------------------------------------------------------------------------------------------

struct Entry {
    FxInfo info;
    FxFunc fn;
};

std::vector<Entry>& entries();

FxParam num(std::string id, std::string name, std::string unit, double min, double max, double value, double step = 0, bool log = false)
{
    FxParam p;
    p.id = std::move(id);
    p.name = std::move(name);
    p.unit = std::move(unit);
    p.min = min;
    p.max = max;
    p.value = value;
    p.step = step;
    p.log = log;
    return p;
}

FxParam choice(std::string id, std::string name, std::vector<std::string> options, int value = 0)
{
    FxParam p;
    p.id = std::move(id);
    p.name = std::move(name);
    p.min = 0;
    p.max = static_cast<double>(options.size() - 1);
    p.value = value;
    p.step = 1;
    p.choices = std::move(options);
    return p;
}

const FxParam tailParam = choice("tail", "At the end", {"Cut off", "Let it ring (longer)"});
const FxParam mixParam = num("mix", "Mix", "%", 0, 100, 50, 1);

FxParam freq(std::string id, std::string name, double min, double max, double value) { return num(std::move(id), std::move(name), "Hz", min, max, value, 0, true); }

void addBuiltIn(std::vector<Entry>& e, FxInfo info, FxFunc fn) { e.push_back({std::move(info), std::move(fn)}); }

// Generators fill this many seconds: the parameter, or the selection they replace when it is longer than 0.
std::size_t genFrames(const SoundBuffer& in, const FxParams& p)
{
    const double s = p.count("seconds") ? p.at("seconds") : 1.0;
    return static_cast<std::size_t>((std::max)(0.0, s) * in.rate);
}

double oscillator(int wave, double phase)
{
    phase -= std::floor(phase);
    switch (wave) {
    case 1: return phase < 0.5 ? 1.0 : -1.0;
    case 2: return 2.0 * phase - 1.0;
    case 3: return 1.0 - 4.0 * std::abs(phase - 0.5);
    default: return std::sin(kTwoPi * phase);
    }
}

void registerVolume(std::vector<Entry>& e)
{
    addBuiltIn(e, {"amplify", "Amplify", "Volume", "Louder or quieter by a fixed amount", {num("gain", "Gain", "dB", -48, 48, 6, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const auto g = static_cast<float>(dbToGain(p.at("gain")));
                   for (float& v : out.samples) v *= g;
                   return out;
               });
    addBuiltIn(e, {"normalize", "Normalize", "Volume", "Raises or lowers the loudest peak to a level",
                   {num("peak", "Peak level", "dB", -24, 0, -1, 0.1), choice("dc", "DC offset", {"Leave", "Remove"}, 1),
                    choice("each", "Channels", {"Together (keeps the balance)", "Each on its own"})}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   if (n == 0) return out;
                   if (p.at("dc") >= 0.5) {
                       for (std::size_t c = 0; c < ch; ++c) {
                           double sum = 0;
                           for (std::size_t f = 0; f < n; ++f) sum += out.samples[f * ch + c];
                           const auto mean = static_cast<float>(sum / static_cast<double>(n));
                           for (std::size_t f = 0; f < n; ++f) out.samples[f * ch + c] -= mean;
                       }
                   }
                   const double target = dbToGain(p.at("peak"));
                   std::vector<float> peaks(ch, 0.0f);
                   for (std::size_t f = 0; f < n; ++f)
                       for (std::size_t c = 0; c < ch; ++c) peaks[c] = (std::max)(peaks[c], std::abs(out.samples[f * ch + c]));
                   const float all = *std::max_element(peaks.begin(), peaks.end());
                   for (std::size_t c = 0; c < ch; ++c) {
                       const float pk = p.at("each") >= 0.5 ? peaks[c] : all;
                       if (pk <= 1e-9f) continue;
                       const auto g = static_cast<float>(target / pk);
                       for (std::size_t f = 0; f < n; ++f) out.samples[f * ch + c] *= g;
                   }
                   return out;
               });
    addBuiltIn(e, {"loudness", "Loudness normalize", "Volume", "Sets the integrated loudness (EBU R128), as streaming services measure it",
                   {num("lufs", "Target", "LUFS", -36, -5, -16, 0.5), num("ceiling", "Peak ceiling", "dB", -6, 0, -1, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   LoudnessMeter meter(in.rate, in.channels);
                   meter.add(in.samples.data(), in.frames());
                   const double now = meter.integrated();
                   if (!std::isfinite(now)) return out;
                   const auto g = static_cast<float>(dbToGain(p.at("lufs") - now));
                   for (float& v : out.samples) v *= g;
                   Limiter lim(in.rate, in.channels, static_cast<float>(dbToGain(p.at("ceiling"))));
                   lim.process(out.samples.data(), out.frames());
                   return out;
               });
    addBuiltIn(e, {"fadein", "Fade in", "Volume", "From silence up to full over the selection",
                   {choice("curve", "Curve", {"Linear", "Equal power", "Exponential (smooth start)", "Logarithmic (fast start)"}, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const int curve = static_cast<int>(p.at("curve"));
                   for (std::size_t f = 0; f < n; ++f) {
                       const double t = n > 1 ? static_cast<double>(f) / static_cast<double>(n - 1) : 1.0;
                       const double g = curve == 1 ? std::sin(t * kPi / 2) : curve == 2 ? t * t * t : curve == 3 ? std::sqrt(t) : t;
                       for (std::size_t c = 0; c < ch; ++c) out.samples[f * ch + c] *= static_cast<float>(g);
                   }
                   return out;
               });
    addBuiltIn(e, {"fadeout", "Fade out", "Volume", "From full down to silence over the selection",
                   {choice("curve", "Curve", {"Linear", "Equal power", "Exponential (smooth end)", "Logarithmic (fast drop)"}, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const int curve = static_cast<int>(p.at("curve"));
                   for (std::size_t f = 0; f < n; ++f) {
                       const double t = n > 1 ? 1.0 - static_cast<double>(f) / static_cast<double>(n - 1) : 0.0;
                       const double g = curve == 1 ? std::sin(t * kPi / 2) : curve == 2 ? t * t * t : curve == 3 ? std::sqrt(t) : t;
                       for (std::size_t c = 0; c < ch; ++c) out.samples[f * ch + c] *= static_cast<float>(g);
                   }
                   return out;
               });
    addBuiltIn(e, {"compressor", "Compressor", "Volume", "Evens out the volume: turns down what goes over the threshold",
                   {num("threshold", "Threshold", "dB", -60, 0, -18, 0.5), num("ratio", "Ratio", ":1", 1, 20, 4, 0.1),
                    num("attack", "Attack", "ms", 0.1, 200, 10, 0.1), num("release", "Release", "ms", 5, 2000, 120, 1),
                    num("knee", "Knee", "dB", 0, 24, 6, 0.5), num("makeup", "Make-up gain", "dB", -12, 30, 0, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double thr = p.at("threshold"), ratio = (std::max)(1.0, p.at("ratio")), knee = p.at("knee");
                   const double att = std::exp(-1.0 / (p.at("attack") / 1000.0 * in.rate));
                   const double rel = std::exp(-1.0 / (p.at("release") / 1000.0 * in.rate));
                   const double makeup = p.at("makeup");
                   double env = 0; // gain reduction, dB (positive)
                   for (std::size_t f = 0; f < n; ++f) {
                       float* fr = out.frame(f);
                       float pk = 0;
                       for (std::size_t c = 0; c < ch; ++c) pk = (std::max)(pk, std::abs(fr[c]));
                       const double lvl = gainToDb(pk);
                       const double over = lvl - thr;
                       double want = 0;
                       if (2 * over > knee) want = over - over / ratio;
                       else if (knee > 0 && 2 * std::abs(over) <= knee) want = (1 / ratio - 1) * -(over + knee / 2) * (over + knee / 2) / (2 * knee);
                       env = want > env ? att * env + (1 - att) * want : rel * env + (1 - rel) * want;
                       const auto g = static_cast<float>(dbToGain(makeup - env));
                       for (std::size_t c = 0; c < ch; ++c) fr[c] *= g;
                   }
                   return out;
               });
    addBuiltIn(e, {"limiter", "Limiter", "Volume", "Keeps peaks under a ceiling without clipping",
                   {num("ceiling", "Ceiling", "dB", -24, 0, -1, 0.1), num("input", "Input gain", "dB", 0, 24, 0, 0.1),
                    num("release", "Release", "ms", 10, 1000, 80, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const auto g = static_cast<float>(dbToGain(p.at("input")));
                   for (float& v : out.samples) v *= g;
                   Limiter lim(in.rate, in.channels, static_cast<float>(dbToGain(p.at("ceiling"))), p.at("release") / 1000.0);
                   lim.process(out.samples.data(), out.frames());
                   return out;
               });
    addBuiltIn(e, {"gate", "Noise gate", "Volume", "Silences the quiet parts between words or notes",
                   {num("threshold", "Threshold", "dB", -80, 0, -45, 0.5), num("reduction", "Reduction", "dB", -100, 0, -60, 1),
                    num("attack", "Attack", "ms", 0.1, 100, 2, 0.1), num("hold", "Hold", "ms", 0, 1000, 60, 1),
                    num("release", "Release", "ms", 5, 2000, 150, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double thr = dbToGain(p.at("threshold"));
                   const double floorG = dbToGain(p.at("reduction"));
                   const double att = 1.0 - std::exp(-1.0 / (p.at("attack") / 1000.0 * in.rate));
                   const double rel = 1.0 - std::exp(-1.0 / (p.at("release") / 1000.0 * in.rate));
                   const auto hold = static_cast<std::size_t>(p.at("hold") / 1000.0 * in.rate);
                   // Looks a little ahead (the attack time) so a word's start is not chopped.
                   const auto ahead = static_cast<std::size_t>(p.at("attack") / 1000.0 * in.rate);
                   std::vector<float> lvl(n);
                   for (std::size_t f = 0; f < n; ++f) {
                       float pk = 0;
                       for (std::size_t c = 0; c < ch; ++c) pk = (std::max)(pk, std::abs(out.samples[f * ch + c]));
                       lvl[f] = pk;
                   }
                   double g = floorG;
                   std::size_t open = 0;
                   for (std::size_t f = 0; f < n; ++f) {
                       const float l = lvl[(std::min)(n - 1, f + ahead)];
                       if (l >= thr) open = hold + 1;
                       const double want = open > 0 ? 1.0 : floorG;
                       if (open > 0) --open;
                       g += (want - g) * (want > g ? att : rel);
                       for (std::size_t c = 0; c < ch; ++c) out.samples[f * ch + c] *= static_cast<float>(g);
                   }
                   return out;
               });
    addBuiltIn(e, {"invert", "Invert", "Volume", "Flips the waveform upside down (polarity)", {}}, [](const SoundBuffer& in, const FxParams&) {
        SoundBuffer out = in;
        for (float& v : out.samples) v = -v;
        return out;
    });
}

void registerTime(std::vector<Entry>& e)
{
    addBuiltIn(e, {"reverse", "Reverse", "Time and pitch", "Plays the selection backwards", {}}, [](const SoundBuffer& in, const FxParams&) {
        SoundBuffer out = in;
        const std::size_t ch = channelsOf(out), n = out.frames();
        for (std::size_t a = 0, b = n; a + 1 < b; ++a, --b) std::swap_ranges(out.frame(a), out.frame(a) + ch, out.frame(b - 1));
        return out;
    });
    addBuiltIn(e, {"speed", "Change speed", "Time and pitch", "Faster and higher, or slower and lower, like a tape",
                   {num("percent", "Speed", "%", 25, 400, 100, 1)}, false, true},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer tmp = in;
                   const double s = std::clamp(p.at("percent") / 100.0, 0.05, 20.0);
                   tmp.rate = static_cast<int>(std::lround(in.rate * s));
                   return resample(tmp, in.rate);
               });
    addBuiltIn(e, {"tempo", "Change tempo", "Time and pitch", "Faster or slower without changing the pitch",
                   {num("percent", "Tempo", "%", 25, 400, 100, 1)}, false, true},
               [](const SoundBuffer& in, const FxParams& p) { return stretch(in, std::clamp(p.at("percent") / 100.0, 0.05, 20.0)); });
    addBuiltIn(e, {"pitch", "Change pitch", "Time and pitch", "Higher or lower without changing the length",
                   {num("semitones", "Pitch", "semitones", -24, 24, 0, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   const double ratio = std::pow(2.0, p.at("semitones") / 12.0);
                   SoundBuffer longer = stretch(in, 1.0 / ratio);
                   longer.rate = static_cast<int>(std::lround(in.rate * ratio));
                   SoundBuffer out = resample(longer, in.rate);
                   out.resize(in.frames());
                   return out;
               });
    addBuiltIn(e, {"truncate", "Shorten silences", "Time and pitch", "Trims long pauses down to a set length",
                   {num("threshold", "Silence under", "dB", -80, -10, -45, 0.5), num("longer", "Pauses longer than", "s", 0.1, 10, 0.75, 0.05),
                    num("keep", "Shorten to", "s", 0, 5, 0.4, 0.05)}, false, true},
               [](const SoundBuffer& in, const FxParams& p) {
                   const std::size_t ch = channelsOf(in), n = in.frames();
                   const double thr = dbToGain(p.at("threshold"));
                   const auto minRun = static_cast<std::size_t>(p.at("longer") * in.rate);
                   const auto keep = static_cast<std::size_t>((std::min)(p.at("keep"), p.at("longer")) * in.rate);
                   SoundBuffer out(in.rate, in.channels);
                   out.samples.reserve(in.samples.size());
                   std::size_t f = 0;
                   auto quiet = [&](std::size_t i) {
                       for (std::size_t c = 0; c < ch; ++c)
                           if (std::abs(in.samples[i * ch + c]) > thr) return false;
                       return true;
                   };
                   while (f < n) {
                       if (!quiet(f)) {
                           out.samples.insert(out.samples.end(), in.frame(f), in.frame(f) + ch);
                           ++f;
                           continue;
                       }
                       std::size_t g = f;
                       while (g < n && quiet(g)) ++g;
                       const std::size_t run = g - f;
                       if (run > minRun) {
                           // Keep half the pause at each end so words keep their breath.
                           const std::size_t a = keep / 2, b = keep - a;
                           out.samples.insert(out.samples.end(), in.frame(f), in.frame(f + a));
                           out.samples.insert(out.samples.end(), in.frame(g - b), in.frame(g - b) + b * ch);
                       } else {
                           out.samples.insert(out.samples.end(), in.frame(f), in.frame(f) + run * ch);
                       }
                       f = g;
                   }
                   return out;
               });
}

void registerSpace(std::vector<Entry>& e)
{
    addBuiltIn(e, {"echo", "Echo", "Delay and space", "Repeats that die away",
                   {num("delay", "Delay", "ms", 10, 3000, 350, 1), num("decay", "Each repeat", "%", 0, 95, 50, 1), mixParam, tailParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   const double decay = p.at("decay") / 100.0;
                   const double repeats = decay > 0.01 ? std::log(0.001) / std::log(decay) : 1;
                   SoundBuffer out = withTail(in, p, p.at("delay") / 1000.0 * (std::min)(repeats, 40.0));
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const auto d = std::max<std::size_t>(1, static_cast<std::size_t>(p.at("delay") / 1000.0 * in.rate));
                   const auto mix = static_cast<float>(p.at("mix") / 100.0);
                   // Each repeat is the one before it, `decay` quieter: wet[f] = decay * (dry[f - d] + wet[f - d]).
                   std::vector<float> wet(n * ch, 0.0f);
                   for (std::size_t f = d; f < n; ++f)
                       for (std::size_t c = 0; c < ch; ++c)
                           wet[f * ch + c] = static_cast<float>(decay * (out.samples[(f - d) * ch + c] + wet[(f - d) * ch + c]));
                   for (std::size_t i = 0; i < n * ch; ++i) out.samples[i] += wet[i] * mix * 2.0f;
                   return out;
               });
    addBuiltIn(e, {"delay", "Delay", "Delay and space", "A tempo delay with feedback, tone and ping-pong",
                   {num("time", "Time", "ms", 1, 2000, 375, 1), num("bpm", "Or sync to tempo (0: off)", "BPM", 0, 300, 0, 1),
                    choice("note", "Note (when synced)", {"1/4", "1/8", "1/8 dotted", "1/16", "1/4 triplet", "1/2"}, 1),
                    num("feedback", "Feedback", "%", 0, 95, 40, 1), freq("tone", "Tone (repeats darker below)", 500, 20000, 6000),
                    choice("pingpong", "Stereo", {"Same on both", "Ping-pong"}, 1), mixParam, tailParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   double ms = p.at("time");
                   if (p.at("bpm") > 0) {
                       static constexpr double beats[] = {1.0, 0.5, 0.75, 0.25, 2.0 / 3.0, 2.0};
                       ms = 60000.0 / p.at("bpm") * beats[std::clamp(static_cast<int>(p.at("note")), 0, 5)];
                   }
                   const double fb = p.at("feedback") / 100.0;
                   const double repeats = fb > 0.01 ? std::log(0.001) / std::log(fb) : 1;
                   SoundBuffer out = withTail(in, p, ms / 1000.0 * (std::min)(repeats + 1, 40.0));
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const auto d = std::max<std::size_t>(1, static_cast<std::size_t>(ms / 1000.0 * in.rate));
                   const bool pp = p.at("pingpong") >= 0.5 && ch >= 2;
                   const auto mix = static_cast<float>(p.at("mix") / 100.0);
                   const Biquad tone = Biquad::make(Biquad::Kind::LowPass, in.rate, p.at("tone"), 0.707);
                   std::vector<DelayLine> lines(ch, DelayLine(d + 2));
                   std::vector<BiquadState> st(ch);
                   std::vector<float> taps(ch);
                   for (std::size_t f = 0; f < n; ++f) {
                       float* fr = out.frame(f);
                       for (std::size_t c = 0; c < ch; ++c) taps[c] = lines[c].read(static_cast<double>(d));
                       for (std::size_t c = 0; c < ch; ++c) {
                           // Ping-pong: the left feeds the right and back, the input enters on the left (mono sum).
                           const std::size_t from = pp ? (c + ch - 1) % ch : c;
                           float input = fr[c];
                           if (pp) {
                               input = 0;
                               if (c == 0)
                                   for (std::size_t k = 0; k < ch; ++k) input += fr[k] / static_cast<float>(ch);
                           }
                           const auto fbk = static_cast<float>(st[c].run(tone, taps[from] * fb));
                           lines[c].push(input + fbk);
                       }
                       for (std::size_t c = 0; c < ch; ++c) fr[c] = fr[c] * (1 - mix * 0.5f) + taps[c] * mix;
                   }
                   return out;
               });
    addBuiltIn(e, {"reverb", "Reverb", "Delay and space", "The sound of a room, from a booth to a hall",
                   {num("room", "Room size", "%", 0, 100, 60, 1), num("damping", "Damping", "%", 0, 100, 50, 1),
                    num("predelay", "Pre-delay", "ms", 0, 200, 20, 1), num("wet", "Reverb level", "dB", -40, 6, -8, 0.5),
                    num("dry", "Original level", "dB", -60, 0, 0, 0.5), num("width", "Stereo width", "%", 0, 100, 100, 1), tailParam}},
               reverb);
}

// Chorus, flanger, vibrato: the sound through a delay whose length sways.
SoundBuffer modulatedDelay(const SoundBuffer& in, double baseMs, double depthMs, double rateHz, double feedback, double mix,
                           int voices, bool vibrato)
{
    SoundBuffer out = in;
    const std::size_t ch = channelsOf(out), n = out.frames();
    const double sr = in.rate;
    const auto maxD = static_cast<std::size_t>((baseMs + depthMs) / 1000.0 * sr) + 4;
    std::vector<DelayLine> lines(ch, DelayLine(maxD + 2));
    std::vector<float> last(ch, 0.0f);
    for (std::size_t f = 0; f < n; ++f) {
        float* fr = out.frame(f);
        for (std::size_t c = 0; c < ch; ++c) {
            lines[c].push(fr[c] + static_cast<float>(last[c] * feedback));
            double wet = 0;
            for (int v = 0; v < voices; ++v) {
                // Each voice and each channel a little apart in phase, for width.
                const double phase = rateHz * static_cast<double>(f) / sr + static_cast<double>(v) / voices + static_cast<double>(c) * 0.25;
                const double d = (baseMs + depthMs * 0.5 * (1 + std::sin(kTwoPi * phase))) / 1000.0 * sr;
                wet += lines[c].read((std::max)(1.0, d));
            }
            wet /= voices;
            last[c] = static_cast<float>(wet);
            fr[c] = vibrato ? static_cast<float>(wet) : static_cast<float>(fr[c] * (1 - mix * 0.5) + wet * mix);
        }
    }
    return out;
}

void registerModulation(std::vector<Entry>& e)
{
    addBuiltIn(e, {"chorus", "Chorus", "Modulation", "Thickens a voice or instrument into several",
                   {num("rate", "Rate", "Hz", 0.05, 5, 0.8, 0.01), num("depth", "Depth", "ms", 0.5, 20, 6, 0.1),
                    num("delay", "Delay", "ms", 5, 40, 18, 0.5), num("voices", "Voices", "", 1, 6, 3, 1), mixParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   return modulatedDelay(in, p.at("delay"), p.at("depth"), p.at("rate"), 0, p.at("mix") / 100.0, static_cast<int>(p.at("voices")), false);
               });
    addBuiltIn(e, {"flanger", "Flanger", "Modulation", "The sweeping jet sound of two tapes rubbing",
                   {num("rate", "Rate", "Hz", 0.02, 5, 0.25, 0.01), num("depth", "Depth", "ms", 0.1, 10, 3, 0.1),
                    num("delay", "Delay", "ms", 0.1, 10, 1, 0.1), num("feedback", "Feedback", "%", -95, 95, 60, 1), mixParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   return modulatedDelay(in, p.at("delay"), p.at("depth"), p.at("rate"), p.at("feedback") / 100.0, p.at("mix") / 100.0, 1, false);
               });
    addBuiltIn(e, {"vibrato", "Vibrato", "Modulation", "The pitch wobbles up and down",
                   {num("rate", "Rate", "Hz", 0.5, 14, 5.5, 0.1), num("depth", "Depth", "ms", 0.1, 5, 1.5, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   return modulatedDelay(in, 1.0, p.at("depth"), p.at("rate"), 0, 1, 1, true);
               });
    addBuiltIn(e, {"phaser", "Phaser", "Modulation", "Notches sweeping through the sound",
                   {num("rate", "Rate", "Hz", 0.02, 8, 0.4, 0.01), num("stages", "Stages", "", 2, 12, 6, 2),
                    freq("low", "Sweep from", 50, 2000, 200), freq("high", "Sweep to", 500, 16000, 3000),
                    num("feedback", "Feedback", "%", -95, 95, 50, 1), mixParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const int stages = std::clamp(static_cast<int>(p.at("stages")), 1, 24);
                   const double lo = p.at("low"), hi = (std::max)(p.at("high"), lo + 1);
                   const double fb = p.at("feedback") / 100.0, mix = p.at("mix") / 100.0;
                   std::vector<double> z(ch * static_cast<std::size_t>(stages), 0.0);
                   std::vector<double> last(ch, 0.0);
                   for (std::size_t f = 0; f < n; ++f) {
                       float* fr = out.frame(f);
                       for (std::size_t c = 0; c < ch; ++c) {
                           const double ph = p.at("rate") * static_cast<double>(f) / in.rate + static_cast<double>(c) * 0.25;
                           const double fc = lo * std::pow(hi / lo, 0.5 * (1 + std::sin(kTwoPi * ph)));
                           const double t = std::tan(kPi * fc / in.rate);
                           const double a = (t - 1) / (t + 1);
                           double x = fr[c] + last[c] * fb;
                           for (int s = 0; s < stages; ++s) {
                               double& zz = z[c * static_cast<std::size_t>(stages) + static_cast<std::size_t>(s)];
                               const double y = a * x + zz;
                               zz = x - a * y;
                               x = y;
                           }
                           last[c] = x;
                           fr[c] = static_cast<float>(fr[c] * (1 - mix * 0.5) + x * mix);
                       }
                   }
                   return out;
               });
    addBuiltIn(e, {"tremolo", "Tremolo", "Modulation", "The volume pulses",
                   {num("rate", "Rate", "Hz", 0.1, 20, 5, 0.1), num("depth", "Depth", "%", 0, 100, 60, 1),
                    choice("shape", "Shape", {"Sine", "Triangle", "Square", "Sawtooth"})}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double depth = p.at("depth") / 100.0;
                   const int shape = static_cast<int>(p.at("shape"));
                   for (std::size_t f = 0; f < n; ++f) {
                       const double m = 0.5 * (1 + lfo(shape, p.at("rate") * static_cast<double>(f) / in.rate));
                       const auto g = static_cast<float>(1 - depth * (1 - m));
                       for (std::size_t c = 0; c < ch; ++c) out.samples[f * ch + c] *= g;
                   }
                   return out;
               });
    addBuiltIn(e, {"autopan", "Auto-pan", "Modulation", "The sound moves from side to side",
                   {num("rate", "Rate", "Hz", 0.05, 10, 0.5, 0.05), num("depth", "Depth", "%", 0, 100, 80, 1),
                    choice("shape", "Shape", {"Sine", "Triangle", "Square", "Sawtooth"})}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in.channels == 1 ? convertChannels(in, 2) : in;
                   const std::size_t n = out.frames();
                   const double depth = p.at("depth") / 100.0;
                   const int shape = static_cast<int>(p.at("shape"));
                   for (std::size_t f = 0; f < n; ++f) {
                       const double pan = depth * lfo(shape, p.at("rate") * static_cast<double>(f) / in.rate); // -1 left .. 1 right
                       const double angle = (pan + 1) * kPi / 4;
                       const auto l = static_cast<float>(std::cos(angle) * std::numbers::sqrt2);
                       const auto r = static_cast<float>(std::sin(angle) * std::numbers::sqrt2);
                       float* fr = out.frame(f);
                       fr[0] *= l;
                       fr[1] *= r;
                   }
                   return in.channels == 1 ? convertChannels(out, 1) : out;
               });
    addBuiltIn(e, {"wahwah", "Wah-wah", "Modulation", "A resonant filter sweeping up and down",
                   {num("rate", "Rate", "Hz", 0.1, 10, 1.5, 0.1), freq("low", "From", 100, 1500, 350), freq("high", "To", 500, 5000, 2200),
                    num("q", "Resonance", "Q", 0.5, 20, 4, 0.1), mixParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double lo = p.at("low"), hi = (std::max)(p.at("high"), lo + 1), mix = p.at("mix") / 100.0;
                   std::vector<BiquadState> st(ch);
                   Biquad bp;
                   for (std::size_t f = 0; f < n; ++f) {
                       if (f % 32 == 0) { // the filter moves every 32 frames: smooth enough, much cheaper
                           const double m = 0.5 * (1 + std::sin(kTwoPi * p.at("rate") * static_cast<double>(f) / in.rate));
                           bp = Biquad::make(Biquad::Kind::BandPass, in.rate, lo * std::pow(hi / lo, m), p.at("q"));
                       }
                       float* fr = out.frame(f);
                       for (std::size_t c = 0; c < ch; ++c) {
                           const double w = st[c].run(bp, fr[c]) * std::sqrt(p.at("q"));
                           fr[c] = static_cast<float>(fr[c] * (1 - mix) + w * mix);
                       }
                   }
                   return out;
               });
}

void registerFilters(std::vector<Entry>& e)
{
    using K = Biquad::Kind;
    const std::vector<std::string> slopes{"12 dB/octave", "24 dB/octave", "36 dB/octave", "48 dB/octave"};
    addBuiltIn(e, {"lowpass", "Low-pass", "EQ and filters", "Keeps the lows, takes off the highs",
                   {freq("freq", "Cutoff", 20, 20000, 2000), choice("slope", "Slope", slopes, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   filterChain(out, butterworth(K::LowPass, in.rate, p.at("freq"), static_cast<int>(p.at("slope")) + 1));
                   return out;
               });
    addBuiltIn(e, {"highpass", "High-pass", "EQ and filters", "Takes off rumble and lows under the cutoff",
                   {freq("freq", "Cutoff", 10, 10000, 80), choice("slope", "Slope", slopes, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   filterChain(out, butterworth(K::HighPass, in.rate, p.at("freq"), static_cast<int>(p.at("slope")) + 1));
                   return out;
               });
    addBuiltIn(e, {"bandpass", "Band-pass", "EQ and filters", "Keeps only a band around a frequency",
                   {freq("freq", "Centre", 20, 20000, 1000), num("q", "Width (Q)", "", 0.1, 30, 1, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const Biquad b = Biquad::make(K::BandPass, in.rate, p.at("freq"), p.at("q"));
                   filterChain(out, {b, b});
                   return out;
               });
    addBuiltIn(e, {"notch", "Notch", "EQ and filters", "Cuts a narrow band (a whistle or a ring)",
                   {freq("freq", "Frequency", 20, 20000, 1000), num("q", "Narrowness (Q)", "", 0.5, 50, 10, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   filterChain(out, {Biquad::make(K::Notch, in.rate, p.at("freq"), p.at("q"))});
                   return out;
               });
    addBuiltIn(e, {"hum", "Hum removal", "EQ and filters", "Takes out mains hum and its harmonics",
                   {choice("mains", "Mains", {"50 Hz (Europe, Asia, Africa)", "60 Hz (Americas)"}, 1), num("harmonics", "Harmonics", "", 1, 10, 5, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const double base = p.at("mains") >= 0.5 ? 60 : 50;
                   std::vector<Biquad> chain;
                   for (int h = 1; h <= static_cast<int>(p.at("harmonics")); ++h) chain.push_back(Biquad::make(K::Notch, in.rate, base * h, 30));
                   filterChain(out, chain);
                   return out;
               });
    addBuiltIn(e, {"peak", "Parametric EQ band", "EQ and filters", "Boosts or cuts around one frequency",
                   {freq("freq", "Frequency", 20, 20000, 1000), num("gain", "Gain", "dB", -24, 24, 3, 0.1), num("q", "Width (Q)", "", 0.1, 20, 1, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   filterChain(out, {Biquad::make(K::Peak, in.rate, p.at("freq"), p.at("q"), p.at("gain"))});
                   return out;
               });
    addBuiltIn(e, {"basstreble", "Bass and treble", "EQ and filters", "Two tone controls, like a stereo's",
                   {num("bass", "Bass", "dB", -24, 24, 0, 0.1), num("treble", "Treble", "dB", -24, 24, 0, 0.1),
                    freq("bassfreq", "Bass below", 40, 500, 200), freq("treblefreq", "Treble above", 1000, 12000, 4000)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   filterChain(out, {Biquad::make(K::LowShelf, in.rate, p.at("bassfreq"), 0.707, p.at("bass")),
                                     Biquad::make(K::HighShelf, in.rate, p.at("treblefreq"), 0.707, p.at("treble"))});
                   return out;
               });
    {
        FxInfo info{"eq10", "10-band EQ", "EQ and filters", "A graphic equalizer, one slider an octave", {}};
        static constexpr double bands[10] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
        static const char* names[10] = {"31 Hz", "62 Hz", "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz", "8 kHz", "16 kHz"};
        for (int i = 0; i < 10; ++i) info.params.push_back(num("b" + std::to_string(i), names[i], "dB", -18, 18, 0, 0.1));
        addBuiltIn(e, std::move(info), [](const SoundBuffer& in, const FxParams& p) {
            SoundBuffer out = in;
            std::vector<Biquad> chain;
            for (int i = 0; i < 10; ++i) {
                const double g = p.at("b" + std::to_string(i));
                if (std::abs(g) < 0.01 || bands[i] >= in.rate * 0.48) continue;
                // An octave wide: Q of about 1.41.
                chain.push_back(Biquad::make(i == 0 ? K::LowShelf : i == 9 ? K::HighShelf : K::Peak, in.rate, bands[i], 1.41, g));
            }
            filterChain(out, chain);
            return out;
        });
    }
    addBuiltIn(e, {"telephone", "Telephone", "EQ and filters", "A narrow, crunchy phone-call or radio voice",
                   {freq("low", "Lowest", 100, 1000, 300), freq("high", "Highest", 1500, 8000, 3400), num("drive", "Crunch", "%", 0, 100, 30, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   std::vector<Biquad> chain = butterworth(K::HighPass, in.rate, p.at("low"), 2);
                   for (const Biquad& b : butterworth(K::LowPass, in.rate, p.at("high"), 2)) chain.push_back(b);
                   chain.push_back(Biquad::make(K::Peak, in.rate, 1500, 1.0, 6));
                   filterChain(out, chain);
                   const double drive = 1 + p.at("drive") / 10.0;
                   for (float& v : out.samples) v = static_cast<float>(std::tanh(v * drive) / std::tanh(drive) * 0.8);
                   return out;
               });
}

void registerCharacter(std::vector<Entry>& e)
{
    addBuiltIn(e, {"overdrive", "Overdrive", "Character", "Warm to fuzzy distortion",
                   {num("drive", "Drive", "dB", 0, 48, 18, 0.5), freq("tone", "Tone", 500, 16000, 5000), num("level", "Output", "dB", -24, 6, -6, 0.5), mixParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const double drive = dbToGain(p.at("drive")), level = dbToGain(p.at("level")), mix = p.at("mix") / 100.0;
                   SoundBuffer wet = in;
                   for (float& v : wet.samples) {
                       // Asymmetric soft clip: a touch of even harmonics, like a valve.
                       const double x = v * drive;
                       v = static_cast<float>((x >= 0 ? std::tanh(x) : std::tanh(x * 0.8) / 0.8) * level);
                   }
                   filterChain(wet, {Biquad::make(Biquad::Kind::LowPass, in.rate, p.at("tone"), 0.707)});
                   for (std::size_t i = 0; i < out.samples.size(); ++i) out.samples[i] = static_cast<float>(out.samples[i] * (1 - mix) + wet.samples[i] * mix);
                   return out;
               });
    addBuiltIn(e, {"bitcrush", "Bitcrusher", "Character", "Retro game sound: fewer bits and a lower sample rate",
                   {num("bits", "Bits", "", 1, 16, 8, 1), num("downsample", "Rate divider", "x", 1, 64, 4, 1), mixParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double levels = std::pow(2.0, p.at("bits") - 1);
                   const auto hold = static_cast<std::size_t>((std::max)(1.0, p.at("downsample")));
                   const double mix = p.at("mix") / 100.0;
                   std::vector<float> held(ch, 0.0f);
                   for (std::size_t f = 0; f < n; ++f) {
                       float* fr = out.frame(f);
                       for (std::size_t c = 0; c < ch; ++c) {
                           if (f % hold == 0) held[c] = static_cast<float>(std::round(fr[c] * levels) / levels);
                           fr[c] = static_cast<float>(fr[c] * (1 - mix) + held[c] * mix);
                       }
                   }
                   return out;
               });
    addBuiltIn(e, {"robot", "Robot voice", "Character", "A metallic, monotone voice (ring modulator)",
                   {freq("freq", "Carrier", 20, 2000, 110), mixParam}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double mix = p.at("mix") / 100.0;
                   for (std::size_t f = 0; f < n; ++f) {
                       const double m = std::sin(kTwoPi * p.at("freq") * static_cast<double>(f) / in.rate);
                       for (std::size_t c = 0; c < ch; ++c) {
                           float& v = out.samples[f * ch + c];
                           v = static_cast<float>(v * (1 - mix) + v * m * mix);
                       }
                   }
                   return out;
               });
}

void registerStereo(std::vector<Entry>& e)
{
    addBuiltIn(e, {"width", "Stereo width", "Stereo", "Narrower toward mono, or wider than the original",
                   {num("width", "Width", "%", 0, 200, 140, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   if (in.channels < 2) return out;
                   const std::size_t n = out.frames();
                   const auto w = static_cast<float>(p.at("width") / 100.0);
                   for (std::size_t f = 0; f < n; ++f) {
                       float* fr = out.frame(f);
                       const float mid = (fr[0] + fr[1]) * 0.5f, side = (fr[0] - fr[1]) * 0.5f * w;
                       fr[0] = mid + side;
                       fr[1] = mid - side;
                   }
                   return out;
               });
    addBuiltIn(e, {"pan", "Pan", "Stereo", "Moves the sound left or right (mono becomes stereo)",
                   {num("pan", "Pan", "%", -100, 100, 0, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in.channels == 1 ? convertChannels(in, 2) : in;
                   const std::size_t n = out.frames();
                   const double angle = (p.at("pan") / 100.0 + 1) * kPi / 4;
                   const auto l = static_cast<float>(std::cos(angle) * std::numbers::sqrt2);
                   const auto r = static_cast<float>(std::sin(angle) * std::numbers::sqrt2);
                   for (std::size_t f = 0; f < n; ++f) {
                       float* fr = out.frame(f);
                       fr[0] *= l;
                       fr[1] *= r;
                   }
                   return out;
               });
    addBuiltIn(e, {"swap", "Swap left and right", "Stereo", "Left becomes right and right becomes left", {}}, [](const SoundBuffer& in, const FxParams&) {
        SoundBuffer out = in;
        if (in.channels < 2) return out;
        for (std::size_t f = 0; f < out.frames(); ++f) std::swap(out.frame(f)[0], out.frame(f)[1]);
        return out;
    });
    addBuiltIn(e, {"mono", "Make mono", "Stereo", "The same sound on every channel",
                   {choice("from", "From", {"Both channels mixed", "Left only", "Right only"})}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const int from = static_cast<int>(p.at("from"));
                   for (std::size_t f = 0; f < n; ++f) {
                       float* fr = out.frame(f);
                       float v = 0;
                       if (from == 0) {
                           for (std::size_t c = 0; c < ch; ++c) v += fr[c];
                           v /= static_cast<float>(ch);
                       } else {
                           v = fr[(std::min)(ch - 1, static_cast<std::size_t>(from - 1))];
                       }
                       for (std::size_t c = 0; c < ch; ++c) fr[c] = v;
                   }
                   return out;
               });
}

void registerRepair(std::vector<Entry>& e)
{
    addBuiltIn(e, {"denoise", "Noise reduction", "Repair", "Takes out steady hiss, hum and fan noise; learns the noise from the quietest parts",
                   {num("strength", "Strength", "%", 0, 100, 60, 1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const std::size_t n = in.frames(), ch = channelsOf(in);
                   std::vector<float> profile = Denoiser::profile(in.samples.data(), n, in.channels);
                   if (profile.empty()) return out;
                   Denoiser d(in.channels, std::move(profile), p.at("strength") / 100.0);
                   const auto lat = static_cast<std::size_t>(Denoiser::kLatency);
                   const std::size_t head = (std::min)(n, lat);
                   d.prime(in.samples.data(), head);
                   // Feed what follows the primed part plus silence for the delay; keep the output from the start.
                   std::vector<float> input(in.samples.begin() + static_cast<std::ptrdiff_t>(head * ch), in.samples.end());
                   input.resize(input.size() + head * ch, 0.0f);
                   std::vector<float> outBuf(input.size());
                   d.process(input.data(), outBuf.data(), input.size() / ch);
                   std::copy(outBuf.begin(), outBuf.begin() + static_cast<std::ptrdiff_t>(n * ch), out.samples.begin());
                   return out;
               });
    addBuiltIn(e, {"dcoffset", "Remove DC offset", "Repair", "Centres a waveform that sits off zero", {}}, [](const SoundBuffer& in, const FxParams&) {
        SoundBuffer out = in;
        filterChain(out, {Biquad::make(Biquad::Kind::HighPass, in.rate, 5, 0.707)});
        return out;
    });
    addBuiltIn(e, {"declip", "Soft clip", "Repair", "Rounds off peaks that would clip, instead of squaring them",
                   {num("ceiling", "Ceiling", "dB", -12, 0, -0.5, 0.1)}},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out = in;
                   const double c = dbToGain(p.at("ceiling"));
                   for (float& v : out.samples) v = static_cast<float>(c * std::tanh(v / c));
                   return out;
               });
}

void registerGenerators(std::vector<Entry>& e)
{
    const FxParam seconds = num("seconds", "Length", "s", 0.01, 600, 1, 0.01);
    const FxParam level = num("level", "Level", "dB", -60, 0, -6, 0.5);
    addBuiltIn(e, {"silence", "Silence", "Generate", "Inserts silence, or silences the selection", {seconds}, true},
               [](const SoundBuffer& in, const FxParams& p) { return SoundBuffer(in.rate, in.channels, genFrames(in, p)); });
    addBuiltIn(e, {"tone", "Tone", "Generate", "A steady tone: sine, square, sawtooth or triangle",
                   {choice("wave", "Wave", {"Sine", "Square", "Sawtooth", "Triangle"}), freq("freq", "Frequency", 10, 20000, 440), level, seconds}, true},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out(in.rate, in.channels, genFrames(in, p));
                   const std::size_t ch = channelsOf(out);
                   const double a = dbToGain(p.at("level"));
                   const int wave = static_cast<int>(p.at("wave"));
                   const auto edge = static_cast<std::size_t>(in.rate * 0.003); // 3 ms ramps: no clicks
                   const std::size_t n = out.frames();
                   for (std::size_t f = 0; f < n; ++f) {
                       double g = a;
                       if (f < edge) g *= static_cast<double>(f) / static_cast<double>(edge);
                       if (n - f < edge) g *= static_cast<double>(n - f) / static_cast<double>(edge);
                       const auto v = static_cast<float>(g * oscillator(wave, p.at("freq") * static_cast<double>(f) / in.rate));
                       for (std::size_t c = 0; c < ch; ++c) out.samples[f * ch + c] = v;
                   }
                   return out;
               });
    addBuiltIn(e, {"chirp", "Chirp", "Generate", "A tone that slides from one pitch to another (a sweep)",
                   {choice("wave", "Wave", {"Sine", "Square", "Sawtooth", "Triangle"}), freq("from", "From", 10, 20000, 220),
                    freq("to", "To", 10, 20000, 1760), choice("curve", "Slide", {"Even in pitch (log)", "Even in hertz (linear)"}), level, seconds}, true},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out(in.rate, in.channels, genFrames(in, p));
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double a = dbToGain(p.at("level")), f0 = p.at("from"), f1 = p.at("to");
                   const bool logCurve = p.at("curve") < 0.5;
                   double phase = 0;
                   for (std::size_t f = 0; f < n; ++f) {
                       const double t = n > 1 ? static_cast<double>(f) / static_cast<double>(n - 1) : 0;
                       const double fr = logCurve ? f0 * std::pow(f1 / f0, t) : f0 + (f1 - f0) * t;
                       const auto v = static_cast<float>(a * oscillator(static_cast<int>(p.at("wave")), phase));
                       phase += fr / in.rate;
                       for (std::size_t c = 0; c < ch; ++c) out.samples[f * ch + c] = v;
                   }
                   return out;
               });
    addBuiltIn(e, {"noise", "Noise", "Generate", "White, pink or brown noise: for tests, wind, sea, or masking",
                   {choice("color", "Colour", {"White (hiss)", "Pink (even per octave)", "Brown (rumble)"}, 1), level, seconds}, true},
               [](const SoundBuffer& in, const FxParams& p) {
                   SoundBuffer out(in.rate, in.channels, genFrames(in, p));
                   const std::size_t ch = channelsOf(out), n = out.frames();
                   const double a = dbToGain(p.at("level"));
                   const int color = static_cast<int>(p.at("color"));
                   std::mt19937 rng(12345);
                   std::uniform_real_distribution<double> uni(-1.0, 1.0);
                   for (std::size_t c = 0; c < ch; ++c) {
                       // Pink: Paul Kellett's filter; brown: leaky integration of white.
                       double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, brown = 0;
                       for (std::size_t f = 0; f < n; ++f) {
                           const double w = uni(rng);
                           double v = w;
                           if (color == 1) {
                               b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
                               b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
                               v = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362) * 0.11;
                               b6 = w * 0.115926;
                           } else if (color == 2) {
                               brown = (brown + 0.02 * w) / 1.02;
                               v = brown * 3.5;
                           }
                           out.samples[f * ch + c] = static_cast<float>(std::clamp(v * a, -1.0, 1.0));
                       }
                   }
                   return out;
               });
    addBuiltIn(e, {"click", "Click track", "Generate", "A metronome: accented first beat of each bar",
                   {num("bpm", "Tempo", "BPM", 20, 300, 120, 1), num("beats", "Beats", "", 1, 2000, 16, 1), num("bar", "Beats a bar", "", 1, 16, 4, 1),
                    freq("freq", "Pitch", 200, 5000, 1000), level}, true},
               [](const SoundBuffer& in, const FxParams& p) {
                   const double beat = 60.0 / p.at("bpm");
                   const auto beats = static_cast<std::size_t>(p.at("beats"));
                   SoundBuffer out(in.rate, in.channels, static_cast<std::size_t>(beat * static_cast<double>(beats) * in.rate));
                   const std::size_t ch = channelsOf(out);
                   const double a = dbToGain(p.at("level"));
                   const auto len = static_cast<std::size_t>(0.05 * in.rate);
                   const auto bar = static_cast<std::size_t>((std::max)(1.0, p.at("bar")));
                   for (std::size_t b = 0; b < beats; ++b) {
                       const auto start = static_cast<std::size_t>(beat * static_cast<double>(b) * in.rate);
                       const bool accent = b % bar == 0;
                       const double fr = p.at("freq") * (accent ? 1.5 : 1.0);
                       for (std::size_t i = 0; i < len && start + i < out.frames(); ++i) {
                           const double t = static_cast<double>(i) / in.rate;
                           const auto v = static_cast<float>(a * (accent ? 1.0 : 0.7) * std::exp(-t * 90) * std::sin(kTwoPi * fr * t));
                           for (std::size_t c = 0; c < ch; ++c) out.samples[(start + i) * ch + c] = v;
                       }
                   }
                   return out;
               });
}

std::mutex& lock()
{
    static std::mutex m;
    return m;
}

std::vector<Entry>& entries()
{
    static std::vector<Entry> e = [] {
        std::vector<Entry> v;
        registerVolume(v);
        registerTime(v);
        registerSpace(v);
        registerModulation(v);
        registerFilters(v);
        registerCharacter(v);
        registerStereo(v);
        registerRepair(v);
        registerGenerators(v);
        return v;
    }();
    return e;
}

} // namespace

const std::vector<FxInfo>& SoundFx::list()
{
    std::lock_guard g(lock());
    thread_local std::vector<FxInfo> copy;
    copy.clear();
    for (const Entry& en : entries()) copy.push_back(en.info);
    return copy;
}

const FxInfo* SoundFx::find(const std::string& id)
{
    std::lock_guard g(lock());
    for (const Entry& en : entries())
        if (en.info.id == id) return &en.info;
    return nullptr;
}

bool SoundFx::add(FxInfo info, FxFunc fn)
{
    if (info.id.empty() || !fn) return false;
    std::lock_guard g(lock());
    auto& e = entries();
    for (Entry& en : e) {
        if (en.info.id == info.id) {
            en = {std::move(info), std::move(fn)};
            return true;
        }
    }
    e.push_back({std::move(info), std::move(fn)});
    return true;
}

bool SoundFx::remove(const std::string& id)
{
    std::lock_guard g(lock());
    auto& e = entries();
    const auto it = std::find_if(e.begin(), e.end(), [&](const Entry& en) { return en.info.id == id; });
    if (it == e.end()) return false;
    e.erase(it);
    return true;
}

SoundBuffer SoundFx::run(const std::string& id, const SoundBuffer& in, const FxParams& params)
{
    FxFunc fn;
    FxParams merged;
    {
        std::lock_guard g(lock());
        for (const Entry& en : entries()) {
            if (en.info.id != id) continue;
            fn = en.fn;
            for (const FxParam& p : en.info.params) merged[p.id] = p.value;
            break;
        }
    }
    if (!fn) throw std::invalid_argument("no audio effect named " + id);
    for (const auto& [k, v] : params) merged[k] = v;
    SoundBuffer out = fn(in, merged);
    out.rate = in.rate;
    if (out.channels != in.channels) out = convertChannels(out, in.channels);
    return out;
}

} // namespace canawesome::media
