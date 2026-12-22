// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/capture/AudioLevels.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <map>
#include <stdexcept>

using namespace canawesome::capture;
using namespace std::chrono_literals;

namespace {

// Devices that send what the test tells them to, and count how often each was opened.
struct Desk {
    std::mutex mutex;
    std::map<std::string, AudioCallback> playing;
    std::map<std::string, int> opened;
    std::map<std::string, bool> broken;

    void send(const std::string& id, float left, float right)
    {
        const float samples[] = {0, 0, left, right};
        AudioPacket p;
        p.samples = samples;
        p.frames = 2;
        std::lock_guard lock(mutex);
        if (const auto it = playing.find(id); it != playing.end()) it->second(p);
    }
    int opens(const std::string& id)
    {
        std::lock_guard lock(mutex);
        return opened[id];
    }
    bool isPlaying(const std::string& id)
    {
        std::lock_guard lock(mutex);
        return playing.count(id) > 0;
    }
};

class FakeDevice final : public AudioCapture {
public:
    FakeDevice(Desk& desk, std::string id) : desk_(desk) { info_.id = std::move(id); }
    ~FakeDevice() override { stop(); }
    AudioFormat format() const override { return {48000, 2}; }
    const AudioDeviceInfo& device() const override { return info_; }
    void start(AudioCallback onPacket) override
    {
        std::lock_guard lock(desk_.mutex);
        desk_.playing[info_.id] = std::move(onPacket);
    }
    void stop() override
    {
        std::lock_guard lock(desk_.mutex);
        desk_.playing.erase(info_.id);
    }

private:
    Desk& desk_;
    AudioDeviceInfo info_;
};

AudioLevels::Opener openerFor(Desk& desk)
{
    return [&desk](const std::string& id) -> std::unique_ptr<AudioCapture> {
        std::lock_guard lock(desk.mutex);
        ++desk.opened[id];
        if (desk.broken[id]) throw std::runtime_error("in use");
        return std::make_unique<FakeDevice>(desk, id);
    };
}

template <class F>
bool soon(F&& f)
{
    for (int i = 0; i < 500; ++i) {
        if (f()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

} // namespace

TEST_CASE("audio levels: each device has its own, the loudest channel, falling when it goes quiet")
{
    Desk desk;
    AudioLevels levels(openerFor(desk), 60s);
    levels.listen({"a", "b"});
    REQUIRE(soon([&] { return desk.isPlaying("a") && desk.isPlaying("b"); }));
    desk.send("a", 0.1f, -0.5f);
    const auto now = levels.levels();
    REQUIRE(now.size() == 2);
    CHECK(now[0].id == "a");
    CHECK(now[0].db <= -6.0);
    CHECK(now[0].db > -30); // -6 dB, less the fall since
    CHECK(now[1].db == Catch::Approx(-120));
    std::this_thread::sleep_for(200ms);
    CHECK(levels.levels()[0].db < now[0].db - 3);
}

TEST_CASE("audio levels: devices no longer asked for are let go, the others stay open")
{
    Desk desk;
    AudioLevels levels(openerFor(desk), 60s);
    levels.listen({"a", "b", "a"});
    REQUIRE(soon([&] { return desk.isPlaying("a") && desk.isPlaying("b"); }));
    CHECK(levels.levels().size() == 2);
    levels.listen({"b"});
    REQUIRE(soon([&] { return !desk.isPlaying("a"); }));
    CHECK(desk.isPlaying("b"));
    CHECK(desk.opens("b") == 1);
    levels.listen({});
    CHECK(levels.levels().empty());
    CHECK(soon([&] { return !desk.isPlaying("b"); }));
}

TEST_CASE("audio levels: a device that fails says why, and is heard once it opens")
{
    Desk desk;
    desk.broken["a"] = true;
    AudioLevels levels(openerFor(desk), 40ms);
    levels.listen({"a"});
    REQUIRE(soon([&] { return levels.levels()[0].problem == "in use"; }));
    {
        std::lock_guard lock(desk.mutex);
        desk.broken["a"] = false;
    }
    REQUIRE(soon([&] { return desk.isPlaying("a"); }));
    CHECK(soon([&] { return levels.levels()[0].problem.empty(); }));
}

TEST_CASE("audio levels: a device that goes silent is opened again")
{
    Desk desk;
    AudioLevels levels(openerFor(desk), 40ms);
    levels.listen({"a"});
    CHECK(soon([&] { return desk.opens("a") >= 3; }));
}
