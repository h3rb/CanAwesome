// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Windows.Graphics.Capture backend. Frames stay on the GPU as D3D11 textures on a device we own, so the
// encoder can share that device and never copy pixels to system memory.
//
// Why WGC over DXGI Desktop Duplication: it captures single windows (Duplication only does whole outputs),
// works across adapters on hybrid-GPU laptops, has no per-output session limit, and on Windows 11 24H2+
// (build 26100) MinUpdateInterval lifts the default pacing so high-refresh displays deliver every frame.
//
// A region across displays (TargetKind::Desktop) runs one capture session per display it touches and copies
// each display's part onto one canvas texture the size of the region; every arriving frame hands the canvas on.
#include "canawesome/capture/Capture.hpp"
#include "canawesome/capture/Desktop.hpp"

#include <windows.h>
#include <d3d11_4.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace canawesome::capture {

namespace wgc = winrt::Windows::Graphics::Capture;
namespace wdx = winrt::Windows::Graphics::DirectX;

namespace {

std::string toUtf8(const wchar_t* text)
{
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) {
        return {};
    }
    std::string out(static_cast<std::size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
    return out;
}

void ensureApartment()
{
    static std::once_flag once;
    std::call_once(once, [] {
        // The caller may already own an apartment (Qt initialises STA on the GUI thread); that is fine.
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (const winrt::hresult_error&) {
        }
    });
}

winrt::com_ptr<ID3D11Device> createDevice()
{
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    winrt::com_ptr<ID3D11Device> device;
    // VIDEO_SUPPORT: the encoder converts BGRA to NV12 with the D3D11 video processor on this device.
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                                           ARRAYSIZE(levels), D3D11_SDK_VERSION, device.put(), nullptr,
                                           nullptr));
    // Capture callbacks, the converter and the encoder thread all touch the immediate context.
    if (auto mt = device.try_as<ID3D11Multithread>()) {
        mt->SetMultithreadProtected(TRUE);
    }
    return device;
}

// The part of a captured window's frame that is the window people see. Windows.Graphics.Capture can hand over
// the whole window rectangle, invisible resize borders included (about 7 px on the left, the right and the
// bottom on Windows 10 and 11, none on top), while the recorder places the window, and so the recorded cursor,
// by its visible bounds (DWMWA_EXTENDED_FRAME_BOUNDS). Left in, those borders pushed the picture sideways
// against the cursor by up to their width (and squeezed it a little), which showed as a cursor a few pixels
// off across but right up and down. The whole frame when it already is the visible part, or mid-resize.
Rect visibleWindowPart(HWND hwnd, int frameWidth, int frameHeight)
{
    const Rect whole{0, 0, frameWidth, frameHeight};
    RECT window{}, visible{};
    if (!GetWindowRect(hwnd, &window) || FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible))))
        return whole;
    if (window.right - window.left != frameWidth || window.bottom - window.top != frameHeight) return whole;
    const int x0 = std::clamp(static_cast<int>(visible.left - window.left), 0, frameWidth);
    const int y0 = std::clamp(static_cast<int>(visible.top - window.top), 0, frameHeight);
    const int x1 = std::clamp(static_cast<int>(visible.right - window.left), x0, frameWidth);
    const int y1 = std::clamp(static_cast<int>(visible.bottom - window.top), y0, frameHeight);
    if (x1 - x0 < 2 || y1 - y0 < 2) return whole;
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

class WgcCapture final : public ScreenCapture {
public:
    WgcCapture()
    {
        ensureApartment();
        d3dDevice_ = createDevice();
        const auto dxgiDevice = d3dDevice_.as<IDXGIDevice>();
        winrt::com_ptr<::IInspectable> inspectable;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.get(), inspectable.put()));
        device_ = inspectable.as<wdx::Direct3D11::IDirect3DDevice>();
    }

    ~WgcCapture() override { stop(); }

    [[nodiscard]] void* device() const override { return d3dDevice_.get(); }

    void start(const CaptureOptions& options, FrameCallback onFrame) override
    {
        stop();
        options_ = options;
        onFrame_ = std::move(onFrame);
        if (options.kind == TargetKind::Desktop) {
            const DesktopPlan plan = planDesktopRegion(listDisplays(), options.region);
            if (plan.empty()) throw std::runtime_error("the region is on no active display");
            if (plan.singleDisplay < 0) {
                startDesktop(plan);
                return;
            }
            // All on one display: an ordinary crop, no canvas.
            options_.kind = TargetKind::Display;
            options_.displayIndex = plan.singleDisplay;
            options_.region = plan.local;
        }
        item_ = createItem(options_);
        size_ = item_.Size();

        pool_ = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
            device_, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, kBuffers, size_);
        frameArrived_ = pool_.FrameArrived(winrt::auto_revoke, {this, &WgcCapture::onFrameArrived});
        session_ = pool_.CreateCaptureSession(item_);
        configure(session_, options.drawCursor);
        session_.StartCapture();
    }

    void stop() override
    {
        frameArrived_.revoke();
        if (session_) {
            session_.Close();
            session_ = nullptr;
        }
        if (pool_) {
            pool_.Close();
            pool_ = nullptr;
        }
        item_ = nullptr;
        for (auto& p : parts_) {
            p->arrived.revoke();
            if (p->session) p->session.Close();
            if (p->pool) p->pool.Close();
        }
        // A frame callback already running finishes before the parts go; one that starts later finds none.
        std::lock_guard lock(canvasMutex_);
        parts_.clear();
        canvas_ = nullptr;
    }

private:
    static constexpr int kBuffers = 3; // 4 measured no better at 120 Hz

    // One display's share of a region across displays.
    struct Part {
        DisplayInfo display;
        Rect area; // virtual-desktop pixels
        wgc::GraphicsCaptureItem item{nullptr};
        wgc::Direct3D11CaptureFramePool pool{nullptr};
        wgc::GraphicsCaptureSession session{nullptr};
        wgc::Direct3D11CaptureFramePool::FrameArrived_revoker arrived;
        winrt::Windows::Graphics::SizeInt32 size{};
        bool seen = false;
    };

    static void configure(const wgc::GraphicsCaptureSession& session, bool drawCursor)
    {
        session.IsCursorCaptureEnabled(drawCursor);
        try {
            session.IsBorderRequired(false); // Windows 11; older builds keep the yellow border
        } catch (const winrt::hresult_error&) {
        }
        try {
            // Default pacing holds delivery below high refresh rates. 1 ms lets every vsync through;
            // FrameStats skips anything faster than the requested rate. Needs build 26100.
            session.MinUpdateInterval(winrt::Windows::Foundation::TimeSpan{std::chrono::milliseconds(1)});
        } catch (const winrt::hresult_error&) {
        }
    }

    void startDesktop(const DesktopPlan& plan)
    {
        region_ = plan.region;
        lastNs_ = 0;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(region_.width);
        desc.Height = static_cast<UINT>(region_.height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        // As the capture textures: the encoder's video processor reads it, the clear writes it.
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        winrt::check_hresult(d3dDevice_->CreateTexture2D(&desc, nullptr, canvas_.put()));
        winrt::com_ptr<ID3D11DeviceContext> context;
        d3dDevice_->GetImmediateContext(context.put());
        // Black where no display shows (the gaps of a desktop that is not a rectangle, or a display that is off).
        winrt::com_ptr<ID3D11RenderTargetView> view;
        winrt::check_hresult(d3dDevice_->CreateRenderTargetView(canvas_.get(), nullptr, view.put()));
        const float black[4] = {0.f, 0.f, 0.f, 1.f};
        context->ClearRenderTargetView(view.get(), black);

        const auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        {
            std::lock_guard lock(canvasMutex_);
            for (const auto& source : plan.parts) {
                auto p = std::make_unique<Part>();
                p->display = source.display;
                p->area = source.area;
                winrt::check_hresult(interop->CreateForMonitor(reinterpret_cast<HMONITOR>(p->display.nativeHandle),
                                                               winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                               winrt::put_abi(p->item)));
                p->size = p->item.Size();
                p->pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
                    device_, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, kBuffers, p->size);
                const std::size_t i = parts_.size();
                p->arrived = p->pool.FrameArrived(winrt::auto_revoke,
                                                  [this, i](const wgc::Direct3D11CaptureFramePool& pool, const winrt::Windows::Foundation::IInspectable&) {
                                                      onPartArrived(i, pool);
                                                  });
                p->session = p->pool.CreateCaptureSession(p->item);
                configure(p->session, options_.drawCursor);
                parts_.push_back(std::move(p));
            }
        }
        for (auto& p : parts_) p->session.StartCapture();
    }

    // Copies a display's newest frame onto the canvas and hands the canvas on, once every display has sent one
    // (until then the canvas would show black where a display has not arrived yet).
    void onPartArrived(std::size_t i, const wgc::Direct3D11CaptureFramePool& pool)
    {
        std::lock_guard lock(canvasMutex_);
        if (i >= parts_.size() || !canvas_) return;
        Part& p = *parts_[i];
        const auto frame = pool.TryGetNextFrame();
        if (!frame) return;
        const auto contentSize = frame.ContentSize();
        if (contentSize.Width != p.size.Width || contentSize.Height != p.size.Height) {
            // The display changed mode while recording.
            p.size = contentSize;
            pool.Recreate(device_, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, kBuffers, p.size);
        }
        winrt::com_ptr<ID3D11Texture2D> texture;
        const auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);

        const int w = std::min(contentSize.Width, static_cast<int>(desc.Width));
        const int h = std::min(contentSize.Height, static_cast<int>(desc.Height));
        // The part in this display's pixels, clipped to what arrived.
        const Rect src = intersect(Rect{p.area.x - p.display.bounds.x, p.area.y - p.display.bounds.y, p.area.width, p.area.height},
                                   Rect{0, 0, w, h});
        if (!src.empty()) {
            const D3D11_BOX box{static_cast<UINT>(src.x), static_cast<UINT>(src.y), 0,
                                static_cast<UINT>(src.x + src.width), static_cast<UINT>(src.y + src.height), 1};
            winrt::com_ptr<ID3D11DeviceContext> context;
            d3dDevice_->GetImmediateContext(context.put());
            context->CopySubresourceRegion(canvas_.get(), 0, static_cast<UINT>(src.x + p.display.bounds.x - region_.x),
                                           static_cast<UINT>(src.y + p.display.bounds.y - region_.y), 0, texture.get(), 0, &box);
        }
        p.seen = true;
        if (!std::all_of(parts_.begin(), parts_.end(), [](const auto& q) { return q->seen; })) return;

        const std::int64_t timestampNs = frame.SystemRelativeTime().count() * 100;
        // Displays deliver on their own threads; a frame stamped no later than the last one handed on would run
        // the timeline backwards. Its pixels are on the canvas and go out with the next frame.
        if (timestampNs <= lastNs_) return;
        lastNs_ = timestampNs;
        VideoFrame out;
        out.timestampNs = timestampNs;
        out.index = index_++;
        out.width = region_.width;
        out.height = region_.height;
        out.kind = NativeKind::D3D11Texture;
        out.texture = canvas_.get();
        out.crop = Rect{0, 0, region_.width, region_.height};
        onFrame_(out);
    }

    wgc::GraphicsCaptureItem createItem(const CaptureOptions& options) const
    {
        const auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        wgc::GraphicsCaptureItem item{nullptr};
        if (options.kind == TargetKind::Window) {
            winrt::check_hresult(interop->CreateForWindow(reinterpret_cast<HWND>(options.window),
                                                          winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                          winrt::put_abi(item)));
            return item;
        }
        const auto displays = listDisplays();
        const auto it = std::find_if(displays.begin(), displays.end(),
                                     [&](const DisplayInfo& d) { return d.index == options.displayIndex; });
        if (it == displays.end()) {
            throw std::runtime_error("no display with index " + std::to_string(options.displayIndex));
        }
        winrt::check_hresult(interop->CreateForMonitor(reinterpret_cast<HMONITOR>(it->nativeHandle),
                                                       winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                       winrt::put_abi(item)));
        return item;
    }

    void onFrameArrived(const wgc::Direct3D11CaptureFramePool& pool, const winrt::Windows::Foundation::IInspectable&)
    {
        const auto frame = pool.TryGetNextFrame();
        if (!frame) {
            return;
        }
        const auto contentSize = frame.ContentSize();
        if (contentSize.Width != size_.Width || contentSize.Height != size_.Height) {
            // A captured window was resized. New buffers take effect from the next frame.
            size_ = contentSize;
            pool.Recreate(device_, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, kBuffers, size_);
        }

        winrt::com_ptr<ID3D11Texture2D> texture;
        const auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);

        VideoFrame out;
        // SystemRelativeTime is QPC expressed in 100 ns ticks: the same clock as monotonicNowNs().
        out.timestampNs = frame.SystemRelativeTime().count() * 100;
        out.index = index_++;
        out.width = std::min(contentSize.Width, static_cast<int>(desc.Width));
        out.height = std::min(contentSize.Height, static_cast<int>(desc.Height));
        out.kind = NativeKind::D3D11Texture;
        out.texture = texture.get();
        out.crop = Rect{0, 0, out.width, out.height};
        if (options_.kind == TargetKind::Window) out.crop = visibleWindowPart(reinterpret_cast<HWND>(options_.window), out.width, out.height);
        if (!options_.region.empty()) {
            // A region of a window is counted from its visible top-left, as the recorder places it.
            const Rect base = out.crop;
            const int x0 = base.x + std::clamp(options_.region.x, 0, base.width);
            const int y0 = base.y + std::clamp(options_.region.y, 0, base.height);
            const int x1 = base.x + std::clamp(options_.region.x + options_.region.width, x0 - base.x, base.width);
            const int y1 = base.y + std::clamp(options_.region.y + options_.region.height, y0 - base.y, base.height);
            out.crop = Rect{x0, y0, x1 - x0, y1 - y0};
        }
        onFrame_(out);
    }

    winrt::com_ptr<ID3D11Device> d3dDevice_;
    wdx::Direct3D11::IDirect3DDevice device_{nullptr};
    wgc::GraphicsCaptureItem item_{nullptr};
    wgc::Direct3D11CaptureFramePool pool_{nullptr};
    wgc::GraphicsCaptureSession session_{nullptr};
    wgc::Direct3D11CaptureFramePool::FrameArrived_revoker frameArrived_;
    winrt::Windows::Graphics::SizeInt32 size_{};
    CaptureOptions options_;
    FrameCallback onFrame_;
    std::uint64_t index_ = 0;
    // Desktop regions.
    std::mutex canvasMutex_;
    std::vector<std::unique_ptr<Part>> parts_;
    winrt::com_ptr<ID3D11Texture2D> canvas_;
    Rect region_;
    std::int64_t lastNs_ = 0;
};

// The GDI names (\\.\DISPLAY1 and so on) of displays whose monitor the system says is there, from its active
// display paths. A path can stay active for a moment after its monitor goes; targetAvailable says so.
// Empty when the query fails: then nothing is ruled out by it.
std::map<std::wstring, bool> displayPaths()
{
    std::map<std::wstring, bool> out;
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 pathCount = 0, modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return {};
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        const LONG result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
        if (result == ERROR_INSUFFICIENT_BUFFER) continue; // the topology changed between the two calls
        if (result != ERROR_SUCCESS) return {};
        paths.resize(pathCount);
        for (const auto& path : paths) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
            source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source.header.size = sizeof(source);
            source.header.adapterId = path.sourceInfo.adapterId;
            source.header.id = path.sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
            // Mirrored displays share a source: any available target keeps it.
            bool& available = out[source.viewGdiDeviceName];
            available = available || path.targetInfo.targetAvailable != FALSE;
        }
        return out;
    }
    return {};
}

// Asks the monitor over DDC/CI whether it is on (VESA power mode, VCP code D6: 1 on, 2 to 5 standby, suspend
// or off). -1 when it does not answer: many monitors, most TVs and every laptop panel.
int monitorPowerMode(HMONITOR monitor)
{
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || count == 0) return -1;
    std::vector<PHYSICAL_MONITOR> physical(count);
    if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, physical.data())) return -1;
    int mode = -1;
    for (const auto& m : physical) {
        DWORD current = 0, maximum = 0;
        if (GetVCPFeatureAndVCPFeatureReply(m.hPhysicalMonitor, 0xD6, nullptr, &current, &maximum)) {
            // One answering "on" is enough: a duplicated display is on if any of its monitors is.
            mode = mode == 1 ? 1 : static_cast<int>(current);
        }
    }
    DestroyPhysicalMonitors(count, physical.data());
    return mode;
}

struct MonitorScan {
    std::vector<DisplayInfo> displays;
    std::map<std::wstring, bool> paths;
    bool probePower = false;
};

BOOL CALLBACK collectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM user)
{
    auto& scan = *reinterpret_cast<MonitorScan*>(user);
    auto& out = scan.displays;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return TRUE;
    }
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode);

    DisplayInfo d;
    d.index = static_cast<int>(out.size());
    d.name = toUtf8(info.szDevice);
    d.bounds = Rect{info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                    info.rcMonitor.bottom - info.rcMonitor.top};
    d.refreshHz = static_cast<double>(mode.dmDisplayFrequency);
    d.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    d.nativeHandle = reinterpret_cast<std::uintptr_t>(monitor);

    if (!scan.paths.empty()) {
        const auto it = scan.paths.find(info.szDevice);
        if (it == scan.paths.end()) {
            d.active = false;
            d.inactiveReason = "no active display path";
        } else if (!it->second) {
            d.active = false;
            d.inactiveReason = "monitor not available";
        }
    }
    // The monitor devices behind this display: none attached and active means nothing shows there.
    bool anyMonitor = false, anyActive = false;
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD i = 0; EnumDisplayDevicesW(info.szDevice, i, &device, 0); ++i) {
        anyMonitor = true;
        anyActive = anyActive || (device.StateFlags & DISPLAY_DEVICE_ACTIVE) != 0;
        device.cb = sizeof(device);
    }
    if (d.active && anyMonitor && !anyActive) {
        d.active = false;
        d.inactiveReason = "monitor not active";
    }
    if (d.active && scan.probePower) {
        const int power = monitorPowerMode(monitor);
        if (power > 1) {
            d.active = false;
            d.inactiveReason = power == 2 ? "monitor in standby" : power == 3 ? "monitor suspended" : "monitor switched off";
        }
    }
    out.push_back(std::move(d));
    return TRUE;
}

BOOL CALLBACK collectWindow(HWND hwnd, LPARAM user)
{
    auto& out = *reinterpret_cast<std::vector<WindowInfo>*>(user);
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr ||
        (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) {
        return TRUE;
    }
    DWORD cloaked = 0;
    DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    wchar_t title[512]{};
    if (cloaked != 0 || GetWindowTextW(hwnd, title, ARRAYSIZE(title)) == 0) {
        return TRUE;
    }
    out.push_back(WindowInfo{reinterpret_cast<std::uintptr_t>(hwnd), toUtf8(title)});
    return TRUE;
}

} // namespace

std::vector<DisplayInfo> listDisplays(bool probePower)
{
    MonitorScan scan;
    scan.paths = displayPaths();
    scan.probePower = probePower;
    EnumDisplayMonitors(nullptr, nullptr, collectMonitor, reinterpret_cast<LPARAM>(&scan));
    // Every display ruled out means the checks misread this system, not that nothing shows: trust none of them.
    if (std::none_of(scan.displays.begin(), scan.displays.end(), [](const DisplayInfo& d) { return d.active; })) {
        for (auto& d : scan.displays) {
            d.active = true;
            d.inactiveReason.clear();
        }
    }
    return std::move(scan.displays);
}

std::vector<WindowInfo> listWindows()
{
    std::vector<WindowInfo> out;
    EnumWindows(collectWindow, reinterpret_cast<LPARAM>(&out));
    return out;
}

bool captureSupported()
{
    ensureApartment();
    try {
        return wgc::GraphicsCaptureSession::IsSupported();
    } catch (const winrt::hresult_error&) {
        return false;
    }
}

std::unique_ptr<ScreenCapture> createScreenCapture()
{
    if (!captureSupported()) {
        return nullptr;
    }
    return std::make_unique<WgcCapture>();
}

std::int64_t monotonicNowNs()
{
    static const std::int64_t frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    const std::int64_t c = counter.QuadPart;
    return (c / frequency) * 1'000'000'000 + (c % frequency) * 1'000'000'000 / frequency;
}

} // namespace canawesome::capture
