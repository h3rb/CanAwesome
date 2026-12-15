// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Windows hardware encoder end to end: every submitted frame must reach the file with its own pixels.
// Regression: the NV12 output views were cached by array slice alone, but each FFmpeg surface is its own
// texture at slice 0, so only the first surface was ever written and every other frame played as solid
// green (all-zero NV12). Needs a GPU with a hardware H.264 encoder; skips where there is none (CI VMs).
// The software path (staging texture, swscale, Media Foundation's or OpenH264's software encoder) runs
// everywhere, CI runners included, and must give the same picture.
#include "canawesome/media/Recording.hpp"
#include "canawesome/media/Repair.hpp"
#include "canawesome/media/VideoDecoder.hpp"
#include "canawesome/media/VideoEncoder.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <windows.h>
#include <d3d11_4.h>

#include <winrt/base.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace canawesome;
namespace fs = std::filesystem;

namespace {

winrt::com_ptr<ID3D11Device> makeDevice()
{
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    winrt::com_ptr<ID3D11Device> device;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
                                 D3D11_SDK_VERSION, device.put(), nullptr, nullptr))) {
        return nullptr;
    }
    if (auto mt = device.try_as<ID3D11Multithread>()) {
        mt->SetMultithreadProtected(TRUE);
    }
    return device;
}

// A BGRA texture like the ones Windows.Graphics.Capture delivers, filled with one grey level.
winrt::com_ptr<ID3D11Texture2D> makeGreyTexture(ID3D11Device* device, int width, int height, float level)
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    winrt::com_ptr<ID3D11Texture2D> texture;
    winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, texture.put()));
    winrt::com_ptr<ID3D11RenderTargetView> rtv;
    winrt::check_hresult(device->CreateRenderTargetView(texture.get(), nullptr, rtv.put()));
    winrt::com_ptr<ID3D11DeviceContext> context;
    device->GetImmediateContext(context.put());
    const float colour[4] = {level, level, level, 1.0f};
    context->ClearRenderTargetView(rtv.get(), colour);
    return texture;
}

double meanLuma(const media::DecodedFrame& frame)
{
    double sum = 0;
    for (int y = 0; y < frame.height; ++y) {
        const std::uint8_t* row = frame.planes[0] + static_cast<std::ptrdiff_t>(y) * frame.strides[0];
        for (int x = 0; x < frame.width; ++x) sum += row[x];
    }
    return sum / (static_cast<double>(frame.width) * frame.height);
}

} // namespace

namespace {

// Encodes 60 frames from three rotating grey sources and checks every one reached the file with its picture.
// Returns false when `encoderName` cannot open here (the caller decides whether that is a skip).
bool encodesEveryFrame(ID3D11Device* device, const std::string& encoderName, std::string& opened, std::string& error)
{
    constexpr int kWidth = 320;
    constexpr int kHeight = 240;
    // Three source textures in rotation, as the capture frame pool hands them out, all mid grey.
    std::vector<winrt::com_ptr<ID3D11Texture2D>> sources;
    for (int i = 0; i < 3; ++i) sources.push_back(makeGreyTexture(device, kWidth, kHeight, 0.5f));

    const fs::path path = fs::temp_directory_path() / "canawesome-d3d11-encoder-test.mkv";
    fs::remove(path);

    auto encoder = media::createHardwareEncoder();
    REQUIRE(encoder != nullptr);
    media::EncoderOptions options;
    options.path = path.string();
    options.width = kWidth;
    options.height = kHeight;
    options.fps = 120;
    options.encoder = encoderName;
    // The software encoders are slower than this loop: wait for room rather than drop frames. The hardware
    // run keeps dropping allowed, so frames pile up and FFmpeg must hand out several surfaces.
    options.offline = encoderName == "software";
    try {
        encoder->open(options, device);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }

    // Submitted back to back, faster than the encoder drains, so FFmpeg must hand out several surfaces.
    constexpr int kFrames = 60;
    for (int i = 0; i < kFrames; ++i) {
        capture::VideoFrame frame;
        frame.kind = capture::NativeKind::D3D11Texture;
        frame.texture = sources[static_cast<std::size_t>(i) % sources.size()].get();
        frame.width = kWidth;
        frame.height = kHeight;
        frame.index = static_cast<std::uint64_t>(i);
        frame.timestampNs = 1'000'000'000LL + i * 8'333'333LL;
        // A region recording: the crop is a sub-rectangle of the source.
        frame.crop = capture::Rect{16, 16, kWidth - 32, kHeight - 32};
        encoder->submit(frame);
    }
    encoder->finish();
    const auto stats = encoder->stats();
    opened = stats.encoderName;
    INFO("encoder " << stats.encoderName);
    REQUIRE(stats.submitted >= 3); // enough frames to need more than one surface

    media::DecoderOptions decoderOptions;
    decoderOptions.hardware = "software";
    auto decoder = media::VideoDecoder::open(path.string(), decoderOptions);
    std::uint64_t decoded = 0;
    while (auto frame = decoder->next()) {
        INFO("frame " << decoded);
        // Mid grey is about luma 126 in limited range; an unwritten NV12 surface decodes as 0.
        // The letterbox bars are limited-range black (16), so the mean stays well above that.
        CHECK(meanLuma(*frame) > 60.0);
        ++decoded;
    }
    CHECK(decoded == stats.submitted);
    decoder.reset();
    fs::remove(path);
    return true;
}

} // namespace

TEST_CASE("D3D11 encoder writes every frame, not just the first surface", "[media][gpu]")
{
    auto device = makeDevice();
    if (!device) SKIP("no hardware D3D11 device");
    std::string opened, error;
    if (!encodesEveryFrame(device.get(), "auto", opened, error)) SKIP(std::string("no video encoder: ") + error);
}

// The fallback for PCs without a hardware encoder: forced here so it runs on every machine.
TEST_CASE("the software encoder writes every frame with its picture", "[media]")
{
    auto device = makeDevice();
    if (!device) SKIP("no D3D11 device");
    std::string opened, error;
    const bool ok = encodesEveryFrame(device.get(), "software", opened, error);
    INFO(error);
    REQUIRE(ok);
    CHECK(opened.find("(software)") != std::string::npos);
}

TEST_CASE("a recording's webcam track is found, in step, and copied into a file of its own", "[media][gpu]")
{
    auto device = makeDevice();
    if (!device) SKIP("no hardware D3D11 device");
    const fs::path path = fs::temp_directory_path() / "canawesome-webcam-test.mkv";
    const fs::path webcam = fs::temp_directory_path() / "canawesome-webcam-test webcam.mkv";
    fs::remove(path);
    fs::remove(webcam);

    // A screen (dark grey, 320x240) from 0 s and a webcam (light grey, 160x120) from 0.5 s, 2 s long, as
    // the recorder writes them: two video tracks in one file.
    auto recording = media::createRecording(path.string());
    REQUIRE(recording != nullptr);
    media::EncoderOptions screenOptions;
    screenOptions.width = 320;
    screenOptions.height = 240;
    screenOptions.fps = 30;
    screenOptions.offline = true; // wait for room instead of dropping frames submitted back to back
    media::EncoderOptions cameraOptions = screenOptions;
    cameraOptions.width = 160;
    cameraOptions.height = 120;
    cameraOptions.title = "Test Camera";
    media::VideoEncoder* screen = nullptr;
    media::VideoEncoder* camera = nullptr;
    try {
        screen = &recording->addVideo(screenOptions, device.get());
        camera = &recording->addVideo(cameraOptions, device.get());
    } catch (const std::exception& e) {
        SKIP(std::string("no hardware encoder: ") + e.what());
    }
    const auto dark = makeGreyTexture(device.get(), 320, 240, 0.2f);
    const auto light = makeGreyTexture(device.get(), 160, 120, 0.9f);
    constexpr std::int64_t origin = 1'000'000'000;
    recording->start(origin);
    for (int i = 0; i < 60; ++i) {
        const std::int64_t t = origin + i * 33'333'333LL;
        capture::VideoFrame frame;
        frame.kind = capture::NativeKind::D3D11Texture;
        frame.texture = dark.get();
        frame.width = 320;
        frame.height = 240;
        frame.index = static_cast<std::uint64_t>(i);
        frame.timestampNs = t;
        frame.crop = capture::Rect{0, 0, 320, 240};
        screen->submit(frame);
        if (t >= origin + 500'000'000) {
            frame.texture = light.get();
            frame.width = 160;
            frame.height = 120;
            frame.crop = capture::Rect{0, 0, 160, 120};
            camera->submit(frame);
        }
    }
    recording->finish(origin + 2'000'000'000);
    recording.reset();

    const auto extras = media::extraVideoTracks(path.string());
    REQUIRE(extras.size() == 1);
    CHECK(extras[0].title == "Test Camera");
    CHECK(extras[0].offset == Catch::Approx(0.5).margin(0.05));

    media::extractTrack(path.string(), extras[0].stream, webcam.string());
    media::DecoderOptions decoderOptions;
    decoderOptions.hardware = "software";
    {
        auto decoder = media::VideoDecoder::open(webcam.string(), decoderOptions);
        CHECK(decoder->info().width == 160);
        int frames = 0;
        while (auto frame = decoder->next()) {
            CHECK(meanLuma(*frame) > 150.0); // the light webcam, not the dark screen
            ++frames;
        }
        CHECK(frames > 30);
        CHECK(media::extraVideoTracks(webcam.string()).empty());
    }
    // For a look in the app: CANAWESOME_KEEP_WEBCAM_TEST=folder keeps the recording there.
    char keep[MAX_PATH]{};
    if (GetEnvironmentVariableA("CANAWESOME_KEEP_WEBCAM_TEST", keep, MAX_PATH) > 0)
        fs::copy_file(path, fs::path(keep) / "screen-and-webcam.mkv", fs::copy_options::overwrite_existing);
    fs::remove(path);
    fs::remove(webcam);
}
