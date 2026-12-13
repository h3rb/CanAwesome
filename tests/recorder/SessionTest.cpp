// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// recorder::Session without hardware: an injected screen source (SessionOptions::screenSource) feeding a
// measure-only session (empty path), the setup canawesome-cli capture --synthetic uses without --out, and
// fake webcams (SessionOptions::cameraSource) for several at once and the ones that will not start.
#include "canawesome/recorder/Session.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace cap = canawesome::capture;
namespace rec = canawesome::recorder;

namespace {

// Sends `count` frames 10 ms apart (a 100 Hz source) on its own thread, as a capture backend would.
class FakeScreen : public cap::ScreenCapture {
public:
    explicit FakeScreen(int count) : count_(count) {}
    ~FakeScreen() override { stop(); }
    FakeScreen(const FakeScreen&) = delete;
    FakeScreen& operator=(const FakeScreen&) = delete;

    [[nodiscard]] void* device() const override { return nullptr; }
    cap::Rect prepare(const cap::CaptureOptions&) override { return {0, 0, 640, 360}; }
    void start(const cap::CaptureOptions&, cap::FrameCallback onFrame) override
    {
        thread_ = std::thread([this, onFrame = std::move(onFrame)] {
            const std::int64_t t0 = cap::monotonicNowNs() + 1'000'000;
            for (int i = 0; i < count_; ++i) {
                cap::VideoFrame f;
                f.timestampNs = t0 + static_cast<std::int64_t>(i) * 10'000'000;
                f.index = static_cast<std::uint64_t>(i);
                f.width = 640;
                f.height = 360;
                f.kind = cap::NativeKind::Memory;
                f.crop = {0, 0, 640, 360};
                onFrame(f);
            }
        });
    }
    void stop() override
    {
        if (thread_.joinable()) thread_.join();
    }

private:
    int count_;
    std::thread thread_;
};

} // namespace

TEST_CASE("a measure-only session paces an injected screen source and writes nothing", "[recorder]")
{
    rec::SessionOptions o; // empty path: measure only
    o.fps = 50;
    o.sourceHz = 100;
    o.recordInput = false;
    o.screenSource = [] { return std::make_unique<FakeScreen>(30); };
    std::atomic<int> seen{0}, kept{0};
    o.onScreenFrame = [&](std::int64_t, bool k) {
        ++seen;
        if (k) ++kept;
    };

    rec::Session session;
    session.start(o);
    session.stop(); // joins the source thread, so every frame has been delivered
    const rec::SessionReport r = session.report();

    CHECK(r.area.width == 640);
    CHECK(r.area.height == 360);
    CHECK(r.screen.delivered == 30);
    CHECK(seen == 30);
    // A 100 Hz source paced to 50 fps keeps every other frame.
    CHECK(r.screen.kept == 15);
    CHECK(r.screen.skipped == 15);
    CHECK(kept == 15);
    CHECK(r.screenEncoder.packets == 0);
    CHECK(r.audio.empty());
}

TEST_CASE("a measure-only session refuses audio", "[recorder]")
{
    rec::SessionOptions o;
    o.screen = false;
    o.mics = {"any"};
    rec::Session session;
    CHECK_THROWS(session.start(o));
}

namespace {

// A webcam that sends `count` memory frames 33 ms apart, or refuses to open with `failure` (as a camera in
// use by another app or short of USB bandwidth does), or stops early with `stopReason`.
class FakeCamera : public cap::CameraCapture {
public:
    FakeCamera(int count, std::string failure, std::string stopReason = {})
        : count_(count), failure_(std::move(failure)), stopReason_(std::move(stopReason))
    {
    }
    ~FakeCamera() override { stop(); }
    FakeCamera(const FakeCamera&) = delete;
    FakeCamera& operator=(const FakeCamera&) = delete;

    cap::CameraMode open(const cap::CameraOptions& options) override
    {
        if (!failure_.empty()) throw std::runtime_error(failure_);
        id_ = options.id;
        return {320, 240, 30, "NV12"};
    }
    [[nodiscard]] void* device() const override { return nullptr; }
    void start(cap::FrameCallback onFrame) override
    {
        thread_ = std::thread([this, onFrame = std::move(onFrame)] {
            const std::int64_t t0 = cap::monotonicNowNs() + 1'000'000;
            for (int i = 0; i < count_; ++i) {
                cap::VideoFrame f;
                f.timestampNs = t0 + static_cast<std::int64_t>(i) * 33'000'000;
                f.index = static_cast<std::uint64_t>(i);
                f.width = 320;
                f.height = 240;
                f.kind = cap::NativeKind::Memory;
                f.crop = {0, 0, 320, 240};
                onFrame(f);
            }
        });
    }
    void stop() override
    {
        if (thread_.joinable()) thread_.join();
    }
    [[nodiscard]] cap::CameraStats stats() const override
    {
        cap::CameraStats s;
        s.error = stopReason_;
        return s;
    }

private:
    int count_;
    std::string failure_;
    std::string stopReason_;
    std::string id_;
    std::thread thread_;
};

// Hands out the given cameras in order, one per webcam the session opens.
std::function<std::unique_ptr<cap::CameraCapture>()> cameras(std::vector<std::function<std::unique_ptr<cap::CameraCapture>()>> makers)
{
    auto list = std::make_shared<std::vector<std::function<std::unique_ptr<cap::CameraCapture>()>>>(std::move(makers));
    auto next = std::make_shared<std::size_t>(0);
    return [list, next]() -> std::unique_ptr<cap::CameraCapture> { return (*list)[(*next)++](); };
}

rec::WebcamOptions webcam(const std::string& id)
{
    rec::WebcamOptions w;
    w.id = id;
    return w;
}

} // namespace

TEST_CASE("a session records several webcams, each on its own track", "[recorder]")
{
    rec::SessionOptions o;
    o.screen = false;
    o.webcams = {webcam("a"), webcam("b"), webcam("c")};
    o.cameraSource = cameras({[] { return std::make_unique<FakeCamera>(5, ""); }, [] { return std::make_unique<FakeCamera>(7, ""); },
                              [] { return std::make_unique<FakeCamera>(9, ""); }});
    rec::Session session;
    session.start(o);
    const rec::SessionStatus live = session.status();
    session.stop();
    const rec::SessionReport r = session.report();

    REQUIRE(live.tracks.size() == 3);
    for (const auto& t : live.tracks) CHECK(t.kind == "webcam");
    CHECK(live.warnings.empty());
    REQUIRE(r.cameras.size() == 3);
    CHECK(r.cameras[0].frames == 5);
    CHECK(r.cameras[1].frames == 7);
    CHECK(r.cameras[2].frames == 9);
    // Fake cameras are not listed, so all share the fallback name; the track titles stay apart.
    CHECK(r.cameras[0].name == "Webcam");
    CHECK(r.cameras[1].name == "Webcam 2");
    CHECK(r.cameras[2].name == "Webcam 3");
    CHECK(r.warnings.empty());
}

TEST_CASE("a webcam that cannot start is left out and the rest record", "[recorder]")
{
    rec::SessionOptions o;
    o.screen = false;
    o.webcams = {webcam("busy"), webcam("ok")};
    o.cameraSource = cameras({[] { return std::make_unique<FakeCamera>(0, "Cam A: in use by another app"); },
                              [] { return std::make_unique<FakeCamera>(4, ""); }});
    rec::Session session;
    session.start(o);
    const rec::SessionStatus live = session.status();
    session.stop();

    REQUIRE(live.tracks.size() == 1);
    REQUIRE(live.warnings.size() == 1);
    CHECK(live.warnings[0] == "Webcam: Cam A: in use by another app");
    CHECK(session.report().cameras.at(0).frames == 4);
}

TEST_CASE("the same webcam asked for twice records once", "[recorder]")
{
    rec::SessionOptions o;
    o.screen = false;
    o.webcams = {webcam("a"), webcam("a")};
    o.cameraSource = cameras({[] { return std::make_unique<FakeCamera>(3, ""); }});
    rec::Session session;
    session.start(o);
    session.stop();
    CHECK(session.report().cameras.size() == 1);
}

TEST_CASE("a session with only webcams, none of which start, refuses to start and says why", "[recorder]")
{
    rec::SessionOptions o;
    o.screen = false;
    o.webcams = {webcam("a"), webcam("b")};
    o.cameraSource = cameras({[] { return std::make_unique<FakeCamera>(0, "no bandwidth"); },
                              [] { return std::make_unique<FakeCamera>(0, "in use"); }});
    rec::Session session;
    try {
        session.start(o);
        FAIL("start should have thrown");
    } catch (const std::runtime_error& e) {
        const std::string what = e.what();
        CHECK(what.find("no bandwidth") != std::string::npos);
        CHECK(what.find("in use") != std::string::npos);
    }
    CHECK_FALSE(session.status().recording);
}

TEST_CASE("a webcam that stops mid-recording is named without stopping the session", "[recorder]")
{
    rec::SessionOptions o;
    o.screen = false;
    o.webcams = {webcam("a"), webcam("b")};
    o.cameraSource = cameras({[] { return std::make_unique<FakeCamera>(3, "", "unplugged"); },
                              [] { return std::make_unique<FakeCamera>(3, ""); }});
    rec::Session session;
    session.start(o);
    const rec::SessionStatus live = session.status();
    CHECK(live.recording);
    REQUIRE(live.tracks.size() == 2);
    CHECK(live.tracks[0].problem == "unplugged");
    CHECK(live.tracks[1].problem.empty());
    REQUIRE(live.warnings.size() == 1);
    CHECK(live.warnings[0] == "Webcam stopped: unplugged");
    CHECK(live.error.empty());
    session.stop();
}

namespace {

// A screen that sends frames only when the test asks, 10 ms apart, so a test can act between them.
class SteppedScreen : public cap::ScreenCapture {
public:
    [[nodiscard]] void* device() const override { return nullptr; }
    cap::Rect prepare(const cap::CaptureOptions&) override { return {0, 0, 640, 360}; }
    void start(const cap::CaptureOptions&, cap::FrameCallback onFrame) override { onFrame_ = std::move(onFrame); }
    void stop() override {}
    void send(int count)
    {
        for (int i = 0; i < count; ++i) {
            cap::VideoFrame f;
            f.timestampNs = t0_ + static_cast<std::int64_t>(next_) * 10'000'000;
            f.index = next_++;
            f.width = 640;
            f.height = 360;
            f.kind = cap::NativeKind::Memory;
            f.crop = {0, 0, 640, 360};
            onFrame_(f);
        }
    }

private:
    cap::FrameCallback onFrame_;
    std::int64_t t0_ = cap::monotonicNowNs();
    std::uint64_t next_ = 0;
};

rec::SessionOptions stepped(SteppedScreen*& screen)
{
    rec::SessionOptions o; // measure only
    o.fps = 100;
    o.sourceHz = 100;
    o.recordInput = false;
    o.screenSource = [&screen] {
        auto s = std::make_unique<SteppedScreen>();
        screen = s.get();
        return s;
    };
    return o;
}

} // namespace

TEST_CASE("a paused session keeps nothing until it goes on, and its clock leaves the pause out", "[recorder]")
{
    SteppedScreen* screen = nullptr;
    rec::Session session;
    session.start(stepped(screen));
    REQUIRE(screen != nullptr);
    screen->send(5);
    CHECK(session.status().tracks.at(0).frames == 5);

    session.pause();
    session.pause(); // twice does nothing
    screen->send(5);
    const rec::SessionStatus held = session.status();
    CHECK(held.paused);
    CHECK(held.tracks.at(0).frames == 5);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(session.status().seconds == held.seconds); // the clock stands still while paused

    session.resume();
    CHECK_FALSE(session.status().paused);
    screen->send(5);
    CHECK(session.status().tracks.at(0).frames == 10);
    CHECK(session.status().seconds >= held.seconds);
    CHECK(session.status().seconds < held.seconds + 0.05); // the 60 ms pause is not counted
    session.stop();
}

TEST_CASE("a source switched off mid-recording is shown off and records again when on", "[recorder]")
{
    SteppedScreen* screen = nullptr;
    rec::Session session;
    session.start(stepped(screen));
    REQUIRE(screen != nullptr);
    screen->send(3);
    CHECK(session.status().tracks.at(0).on);

    CHECK(session.setTrackOn(0, false));
    screen->send(3);
    const rec::SessionStatus off = session.status();
    CHECK_FALSE(off.tracks.at(0).on);
    // Memory frames have no black stand-in (that is the Windows GPU path), so nothing is recorded.
    CHECK(off.tracks.at(0).frames == 3);

    CHECK(session.setTrackOn(0, true));
    screen->send(3);
    CHECK(session.status().tracks.at(0).on);
    CHECK(session.status().tracks.at(0).frames == 6);
    CHECK_FALSE(session.setTrackOn(7, false)); // no such track
    session.stop();
    CHECK_FALSE(session.setTrackOn(0, false)); // not recording
}

TEST_CASE("only an audio track takes a volume, and only while recording", "[recorder]")
{
    SteppedScreen* screen = nullptr;
    rec::Session session;
    session.start(stepped(screen));
    REQUIRE(screen != nullptr);
    CHECK(session.status().tracks.at(0).volume == 1.0);
    CHECK_FALSE(session.setTrackVolume(0, 0.5)); // the screen has no volume
    CHECK_FALSE(session.setTrackVolume(3, 0.5)); // no such track
    session.stop();
    CHECK_FALSE(session.setTrackVolume(0, 0.5)); // not recording
}
