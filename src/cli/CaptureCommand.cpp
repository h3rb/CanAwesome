// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// `canawesome-cli capture`: records the screen and measures the pipeline (spikes 2 and 3's pass/fail bench).
// `canawesome-cli pattern`: a window that changes every vsync, so the bench can tell drops from idle.
// Windows and Linux share the bench; the platform pieces (CPU and GPU meters, the test pattern, synthetic
// frames) sit in the #ifdef blocks below.
#include "CaptureCommand.hpp"

#include "canawesome/capture/Audio.hpp"
#include "canawesome/capture/Camera.hpp"
#include "canawesome/capture/Capture.hpp"
#include "canawesome/capture/FrameStats.hpp"
#include "canawesome/media/Recording.hpp"
#include "canawesome/media/VideoEncoder.hpp"
#include "canawesome/recorder/Session.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#    include <windows.h>
#    include <d3d11_1.h>
#    include <dxgi1_2.h>
#    include <dwmapi.h>
#    include <pdh.h>
#    include <winrt/base.h>
#else
#    include <csignal>
#    include <cstring>
#    include <ctime>
#    include <dirent.h>
#    include <spawn.h>
#    include <sys/wait.h>
#    include <unistd.h>
extern char** environ;
#endif

namespace canawesome::cli {

namespace cap = canawesome::capture;
namespace med = canawesome::media;
namespace rec = canawesome::recorder;

namespace {

struct Args {
    bool list = false;
    int display = 0;
    std::uintptr_t window = 0;
    cap::Rect region;
    cap::Rect area; // --area: virtual-desktop pixels, may span displays
    int fps = 120;
    double seconds = 10.0;
    std::string out;
    std::string codec = "h264";
    std::string encoder = "auto";
    std::int64_t bitrate = 0;
    int width = 0;
    int height = 0;
    bool pattern = false;
    bool synthetic = false;
    bool recordInput = false;
    bool drawCursor = false;
    bool gate = false;
    std::string json;
    std::string timestamps;
    std::vector<std::string> mics;
    bool systemAudio = false;
    std::string systemDevice = "default-system";
    std::string audioCodec = "flac";
    bool driftCorrection = true;
    bool noVideo = false;
    std::string audioTimestamps;
    std::string session = "portal"; // Linux
    bool dmabuf = false;            // Linux
    std::string convert = "auto";   // Linux
    std::vector<std::string> webcams; // camera names, ids or "default", one track each
    int webcamWidth = 1920;
    int webcamHeight = 1080;
    double webcamFps = 30;
};

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// "1,2,3,4" or "1920x1080" -> integers; throws on anything else.
std::vector<int> parseInts(const std::string& text, char sep, std::size_t count, const char* what)
{
    std::vector<int> out;
    std::stringstream in(text);
    std::string part;
    while (std::getline(in, part, sep)) {
        out.push_back(std::stoi(part));
    }
    if (out.size() != count) {
        throw std::runtime_error(what);
    }
    return out;
}

std::optional<Args> parse(const std::vector<std::string>& argv)
{
    Args a;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        const std::string& k = argv[i];
        const auto next = [&]() -> std::string {
            if (i + 1 >= argv.size()) {
                throw std::runtime_error("missing value for " + k);
            }
            return argv[++i];
        };
        if (k == "--list") a.list = true;
        else if (k == "--display") a.display = std::stoi(next());
        else if (k == "--window") a.window = static_cast<std::uintptr_t>(std::stoull(next(), nullptr, 0));
        else if (k == "--region") {
            const auto v = parseInts(next(), ',', 4, "--region takes x,y,w,h");
            a.region = {v[0], v[1], v[2], v[3]};
        }
        else if (k == "--area") {
            const auto v = parseInts(next(), ',', 4, "--area takes x,y,w,h");
            a.area = {v[0], v[1], v[2], v[3]};
        }
        else if (k == "--fps") a.fps = std::stoi(next());
        else if (k == "--seconds") a.seconds = std::stod(next());
        else if (k == "--out") a.out = next();
        else if (k == "--codec") a.codec = next();
        else if (k == "--encoder") a.encoder = next();
        else if (k == "--bitrate") a.bitrate = std::stoll(next());
        else if (k == "--size") {
            const auto v = parseInts(next(), 'x', 2, "--size takes WxH");
            a.width = v[0];
            a.height = v[1];
        }
        else if (k == "--pattern") a.pattern = true;
        else if (k == "--synthetic") a.synthetic = true;
        else if (k == "--input") a.recordInput = true;
        else if (k == "--draw-cursor") a.drawCursor = true;
        else if (k == "--gate") { a.gate = true; a.pattern = true; } // no pattern without video, see runCapture
        else if (k == "--json") a.json = next();
        else if (k == "--timestamps") a.timestamps = next();
        else if (k == "--mic") a.mics.push_back(next());
        else if (k == "--webcam") a.webcams.push_back(next());
        else if (k == "--webcam-size") {
            const auto v = parseInts(next(), 'x', 2, "--webcam-size takes WxH");
            a.webcamWidth = v[0];
            a.webcamHeight = v[1];
        }
        else if (k == "--webcam-fps") a.webcamFps = std::stod(next());
        else if (k == "--system-audio") a.systemAudio = true;
        else if (k == "--system-device") { a.systemAudio = true; a.systemDevice = next(); }
        else if (k == "--audio-codec") a.audioCodec = next();
        else if (k == "--no-drift-correction") a.driftCorrection = false;
        else if (k == "--no-video") a.noVideo = true;
        else if (k == "--audio-timestamps") a.audioTimestamps = next();
        else if (k == "--session") a.session = next();
        else if (k == "--dmabuf") a.dmabuf = true;
        else if (k == "--convert") a.convert = next();
        else throw std::runtime_error("unknown option " + k);
    }
    return a;
}

void printUsage()
{
    std::cout <<
        "Usage: canawesome-cli capture [options]\n"
        "  --list                 list displays, windows and audio devices\n"
        "  --display N            capture display N (default 0)\n"
        "  --window HWND          capture a window instead\n"
        "  --region x,y,w,h       crop inside the target\n"
        "  --area x,y,w,h         record this part of the desktop (virtual-desktop pixels, as --list shows);\n"
        "                         it may be larger than a display or span several (Windows)\n"
        "  --fps N                maximum frame rate (default 120)\n"
        "  --seconds S            duration (default 10)\n"
        "  --out FILE             encode to FILE (.mkv recommended); omit to measure capture only\n"
        "  --codec h264|hevc      --bitrate BPS   --size WxH\n"
        "  --encoder E            Windows: auto|nvenc|amf|mf|software. Linux: auto|vaapi|nvenc|software\n"
        "                         auto falls back to software (slower) where no hardware encoder opens\n"
        "Linux only:\n"
        "  --session portal|mutter  portal (default): the desktop's ScreenCast portal and its picker.\n"
        "                         mutter: GNOME's own API, no picker (benches, headless test desktops)\n"
        "  --dmabuf               ask for DMA-BUF frames (zero copy into VA-API) instead of shared memory\n"
        "  --convert auto|cpu     VA-API: RGB to NV12 on the GPU (auto) or with swscale (cpu)\n"
        "Both:\n"
        "  --pattern              show a test pattern that changes every vsync (needed for drop counts)\n"
        "  --synthetic            skip the compositor: feed the encoder at --fps from a scrolling screenshot\n"
        "  --input                record cursor and clicks to FILE.input.jsonl (capture.input.jsonl without --out)\n"
        "  --draw-cursor          burn the cursor into the video\n"
        "  --mic NAME             record a microphone on its own track (repeatable). NAME: default-mic, an\n"
        "                         id, or part of a name from --list\n"
        "  --system-audio         record what the default output device plays, on its own track\n"
        "  --system-device NAME   ...from another output device\n"
        "  --audio-codec C        flac (default, lossless), aac or opus\n"
        "  --webcam NAME          record a camera on its own video track (repeatable, one track each).\n"
        "                         NAME: default, an id, or part of a name from --list. A camera that\n"
        "                         cannot start (in use, no USB bandwidth) is left out with a warning\n"
        "  --webcam-size WxH      wanted size of every camera (default 1920x1080); the closest mode is used\n"
        "  --webcam-fps N         wanted rate of every camera (default 30)\n"
        "  --no-drift-correction  trust the sound cards' clocks (shows how far they drift)\n"
        "  --no-video             audio only: long drift runs without gigabytes of video\n"
        "  --audio-timestamps P   log every audio packet to P.N.txt (time, arrival, frames, device position)\n"
        "  --gate                 pass/fail check (implies --pattern with video); exit code 1 on fail\n"
        "  --json FILE            write the measurements as JSON\n";
}

// Spike 2 and 3 pass gate (dev plan, "What to tackle first"). Thresholds are guesses until tuned.
constexpr double kGateMaxMissedPercent = 0.5;
constexpr double kGateMaxCpuPercent = 10.0;
constexpr double kGateMinFpsRatio = 0.97;

#ifdef _WIN32

// Process CPU time as a share of the whole machine.
class CpuMeter {
public:
    CpuMeter() { start_ = sample(); wallStart_ = std::chrono::steady_clock::now(); }
    [[nodiscard]] double percentOfMachine() const
    {
        const double cpu = static_cast<double>(sample() - start_) / 1e7;
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart_).count();
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        return wall > 0 ? 100.0 * cpu / wall / si.dwNumberOfProcessors : 0.0;
    }
    [[nodiscard]] double coresUsed() const
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        return percentOfMachine() * si.dwNumberOfProcessors / 100.0;
    }

private:
    static std::uint64_t sample()
    {
        FILETIME c, e, k, u;
        GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
        const auto v = [](FILETIME f) { return (static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
        return v(k) + v(u);
    }
    std::uint64_t start_;
    std::chrono::steady_clock::time_point wallStart_;
};

// GPU engine utilisation from the same counters Task Manager reads. Capture work done for us inside
// dwm.exe is not attributed to our process, so the system-wide totals are reported too.
class GpuMeter {
public:
    GpuMeter()
    {
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) {
            return;
        }
        PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter_);
        PdhCollectQueryData(query_);
        pid_ = "pid_" + std::to_string(GetCurrentProcessId()) + "_";
        thread_ = std::thread([this] { loop(); });
    }
    ~GpuMeter()
    {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (query_) PdhCloseQuery(query_);
    }
    // engine type -> average percent, for "self" and "system"
    [[nodiscard]] std::map<std::string, double> averages(bool self) const
    {
        std::lock_guard lock(mutex_);
        std::map<std::string, double> out;
        if (samples_ == 0) return out;
        for (const auto& [k, v] : (self ? self_ : system_)) out[k] = v / samples_;
        return out;
    }

private:
    void loop()
    {
        while (!stop_) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            if (PdhCollectQueryData(query_) != ERROR_SUCCESS) continue;
            DWORD bytes = 0, count = 0;
            PdhGetFormattedCounterArrayA(counter_, PDH_FMT_DOUBLE, &bytes, &count, nullptr);
            std::vector<std::byte> buf(bytes);
            auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_A*>(buf.data());
            if (PdhGetFormattedCounterArrayA(counter_, PDH_FMT_DOUBLE, &bytes, &count, items) != ERROR_SUCCESS) continue;
            std::map<std::string, double> self, system;
            for (DWORD i = 0; i < count; ++i) {
                const std::string name = items[i].szName;
                const auto at = name.find("engtype_");
                if (at == std::string::npos) continue;
                const std::string type = name.substr(at + 8);
                system[type] += items[i].FmtValue.doubleValue;
                if (name.rfind(pid_, 0) == 0) self[type] += items[i].FmtValue.doubleValue;
            }
            std::lock_guard lock(mutex_);
            for (const auto& [k, v] : self) self_[k] += v;
            for (const auto& [k, v] : system) system_[k] += v;
            ++samples_;
        }
    }
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    std::string pid_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    mutable std::mutex mutex_;
    std::map<std::string, double> self_, system_;
    int samples_ = 0;
};

// Runs `canawesome-cli pattern` as a child so its rendering cost stays out of our CPU numbers.
class PatternProcess {
public:
    PatternProcess(int display, double seconds)
    {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" pattern --display " + std::to_wstring(display) +
                           L" --seconds " + std::to_wstring(static_cast<int>(seconds) + 5);
        STARTUPINFOW si{sizeof(si)};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi_)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500)); // window up and presenting
        }
    }
    ~PatternProcess()
    {
        if (pi_.hProcess) {
            TerminateProcess(pi_.hProcess, 0);
            CloseHandle(pi_.hProcess);
            CloseHandle(pi_.hThread);
        }
    }

private:
    PROCESS_INFORMATION pi_{};
};

#else // Linux

int machineCores()
{
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? static_cast<int>(n) : 1;
}

// Process CPU time as a share of the whole machine.
class CpuMeter {
public:
    CpuMeter() : start_(sample()), wallStart_(std::chrono::steady_clock::now()) {}
    [[nodiscard]] double percentOfMachine() const
    {
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart_).count();
        return wall > 0 ? 100.0 * (sample() - start_) / wall / machineCores() : 0.0;
    }
    [[nodiscard]] double coresUsed() const { return percentOfMachine() * machineCores() / 100.0; }

private:
    static double sample()
    {
        timespec ts{};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
    }
    double start_;
    std::chrono::steady_clock::time_point wallStart_;
};

// On Linux the compositor, PipeWire and the portal do part of the capture work in their own processes
// (like dwm.exe on Windows). Their CPU time over the run, by process name, as a share of the machine.
// There is no vendor-neutral GPU engine counter, so GPU use is not measured here.
class GpuMeter {
public:
    GpuMeter() : start_(sample()), wallStart_(std::chrono::steady_clock::now()) {}
    [[nodiscard]] std::map<std::string, double> averages(bool self) const
    {
        if (self) return {};
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart_).count();
        const double ticks = static_cast<double>(sysconf(_SC_CLK_TCK));
        std::map<std::string, double> out;
        for (const auto& [name, t] : sample()) {
            const auto before = start_.find(name);
            const double used = static_cast<double>(t - (before == start_.end() ? 0 : before->second)) / ticks;
            if (wall > 0) out["cpu:" + name] = 100.0 * used / wall / machineCores();
        }
        return out;
    }

private:
    static std::map<std::string, unsigned long long> sample()
    {
        static const char* kNames[] = {"gnome-shell", "sway", "pipewire", "wireplumber", "xdg-desktop-por",
                                       "Xwayland", "kwin_wayland", "ffplay"};
        std::map<std::string, unsigned long long> out;
        DIR* proc = opendir("/proc");
        if (proc == nullptr) return out;
        while (dirent* e = readdir(proc)) {
            if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
            std::ifstream f(std::string("/proc/") + e->d_name + "/stat");
            std::string line;
            if (!std::getline(f, line)) continue;
            const auto open = line.find('('), close = line.rfind(')');
            if (open == std::string::npos || close == std::string::npos) continue;
            const std::string comm = line.substr(open + 1, close - open - 1);
            bool wanted = false;
            for (const char* n : kNames) wanted = wanted || comm == n;
            if (!wanted) continue;
            // Fields after the command: state is 3rd, utime 14th, stime 15th.
            std::istringstream rest(line.substr(close + 2));
            std::string field;
            unsigned long long utime = 0, stime = 0;
            for (int i = 3; i <= 15 && rest >> field; ++i) {
                if (i == 14) utime = std::stoull(field);
                if (i == 15) stime = std::stoull(field);
            }
            out[comm] += utime + stime;
        }
        closedir(proc);
        return out;
    }
    std::map<std::string, unsigned long long> start_;
    std::chrono::steady_clock::time_point wallStart_;
};

// Test pattern on Wayland: ffplay showing FFmpeg's testsrc2 (a moving pattern and a frame counter) at the
// display's rate, so every composition has new content. A child process keeps its cost out of our numbers.
class PatternProcess {
public:
    PatternProcess(const cap::DisplayInfo& display, double fps, double seconds)
    {
        const int w = display.bounds.width > 0 ? display.bounds.width / 2 : 960;
        const int h = display.bounds.height > 0 ? display.bounds.height / 2 : 540;
        const std::string source = "testsrc2=size=" + std::to_string(w) + "x" + std::to_string(h) +
                                   ":rate=" + std::to_string(static_cast<int>(fps + 0.5));
        std::vector<std::string> args = {"ffplay", "-hide_banner", "-loglevel", "error", "-an", "-noborder",
                                         "-window_title", "CanAwesome test pattern", "-left",
                                         std::to_string(display.bounds.x + w / 2), "-top",
                                         std::to_string(display.bounds.y + h / 2), "-t",
                                         std::to_string(static_cast<int>(seconds) + 5), "-f", "lavfi", "-i", source};
        std::vector<char*> argv;
        for (auto& s : args) argv.push_back(s.data());
        argv.push_back(nullptr);
        // SDL prefers X11 when DISPLAY is set (WSLg sets it); the pattern must land on the captured desktop.
        std::vector<std::string> env;
        for (char** e = environ; *e; ++e) {
            if (std::strncmp(*e, "SDL_VIDEODRIVER=", 16) != 0) env.emplace_back(*e);
        }
        env.emplace_back("SDL_VIDEODRIVER=wayland");
        std::vector<char*> envp;
        for (auto& s : env) envp.push_back(s.data());
        envp.push_back(nullptr);
        if (posix_spawnp(&pid_, "ffplay", nullptr, nullptr, argv.data(), envp.data()) != 0) {
            pid_ = 0;
            std::cerr << "test pattern: ffplay not found (install ffmpeg); drop counts will be meaningless\n";
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1500)); // window up and presenting
    }
    ~PatternProcess()
    {
        if (pid_ > 0) {
            kill(pid_, SIGTERM);
            waitpid(pid_, nullptr, 0);
        }
    }
    PatternProcess(const PatternProcess&) = delete;
    PatternProcess& operator=(const PatternProcess&) = delete;

private:
    pid_t pid_ = 0;
};

#endif

std::string jsonEscape(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o;
}

// Copies one real frame of the display, then replays it scrolling sideways at a fixed rate.
// Isolates the convert+encode half of the pipeline from the compositor's refresh limit.
#ifdef _WIN32
void runSynthetic(cap::ScreenCapture& capture, const cap::CaptureOptions& opts, const Args& a,
                  const std::function<void(const cap::VideoFrame&)>& sink)
{
    auto* device = static_cast<ID3D11Device*>(capture.device());
    winrt::com_ptr<ID3D11DeviceContext> ctx;
    device->GetImmediateContext(ctx.put());
    winrt::com_ptr<ID3D11Texture2D> base, src;
    std::mutex m;
    std::condition_variable cv;
    capture.start(opts, [&](const cap::VideoFrame& f) {
        std::lock_guard lock(m);
        if (base) return;
        D3D11_TEXTURE2D_DESC d{};
        static_cast<ID3D11Texture2D*>(f.texture)->GetDesc(&d);
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = 0;
        d.MiscFlags = 0;
        d.CPUAccessFlags = 0;
        device->CreateTexture2D(&d, nullptr, base.put());
        device->CreateTexture2D(&d, nullptr, src.put());
        ctx->CopyResource(base.get(), static_cast<ID3D11Texture2D*>(f.texture));
        cv.notify_one();
    });
    {
        std::unique_lock lock(m);
        if (!cv.wait_for(lock, std::chrono::seconds(5), [&] { return base != nullptr; })) {
            throw std::runtime_error("no frame from the display within 5 s");
        }
    }
    capture.stop();

    D3D11_TEXTURE2D_DESC d{};
    base->GetDesc(&d);
    const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const std::int64_t periodNs = 1'000'000'000LL / a.fps;
    const std::int64_t start = cap::monotonicNowNs();
    std::int64_t next = start;
    std::uint64_t index = 0;
    while (cap::monotonicNowNs() - start < static_cast<std::int64_t>(a.seconds * 1e9)) {
        next += periodNs;
        const auto waitNs = next - cap::monotonicNowNs();
        if (waitNs > 0) {
            LARGE_INTEGER due;
            due.QuadPart = -(waitNs / 100);
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 1000);
        }
        const UINT shift = static_cast<UINT>((index * 8) % d.Width); // 8 px per frame: steady full-frame motion
        D3D11_BOX left{shift, 0, 0, d.Width, d.Height, 1};
        D3D11_BOX right{0, 0, 0, shift, d.Height, 1};
        ctx->CopySubresourceRegion(src.get(), 0, 0, 0, 0, base.get(), 0, &left);
        if (shift > 0) ctx->CopySubresourceRegion(src.get(), 0, d.Width - shift, 0, 0, base.get(), 0, &right);

        cap::VideoFrame f;
        // Its slot on the fixed grid, not the send time: a timer oversleep then a catch-up burst would read as
        // pacing skips, and this mode measures the encoder, not the timer.
        f.timestampNs = next;
        f.index = index++;
        f.width = static_cast<int>(d.Width);
        f.height = static_cast<int>(d.Height);
        f.texture = src.get();
        f.crop = {0, 0, f.width, f.height};
        sink(f);
    }
    CloseHandle(timer);
}
#else
void runSynthetic(cap::ScreenCapture& capture, const cap::CaptureOptions& opts, const Args& a,
                  const std::function<void(const cap::VideoFrame&)>& sink)
{
    // One shared-memory frame from the stream (a DMA-BUF one cannot be copied here).
    std::vector<std::uint8_t> base;
    int width = 0, height = 0;
    std::uint32_t format = 0;
    std::mutex m;
    std::condition_variable cv;
    capture.start(opts, [&](const cap::VideoFrame& f) {
        std::lock_guard lock(m);
        if (!base.empty() || f.kind != cap::NativeKind::Memory) return;
        width = f.width;
        height = f.height;
        format = f.drmFormat;
        base.resize(static_cast<std::size_t>(width) * 4 * static_cast<std::size_t>(height));
        for (int y = 0; y < height; ++y) {
            std::memcpy(base.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4, f.data + static_cast<std::ptrdiff_t>(y) * f.stride,
                        static_cast<std::size_t>(width) * 4);
        }
        cv.notify_one();
    });
    {
        std::unique_lock lock(m);
        if (!cv.wait_for(lock, std::chrono::seconds(5), [&] { return !base.empty(); })) {
            throw std::runtime_error("no shared-memory frame from the display within 5 s (drop --dmabuf)");
        }
    }
    capture.stop();

    const std::size_t row = static_cast<std::size_t>(width) * 4;
    std::vector<std::uint8_t> frameBuf(base.size());
    const std::int64_t periodNs = 1'000'000'000LL / a.fps;
    const std::int64_t start = cap::monotonicNowNs();
    std::int64_t next = start;
    std::uint64_t index = 0;
    while (cap::monotonicNowNs() - start < static_cast<std::int64_t>(a.seconds * 1e9)) {
        next += periodNs;
        const timespec due{static_cast<time_t>(next / 1'000'000'000LL), static_cast<long>(next % 1'000'000'000LL)};
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &due, nullptr);
        const std::size_t shift = (index * 8 % static_cast<std::size_t>(width)) * 4; // 8 px per frame
        for (int y = 0; y < height; ++y) {
            const std::uint8_t* src = base.data() + static_cast<std::size_t>(y) * row;
            std::uint8_t* dst = frameBuf.data() + static_cast<std::size_t>(y) * row;
            std::memcpy(dst, src + shift, row - shift);
            std::memcpy(dst + (row - shift), src, shift);
        }
        cap::VideoFrame f;
        f.timestampNs = next; // its slot on the fixed grid, as on Windows
        f.index = index++;
        f.width = width;
        f.height = height;
        f.kind = cap::NativeKind::Memory;
        f.drmFormat = format;
        f.data = frameBuf.data();
        f.stride = width * 4;
        f.crop = {0, 0, width, height};
        sink(f);
    }
}
#endif

void printAudio(const med::AudioTrackStats& t, double frameMs)
{
    const double uncorrected30 = t.deviceDriftPpm * 1e-6 * 1800.0 * 1000.0;
    std::cout << "audio       " << t.title << (t.system ? " [system]" : "") << ": " << t.inputRate << " Hz "
              << t.inputChannels << " ch -> " << t.codec << ", " << t.packets << " packets, " << t.durationS
              << " s, peak " << t.peakDb << " dBFS, rms " << t.rmsDb << " dBFS\n"
              << "            clock ";
    if (t.driftSpanS > 0) {
        std::cout << t.deviceDriftPpm << " ppm (by arrival " << t.arrivalDriftPpm << " ppm) over " << t.driftSpanS
                  << " s: " << uncorrected30 << " ms per 30 min uncorrected\n";
    } else {
        std::cout << "not measured (lost data or quiet periods)\n";
    }
    std::cout << "            sync error max " << t.sync.maxWindowErrorMs << " ms averaged, " << t.sync.maxErrorMs
              << " ms per packet, last " << t.sync.lastWindowErrorMs << " ms (one frame = " << frameMs << " ms)\n"
              << "            lead-in/gaps " << t.sync.silenceInserted << " samples, gaps filled " << t.sync.gapsFilled
              << ", overlaps trimmed " << t.sync.overlapsTrimmed << ", quiet fills " << t.silenceFills
              << ", discontinuities " << t.discontinuities << ", queue drops " << t.queueDrops
              << (t.error.empty() ? "" : ", ERROR " + t.error) << "\n";
}

bool audioPasses(const med::AudioTrackStats& t, double frameMs)
{
    return t.error.empty() && t.queueDrops == 0 && t.sync.maxWindowErrorMs < frameMs && (t.system || t.packets > 0);
}

// What the run measured besides the session itself.
struct Measured {
    bool video = false;
    std::string sourceName;
    double expectedFps = 0;
    double cpuPercent = 0;
    double cores = 0;
    std::map<std::string, double> gpuSelf, gpuSystem;
    bool hasEncoder = false;
    bool hasCameraEncoder = false;
};

// Prints the results, applies the pass gates and writes --json. Returns the exit code.
int printResults(const Args& a, const rec::SessionReport& r, const Measured& m)
{
    const bool video = m.video;
    const auto& s = r.screen;
    const auto& es = r.screenEncoder;
    const auto& area = r.area;
    const double frameMs = 1000.0 / a.fps; // audio may drift less than one frame at the requested rate
    const double expectedFps = m.expectedFps;
    const double cpuPercent = m.cpuPercent;
    const double cores = m.cores;
    const auto& sourceName = m.sourceName;
    // Lost = holes in the recording (no source frame for an output slot) plus frames a busy encoder refused.
    const double expectedFrames = static_cast<double>(s.kept + s.lost);
    const double lostPercent = expectedFrames > 0
        ? 100.0 * static_cast<double>(s.lost + es.droppedBusy) / expectedFrames
        : 100.0;
    const double fpsRatio = s.averageFps / expectedFps;
    const bool videoPass = !video || (lostPercent < kGateMaxMissedPercent && fpsRatio >= kGateMinFpsRatio);
    const auto& audioStats = r.audio;
    bool audioPass = true;
    for (const auto& t : audioStats) audioPass = audioPass && audioPasses(t, frameMs);
    const bool pass = videoPass && audioPass && cpuPercent < kGateMaxCpuPercent;

    std::ostringstream gpuText;
    for (const auto& [k, v] : m.gpuSelf) gpuText << " " << k << "=" << v << "%";
    gpuText << " | system:";
    for (const auto& [k, v] : m.gpuSystem) gpuText << " " << k << "=" << v << "%";

    if (video) {
        std::cout << "source      " << sourceName << " "
                  << area.width << "x" << area.height << ", display " << r.refreshHz << " Hz, target " << a.fps
                  << " fps, expected " << expectedFps << " fps\n"
                  << "frames      delivered " << s.delivered << ", kept " << s.kept << ", skipped by pacing " << s.skipped
                  << ", source misses " << s.missed << " (" << s.missedPercent << "%), lost " << s.lost << "\n"
                  << "rate        " << s.averageFps << " fps over " << s.durationS << " s; interval p50 " << s.intervalP50Ms
                  << " ms, p99 " << s.intervalP99Ms << " ms, max " << s.intervalMaxMs << " ms\n";
    }
    if (m.hasEncoder) {
        std::cout << "encoder     " << es.encoderName << ": " << es.packets << " packets, " << es.droppedBusy
                  << " dropped (busy), " << es.coalesced << " skipped (same ms), " << (s.durationS > 0 ? static_cast<double>(es.bytes) * 8 / s.durationS / 1e6 : 0) << " Mbit/s, "
                  << "submit " << r.submitMsAverage << " ms/frame avg\n";
    }
    for (const auto& c : r.cameras) {
        const auto& cs = c.stats;
        const auto& mode = c.mode;
        const double span = static_cast<double>(c.lastNs - c.firstNs) / 1e9;
        const auto frames = c.frames + c.dropped;
        std::cout << "webcam      " << c.name << ": " << mode.width << "x" << mode.height << " "
                  << mode.format << " at " << mode.fps << " fps; " << frames << " frames, "
                  << (span > 0 && frames > 1 ? static_cast<double>(frames - 1) / span : 0) << " fps, first frame "
                  << (c.firstNs >= 0 ? static_cast<double>(c.firstNs - r.originNs) / 1e6 : -1)
                  << " ms after start, clock " << cs.clock << " (" << cs.lagMs << " ms before arrival), gaps " << cs.gaps << ", read errors " << cs.readErrors;
        if (m.hasCameraEncoder) {
            std::cout << "; encoder " << c.encoder.encoderName << " " << c.encoder.packets << " packets, " << c.dropped << " dropped";
        }
        std::cout << "\n";
    }
    for (const auto& w : r.warnings) std::cout << "warning     " << w << "\n";
    for (const auto& t : audioStats) printAudio(t, frameMs);
    std::cout << "cpu         " << cpuPercent << "% of machine (" << cores << " cores)\n"
              << "gpu         self:" << gpuText.str() << "\n";
    if (a.gate) {
        std::cout << "gate        " << (pass ? "PASS" : "FAIL") << " (";
        if (video) {
            std::cout << "lost " << lostPercent << "% < " << kGateMaxMissedPercent << "%, fps " << fpsRatio * 100
                      << "% of expected >= " << kGateMinFpsRatio * 100 << "%, ";
        }
        if (!audioStats.empty()) std::cout << "audio sync under " << frameMs << " ms on every track: " << (audioPass ? "yes" : "no") << ", ";
        std::cout << "cpu " << cpuPercent << "% < " << kGateMaxCpuPercent << "%)\n";
    }

    if (!a.json.empty()) {
        std::ofstream j(a.json, std::ios::binary);
        const auto map = [](const std::map<std::string, double>& values) {
            std::ostringstream o;
            o << "{";
            bool first = true;
            for (const auto& [k, v] : values) { o << (first ? "" : ",") << "\"" << jsonEscape(k) << "\":" << v; first = false; }
            return o.str() + "}";
        };
        std::ostringstream tracksJson;
        for (std::size_t i = 0; i < audioStats.size(); ++i) {
            const auto& t = audioStats[i];
            tracksJson << (i ? "," : "") << "{\"title\":\"" << jsonEscape(t.title) << "\",\"system\":" << (t.system ? "true" : "false")
                       << ",\"codec\":\"" << t.codec << "\",\"inputRate\":" << t.inputRate << ",\"inputChannels\":" << t.inputChannels
                       << ",\"packets\":" << t.packets << ",\"durationS\":" << t.durationS << ",\"peakDb\":" << t.peakDb
                       << ",\"rmsDb\":" << t.rmsDb << ",\"deviceDriftPpm\":" << t.deviceDriftPpm << ",\"arrivalDriftPpm\":"
                       << t.arrivalDriftPpm << ",\"driftSpanS\":" << t.driftSpanS << ",\"maxWindowErrorMs\":"
                       << t.sync.maxWindowErrorMs << ",\"maxErrorMs\":" << t.sync.maxErrorMs << ",\"lastWindowErrorMs\":"
                       << t.sync.lastWindowErrorMs << ",\"silenceInserted\":" << t.sync.silenceInserted << ",\"gapsFilled\":"
                       << t.sync.gapsFilled << ",\"overlapsTrimmed\":" << t.sync.overlapsTrimmed << ",\"silenceFills\":"
                       << t.silenceFills << ",\"discontinuities\":" << t.discontinuities << ",\"queueDrops\":" << t.queueDrops
                       << ",\"driftCorrection\":" << (a.driftCorrection ? "true" : "false") << ",\"error\":\""
                       << jsonEscape(t.error) << "\"}";
        }
        j << "{\"source\":\"" << sourceName << "\",\"width\":" << area.width
          << ",\"height\":" << area.height << ",\"refreshHz\":" << r.refreshHz << ",\"targetFps\":" << a.fps
          << ",\"expectedFps\":" << expectedFps << ",\"delivered\":" << s.delivered << ",\"kept\":" << s.kept
          << ",\"skipped\":" << s.skipped << ",\"missed\":" << s.missed << ",\"lost\":" << s.lost << ",\"averageFps\":" << s.averageFps
          << ",\"durationS\":" << s.durationS << ",\"intervalP50Ms\":" << s.intervalP50Ms << ",\"intervalP99Ms\":"
          << s.intervalP99Ms << ",\"intervalMaxMs\":" << s.intervalMaxMs << ",\"encoder\":\""
          << jsonEscape(es.encoderName) << "\",\"encoderDropped\":" << es.droppedBusy << ",\"encoderSkipped\":" << es.coalesced << ",\"bytes\":" << es.bytes
          << ",\"lostPercent\":" << lostPercent << ",\"cpuPercent\":" << cpuPercent << ",\"cpuCores\":" << cores
          << ",\"gpuSelf\":" << map(m.gpuSelf) << ",\"gpuSystem\":" << map(m.gpuSystem)
          << ",\"audio\":[" << tracksJson.str() << "]"
          << ",\"pass\":" << (pass ? "true" : "false") << "}\n";
    }
    return a.gate && !pass ? 1 : 0;
}

// --synthetic: one real frame from the display, then that frame shifted 8 px every period at exactly --fps,
// so encoder throughput is measured without depending on what the desktop is doing.
class SyntheticCapture : public cap::ScreenCapture {
public:
    explicit SyntheticCapture(const Args& a) : a_(a), inner_(cap::createScreenCapture())
    {
        if (!inner_) throw std::runtime_error("screen capture is not supported on this system");
    }
    ~SyntheticCapture() override { stop(); }
    SyntheticCapture(const SyntheticCapture&) = delete;
    SyntheticCapture& operator=(const SyntheticCapture&) = delete;

    [[nodiscard]] void* device() const override { return inner_->device(); }
    cap::Rect prepare(const cap::CaptureOptions& options) override { return inner_->prepare(options); }
    void start(const cap::CaptureOptions& options, cap::FrameCallback onFrame) override
    {
        thread_ = std::thread([this, options, onFrame = std::move(onFrame)] {
            try {
                runSynthetic(*inner_, options, a_, onFrame);
            } catch (const std::exception& e) {
                std::cerr << "synthetic source: " << e.what() << "\n";
            }
        });
    }
    // The source runs for --seconds by itself; stop waits for it.
    void stop() override
    {
        if (thread_.joinable()) thread_.join();
    }

private:
    const Args& a_;
    std::unique_ptr<cap::ScreenCapture> inner_;
    std::thread thread_;
};

// Every capture run: the same recorder::Session the app uses, with the measurements around it. Without --out
// it measures only (no file, no encoders).
int runRecording(const Args& a, bool video)
{
    rec::SessionOptions o;
    o.path = a.out;
    o.screen = video;
    o.target = a.window ? cap::TargetKind::Window : !a.area.empty() ? cap::TargetKind::Desktop : cap::TargetKind::Display;
    o.display = a.display;
    o.window = a.window;
    o.region = !a.area.empty() && !a.window ? a.area : a.region;
    o.fps = a.fps;
    o.codec = a.codec;
    o.encoder = a.encoder;
    o.mics = a.mics;
    o.systemAudio = a.systemAudio;
    o.systemDevice = a.systemDevice;
    o.recordInput = a.recordInput;
    o.width = a.width;
    o.height = a.height;
    o.bitrate = a.bitrate;
    o.convert = a.convert;
    o.audioCodec = a.audioCodec;
    o.driftCorrection = a.driftCorrection;
    o.drawCursor = a.drawCursor;
    o.captureSession = a.session;
    o.allowDmaBuf = a.dmabuf;
    if (a.out.empty()) o.inputPath = "capture.input.jsonl";
    if (a.synthetic) {
        o.screenSource = [&a] { return std::make_unique<SyntheticCapture>(a); };
        o.sourceHz = a.fps;
    }

    if (!a.webcams.empty()) {
        const auto cameras = cap::listCameras();
        for (const std::string& wanted : a.webcams) {
            rec::WebcamOptions w;
            for (const auto& c : cameras) {
                if (wanted == "default" || c.id == wanted || lower(c.name).find(lower(wanted)) != std::string::npos) {
                    w.id = c.id;
                    break;
                }
            }
            if (w.id.empty()) {
                std::cerr << (cameras.empty() ? std::string("no camera found") : "no camera matches " + wanted + " (see --list)") << "\n";
                return 2;
            }
            w.width = a.webcamWidth;
            w.height = a.webcamHeight;
            w.fps = a.webcamFps;
            o.webcams.push_back(w);
        }
    }

    std::mutex deliveredMutex;
    std::vector<std::pair<std::int64_t, bool>> delivered;
    if (!a.timestamps.empty()) {
        o.onScreenFrame = [&](std::int64_t ns, bool kept) {
            std::lock_guard lock(deliveredMutex);
            delivered.emplace_back(ns, kept);
        };
    }
    std::vector<std::unique_ptr<std::ofstream>> packetLogs;
    if (!a.audioTimestamps.empty()) {
        const std::size_t n = a.mics.size() + (a.systemAudio ? 1 : 0);
        for (std::size_t i = 0; i < n; ++i) {
            packetLogs.push_back(std::make_unique<std::ofstream>(a.audioTimestamps + "." + std::to_string(i) + ".txt", std::ios::binary));
        }
        // Each track's callback runs on its own capture thread and writes only its own log.
        o.onAudioPacket = [&packetLogs](std::size_t i, const cap::AudioPacket& p) {
            *packetLogs[i] << p.timestampNs << " " << p.arrivalNs << " " << p.frames << " " << p.devicePosition
                           << (p.discontinuity ? " d\n" : "\n");
        };
    }

    const auto displays = cap::listDisplays();
    cap::DisplayInfo display;
    if (video && a.display >= 0 && a.display < static_cast<int>(displays.size())) {
        display = displays[static_cast<std::size_t>(a.display)];
    }
    std::optional<PatternProcess> pattern;
#ifdef _WIN32
    if (video && a.pattern && !a.synthetic) pattern.emplace(a.display, a.seconds);
#else
    if (video && a.pattern && !a.synthetic) pattern.emplace(display, std::max<double>(a.fps, display.refreshHz), a.seconds);
#endif

    GpuMeter gpu;
    CpuMeter cpu;
    rec::Session session;
    try {
        session.start(o);
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    std::this_thread::sleep_for(std::chrono::duration<double>(a.seconds));

    Measured m;
    m.video = video;
    m.sourceName = !video ? "none" : a.synthetic ? "synthetic" : a.window ? "window" : !a.area.empty() ? "area" : "display " + std::to_string(a.display);
    m.cpuPercent = cpu.percentOfMachine();
    m.cores = cpu.coresUsed();
    m.gpuSelf = gpu.averages(true);
    m.gpuSystem = gpu.averages(false);
    m.hasEncoder = video && !a.out.empty();
    m.hasCameraEncoder = !a.out.empty();
    session.stop();
    pattern.reset();

    const rec::SessionReport r = session.report();
    const double refresh = a.synthetic || r.refreshHz <= 0 ? a.fps : r.refreshHz;
    m.expectedFps = std::min<double>(a.fps, refresh);
    if (!a.timestamps.empty()) {
        std::ofstream t(a.timestamps, std::ios::binary);
        for (const auto& [ns, kept] : delivered) t << ns << (kept ? " k\n" : " s\n");
    }
    return printResults(a, r, m);
}

int runCapture(const Args& a)
{
    if (a.list) {
        for (const auto& d : cap::listDisplays(true)) {
            std::cout << "display " << d.index << ": " << d.name << " " << d.bounds.width << "x" << d.bounds.height
                      << " at " << d.bounds.x << "," << d.bounds.y << ", " << d.refreshHz << " Hz"
                      << (d.primary ? ", primary" : "") << (d.active ? "" : ", inactive (" + d.inactiveReason + ")")
                      << "\n";
        }
        for (const auto& w : cap::listWindows()) {
            std::cout << "window 0x" << std::hex << w.nativeHandle << std::dec << ": " << w.title << "\n";
        }
        for (const auto& c : cap::listCameras()) {
            std::cout << "camera " << c.name << "\n       " << c.id << "\n";
        }
        for (const auto& d : cap::listAudioDevices()) {
            std::cout << (d.system ? "output " : "mic    ") << d.name << ", " << d.sampleRate << " Hz " << d.channels
                      << " ch" << (d.isDefault ? ", default" : "") << "\n       " << d.id << "\n";
        }
        return 0;
    }
    if (a.noVideo && a.out.empty()) {
        std::cerr << "--no-video needs --out\n";
        return 2;
    }
    const bool video = !a.noVideo;
    if (a.out.empty() && (!a.mics.empty() || a.systemAudio)) {
        std::cerr << "audio needs --out\n";
        return 2;
    }
#ifdef _WIN32
    // Linux: the portal picks the source, so an unknown display index (or none listed) is not an error.
    if (video && (a.display < 0 || a.display >= static_cast<int>(cap::listDisplays().size()))) {
        std::cerr << "no display " << a.display << " (see --list)\n";
        return 2;
    }
#endif
    if (video && !cap::captureSupported()) {
        std::cerr << "screen capture is not supported on this system\n";
        return 1;
    }
    return runRecording(a, video);
}

#ifdef _WIN32

// Test pattern: a borderless topmost window over a quarter of the display that changes colour and moves a
// bar every vsync. Esc closes it.
int runPattern(const std::vector<std::string>& argv)
{
    int displayIndex = 0;
    double seconds = 60;
    for (std::size_t i = 0; i + 1 < argv.size(); i += 2) {
        if (argv[i] == "--display") displayIndex = std::stoi(argv[i + 1]);
        else if (argv[i] == "--seconds") seconds = std::stod(argv[i + 1]);
    }
    const auto displays = cap::listDisplays();
    if (displayIndex < 0 || displayIndex >= static_cast<int>(displays.size())) return 2;
    const auto b = displays[static_cast<std::size_t>(displayIndex)].bounds;

    WNDCLASSW wc{};
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_KEYDOWN && w == VK_ESCAPE) { PostQuitMessage(0); return 0; }
        if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(h, m, w, l);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"CanAwesomePattern";
    RegisterClassW(&wc);
    const int w = b.width / 2, h = b.height / 2;
    const HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"CanAwesome test pattern", WS_POPUP | WS_VISIBLE,
                                      b.x + b.width / 4, b.y + b.height / 4, w, h, nullptr, nullptr, wc.hInstance, nullptr);

    winrt::com_ptr<ID3D11Device> device;
    winrt::com_ptr<ID3D11DeviceContext> ctx;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, ctx.put());
    winrt::com_ptr<IDXGIFactory2> factory;
    CreateDXGIFactory1(IID_PPV_ARGS(factory.put()));
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = static_cast<UINT>(w);
    sd.Height = static_cast<UINT>(h);
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    winrt::com_ptr<IDXGISwapChain1> swap;
    winrt::check_hresult(factory->CreateSwapChainForHwnd(device.get(), hwnd, &sd, nullptr, nullptr, swap.put()));
    const auto ctx1 = ctx.as<ID3D11DeviceContext1>();

    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    std::uint64_t n = 0;
    MSG msg{};
    while (std::chrono::steady_clock::now() < end) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            DispatchMessageW(&msg);
        }
        winrt::com_ptr<ID3D11Texture2D> back;
        swap->GetBuffer(0, IID_PPV_ARGS(back.put()));
        winrt::com_ptr<ID3D11RenderTargetView> rtv;
        device->CreateRenderTargetView(back.get(), nullptr, rtv.put());
        const float t = static_cast<float>(n % 240) / 240.0f;
        const float bg[4] = {t, 0.3f, 1.0f - t, 1.0f};
        const float fg[4] = {1, 1, 1, 1};
        ctx1->ClearView(rtv.get(), bg, nullptr, 0);
        const LONG x = static_cast<LONG>((n * 7) % static_cast<std::uint64_t>(w));
        const D3D11_RECT bar{x, 0, x + 24, h};
        ctx1->ClearView(rtv.get(), fg, &bar, 1);
        // Not vsynced: a windowed swap chain paces to the primary display's refresh, which would cap a
        // 120 Hz secondary at 60. Presenting unthrottled guarantees new content at every composition; the
        // flip-model queue blocks Present once it is full, so this does not spin.
        swap->Present(0, 0);
        ++n;
    }
    return 0;
}

#endif // _WIN32

std::vector<std::string> rest(int argc, char** argv)
{
    return std::vector<std::string>(argv + 2, argv + argc);
}

} // namespace

int runCaptureCommand(int argc, char** argv)
{
    try {
        const auto args = rest(argc, argv);
        if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
            printUsage();
            return 0;
        }
#ifdef _WIN32
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // physical pixels
#endif
        return runCapture(*parse(args));
    } catch (const std::exception& e) {
        std::cerr << "capture: " << e.what() << "\n";
        return 1;
    }
}

int runPatternCommand(int argc, char** argv)
{
#ifdef _WIN32
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        return runPattern(rest(argc, argv));
    } catch (const std::exception& e) {
        std::cerr << "pattern: " << e.what() << "\n";
        return 1;
    }
#else
    // Linux: the bench starts ffplay itself (see PatternProcess); this just runs the same pattern by hand.
    (void)argc;
    (void)argv;
    std::cerr << "on Linux run: ffplay -f lavfi -i testsrc2=size=960x540:rate=120\n";
    return 1;
#endif
}

} // namespace canawesome::cli
