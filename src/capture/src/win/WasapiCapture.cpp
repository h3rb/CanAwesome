// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// WASAPI audio capture: shared mode, one stream per endpoint. Microphones are capture endpoints; system
// audio is a render endpoint opened in loopback mode. The audio engine converts to 32-bit float at the
// device's own rate; drift against the video clock is corrected later, from the packet timestamps.
#include "canawesome/capture/Audio.hpp"
#include "canawesome/capture/Capture.hpp"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propidl.h>
// Last: defines (rather than declares) the property keys used here.
#include <initguid.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>

#include <winrt/base.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <stdexcept>
#include <thread>

namespace canawesome::capture {

namespace {

constexpr REFERENCE_TIME kBufferDuration = 2'000'000; // 200 ms of slack in the engine before data is lost

// COM for the calling thread, multithreaded. Leaves an existing apartment alone.
class ComScope {
public:
    ComScope() : ok_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~ComScope()
    {
        if (ok_) CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

private:
    bool ok_;
};

std::string utf8(const wchar_t* w)
{
    if (w == nullptr) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(std::max(n, 1)) - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wide(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<std::size_t>(std::max(n, 1)) - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

winrt::com_ptr<IMMDeviceEnumerator> enumerator()
{
    winrt::com_ptr<IMMDeviceEnumerator> e;
    winrt::check_hresult(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(e.put())));
    return e;
}

AudioDeviceInfo describe(IMMDevice* device, bool system, const std::wstring& defaultId)
{
    AudioDeviceInfo info;
    info.system = system;
    LPWSTR id = nullptr;
    if (SUCCEEDED(device->GetId(&id))) {
        info.id = utf8(id);
        info.isDefault = defaultId == id;
        CoTaskMemFree(id);
    }
    winrt::com_ptr<IPropertyStore> props;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, props.put()))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) {
            info.name = utf8(v.pwszVal);
        }
        PropVariantClear(&v);
    }
    winrt::com_ptr<IAudioClient> client;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.put_void()))) {
        WAVEFORMATEX* mix = nullptr;
        if (SUCCEEDED(client->GetMixFormat(&mix))) {
            info.sampleRate = static_cast<int>(mix->nSamplesPerSec);
            info.channels = mix->nChannels;
            CoTaskMemFree(mix);
        }
    }
    return info;
}

std::wstring defaultId(IMMDeviceEnumerator* e, EDataFlow flow)
{
    winrt::com_ptr<IMMDevice> d;
    LPWSTR id = nullptr;
    if (FAILED(e->GetDefaultAudioEndpoint(flow, eConsole, d.put())) || FAILED(d->GetId(&id))) return {};
    std::wstring out = id;
    CoTaskMemFree(id);
    return out;
}

std::vector<AudioDeviceInfo> enumerate(IMMDeviceEnumerator* e)
{
    std::vector<AudioDeviceInfo> out;
    for (const EDataFlow flow : {eCapture, eRender}) {
        const std::wstring def = defaultId(e, flow);
        winrt::com_ptr<IMMDeviceCollection> list;
        if (FAILED(e->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, list.put()))) continue;
        UINT count = 0;
        list->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            winrt::com_ptr<IMMDevice> d;
            if (SUCCEEDED(list->Item(i, d.put()))) out.push_back(describe(d.get(), flow == eRender, def));
        }
    }
    return out;
}

class WasapiCapture final : public AudioCapture {
public:
    explicit WasapiCapture(const std::string& query)
    {
        ComScope com;
        auto e = enumerator();
        winrt::com_ptr<IMMDevice> device;
        if (query == "default-mic" || query == "default-system") {
            const EDataFlow flow = query == "default-mic" ? eCapture : eRender;
            winrt::check_hresult(e->GetDefaultAudioEndpoint(flow, eConsole, device.put()));
            info_ = describe(device.get(), flow == eRender, defaultId(e.get(), flow));
        } else {
            // Exact id first, then a case-insensitive name match (microphones win over outputs).
            const auto all = enumerate(e.get());
            auto it = std::find_if(all.begin(), all.end(), [&](const auto& d) { return d.id == query; });
            if (it == all.end()) {
                const std::string q = lower(query);
                it = std::find_if(all.begin(), all.end(), [&](const auto& d) { return lower(d.name).find(q) != std::string::npos; });
            }
            if (it == all.end()) throw std::runtime_error("no audio device matches \"" + query + "\"");
            info_ = *it;
            winrt::check_hresult(e->GetDevice(wide(info_.id).c_str(), device.put()));
        }
        winrt::check_hresult(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client_.put_void()));

        WAVEFORMATEX* mix = nullptr;
        winrt::check_hresult(client_->GetMixFormat(&mix));
        // Ask for float at the device's own rate and channel layout; the engine converts if it must.
        WAVEFORMATEXTENSIBLE want{};
        want.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        want.Format.nChannels = mix->nChannels;
        want.Format.nSamplesPerSec = mix->nSamplesPerSec;
        want.Format.wBitsPerSample = 32;
        want.Format.nBlockAlign = static_cast<WORD>(mix->nChannels * 4);
        want.Format.nAvgBytesPerSec = want.Format.nSamplesPerSec * want.Format.nBlockAlign;
        want.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        want.Samples.wValidBitsPerSample = 32;
        want.dwChannelMask = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
                                 ? reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->dwChannelMask
                                 : 0;
        want.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        CoTaskMemFree(mix);

        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                      AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (info_.system) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        winrt::check_hresult(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufferDuration, 0,
                                                 &want.Format, nullptr));
        format_.sampleRate = static_cast<int>(want.Format.nSamplesPerSec);
        format_.channels = want.Format.nChannels;
        event_.attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        winrt::check_hresult(client_->SetEventHandle(event_.get()));
        winrt::check_hresult(client_->GetService(IID_PPV_ARGS(capture_.put())));
    }

    ~WasapiCapture() override { stop(); }

    AudioFormat format() const override { return format_; }
    const AudioDeviceInfo& device() const override { return info_; }

    void start(AudioCallback onPacket) override
    {
        if (thread_.joinable()) return;
        callback_ = std::move(onPacket);
        stopping_ = false;
        winrt::check_hresult(client_->Start());
        thread_ = std::thread([this] { loop(); });
    }

    void stop() override
    {
        if (!thread_.joinable()) return;
        stopping_ = true;
        SetEvent(event_.get());
        thread_.join();
        client_->Stop();
    }

private:
    void loop()
    {
        ComScope com;
        DWORD task = 0;
        const HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        std::vector<float> silence;
        while (!stopping_) {
            // Loopback signals the event only while something plays, so poll as well.
            WaitForSingleObject(event_.get(), 10);
            for (;;) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                UINT64 devicePosition = 0;
                UINT64 qpc = 0;
                const HRESULT hr = capture_->GetBuffer(&data, &frames, &flags, &devicePosition, &qpc);
                if (hr == AUDCLNT_S_BUFFER_EMPTY || FAILED(hr)) {
                    if (FAILED(hr)) stopping_ = true; // device unplugged or reset; the track ends here
                    break;
                }
                AudioPacket p;
                p.frames = static_cast<int>(frames);
                p.arrivalNs = monotonicNowNs();
                // qpc is QPC in 100 ns units: the same clock as the video frames.
                p.timestampNs = (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) || qpc == 0
                                    ? p.arrivalNs - static_cast<std::int64_t>(frames) * 1'000'000'000 / format_.sampleRate
                                    : static_cast<std::int64_t>(qpc) * 100;
                p.devicePosition = devicePosition;
                p.discontinuity = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                    silence.assign(static_cast<std::size_t>(frames) * static_cast<std::size_t>(format_.channels), 0.0f);
                    p.samples = silence.data();
                } else {
                    p.samples = reinterpret_cast<const float*>(data);
                }
                callback_(p);
                capture_->ReleaseBuffer(frames);
            }
        }
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    }

    AudioDeviceInfo info_;
    AudioFormat format_;
    winrt::com_ptr<IAudioClient> client_;
    winrt::com_ptr<IAudioCaptureClient> capture_;
    winrt::handle event_;
    AudioCallback callback_;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

} // namespace

std::vector<AudioDeviceInfo> listAudioDevices()
{
    ComScope com;
    return enumerate(enumerator().get());
}

std::unique_ptr<AudioCapture> createAudioCapture(const std::string& id)
{
    try {
        return std::make_unique<WasapiCapture>(id);
    } catch (const winrt::hresult_error& e) {
        // Not a std::exception: say it as the std::runtime_error callers expect (microphone access turned off
        // in Windows, or another app holding the device).
        throw std::runtime_error("cannot open the audio device: " + winrt::to_string(e.message()));
    }
}

} // namespace canawesome::capture
