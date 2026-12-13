# Screen capture

How recording gets pixels from the screen into a file, and how to measure it. Why it is built this way: [decision 0009](../../2nd/decisions/0009%20Windows%20capture%20and%20encode%20pipeline.md).

## Pipeline (Windows)

```
Windows.Graphics.Capture ──BGRA texture──▶ D3D11 video processor ──NV12 texture──▶ FFmpeg encoder ──▶ .mkv
   (src/capture)            same ID3D11Device      (src/media)         FFmpeg pool     NVENC / AMF / MF
Raw Input ──cursor and clicks──▶ <file>.input.jsonl
```

Microphones and system audio go into the same file on their own tracks: [audio.md](audio.md).

- Frames never leave the GPU. The capture device is created with video support and shared with FFmpeg, so the colour conversion and the encoder read the capture texture directly.
- The cursor is **not** drawn into the video by default. It is recorded as data with the same clock as the frames (QPC), so the editor can draw, enlarge, smooth or hide it and drive auto-zoom from clicks. `--draw-cursor` burns it in instead.
- Region capture crops on the GPU in the video processor. Window capture follows window resizes; the output size stays fixed and the window is scaled to fit.
- Frames arrive on a system thread. `FrameStats` drops frames that arrive faster than the requested rate (a 240 Hz display recorded at 120 fps) and counts frames that never arrived.
- The encoder queue holds 8 frames. When it is full, new frames are dropped and counted, so a slow encoder never stalls capture.

## Code

| Path | What |
|---|---|
| `src/capture/include/canawesome/capture/Capture.hpp` | Platform-neutral interface: displays, windows, `ScreenCapture`, `InputRecorder` |
| `src/capture/src/win/` | Windows backends: `WgcCapture.cpp`, `RawInputRecorder.cpp` |
| `src/capture/src/linux/` | Linux backends (portal and PipeWire): [capture-linux.md](capture-linux.md) |
| `src/capture/src/Unsupported.cpp` | Stub for platforms without a backend (macOS) |
| `src/media/` | `VideoEncoder` interface; `win/D3D11FfmpegEncoder.cpp` needs `CANAWESOME_WITH_FFMPEG=ON`. `Recording` puts video and audio tracks in one file ([audio.md](audio.md)) |
| `src/cli/CaptureCommand.cpp` | `canawesome-cli capture` bench and `canawesome-cli pattern` test window |
| `src/capture/src/win/MfCamera.cpp` | Webcams through Media Foundation, each on its own video track ([decision 0015](../../2nd/decisions/0015%20Webcam%20capture%20on%20Windows.md)) |
| `src/media/src/ffmpeg/Repair.cpp`, `src/cli/RepairCommand.cpp` | `canawesome-cli repair`: closes a recording that was cut off |

## Measuring

```powershell
canawesome-cli capture --list
canawesome-cli capture --display 1 --seconds 600 --out rec.mkv --input --gate --json gate.json
```

Gate on the primary display (`--list` marks it; on REMORSE it is display 1). `--gate` opens the test pattern (a window over the middle quarter of the display that changes every vsync, run as a child process so its cost is not counted) and applies spike 2's pass criteria:

| Measure | Pass |
|---|---|
| Lost frames: holes in the recording (output slots with no frame), plus frames the encoder refused | under 0.5% |
| CPU of the recording process, share of all logical cores | under 10% |
| Kept frame rate | at least 97% of min(requested fps, display refresh) |

Other modes:

- No `--out`: capture only, no encoding.
- `--synthetic`: skips the compositor and feeds the encoder at `--fps` from a scrolling screenshot of the display. Use it to prove the encoder keeps up at 120 fps on a 60 Hz monitor.
- `--timestamps FILE`: every delivered frame's time, for checking pacing by hand.

Limits of the numbers:

- **Frame rate is capped by the display.** Windows composes once per refresh, so a 60 Hz monitor delivers at most 60 fps whatever is requested. A real 120 fps test needs a 120 Hz+ display. The [Virtual Display Driver](https://github.com/VirtualDrivers/Virtual-Display-Driver) gives a 120 Hz virtual screen; on REMORSE it reached 115 fps, so treat it as a stand-in, not proof.
- **The test pattern presents unthrottled.** A vsynced window on a non-primary display paces to the primary's refresh, which capped a 120 Hz virtual screen at 60.
- **Source misses are reported separately from losses.** A vsync with no frame only becomes a lost frame when no other frame fills that output slot; at 30 fps from a 60 Hz display it usually costs nothing. The bench cannot tell a compositor miss from the test pattern failing to present.
- **Non-primary displays deliver duplicate frames and miss more vsyncs** than the primary one on REMORSE. Gate on the primary display, and report the others separately.
- **Synthetic runs time frames with a high-resolution timer**, so their source-miss count is timer jitter. Judge them by encoder drops and encoder load.
- **Some capture work is billed to dwm.exe**, not to the recorder. The `system:` GPU figures include it, along with everything else running.
- **The CPU limit is for ordinary laptops.** A desktop with a fast CPU passes it easily; run the gate on a mid-range laptop before treating it as met.
- Windows capture is not testable in CI. Unit tests cover `FrameStats` only. Linux capture runs in WSL2 inside a headless test desktop: [capture-linux.md](capture-linux.md).

## If the recorder dies mid-recording

Recordings are written so that whatever is on disk when the app crashes, is killed or loses power plays ([decision 0014](../../2nd/decisions/0014%20Crash-safe%20recordings.md)):

- **Matroska (`.mkv`, recommended):** a cluster closes every second and goes straight to the file. A cut-off file plays in VLC, mpv and FFmpeg but has no length, so players cannot show a duration or seek well until it is repaired.
- **MP4 (`.mp4`):** written as one-second fragments (`frag_keyframe+empty_moov`) instead of one index at the end. A plain MP4 cut off before its index is unreadable. MP4 does not keep track names (each microphone's name), so Matroska stays the default.

About a second is lost: the cluster or fragment being written. Power loss can also lose what Windows had not yet written to the disk.

Exports are not written this way (`media::RecordingOptions::crashSafe` off): an exported MP4 is a plain one with its index at the front (`faststart`), which every player and editor reads and which seeks at once on the web. Both MP4 and Matroska exports carry the project's markers in the exported part as chapters (`core::chaptersFor`).

```powershell
canawesome-cli repair rec.mkv            # writes rec.repaired.mkv with its length and seek index
scripts/crash-test.ps1 -Seconds 8 -Mic   # records, kills the recorder, reports what survived, repairs
```

`repair` copies the tracks without re-encoding and stops at the last whole packet. `scripts/crash-test.ps1` needs FFmpeg's `ffprobe` in `third_party/ffmpeg/bin` and plays no sound.

## Webcam

```powershell
canawesome-cli capture --list                                   # cameras are listed with the displays
canawesome-cli capture --display 1 --webcam brio --mic default-mic --out rec.mkv
canawesome-cli capture --webcam c922 --webcam-size 1280x720 --webcam-fps 60 --out rec.mkv
canawesome-cli capture --webcam brio --webcam c922 --out rec.mkv  # two cameras, a track each
```

Each camera goes on its own video track, named after the camera (a second camera of the same model gets " 2"). Opening a camera starts it and waits up to 5 s for its first picture, so a camera that cannot stream fails before recording starts. That camera is then left out with a `warning` line (in use by another app, no USB bandwidth left, unplugged) and the others record; `recorder::Session` throws only when nothing else is left to record. USB webcams share their port's bandwidth: two 1080p MJPG cameras on one USB 2 hub often cannot both stream. A camera that stops mid-recording ends its track early, and the session reports it in `SessionStatus::warnings` without stopping. The closest mode the camera offers to `--webcam-size` and `--webcam-fps` (default 1920x1080 at 30) is used; the `webcam` line in the output says which, how many frames arrived, and which clock timed them (`sample` is right; `arrival` means the camera gives no capture time and the track runs late by the camera's latency, typically 30 to 90 ms).
