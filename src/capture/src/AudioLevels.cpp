// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/capture/AudioLevels.hpp"

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#endif

#include <algorithm>
#include <cmath>
#include <exception>
#include <utility>

namespace canawesome::capture {

namespace {

using Clock = std::chrono::steady_clock;

// The devices are COM objects on Windows: the apartment has to outlive them, so the worker holds it.
class Apartment {
public:
#ifdef _WIN32
    Apartment() : ok_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~Apartment()
    {
        if (ok_) CoUninitialize();
    }
#else
    Apartment() = default;
#endif
    Apartment(const Apartment&) = delete;
    Apartment& operator=(const Apartment&) = delete;

private:
#ifdef _WIN32
    bool ok_;
#endif
};

} // namespace

struct AudioLevels::Source {
    explicit Source(std::string deviceId) : id(std::move(deviceId)) {}

    const std::string id;

    mutable std::mutex mutex;
    double level = 0; // the peak when `at` was set
    Clock::time_point at{};
    Clock::time_point heard{}; // the last packet, or the last try at opening
    std::string problem;

    double levelAt(Clock::time_point now) const
    {
        const double s = std::chrono::duration<double>(now - at).count();
        return s <= 0 ? level : level * std::pow(10.0, -s);
    }

    void take(const AudioPacket& p, int channels)
    {
        double peak = 0;
        if (p.samples != nullptr) {
            const std::size_t n = static_cast<std::size_t>(std::max(p.frames, 0)) * static_cast<std::size_t>(channels);
            for (std::size_t i = 0; i < n; ++i) peak = std::max(peak, std::abs(static_cast<double>(p.samples[i])));
        }
        std::lock_guard lock(mutex);
        const auto now = Clock::now();
        level = std::max(levelAt(now), peak);
        at = heard = now;
    }
};

AudioLevels::AudioLevels(Opener open, std::chrono::milliseconds retryAfter)
    : open_(std::move(open)), retryAfter_(retryAfter), worker_([this] { run(); })
{
}

AudioLevels::~AudioLevels()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    worker_.join();
}

void AudioLevels::listen(std::vector<std::string> ids)
{
    {
        std::lock_guard lock(mutex_);
        std::vector<std::shared_ptr<Source>> next;
        for (std::string& id : ids) {
            const auto same = [&](const auto& s) { return s->id == id; };
            if (std::any_of(next.begin(), next.end(), same)) continue;
            const auto it = std::find_if(wanted_.begin(), wanted_.end(), same);
            next.push_back(it != wanted_.end() ? *it : std::make_shared<Source>(std::move(id)));
        }
        if (next == wanted_) return;
        wanted_ = std::move(next);
        changed_ = true;
    }
    wake_.notify_one();
}

std::vector<AudioLevels::Level> AudioLevels::levels() const
{
    std::lock_guard lock(mutex_);
    std::vector<Level> out;
    const auto now = Clock::now();
    for (const auto& s : wanted_) {
        std::lock_guard one(s->mutex);
        const double v = s->levelAt(now);
        out.push_back({s->id, v > 1e-6 ? 20 * std::log10(v) : -120.0, s->problem});
    }
    return out;
}

void AudioLevels::run()
{
    [[maybe_unused]] const Apartment apartment; // empty outside Windows
    struct Open {
        std::shared_ptr<Source> source;
        std::unique_ptr<AudioCapture> capture; // null when it could not be opened
    };
    std::vector<Open> open;

    std::unique_lock lock(mutex_);
    while (!stopping_) {
        changed_ = false;
        const auto wanted = wanted_;
        lock.unlock();

        std::erase_if(open, [&](const Open& o) { return std::find(wanted.begin(), wanted.end(), o.source) == wanted.end(); });
        for (const auto& source : wanted) {
            {
                // Let go of everything at once when asked to: a recording may be about to start.
                std::lock_guard again(mutex_);
                if (changed_ || stopping_) break;
            }
            auto it = std::find_if(open.begin(), open.end(), [&](const Open& o) { return o.source == source; });
            if (it != open.end()) {
                {
                    std::lock_guard one(source->mutex);
                    if (Clock::now() - source->heard < retryAfter_) continue;
                }
                it->capture.reset();
            } else {
                it = open.insert(open.end(), Open{source, nullptr});
            }
            std::string problem;
            try {
                it->capture = open_(source->id);
                if (it->capture) {
                    const int channels = std::max(1, it->capture->format().channels);
                    it->capture->start([source, channels](const AudioPacket& p) { source->take(p, channels); });
                } else {
                    problem = "audio capture is not supported on this system";
                }
            } catch (const std::exception& e) {
                it->capture.reset();
                problem = e.what();
            } catch (...) {
                it->capture.reset();
                problem = "the device could not be opened";
            }
            std::lock_guard one(source->mutex);
            source->problem = std::move(problem);
            source->heard = Clock::now();
        }

        lock.lock();
        const auto woken = [this] { return changed_ || stopping_; };
        if (wanted_.empty()) wake_.wait(lock, woken);
        else wake_.wait_for(lock, retryAfter_ / 4, woken);
    }
    lock.unlock();
    open.clear(); // before the apartment goes
}

} // namespace canawesome::capture
