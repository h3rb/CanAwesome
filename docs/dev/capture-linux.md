# Screen capture on Linux

How recording works on Linux, how to test it without a Linux desktop, and what the numbers mean. Why it is built this way: [decision 0011](../../2nd/decisions/0011%20Linux%20capture%20pipeline.md). The Windows side: [capture.md](capture.md). Audio tracks: [audio.md](audio.md).

## Pipeline

```
xdg-desktop-portal ScreenCast ─┐                       ┌─ DMA-BUF ─▶ VA-API import ─▶ VA video processor ─▶ NV12 ─▶ h264_vaapi
  (or GNOME's own ScreenCast)  ├─▶ PipeWire node ─▶ pw_stream ─┤                                                         ──▶ .mkv
                               │   (src/capture/src/linux)     └─ shared memory ─▶ upload + VPP, or swscale ─▶ NV12 ─▶ h264_vaapi / h264_nvenc / libx264
cursor metadata ───────────────┘ ─▶ <file>.input.jsonl (positions only)
PipeWire audio nodes (mics, sink monitors) ─▶ one track each, same file
```

- **Session.** `--session portal` (default) asks `org.freedesktop.portal.ScreenCast`, the only route a Flatpak can take and the one every Wayland desktop with a portal backend offers (GNOME, KDE, wlroots). The desktop shows its own picker. We ask for `persist_mode=2` and save the restore token in `~/.local/state/canawesome/`, so later runs skip the picker where the backend allows. `--session mutter` calls `org.gnome.Mutter.ScreenCast` directly: the same PipeWire stream with no dialog, for benches and headless GNOME only.
- **Frames.** A `pw_stream` per capture. We offer BGRx/BGRA/RGBx/RGBA at any size, `framerate 0/1` (frames come when the screen changes) and `maxFramerate` = `--fps`, so the rate stays adjustable up to 120 and beyond. With `--dmabuf` we also offer DMA-BUF (linear or implicit modifier) ahead of shared memory. Each callback takes the newest buffer and gives older ones straight back.
- **Timestamps.** The buffer's `spa_meta_header.pts`, which GNOME stamps with `CLOCK_MONOTONIC`, the same clock as audio and input. If a producer uses another clock (more than 1 s from now), arrival time is used instead.
- **Crop.** `spa_meta_videocrop` from the compositor, then `--region` (desktop coordinates), applied by the encoder.
- **Cursor.** Not drawn into the frames by default: portal cursor mode *metadata* where the backend offers it (GNOME, KDE), otherwise embedded. Positions from the metadata go to `<file>.input.jsonl`. Wayland gives applications no clicks; that needs the opt-in input helper the dev plan defers.
- **Displays.** `capture --list` reads `wl_output` (connector name, mode, refresh rate). The portal picks the screen itself, so `--display` only labels the run and names the connector for `--session mutter`. Window lists do not exist on Wayland: `--window 1` asks the portal for a window instead.

## Encoders (`src/media/src/linux/LinuxFfmpegEncoder.cpp`)

`--encoder auto` tries them in this order:

| Encoder | Input | When |
|---|---|---|
| `h264_vaapi` / `hevc_vaapi` | NV12 VA surface from the VA video processor (crop, scale, RGB to BT.709 NV12 in one GPU pass). DMA-BUF frames are imported with no copy; shared-memory frames are uploaded once. Without VPP, swscale converts on the CPU | Intel, AMD, and Mesa's d3d12 driver where WSL exposes `/dev/dri` |
| `h264_nvenc` / `hevc_nvenc` | NV12 from swscale (CPU) | NVIDIA: its Linux driver has no VA-API encode. Also the encoder that works inside WSL2 on REMORSE |
| `libx264` / `libopenh264` (`libx265` for HEVC) | NV12 from swscale, or YUV420P for OpenH264 (it takes nothing else) | Nothing else opened. Marked "(software)" in the stats. An LGPL FFmpeg build (BtbN's) has OpenH264 and no x264 |

`--convert cpu` forces swscale on the VA-API path. Frames that arrive as shared memory are converted (or uploaded) inside the PipeWire callback, because PipeWire reuses the buffer as soon as the callback returns; the encoder itself runs on its own thread behind an 8-frame queue, like Windows.

FFmpeg comes from the distribution (6.1 on Ubuntu 24.04; `AudioTrack.cpp` handles both the 6.x and 7.1+ sample-format APIs).

## Audio (`src/capture/src/linux/PipeWireAudio.cpp`)

One `pw_stream` per device: `Audio/Source` nodes are microphones; `Audio/Sink` nodes are recorded through their monitor (`stream.capture.sink`) for system audio. `default-mic` and `default-system` follow PipeWire's default devices. Samples arrive as 32-bit float at the device's own rate and channel count. The capture time is the graph cycle's `CLOCK_MONOTONIC` start minus the stream's reported delay. `AudioSync` (drift and gap correction) is shared with Windows.

PipeWire already runs every device against one graph clock and resamples followers, so drift between devices on one machine is mostly absorbed before it reaches us. Device-level xruns are not reported per buffer, so `discontinuities` stays 0 on Linux; gaps still show up in the sync statistics.

## Webcams (`src/capture/src/linux/V4l2Camera.cpp`)

V4L2, read directly: `listCameras()` opens each `/dev/videoN`, keeps nodes that capture video, stream, and offer YUYV, UYVY, NV12 or MJPG (UVC's metadata nodes have none of these and drop out), and names each by its `/dev/v4l/by-id/` link when there is one, so the id survives reboots and another USB port. The name is the driver's card name.

- **Mode.** Every format, size and rate the camera lists; the closest to `--webcam-size` and `--webcam-fps` wins, sizes first. Uncompressed wins a tie and MJPG wins over a miss, as on Windows: most USB 2 cameras offer 1080p30 only as MJPG. Cameras that list ranges get the wanted size and rate clamped to them.
- **Frames.** Four memory-mapped buffers, read on the camera's own thread with `poll`. Each frame is converted to BGRX in memory (`CameraConvert.cpp`: YUYV, UYVY and NV12 as BT.601 limited range; MJPG through libjpeg-turbo, which fills in the Huffman tables UVC cameras leave out) and handed to the encoder like a shared-memory screen frame.
- **Timestamps.** UVC stamps each buffer on `CLOCK_MONOTONIC` when the frame's first packet arrived: the capture clock, so the track lines up with screen and audio (`clock` "device"). A stamp more than a second before arrival, or after it, is not trusted, and arrival time is used.
- **Gaps.** A jump in the driver's sequence number counts one gap; buffers flagged as errors and frames that do not decode count as read errors. A camera that is unplugged ends the stream.
- **Flatpak.** A sandbox cannot open `/dev/video*`. The camera portal hands out a PipeWire node instead; that comes with the Flatpak build.

`canawesome-cli capture --list` shows the cameras. Without a desktop, `--synthetic` stands in for the screen, so a camera can be recorded on its own:

```bash
build/linux-gcc-debug/src/cli/canawesome-cli capture --synthetic --webcam default --seconds 10 --out /tmp/cam.mkv
```

### A real webcam inside WSL2

WSL2's kernel has the UVC driver as a module but no USB devices of its own. [usbipd-win](https://github.com/dorssel/usbipd-win) passes one through (Windows then loses the camera until it is detached):

```powershell
winget install usbipd                    # once, as administrator
usbipd list                              # find the camera's BUSID
usbipd bind --busid 2-3                  # once per device, as administrator
usbipd attach --wsl --busid 2-3
```

Then inside WSL: `sudo modprobe uvcvideo`, and the camera appears as `/dev/video0` (your user needs the `video` group). `usbipd detach --busid 2-3` gives it back to Windows.

## Testing without a Linux desktop (WSL2, CI, SSH)

```bash
bash scripts/setup-linux-capture.sh        # once: PipeWire, portals, gnome-shell, sway, VA-API tools, ffmpeg
cmake --preset linux-gcc-release -DCANAWESOME_WITH_FFMPEG=ON && cmake --build --preset linux-gcc-release
scripts/linux-test-desktop.sh gnome --size 1920x1080 --refresh 120 -- \
    build/linux-gcc-release/src/cli/canawesome-cli capture --session mutter --fps 120 --seconds 30 --gate --out /tmp/a.mkv
```

`linux-test-desktop.sh` starts a private D-Bus session, PipeWire and WirePlumber (unless already running), and a headless compositor that renders into memory:

- `gnome`: `gnome-shell --headless` with a virtual monitor (`WxH@R` works on GNOME 46). Use `--session mutter`: GNOME's portal picker would wait for a click nobody can make.
- `sway`: wlroots' headless backend, with xdg-desktop-portal-wlr set to pick the output without asking, so the real portal path runs unattended. **On WSL2 this does not work yet**: with no GPU, sway renders with pixman and xdg-desktop-portal-wlr 0.7.1 fails with "unable to receive a valid format from wlr_screencopy". Expected to work on a machine with a render node.

The bench starts `ffplay` with FFmpeg's `testsrc2` as the test pattern (`--pattern`, implied by `--gate`), forced onto Wayland (`SDL_VIDEODRIVER=wayland`) so it lands on the captured desktop rather than WSLg.

Real microphone and speakers inside WSL2: WSLg exposes Windows' default devices as a PulseAudio server. PipeWire can tunnel to it:

```bash
pw-cli -m load-module libpipewire-module-pulse-tunnel '{ tunnel.mode = source pulse.server.address = "unix:/mnt/wslg/PulseServer" node.name = wslg-mic }' &
pw-cli -m load-module libpipewire-module-pulse-tunnel '{ tunnel.mode = sink pulse.server.address = "unix:/mnt/wslg/PulseServer" node.name = wslg-speakers }' &
```

## Limits of WSL2 numbers

- **The compositor renders in software.** WSL2 has no GPU path for gnome-shell (Mesa falls back to llvmpipe), so GNOME's own frame rate is the bottleneck: about 51 fps on a 60 Hz virtual monitor and 89 to 98 fps on a 120 Hz one, with 2 to 5 cores busy in gnome-shell. Our process is well under 1% of the machine. These numbers say nothing about GNOME on real hardware.
- **No VA-API.** The WSL2 kernel on REMORSE (6.6.87.2) has no `/dev/dri`, and Mesa's d3d12 VA driver fails to initialise through X11 or Wayland. The VA-API and DMA-BUF code compiles but has not run. NVENC works through WSL's `libnvidia-encode`.
- **No DMA-BUF.** Without a render node the compositor can only hand out shared memory, so every frame costs one CPU copy and conversion: about 3.5 ms per 1080p frame and 14 ms per 4K frame in one thread. 1080p120 fits; 4K above about 60 fps does not on this path.
- **No clicks, no real cursor.** Headless desktops have no pointer, so cursor metadata never moves.

## What needs a real Linux desktop

Until 0.2 Linux work is built and tested in WSL2 only. These parts compile and are covered as far as WSL2 allows, but have not run where it matters:

| Part | Checked in WSL2 | Still needs |
|---|---|---|
| Screen capture through the portal (`--session portal`) | Headless GNOME through `--session mutter`; the portal path fails on WSL2 (sway's screencopy needs a render node) | A GNOME and a KDE desktop: the picker, restore tokens, window capture |
| VA-API and DMA-BUF encode | Compiles; WSL2 has no `/dev/dri` | An Intel or AMD GPU: zero-copy path, VPP colour conversion, 4K above 60 fps |
| 120 fps capture | 89 to 98 fps on a software-rendered headless GNOME | Real hardware (moved to 0.2 with the laptop CPU check) |
| Webcam (V4L2) | Unit tests for conversion and mode choice. A real UVC camera through usbipd (2026-12-09): 1080p MJPG and 480p YUYV recorded with correct colour, device timestamps and NVENC; about 17 fps, probably USB/IP or the camera's auto exposure (not yet checked on bare metal) | Cameras on bare metal, hot-unplug while recording |
| Global hotkeys (portal) | The whole D-Bus exchange against `scripts/test-portal-shortcuts.py` | KDE Plasma 6 and GNOME 48+: the desktop's dialog, keys the user changes, keys held by another app |
| Cursor and clicks | Positions from stream metadata | A real pointer; clicks need the input helper the dev plan defers |
| The editor (Qt Quick on Wayland and X11) | Builds; starts on the offscreen platform for the smoke tests | GPU preview on Mesa drivers, the tray icon, high-DPI scaling |

## Code

| Path | What |
|---|---|
| `src/capture/src/linux/ScreenCastSession.cpp` | Portal and GNOME ScreenCast over D-Bus (GIO), restore tokens |
| `src/capture/src/linux/PipeWireCapture.cpp` | `ScreenCapture` on `pw_stream`, cursor metadata, `monotonicNowNs` |
| `src/capture/src/linux/PipeWireAudio.cpp` | Audio devices from the PipeWire registry, one stream each |
| `src/capture/src/linux/WaylandOutputs.cpp` | `listDisplays()` from `wl_output` |
| `src/media/src/linux/LinuxFfmpegEncoder.cpp` | VA-API (VPP, DMA-BUF import), NVENC, software |
| `scripts/setup-linux-capture.sh`, `scripts/linux-test-desktop.sh` | Test environment |
