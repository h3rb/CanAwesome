// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/recorder/Session.hpp"

#include "canawesome/capture/Audio.hpp"
#include "canawesome/capture/Camera.hpp"
#include "canawesome/capture/Desktop.hpp"
#include "canawesome/capture/FrameStats.hpp"
#include "canawesome/media/Recording.hpp"
#include "canawesome/media/Repair.hpp"
#include "canawesome/media/VideoEncoder.hpp"

#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>

namespace canawesome::recorder {

namespace cap = canawesome::capture;
namespace med = canawesome::media;
namespace fs = std::filesystem;

namespace {

fs::path markerFor(const fs::path& recording)
{
    return fs::path(recording.string() + ".recording");
}

using Pauses = std::vector<std::pair<std::int64_t, std::int64_t>>; // [start, end) on the capture clock

void writeInput(const std::string& path, const std::vector<cap::InputEvent>& events, std::int64_t originNs, const cap::Rect& area,
                const Pauses& pauses)
{
    std::ofstream f(path, std::ios::binary);
    // Same format as canawesome-cli capture --input: microseconds from the recording's origin.
    f << "{\"format\":\"canawesome-input/0\",\"originX\":" << area.x << ",\"originY\":" << area.y << ",\"width\":" << area.width
      << ",\"height\":" << area.height << "}\n";
    static const char* kTypes[] = {"move", "down", "up", "wheel", "key", "pad"};
    for (const auto& e : events) {
        // Recording time: paused stretches are not in the file, so events in them go and later ones move up.
        std::int64_t held = 0;
        bool inPause = false;
        for (const auto& [from, to] : pauses) {
            if (e.timestampNs >= to) held += to - from;
            else if (e.timestampNs >= from) inPause = true;
        }
        if (inPause) continue;
        f << "{\"t\":" << (e.timestampNs - originNs - held) / 1000 << ",\"e\":\"" << kTypes[static_cast<int>(e.type)] << "\",\"x\":" << e.x
          << ",\"y\":" << e.y;
        if (e.button && e.type != cap::InputEvent::Type::Pad) f << ",\"b\":" << e.button;
        if (e.wheelDelta) f << ",\"w\":" << e.wheelDelta;
        if (e.type == cap::InputEvent::Type::Key) f << ",\"k\":" << e.key << ",\"m\":" << e.modifiers;
        if (e.type == cap::InputEvent::Type::Pad) f << ",\"k\":" << e.key << ",\"p\":" << e.button;
        f << "}\n";
    }
}

struct VideoCounter {
    std::atomic<std::uint64_t> frames{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::int64_t> firstNs{-1};
    std::atomic<std::int64_t> lastNs{-1};
};

// A black picture to record in place of a source switched off mid-recording, made once on the source's own
// device and the size of its frames. Windows only (D3D11 BGRA textures); elsewhere a source that is off sends
// nothing, and the track holds its last picture until it is on again.
class BlackFrame {
public:
    BlackFrame() = default;
    BlackFrame(const BlackFrame&) = delete;
    BlackFrame& operator=(const BlackFrame&) = delete;
#ifdef _WIN32
    ~BlackFrame()
    {
        if (texture_ != nullptr) texture_->Release();
    }

    // Called on the source's capture thread only.
    std::optional<cap::VideoFrame> like(const cap::VideoFrame& f)
    {
        if (f.kind != cap::NativeKind::D3D11Texture || f.texture == nullptr || failed_) return std::nullopt;
        auto* source = static_cast<ID3D11Texture2D*>(f.texture);
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        if (texture_ == nullptr || desc.Width != width_ || desc.Height != height_) {
            if (texture_ != nullptr) texture_->Release();
            texture_ = nullptr;
            if (!make(*source, desc)) {
                failed_ = true;
                return std::nullopt;
            }
        }
        cap::VideoFrame black = f;
        black.texture = texture_;
        return black;
    }

private:
    bool make(ID3D11Texture2D& source, const D3D11_TEXTURE2D_DESC& like)
    {
        if (like.Format != DXGI_FORMAT_B8G8R8A8_UNORM && like.Format != DXGI_FORMAT_B8G8R8X8_UNORM &&
            like.Format != DXGI_FORMAT_R8G8B8A8_UNORM) {
            return false;
        }
        ID3D11Device* device = nullptr;
        source.GetDevice(&device);
        if (device == nullptr) return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = like.Width;
        desc.Height = like.Height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = like.Format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        const std::vector<std::uint32_t> pixels(static_cast<std::size_t>(like.Width) * like.Height, 0xff000000u); // opaque black
        D3D11_SUBRESOURCE_DATA data{};
        data.pSysMem = pixels.data();
        data.SysMemPitch = like.Width * 4;
        const HRESULT hr = device->CreateTexture2D(&desc, &data, &texture_);
        device->Release();
        if (FAILED(hr)) {
            texture_ = nullptr;
            return false;
        }
        width_ = like.Width;
        height_ = like.Height;
        return true;
    }

    ID3D11Texture2D* texture_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    bool failed_ = false;
#else
    std::optional<cap::VideoFrame> like(const cap::VideoFrame&) { return std::nullopt; }
#endif
};

struct Camera {
    std::unique_ptr<cap::CameraCapture> capture;
    std::string name; // the track's title, unique in the recording
    cap::CameraMode mode;
    med::VideoEncoder* encoder = nullptr;
    VideoCounter count;
    std::atomic<bool> on{true}; // false: switched off mid-recording (Session::setTrackOn)
    BlackFrame black;
};

// "Logitech C920", then "Logitech C920 2" for a second camera of the same model.
std::string uniqueName(const std::string& name, const std::vector<std::unique_ptr<Camera>>& taken)
{
    const auto used = [&](const std::string& n) {
        for (const auto& c : taken)
            if (c->name == n) return true;
        return false;
    };
    if (!used(name)) return name;
    for (int n = 2;; ++n) {
        const std::string candidate = name + " " + std::to_string(n);
        if (!used(candidate)) return candidate;
    }
}

} // namespace

struct Session::Impl {
    SessionOptions options;
    std::unique_ptr<med::Recording> recording;
    std::unique_ptr<cap::ScreenCapture> screen;
    cap::CaptureOptions screenOptions;
    cap::Rect area;
    med::VideoEncoder* screenEncoder = nullptr;
    std::unique_ptr<cap::FrameStats> pacing;
    std::mutex pacingMutex;
    VideoCounter screenCount;
    std::vector<std::unique_ptr<Camera>> cameras; // pointers: the capture threads hold them
    std::vector<std::string> warnings;            // webcams left out at the start
    double refreshHz = 0;
    double submitMsTotal = 0; // under pacingMutex
    std::uint64_t submitCount = 0;
    std::int64_t endNs = 0;
    std::vector<std::unique_ptr<cap::AudioCapture>> audio;
    std::vector<med::AudioTrackEncoder*> tracks;
    std::vector<std::string> trackKinds;
    std::unique_ptr<std::atomic<bool>[]> audioOn; // one for each audio track
    std::unique_ptr<std::atomic<float>[]> audioGain; // one for each audio track: 1 as captured
    std::atomic<bool> screenOn{true};
    BlackFrame screenBlack;
    std::atomic<bool> paused{false};
    std::int64_t pausedAtNs = -1;   // under mutex; -1 when not paused
    std::int64_t pausedTotalNs = 0; // under mutex: every pause so far, the current one left out
    Pauses pauses;                  // under mutex
    std::unique_ptr<cap::InputRecorder> input;
    std::int64_t originNs = 0;
    bool running = false;
    mutable std::mutex mutex;
    std::string error;

    void stopAll()
    {
        if (screen) screen->stop();
        for (auto& c : cameras) c->capture->stop();
        for (auto& a : audio) a->stop();
    }
};

Session::Session() : d_(std::make_unique<Impl>()) {}

Session::~Session()
{
    try {
        stop();
    } catch (...) {
    }
}

void Session::start(const SessionOptions& options)
{
    if (d_->running) throw std::logic_error("already recording");
    auto d = std::make_unique<Impl>();
    d->options = options;
    if (!options.screen && options.webcams.empty() && options.mics.empty() && !options.systemAudio) {
        throw std::runtime_error("nothing to record");
    }
    const bool toFile = !options.path.empty();
    if (!toFile && (!options.mics.empty() || options.systemAudio)) throw std::runtime_error("audio needs an output file");
    if (toFile) {
        med::RecordingOptions ro;
        ro.replaySeconds = options.replaySeconds;
        d->recording = med::createRecording(options.path, ro);
        if (!d->recording) throw std::runtime_error("this build has no encoder (FFmpeg)");
    }

    // Screen.
    if (options.screen) {
        d->screen = options.screenSource ? options.screenSource() : cap::createScreenCapture();
        if (!d->screen) throw std::runtime_error("screen capture is not supported on this system");
        const auto displays = cap::listDisplays();
        cap::DisplayInfo display;
        cap::TargetKind target = options.target;
        int displayIndex = options.display;
        cap::Rect region = options.region;
        cap::Rect desktopArea; // Desktop across displays: what gets recorded, in virtual-desktop pixels
        if (target == cap::TargetKind::Desktop) {
            const cap::DesktopPlan plan = cap::planDesktopRegion(displays, region);
            if (plan.empty()) throw std::runtime_error("the region is on no active display");
            if (plan.singleDisplay >= 0) {
                // All on one display: record it as that display, cropped.
                target = cap::TargetKind::Display;
                displayIndex = plan.singleDisplay;
                region = plan.local;
            } else {
#ifndef _WIN32
                throw std::runtime_error("a region across displays records on Windows only for now");
#endif
                region = plan.region;
                desktopArea = plan.region;
                for (const auto& part : plan.parts)
                    if (part.display.refreshHz >= display.refreshHz) display = part.display;
            }
        }
        if (target == cap::TargetKind::Display && displayIndex >= 0 && displayIndex < static_cast<int>(displays.size())) {
            display = displays[static_cast<std::size_t>(displayIndex)];
        }
        auto& so = d->screenOptions;
        so.kind = target;
        so.displayIndex = displayIndex;
        so.window = options.window;
        so.region = region;
        so.maxFps = options.fps;
        so.drawCursor = options.drawCursor;
        so.session = options.captureSession;
        so.allowDmaBuf = options.allowDmaBuf;
        d->area = display.bounds;
#ifdef _WIN32
        if (target == cap::TargetKind::Window) {
            RECT r{};
            DwmGetWindowAttribute(reinterpret_cast<HWND>(options.window), DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r));
            d->area = {r.left, r.top, r.right - r.left, r.bottom - r.top};
        }
#endif
        if (target == cap::TargetKind::Desktop) {
            d->area = desktopArea;
        } else {
            const cap::Rect source = d->screen->prepare(so);
            if (!source.empty()) d->area = source;
            // The area keeps its place on the desktop: the cursor track is drawn relative to it.
            if (!region.empty()) d->area = {d->area.x + region.x, d->area.y + region.y, region.width, region.height};
        }
        if (d->area.empty()) throw std::runtime_error("nothing to capture: no such display or window");
        const double refresh = options.sourceHz > 0 ? options.sourceHz : display.refreshHz > 0 ? display.refreshHz : options.fps;
        d->refreshHz = display.refreshHz;
        d->pacing = std::make_unique<cap::FrameStats>(refresh, options.fps);

        med::EncoderOptions eo;
        eo.width = options.width > 0 ? options.width : d->area.width;
        eo.height = options.height > 0 ? options.height : d->area.height;
        eo.fps = options.fps;
        eo.codec = options.codec;
        eo.encoder = options.encoder;
        eo.convert = options.convert;
        eo.bitrate = options.bitrate;
        eo.title = "Screen";
        if (d->recording) d->screenEncoder = &d->recording->addVideo(eo, d->screen->device());
    }

    // Webcams, one track each. One that will not open is left out with a warning: two webcams on one USB
    // port often cannot both stream, and a camera another app holds cannot be shared.
    if (!options.webcams.empty()) {
        const std::vector<cap::CameraInfo> known = options.cameraSource ? std::vector<cap::CameraInfo>{} : cap::listCameras();
        std::vector<std::string> seen;
        for (const WebcamOptions& w : options.webcams) {
            if (std::find(seen.begin(), seen.end(), w.id) != seen.end()) continue; // the same camera twice
            seen.push_back(w.id);
            auto camera = std::make_unique<Camera>();
            camera->capture = options.cameraSource ? options.cameraSource() : cap::createCameraCapture();
            if (!camera->capture) throw std::runtime_error("webcams are not supported on this system yet");
            std::string name = "Webcam";
            for (const auto& c : known)
                if (c.id == w.id && !c.name.empty()) name = c.name;
            camera->name = uniqueName(name, d->cameras);
            try {
                cap::CameraOptions co;
                co.id = w.id;
                co.width = w.width;
                co.height = w.height;
                co.fps = w.fps;
                camera->mode = camera->capture->open(co);
                med::EncoderOptions eo;
                eo.width = camera->mode.width;
                eo.height = camera->mode.height;
                eo.fps = static_cast<int>(std::lround(std::max(camera->mode.fps, 1.0)));
                eo.codec = options.codec;
                eo.encoder = options.encoder;
                eo.title = camera->name;
                // Adds the track last: an encoder that will not open (out of hardware sessions) adds none.
                if (d->recording) camera->encoder = &d->recording->addVideo(eo, camera->capture->device());
            } catch (const std::exception& e) {
                camera->capture->stop();
                const std::string why = e.what();
                // The camera's message usually starts with its name already.
                d->warnings.push_back(why.rfind(name, 0) == 0 ? why : camera->name + ": " + why);
                continue;
            }
            d->cameras.push_back(std::move(camera));
        }
        if (!options.screen && d->cameras.empty() && options.mics.empty() && !options.systemAudio) {
            std::string all;
            for (const auto& w : d->warnings) all += (all.empty() ? "" : "; ") + w;
            throw std::runtime_error(d->warnings.size() == 1 ? all : "no webcam could be opened: " + all);
        }
    }

    // Microphones and system audio, one track each.
    std::vector<std::pair<std::string, bool>> sources;
    for (const auto& m : options.mics) sources.emplace_back(m, false);
    if (options.systemAudio) sources.emplace_back(options.systemDevice, true);
    for (const auto& [id, system] : sources) {
        auto ac = cap::createAudioCapture(id);
        if (!ac) throw std::runtime_error("audio capture is not supported on this system");
        med::AudioTrackOptions to;
        to.title = ac->device().name;
        to.codec = options.audioCodec;
        to.driftCorrection = options.driftCorrection;
        d->tracks.push_back(&d->recording->addAudio(to, ac->format(), ac->device().system));
        d->trackKinds.push_back(system ? "system" : "mic");
        d->audio.push_back(std::move(ac));
    }

    const bool replay = options.replaySeconds > 0;
    if (options.recordInput && options.screen && !replay) {
        d->input = cap::createInputRecorder();
        if (d->input) d->input->start();
    }

    // The marker goes down before the first byte of the recording, so a crash at any point leaves it.
    if (toFile && !replay) {
        std::ofstream marker(markerFor(options.path), std::ios::binary | std::ios::trunc);
        marker << "recording started " << std::time(nullptr) << "\n";
    }

    d->audioOn = std::make_unique<std::atomic<bool>[]>(d->audio.size());
    for (std::size_t i = 0; i < d->audio.size(); ++i) d->audioOn[i] = true;
    d->audioGain = std::make_unique<std::atomic<float>[]>(d->audio.size());
    for (std::size_t i = 0; i < d->audio.size(); ++i) d->audioGain[i] = 1.0f;

    Impl* raw = d.get();
    try {
        for (std::size_t i = 0; i < d->audio.size(); ++i) {
            const int channels = std::max(1, d->audio[i]->format().channels);
            d->audio[i]->start([raw, i, channels, track = d->tracks[i], zeros = std::vector<float>(),
                                scaled = std::vector<float>()](const cap::AudioPacket& p) mutable {
                if (raw->options.onAudioPacket) raw->options.onAudioPacket(i, p);
                if (raw->paused) return;
                if (raw->audioOn[i]) {
                    const float gain = raw->audioGain[i].load();
                    if (gain == 1.0f || p.samples == nullptr) {
                        track->submit(p);
                        return;
                    }
                    // Its volume turned up or down: scaled, and held to full scale so it cannot wrap.
                    const std::size_t n = static_cast<std::size_t>(p.frames) * static_cast<std::size_t>(channels);
                    scaled.resize(n);
                    for (std::size_t k = 0; k < n; ++k) scaled[k] = std::clamp(p.samples[k] * gain, -1.0f, 1.0f);
                    cap::AudioPacket louder = p;
                    louder.samples = scaled.data();
                    track->submit(louder);
                    return;
                }
                // Switched off: silence in its place, so the track keeps time with the rest.
                zeros.assign(static_cast<std::size_t>(p.frames) * static_cast<std::size_t>(channels), 0.0f);
                cap::AudioPacket quiet = p;
                quiet.samples = zeros.data();
                track->submit(quiet);
            });
        }
        d->originNs = cap::monotonicNowNs();
        if (d->recording) d->recording->start(d->originNs);
        for (auto& c : d->cameras) {
            c->capture->start([raw, camera = c.get()](const cap::VideoFrame& f) {
                if (f.timestampNs < raw->originNs || raw->paused) return;
                std::int64_t none = -1;
                camera->count.firstNs.compare_exchange_strong(none, f.timestampNs);
                camera->count.lastNs = f.timestampNs;
                std::optional<cap::VideoFrame> black;
                if (!camera->on) {
                    black = camera->black.like(f);
                    if (!black) return;
                }
                if (camera->encoder == nullptr || camera->encoder->submit(black ? *black : f)) ++camera->count.frames;
                else ++camera->count.dropped;
            });
        }
        if (d->screen) {
            d->screen->start(d->screenOptions, [raw](const cap::VideoFrame& f) {
                std::lock_guard lock(raw->pacingMutex);
                const bool keep = raw->pacing->accept(f.timestampNs);
                if (raw->options.onScreenFrame) raw->options.onScreenFrame(f.timestampNs, keep);
                if (!keep || raw->paused) return;
                std::optional<cap::VideoFrame> black;
                if (!raw->screenOn) {
                    black = raw->screenBlack.like(f);
                    if (!black) return;
                }
                const std::int64_t t0 = cap::monotonicNowNs();
                if (raw->screenEncoder == nullptr || raw->screenEncoder->submit(black ? *black : f)) ++raw->screenCount.frames;
                else ++raw->screenCount.dropped;
                raw->submitMsTotal += static_cast<double>(cap::monotonicNowNs() - t0) / 1e6;
                ++raw->submitCount;
            });
        }
    } catch (...) {
        d->stopAll();
        if (d->recording) d->recording->finish(cap::monotonicNowNs());
        std::error_code ec;
        if (toFile && !replay) fs::remove(markerFor(options.path), ec);
        throw;
    }
    d->running = true;
    d_ = std::move(d);
}

void Session::stop()
{
    if (!d_->running) return;
    d_->running = false;
    d_->stopAll();
    const std::int64_t endNs = cap::monotonicNowNs();
    d_->endNs = endNs;
    {
        std::lock_guard lock(d_->mutex);
        if (d_->pausedAtNs >= 0) {
            d_->pauses.emplace_back(d_->pausedAtNs, endNs);
            d_->pausedTotalNs += endNs - d_->pausedAtNs;
            d_->pausedAtNs = -1;
        }
    }
    if (d_->recording) d_->recording->finish(endNs); // ends where a pause began
    if (d_->input) {
        d_->input->stop();
        const std::string inputPath = !d_->options.inputPath.empty() ? d_->options.inputPath : d_->options.path + ".input.jsonl";
        writeInput(inputPath, d_->input->drain(), d_->originNs, d_->area, d_->pauses);
    }
    std::error_code ec;
    if (!d_->options.path.empty() && d_->options.replaySeconds <= 0) fs::remove(markerFor(d_->options.path), ec);
}

double Session::saveReplay(const std::string& path)
{
    if (!d_->running || !d_->recording || d_->options.replaySeconds <= 0) throw std::logic_error("not recording a replay");
    return d_->recording->saveReplay(path);
}

void Session::pause()
{
    if (!d_->running || d_->options.replaySeconds > 0) return;
    std::lock_guard lock(d_->mutex);
    if (d_->pausedAtNs >= 0) return;
    d_->pausedAtNs = cap::monotonicNowNs();
    d_->paused = true;
    if (d_->recording) d_->recording->pause(d_->pausedAtNs);
}

void Session::resume()
{
    std::lock_guard lock(d_->mutex);
    if (d_->pausedAtNs < 0) return;
    const std::int64_t now = cap::monotonicNowNs();
    if (d_->recording) d_->recording->resume(now);
    d_->pauses.emplace_back(d_->pausedAtNs, now);
    d_->pausedTotalNs += now - d_->pausedAtNs;
    d_->pausedAtNs = -1;
    d_->paused = false;
}

bool Session::setTrackOn(std::size_t index, bool on)
{
    if (!d_->running) return false;
    if (d_->screen) {
        if (index == 0) {
            d_->screenOn = on;
            return true;
        }
        --index;
    }
    if (index < d_->cameras.size()) {
        d_->cameras[index]->on = on;
        return true;
    }
    index -= d_->cameras.size();
    if (index < d_->audio.size()) {
        d_->audioOn[index] = on;
        return true;
    }
    return false;
}

bool Session::setTrackVolume(std::size_t index, double volume)
{
    if (!d_->running || !d_->audioGain) return false;
    const std::size_t first = (d_->screen ? 1 : 0) + d_->cameras.size();
    if (index < first || index - first >= d_->audio.size()) return false;
    d_->audioGain[index - first] = static_cast<float>(std::clamp(volume, 0.0, 2.0));
    return true;
}

SessionStatus Session::status() const
{
    SessionStatus s;
    s.recording = d_->running;
    {
        std::lock_guard lock(d_->mutex);
        s.paused = d_->pausedAtNs >= 0;
        if (d_->originNs > 0) {
            const std::int64_t now = s.paused ? d_->pausedAtNs : d_->running ? cap::monotonicNowNs() : d_->endNs;
            s.seconds = static_cast<double>(now - d_->originNs - d_->pausedTotalNs) / 1e9;
        }
    }
    if (d_->screen) {
        s.tracks.push_back({"Screen", "screen", d_->screenCount.frames.load(), d_->screenCount.dropped.load(), -120, {}, d_->screenOn});
    }
    s.warnings = d_->warnings;
    for (const auto& c : d_->cameras) {
        const std::string problem = c->capture->stats().error;
        s.tracks.push_back({c->name, "webcam", c->count.frames.load(), c->count.dropped.load(), -120, problem, c->on});
        if (!problem.empty()) s.warnings.push_back(c->name + " stopped: " + problem);
    }
    for (std::size_t i = 0; i < d_->tracks.size(); ++i) {
        const auto t = d_->tracks[i]->stats();
        s.tracks.push_back({t.title, d_->trackKinds[i], t.packets, t.queueDrops, t.peakDb, {}, d_->audioOn ? d_->audioOn[i].load() : true,
                            d_->audioGain ? static_cast<double>(d_->audioGain[i].load()) : 1.0});
        s.tracks.back().levelDb = t.levelDb;
        if (!t.error.empty() && s.error.empty()) s.error = t.title + ": " + t.error;
    }
    return s;
}

SessionReport Session::report() const
{
    SessionReport r;
    r.area = d_->area;
    r.refreshHz = d_->refreshHz;
    r.originNs = d_->originNs;
    r.endNs = d_->endNs;
    if (d_->pacing) {
        std::lock_guard lock(d_->pacingMutex);
        r.screen = d_->pacing->summary();
        r.submitMsAverage = d_->submitCount > 0 ? d_->submitMsTotal / static_cast<double>(d_->submitCount) : 0;
    }
    if (d_->screenEncoder) r.screenEncoder = d_->screenEncoder->stats();
    r.warnings = d_->warnings;
    for (const auto& c : d_->cameras) {
        SessionReport::Camera rc;
        rc.name = c->name;
        rc.mode = c->mode;
        rc.stats = c->capture->stats();
        rc.frames = c->count.frames.load();
        rc.dropped = c->count.dropped.load();
        rc.firstNs = c->count.firstNs.load();
        rc.lastNs = c->count.lastNs.load();
        if (c->encoder) rc.encoder = c->encoder->stats();
        if (!rc.stats.error.empty()) r.warnings.push_back(c->name + " stopped: " + rc.stats.error);
        r.cameras.push_back(std::move(rc));
    }
    for (const auto* t : d_->tracks) r.audio.push_back(t->stats());
    return r;
}

std::vector<fs::path> findUnfinished(const fs::path& folder)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(folder, ec)) {
        if (e.path().extension() != ".recording") continue;
        fs::path media = e.path();
        media.replace_extension(); // drop .recording
        if (fs::exists(media, ec)) out.push_back(media);
        else fs::remove(e.path(), ec); // nothing was written before the stop
    }
    return out;
}

void recoverUnfinished(const fs::path& recording)
{
    fs::path cut = recording;
    cut.replace_extension(".cut-off" + recording.extension().string());
    fs::rename(recording, cut);
    try {
        med::repairRecording(cut.string(), recording.string());
    } catch (...) {
        std::error_code ec;
        fs::remove(recording, ec);
        fs::rename(cut, recording, ec);
        throw;
    }
    std::error_code ec;
    fs::remove(markerFor(recording), ec);
}

} // namespace canawesome::recorder
