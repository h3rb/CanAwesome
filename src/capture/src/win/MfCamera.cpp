// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Webcams through Media Foundation: the source reader decodes whatever the camera sends (MJPG, YUY2, NV12)
// to 32-bit RGB in system memory, and each frame is copied into a BGRA texture on the camera's own D3D11
// device for the hardware encoder. A camera at 1080p30 is about 250 MB/s of copies, small next to the
// screen path, and the reader's converters handle every camera format without code of ours.
#include "canawesome/capture/Camera.hpp"

#include <windows.h>
#include <d3d11_4.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <winrt/base.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace canawesome::capture {

namespace {

// MFSampleExtension_DeviceReferenceSystemTime (mfcaptureengine.h): the driver's capture time, QPC in 100 ns.
constexpr GUID kDeviceReferenceSystemTime = {0x6523775a, 0xba2d, 0x405f, {0xb2, 0xc5, 0x01, 0xff, 0x88, 0xe2, 0xe8, 0xf6}};

std::string toUtf8(const wchar_t* text)
{
    if (text == nullptr || *text == 0) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(length - 1, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
    return out;
}

void check(HRESULT hr, const char* what)
{
    if (FAILED(hr)) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), " (0x%08lx)", static_cast<unsigned long>(hr));
        throw std::runtime_error(std::string(what) + buf);
    }
}

// What a camera failure means to the person recording, or "" when the code says nothing useful. USB
// webcams share their port's bandwidth: a second one on the same port or hub often opens but cannot start
// streaming, which Windows reports with the same codes as a camera another app holds.
std::string cameraTrouble(HRESULT hr)
{
    if (hr == MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED || hr == MF_E_VIDEO_DEVICE_LOCKED ||
        hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || hr == HRESULT_FROM_WIN32(ERROR_BUSY)) {
        return "in use by another app";
    }
    if (hr == E_ACCESSDENIED) return "Windows does not let apps use the camera (Settings, Privacy & security, Camera)";
    if (hr == MF_E_HW_MFT_FAILED_START_STREAMING || hr == HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES) ||
        hr == E_OUTOFMEMORY || hr == HRESULT_FROM_WIN32(ERROR_GEN_FAILURE)) {
        return "could not start: another app may be using it, or its USB port has no bandwidth left "
               "(plug it into another USB port, away from the other webcams)";
    }
    if (hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED) ||
        hr == HRESULT_FROM_WIN32(ERROR_DEVICE_REMOVED)) {
        return "unplugged";
    }
    return {};
}

std::string hex(HRESULT hr)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08lx", static_cast<unsigned long>(hr));
    return buf;
}

// MFStartup once per process; Media Foundation reference-counts it.
struct MfRuntime {
    MfRuntime()
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    }
};
void ensureMf()
{
    static MfRuntime runtime;
}

std::string allocatedString(IMFActivate* a, const GUID& key)
{
    wchar_t* value = nullptr;
    UINT32 length = 0;
    if (FAILED(a->GetAllocatedString(key, &value, &length))) return {};
    std::string out = toUtf8(value);
    CoTaskMemFree(value);
    return out;
}

std::vector<winrt::com_ptr<IMFActivate>> enumerateCameras()
{
    ensureMf();
    winrt::com_ptr<IMFAttributes> attrs;
    check(MFCreateAttributes(attrs.put(), 1), "MFCreateAttributes");
    check(attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID), "camera filter");
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    check(MFEnumDeviceSources(attrs.get(), &list, &count), "MFEnumDeviceSources");
    std::vector<winrt::com_ptr<IMFActivate>> out;
    for (UINT32 i = 0; i < count; ++i) {
        winrt::com_ptr<IMFActivate> a;
        a.attach(list[i]);
        out.push_back(std::move(a));
    }
    CoTaskMemFree(list);
    return out;
}

std::string subtypeName(const GUID& g)
{
    if (g == MFVideoFormat_NV12) return "NV12";
    if (g == MFVideoFormat_YUY2) return "YUY2";
    if (g == MFVideoFormat_MJPG) return "MJPG";
    if (g == MFVideoFormat_RGB32) return "RGB32";
    if (g == MFVideoFormat_RGB24) return "RGB24";
    if (g == MFVideoFormat_I420) return "I420";
    if (g == MFVideoFormat_H264) return "H264";
    // FourCC subtypes keep the code in Data1.
    char cc[5] = {static_cast<char>(g.Data1 & 0xff), static_cast<char>((g.Data1 >> 8) & 0xff),
                  static_cast<char>((g.Data1 >> 16) & 0xff), static_cast<char>((g.Data1 >> 24) & 0xff), 0};
    for (int i = 0; i < 4; ++i) {
        if (cc[i] < 0x20 || cc[i] > 0x7e) {
            char hex[16];
            std::snprintf(hex, sizeof(hex), "0x%08lx", static_cast<unsigned long>(g.Data1));
            return hex;
        }
    }
    return cc;
}

winrt::com_ptr<ID3D11Device> createDevice()
{
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    winrt::com_ptr<ID3D11Device> device;
    // VIDEO_SUPPORT: the encoder converts BGRA to NV12 with the D3D11 video processor on this device.
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                            device.put(), nullptr, nullptr),
          "D3D11CreateDevice");
    if (auto mt = device.try_as<ID3D11Multithread>()) mt->SetMultithreadProtected(TRUE);
    return device;
}

class MfCamera final : public CameraCapture {
public:
    ~MfCamera() override { stop(); }

    CameraMode open(const CameraOptions& options) override
    {
        ensureMf();
        winrt::com_ptr<IMFActivate> chosen;
        for (auto& a : enumerateCameras()) {
            if (options.id.empty() || allocatedString(a.get(), MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK) == options.id) {
                chosen = a;
                break;
            }
        }
        if (!chosen) throw std::runtime_error("camera not found (unplugged?)");
        name_ = allocatedString(chosen.get(), MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME);
        fail(chosen->ActivateObject(IID_PPV_ARGS(source_.put())), "could not be opened (in use by another app?)");

        winrt::com_ptr<IMFAttributes> attrs;
        check(MFCreateAttributes(attrs.put(), 2), "MFCreateAttributes");
        // The reader adds the MJPG decoder and the colour converter to RGB32.
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        fail(MFCreateSourceReaderFromMediaSource(source_.get(), attrs.get(), reader_.put()), "could not be read");

        // Pick the camera's mode closest to the wanted size, then rate. Uncompressed beats MJPG at a tie
        // (no decode), and MJPG beats nothing: most cameras offer 1080p30 only as MJPG over USB 2.
        const auto stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        winrt::com_ptr<IMFMediaType> best;
        double bestScore = 1e300;
        for (DWORD i = 0;; ++i) {
            winrt::com_ptr<IMFMediaType> t;
            if (FAILED(reader_->GetNativeMediaType(stream, i, t.put()))) break;
            UINT32 w = 0, h = 0, num = 0, den = 1;
            MFGetAttributeSize(t.get(), MF_MT_FRAME_SIZE, &w, &h);
            MFGetAttributeRatio(t.get(), MF_MT_FRAME_RATE, &num, &den);
            GUID sub{};
            t->GetGUID(MF_MT_SUBTYPE, &sub);
            if (sub == MFVideoFormat_H264 || w == 0 || h == 0) continue;
            const double fps = den > 0 ? static_cast<double>(num) / den : 0;
            const double sizeMiss = std::abs(std::log(static_cast<double>(w) * h / (static_cast<double>(options.width) * options.height)));
            const double rateMiss = std::abs(std::log(std::max(fps, 1.0) / std::max(options.fps, 1.0)));
            const double score = sizeMiss * 10 + rateMiss * 4 + (sub == MFVideoFormat_MJPG ? 0.01 : 0);
            if (score < bestScore) {
                bestScore = score;
                best = t;
                mode_ = CameraMode{static_cast<int>(w), static_cast<int>(h), fps, subtypeName(sub)};
            }
        }
        if (!best) throw std::runtime_error(name_ + ": no usable video mode");
        fail(reader_->SetCurrentMediaType(stream, nullptr, best.get()), "refused its own video mode");

        winrt::com_ptr<IMFMediaType> out;
        check(MFCreateMediaType(out.put()), "MFCreateMediaType");
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(out.get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(mode_.width), static_cast<UINT32>(mode_.height));
        check(reader_->SetCurrentMediaType(stream, nullptr, out.get()), "convert camera frames to RGB");

        device_ = createDevice();
        device_->GetImmediateContext(context_.put());
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(mode_.width);
        desc.Height = static_cast<UINT>(mode_.height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        check(device_->CreateTexture2D(&desc, nullptr, texture_.put()), "camera texture");
        firstPicture();
        return mode_;
    }

    void* device() const override { return device_.get(); }

    void start(FrameCallback onFrame) override
    {
        if (!reader_) throw std::logic_error("open the camera first");
        onFrame_ = std::move(onFrame);
        running_ = true;
        worker_ = std::thread([this] { loop(); });
    }

    void stop() override
    {
        running_ = false;
        if (worker_.joinable()) worker_.join();
        if (source_) source_->Shutdown();
    }

    CameraStats stats() const override
    {
        std::lock_guard lock(statsMutex_);
        return stats_;
    }

private:
    // Throws std::runtime_error naming the camera and, where the code tells, what is wrong.
    void fail(HRESULT hr, const char* what) const
    {
        if (SUCCEEDED(hr)) return;
        const std::string trouble = cameraTrouble(hr);
        throw std::runtime_error((name_.empty() ? std::string("Webcam") : name_) + ": " + (trouble.empty() ? what : trouble) +
                                 " (" + hex(hr) + ")");
    }

    // Starts the camera and waits for one picture, so a camera that opens but cannot stream (no USB
    // bandwidth left, taken by another app) fails before the recording starts instead of giving an empty
    // track. The read blocks with no timeout of its own, so it runs on a thread; shutting the source down
    // ends it if the camera stays silent. The picture is dropped: it is from before the recording's origin.
    void firstPicture()
    {
        auto read = std::async(std::launch::async, [this]() -> HRESULT {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            DWORD flags = 0;
            LONGLONG sampleTime = 0;
            HRESULT hr = S_OK;
            // Some cameras send a stream tick or an empty sample before their first picture.
            for (int i = 0; i < 10 && SUCCEEDED(hr); ++i) {
                winrt::com_ptr<IMFSample> sample;
                flags = 0;
                hr = reader_->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &sampleTime, sample.put());
                if (SUCCEEDED(hr) && (flags & MF_SOURCE_READERF_ERROR) != 0) hr = MF_E_HW_MFT_FAILED_START_STREAMING;
                if (SUCCEEDED(hr) && (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) hr = MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED;
                if (SUCCEEDED(hr) && sample) break;
            }
            CoUninitialize();
            return hr;
        });
        if (read.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
            source_->Shutdown(); // ends the read
            read.wait();
            throw std::runtime_error(name_ + ": sent no picture for 5 seconds (its USB port may have no bandwidth left; "
                                             "plug it into another USB port, away from the other webcams)");
        }
        fail(read.get(), "could not start");
    }

    void loop()
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const auto stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        std::uint64_t index = 0;
        while (running_) {
            DWORD flags = 0;
            LONGLONG sampleTime = 0;
            winrt::com_ptr<IMFSample> sample;
            // Blocks until the camera's next frame (a frame period at most).
            const HRESULT hr = reader_->ReadSample(stream, 0, nullptr, &flags, &sampleTime, sample.put());
            const std::int64_t arrival = monotonicNowNs();
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR) != 0) {
                std::lock_guard lock(statsMutex_);
                ++stats_.readErrors;
                if (stats_.readErrors > 50) { // unplugged, or taken over by another app
                    const std::string trouble = FAILED(hr) ? cameraTrouble(hr) : std::string();
                    stats_.error = trouble.empty() ? "stopped sending pictures (unplugged?)" : trouble;
                    break;
                }
                continue;
            }
            if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                std::lock_guard lock(statsMutex_);
                if (running_) stats_.error = "stopped sending pictures (unplugged?)";
                break;
            }
            if (!sample) continue;
            if ((flags & MF_SOURCE_READERF_STREAMTICK) != 0) {
                std::lock_guard lock(statsMutex_);
                ++stats_.gaps;
            }

            // Frame time, best first: the driver's capture time (MFSampleExtension_DeviceReferenceSystemTime),
            // then the reader's sample time, both QPC in 100 ns ticks like monotonicNowNs(); a value that
            // is not within a second before arrival is on some other clock and is not used. Arrival time is
            // the last resort: it is later than capture by the camera's latency (25 to 80 ms on REMORSE).
            UINT64 deviceTime = 0;
            const char* clock = "arrival";
            std::int64_t ts = arrival;
            const auto plausible = [arrival](std::int64_t t) { return t > 0 && arrival - t >= 0 && arrival - t < 1'000'000'000LL; };
            if (SUCCEEDED(sample->GetUINT64(kDeviceReferenceSystemTime, &deviceTime)) &&
                plausible(static_cast<std::int64_t>(deviceTime) * 100)) {
                ts = static_cast<std::int64_t>(deviceTime) * 100;
                clock = "device";
            } else if (plausible(sampleTime * 100)) {
                ts = sampleTime * 100;
                clock = "sample";
            }
            {
                std::lock_guard lock(statsMutex_);
                stats_.lagMs = static_cast<double>(arrival - ts) / 1e6;
            }
            if (!upload(*sample)) continue;

            VideoFrame f;
            f.timestampNs = ts;
            f.index = index++;
            f.width = mode_.width;
            f.height = mode_.height;
            f.kind = NativeKind::D3D11Texture;
            f.texture = texture_.get();
            f.crop = Rect{0, 0, mode_.width, mode_.height};
            onFrame_(f);
            std::lock_guard lock(statsMutex_);
            ++stats_.frames;
            stats_.clock = clock;
        }
        CoUninitialize();
    }

    // Copies the RGB32 frame into the texture, top row first whatever the buffer's orientation.
    bool upload(IMFSample& sample)
    {
        winrt::com_ptr<IMFMediaBuffer> buffer;
        if (FAILED(sample.ConvertToContiguousBuffer(buffer.put()))) return false;
        BYTE* data = nullptr;
        LONG pitch = 0;
        winrt::com_ptr<IMF2DBuffer> buffer2d = buffer.try_as<IMF2DBuffer>();
        if (buffer2d && SUCCEEDED(buffer2d->Lock2D(&data, &pitch))) {
            copyRows(data, pitch);
            buffer2d->Unlock2D();
            return true;
        }
        DWORD length = 0;
        if (FAILED(buffer->Lock(&data, nullptr, &length))) return false;
        const LONG stride = mode_.width * 4;
        const bool ok = length >= static_cast<DWORD>(stride * mode_.height);
        // A plain RGB32 buffer is bottom-up (positive default stride means top-down, which the reader
        // does not produce for RGB32).
        if (ok) copyRows(data + static_cast<std::ptrdiff_t>(stride) * (mode_.height - 1), -stride);
        buffer->Unlock();
        return ok;
    }

    void copyRows(const BYTE* firstRow, LONG pitch)
    {
        if (pitch > 0) {
            context_->UpdateSubresource(texture_.get(), 0, nullptr, firstRow, static_cast<UINT>(pitch), 0);
            return;
        }
        // Bottom-up rows: flip into a scratch buffer.
        const std::size_t row = static_cast<std::size_t>(mode_.width) * 4;
        flip_.resize(row * static_cast<std::size_t>(mode_.height));
        for (int y = 0; y < mode_.height; ++y) {
            std::memcpy(flip_.data() + row * static_cast<std::size_t>(y), firstRow + static_cast<std::ptrdiff_t>(pitch) * y, row);
        }
        context_->UpdateSubresource(texture_.get(), 0, nullptr, flip_.data(), static_cast<UINT>(row), 0);
    }

    std::string name_;
    CameraMode mode_;
    winrt::com_ptr<IMFMediaSource> source_;
    winrt::com_ptr<IMFSourceReader> reader_;
    winrt::com_ptr<ID3D11Device> device_;
    winrt::com_ptr<ID3D11DeviceContext> context_;
    winrt::com_ptr<ID3D11Texture2D> texture_;
    std::vector<BYTE> flip_;
    FrameCallback onFrame_;
    std::atomic<bool> running_{false};
    std::thread worker_;
    mutable std::mutex statsMutex_;
    CameraStats stats_;
};

} // namespace

std::vector<CameraInfo> listCameras()
{
    std::vector<CameraInfo> out;
    for (auto& a : enumerateCameras()) {
        out.push_back({allocatedString(a.get(), MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK),
                       allocatedString(a.get(), MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME)});
    }
    return out;
}

std::unique_ptr<CameraCapture> createCameraCapture()
{
    return std::make_unique<MfCamera>();
}

} // namespace canawesome::capture
