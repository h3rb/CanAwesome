// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "NativeSplash.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "canawesome/core/BuildInfo.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <string>
#include <thread>

namespace canawesome::app::splash {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kSplashResource = 101; // canawesome.rc.in: the picture, as RCDATA
constexpr ULONGLONG kLibraryShownMs = 700; // how long a library's name stays up after it loaded
constexpr double kPictureHeight = 756.0; // the layout below is measured on the 1344x756 picture

// What the splash shows. The loader callback writes it while holding the loader lock, so it is plain fixed
// buffers behind a slim lock: nothing in here allocates or loads anything.
struct State {
    SRWLOCK lock = SRWLOCK_INIT;
    wchar_t stage[128] = L"Starting CanAwesome";
    wchar_t library[128] = L"";
    ULONGLONG libraryTick = 0;
    double progress = 0.0; // 0..1
    double target = 0.2;   // where loading libraries moves the bar towards
    unsigned version = 0;
};
State g_state;

std::thread* g_thread = nullptr; // never destroyed: a joinable std::thread at exit would end the process
std::atomic<HWND> g_window{nullptr};
std::atomic<bool> g_closing{false};
PVOID g_notificationCookie = nullptr;

// LdrRegisterDllNotification (ntdll; documented, but the SDK ships no header for it).
struct LoaderString {
    USHORT length; // bytes
    USHORT maximumLength;
    PWSTR buffer;
};
struct DllNotificationData {
    ULONG flags;
    const LoaderString* fullDllName;
    const LoaderString* baseDllName;
    PVOID dllBase;
    ULONG sizeOfImage;
};
constexpr ULONG kDllLoaded = 1;
using DllNotificationFunction = VOID(CALLBACK*)(ULONG reason, const DllNotificationData* data, PVOID context);
using RegisterDllNotification = LONG(NTAPI*)(ULONG flags, DllNotificationFunction function, PVOID context, PVOID* cookie);
using UnregisterDllNotification = LONG(NTAPI*)(PVOID cookie);

template <typename F>
F ntdllFunction(const char* name)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll == nullptr ? nullptr : reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(ntdll, name)));
}

VOID CALLBACK onDllNotification(ULONG reason, const DllNotificationData* data, PVOID)
{
    if (reason != kDllLoaded || data == nullptr || data->baseDllName == nullptr || data->baseDllName->buffer == nullptr) return;
    const LoaderString& name = *data->baseDllName;
    AcquireSRWLockExclusive(&g_state.lock);
    const size_t n = (std::min)(static_cast<size_t>(name.length / sizeof(wchar_t)), std::size(g_state.library) - 1);
    std::wmemcpy(g_state.library, name.buffer, n);
    g_state.library[n] = L'\0';
    g_state.libraryTick = GetTickCount64();
    g_state.progress += (g_state.target - g_state.progress) * 0.08; // each library moves the bar a little
    ++g_state.version;
    ReleaseSRWLockExclusive(&g_state.lock);
}

struct Picture {
    HBITMAP bitmap = nullptr;
    int width = 0;
    int height = 0;
};

// The picture from the executable's resources, decoded at its own size (one image pixel to one screen pixel,
// so it stays sharp) or smaller, to at most half the work area's width.
Picture loadPicture(const RECT& work)
{
    Picture picture;
    HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(kSplashResource), RT_RCDATA);
    HGLOBAL loaded = resource == nullptr ? nullptr : LoadResource(nullptr, resource);
    void* bytes = loaded == nullptr ? nullptr : LockResource(loaded);
    const DWORD size = resource == nullptr ? 0 : SizeofResource(nullptr, resource);
    if (bytes == nullptr || size == 0) return picture;

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
        || FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(bytes), size))
        || FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))
        || FAILED(decoder->GetFrame(0, &frame)))
        return picture;
    UINT sourceWidth = 0, sourceHeight = 0;
    if (FAILED(frame->GetSize(&sourceWidth, &sourceHeight)) || sourceWidth == 0 || sourceHeight == 0) return picture;

    const double widest = (work.right - work.left) / 2.0;
    const int width = static_cast<int>(std::lround((std::min)(static_cast<double>(sourceWidth), widest)));
    const int height = static_cast<int>(std::lround(static_cast<double>(width) * sourceHeight / sourceWidth));
    if (width <= 0 || height <= 0) return picture;

    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateBitmapScaler(&scaler))
        || FAILED(scaler->Initialize(frame.Get(), static_cast<UINT>(width), static_cast<UINT>(height),
                                     WICBitmapInterpolationModeHighQualityCubic))
        || FAILED(factory->CreateFormatConverter(&converter))
        || FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                        WICBitmapPaletteTypeCustom)))
        return picture;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap == nullptr) return picture;
    const UINT stride = static_cast<UINT>(width) * 4;
    if (FAILED(converter->CopyPixels(nullptr, stride, stride * static_cast<UINT>(height), static_cast<BYTE*>(bits)))) {
        DeleteObject(bitmap);
        return picture;
    }
    picture.bitmap = bitmap;
    picture.width = width;
    picture.height = height;
    return picture;
}

Picture g_picture;
wchar_t g_buildLine[160] = L""; // version, PR and build day, as the About dialog shows them
unsigned g_paintedVersion = ~0u;
bool g_paintedLibrary = false;

void paint(HDC target)
{
    const int w = g_picture.width;
    const int h = g_picture.height;
    const double s = h / kPictureHeight;

    wchar_t line[160];
    double progress = 0.0;
    AcquireSRWLockShared(&g_state.lock);
    const bool showLibrary = g_state.library[0] != L'\0' && GetTickCount64() - g_state.libraryTick < kLibraryShownMs;
    if (showLibrary)
        std::swprintf(line, std::size(line), L"Loading %ls", g_state.library);
    else
        std::swprintf(line, std::size(line), L"%ls", g_state.stage);
    progress = std::clamp(g_state.progress, 0.0, 1.0);
    g_paintedVersion = g_state.version;
    ReleaseSRWLockShared(&g_state.lock);
    g_paintedLibrary = showLibrary;

    // Drawn off screen, then copied in one go, so nothing flickers.
    HDC buffer = CreateCompatibleDC(target);
    HBITMAP canvas = CreateCompatibleBitmap(target, w, h);
    HGDIOBJ oldCanvas = SelectObject(buffer, canvas);
    HDC source = CreateCompatibleDC(target);
    HGDIOBJ oldSource = SelectObject(source, g_picture.bitmap);
    BitBlt(buffer, 0, 0, w, h, source, 0, 0, SRCCOPY);
    SelectObject(source, oldSource);
    DeleteDC(source);

    // The empty floor at the bottom centre of the picture: the line, then the bar under it.
    HFONT font = CreateFontW(-static_cast<int>(std::lround(15 * s)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(buffer, font);
    SetBkMode(buffer, TRANSPARENT);
    SetTextColor(buffer, RGB(196, 202, 222));
    RECT textRect{static_cast<LONG>(w * 0.30), static_cast<LONG>(645 * s), static_cast<LONG>(w * 0.70), static_cast<LONG>(675 * s)};
    DrawTextW(buffer, line, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(buffer, oldFont);
    DeleteObject(font);

    // The version, PR and build day, centred at the very bottom, in the font and size the About dialog's text has
    // (Qt's default font on Windows is the message font).
    if (g_buildLine[0] != L'\0') {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof metrics;
        const UINT dpi = GetDpiForWindow(g_window.load());
        if (dpi != 0 && SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, dpi)) {
            metrics.lfMessageFont.lfQuality = CLEARTYPE_QUALITY;
            HFONT buildFont = CreateFontIndirectW(&metrics.lfMessageFont);
            HGDIOBJ oldBuildFont = SelectObject(buffer, buildFont);
            SetTextColor(buffer, RGB(128, 134, 156));
            const int margin = static_cast<int>(std::lround(6.0 * dpi / 96.0));
            RECT buildRect{margin, 0, w - margin, h - margin};
            DrawTextW(buffer, g_buildLine, -1, &buildRect, DT_CENTER | DT_BOTTOM | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(buffer, oldBuildFont);
            DeleteObject(buildFont);
        }
    }

    const int barLeft = static_cast<int>(w * 0.37);
    const int barRight = static_cast<int>(w * 0.63);
    const int barTop = static_cast<int>(std::lround(686 * s));
    const int barHeight = (std::max)(3, static_cast<int>(std::lround(5 * s)));
    const int radius = barHeight;
    HRGN track = CreateRoundRectRgn(barLeft, barTop, barRight + 1, barTop + barHeight + 1, radius, radius);
    HBRUSH trackBrush = CreateSolidBrush(RGB(42, 46, 62));
    FillRgn(buffer, track, trackBrush);
    DeleteObject(trackBrush);
    // The filled part fades from the title's gold to its violet, inside the track's rounded ends.
    SelectClipRgn(buffer, track);
    const int fillRight = barLeft + static_cast<int>(std::lround((barRight - barLeft) * progress));
    for (int x = barLeft; x < fillRight; ++x) {
        const double t = static_cast<double>(x - barLeft) / (std::max)(1, barRight - barLeft);
        const COLORREF c = RGB(static_cast<int>(244 + (176 - 244) * t), static_cast<int>(176 + (96 - 176) * t),
                               static_cast<int>(64 + (244 - 64) * t));
        HBRUSH b = CreateSolidBrush(c);
        RECT column{x, barTop, x + 1, barTop + barHeight};
        FillRect(buffer, &column, b);
        DeleteObject(b);
    }
    SelectClipRgn(buffer, nullptr);
    DeleteObject(track);

    BitBlt(target, 0, 0, w, h, buffer, 0, 0, SRCCOPY);
    SelectObject(buffer, oldCanvas);
    DeleteObject(canvas);
    DeleteDC(buffer);
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        paint(dc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_TIMER: {
        AcquireSRWLockExclusive(&g_state.lock);
        // Creeps on while no library loads (the interface compiling, say), so the bar never looks stuck.
        const double creep = (g_state.target - g_state.progress) * 0.004;
        if (creep > 0.0) {
            g_state.progress += creep;
            ++g_state.version;
        }
        const bool changed = g_state.version != g_paintedVersion;
        const bool expired = g_paintedLibrary && GetTickCount64() - g_state.libraryTick >= kLibraryShownMs;
        ReleaseSRWLockExclusive(&g_state.lock);
        if (changed || expired) InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

void run()
{
    // Sharp on high-DPI screens, without touching the process's DPI mode, which Qt sets later.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor);
    g_picture = loadPicture(monitor.rcWork);
    const std::string build = canawesome::core::buildSummary();
    const int written = MultiByteToWideChar(CP_UTF8, 0, build.data(), static_cast<int>(build.size()), g_buildLine,
                                            static_cast<int>(std::size(g_buildLine)) - 1);
    g_buildLine[(std::max)(written, 0)] = L'\0';
    if (g_picture.bitmap != nullptr && !g_closing.load()) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = windowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_APPSTARTING);
        wc.lpszClassName = L"CanAwesomeSplash";
        RegisterClassExW(&wc);
        const RECT& work = monitor.rcWork;
        const int x = work.left + (work.right - work.left - g_picture.width) / 2;
        const int y = work.top + (work.bottom - work.top - g_picture.height) / 2;
        HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"CanAwesome", WS_POPUP, x, y,
                                      g_picture.width, g_picture.height, nullptr, nullptr, wc.hInstance, nullptr);
        if (window != nullptr) {
            g_window.store(window);
            if (g_closing.load()) {
                DestroyWindow(window); // finish() came while the window was being made
            } else {
                ShowWindow(window, SW_SHOWNOACTIVATE);
                UpdateWindow(window);
                SetTimer(window, 1, 30, nullptr);
            }
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            g_window.store(nullptr);
        }
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
    }
    if (g_picture.bitmap != nullptr) DeleteObject(g_picture.bitmap);
    g_picture = {};
    if (SUCCEEDED(com)) CoUninitialize();
}

} // namespace

bool isPlainStart(int argc, char* argv[])
{
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (a == nullptr || a[0] != '-') continue; // a file
        if (std::strcmp(a, "--") == 0) return true; // files only from here on
        if (std::strcmp(a, "--agent") == 0 || std::strncmp(a, "--hw=", 5) == 0) continue;
        if (std::strcmp(a, "--hw") == 0) {
            ++i; // its value
            continue;
        }
        return false;
    }
    return true;
}

namespace {

std::wstring folderOf(const std::wstring& path)
{
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool isTrue(const wchar_t* value)
{
    return _wcsicmp(value, L"true") == 0 || std::wcscmp(value, L"1") == 0;
}

} // namespace

bool skippedInPreferences()
{
    // Portable copy: portable.txt beside the executable or one folder up (PortableMode.cpp looks in the same places).
    wchar_t exe[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n > 0 && n < std::size(exe)) {
        const std::wstring here = folderOf(exe);
        for (const std::wstring& root : {here, folderOf(here)}) {
            if (root.empty() || GetFileAttributesW((root + L"\\portable.txt").c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            const std::wstring ini = root + L"\\data\\settings\\CanAwesome\\CanAwesome.ini";
            wchar_t value[16] = L"";
            GetPrivateProfileStringW(L"ui", L"skipSplash", L"false", value, static_cast<DWORD>(std::size(value)), ini.c_str());
            return isTrue(value);
        }
    }
    // Installed: HKCU\Software\CanAwesome\CanAwesome\ui, where QSettings writes a bool as the text "true" or "false".
    wchar_t value[16] = L"";
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\CanAwesome\\CanAwesome\\ui", L"skipSplash", RRF_RT_REG_SZ, nullptr, value,
                     &size) != ERROR_SUCCESS)
        return false;
    return isTrue(value);
}

void start()
{
    if (g_thread != nullptr) return;
    if (auto reg = ntdllFunction<RegisterDllNotification>("LdrRegisterDllNotification"))
        reg(0, onDllNotification, nullptr, &g_notificationCookie);
    g_thread = new std::thread(run);
}

void stage(const wchar_t* text, int from, int to)
{
    AcquireSRWLockExclusive(&g_state.lock);
    wcsncpy_s(g_state.stage, text, _TRUNCATE);
    g_state.library[0] = L'\0';
    g_state.progress = (std::max)(g_state.progress, from / 100.0);
    g_state.target = to / 100.0;
    ++g_state.version;
    ReleaseSRWLockExclusive(&g_state.lock);
}

void finish()
{
    if (g_thread == nullptr) return;
    if (g_notificationCookie != nullptr) {
        if (auto unreg = ntdllFunction<UnregisterDllNotification>("LdrUnregisterDllNotification")) unreg(g_notificationCookie);
        g_notificationCookie = nullptr;
    }
    g_closing.store(true);
    if (HWND window = g_window.load()) PostMessageW(window, WM_CLOSE, 0, 0);
    g_thread->join();
    delete g_thread;
    g_thread = nullptr;
}

} // namespace canawesome::app::splash
