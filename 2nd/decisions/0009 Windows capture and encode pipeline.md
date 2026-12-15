# 0009 Windows capture and encode pipeline

- Status: Accepted for 30 and 60 fps; 120 fps reaches 96% on a virtual display, real-monitor test pending
- Date: 2026-12-03

## Context

Spike 2 of the [dev plan](https://claude.ai/artifact/3Fio2kpAxDZQFUnU7vDbNg) had to prove Windows recording before the stack is locked: up to 120 fps (a release-1 promise; common commercial editors stop at 60), low overhead on ordinary laptops, cursor and click data for auto-zoom, multi-monitor, window and region capture, and room for webcam and several microphones on their own tracks. Capture code must sit behind a platform interface in Qt-free code so Linux (portal and PipeWire, spike 3) can slot in.

## Decision

- **Capture: Windows.Graphics.Capture (WGC)** on a D3D11 device we create with video support. Chosen over DXGI Desktop Duplication because it captures single windows (Duplication only does whole outputs), works across adapters on hybrid-GPU laptops, and on Windows 11 24H2+ (build 26100) `MinUpdateInterval` lifts its default pacing for high-refresh displays. Duplication stays the fallback if a 120 Hz test shows WGC cannot keep up. No injected game hooks.
- **Colour conversion: D3D11 video processor**, BGRA to NV12 (BT.709 limited range) on the GPU's video engine, with crop and scale in the same pass. Every vendor's encoder then gets its native input.
- **Encode: FFmpeg (LGPL shared)** with `h264_nvenc`, `h264_amf`, `h264_mf` (or HEVC), tried in that order, using FFmpeg's D3D11 frames on the capture device. Chosen over driving Media Foundation directly: one API for all vendors plus muxing, the library the editor needs anyway, and the same shape as VA-API on Linux. Quick Sync through `*_qsv` is not wired up yet; Intel machines use `*_mf` until then.
- **Software fallback** (2026-12-15): with no hardware encoder, or no video engine at all (VMs, CI runners, Microsoft Basic Render Driver), `--encoder auto` copies each frame's crop to a staging texture, converts with swscale and encodes with `h264_mf` as a software MFT (Microsoft's H.264 encoder, patent-licensed with Windows), then `libopenh264` (BSD, inside BtbN's LGPL build; built from source, so Cisco's patent grant does not cover it). x264 stays out: it would make the FFmpeg bundle GPL. HEVC has no LGPL software encoder; `hevc_mf` works only where the HEVC Video Extensions are installed. `--encoder software` forces this path. Slower, and frames may drop at high rates while recording; exports wait instead.
- **Zero copy**: pixels never leave the GPU. NV12 surfaces are single textures from FFmpeg's pool, not a texture array: NVIDIA's driver refuses NV12 arrays bound as render targets.
- **Container: Matroska** while recording, because it survives a crash mid-file. Variable frame rate with microsecond timestamps from the capture clock.
- **Cursor as data**: not burned in by default. Raw Input (not global hooks) records moves, clicks and wheel on the same QPC clock to `<file>.input.jsonl`, for auto-zoom and cursor effects.
- **Encoder backpressure**: an 8-frame queue; when full, new frames are dropped and counted, so a slow encoder never stalls capture.
- **FFmpeg source**: BtbN/FFmpeg-Builds, release branch (9.1), pinned by tag and SHA-256 in `scripts/fetch-ffmpeg.ps1`.
- **Gate metric**: "lost" counts holes in the recording (output slots with no frame) plus encoder drops, not every missed vsync. At 30 fps from a 60 Hz display a missed vsync usually costs nothing.

## Measurements (REMORSE: RTX 4090, i9-14900K, two 3840×2160 displays at 60 Hz, Windows build 26300)

| Run | Frames kept / expected | Lost | CPU (all cores) | NVENC busy |
|---|---|---|---|---|
| 4K 30 fps, 180 s, secondary display, H.264 | 5400 / 5400 | 0 | 0.11% | 39% |
| 4K 60 fps, 60 s, primary display, H.264 | 3600 / 3600 | 0% | 0.17% | ~60% |
| 4K 60 fps, 60 s, secondary display, H.264 | 3587 / 3600 | 0.36% | 0.14% | ~60% |
| 4K 60 fps, 180 s, secondary display, H.264 | 10680 / ~10800 | ~1.1% | 0.15% | 62% |
| 1440p 120 fps, 30 s, virtual 120 Hz display, H.264 | 3445 / 3600 (114.8 fps) | 4.3% | 0.21% | 40% |
| 1440p 60 fps, 60 s, virtual 120 Hz display, H.264 | 3600 / 3600 | 0.03% | 0.14% | 30% |
| 1440p 30 fps, 60 s, virtual 120 Hz display, H.264 | 1801 / 1800 | 0 | 0.12% | 16% |
| Synthetic 1440p 120 fps, 60 s, H.264 | 0 encoder drops | – | 0.21% | 59% |
| Synthetic 4K 120 fps, 30 s, HEVC | 0 encoder drops | – | 0.22% | 87% |

- The secondary display delivers duplicate frames (same timestamp) and occasionally skips a vsync; the primary display does not. Likely compositor timing on the non-primary output (guess, not verified). The 180 s run was measured with the older metric; the loss figure is derived from kept frames.
- Synthetic runs feed the encoder from a high-resolution timer, so their "missed" counts measure timer jitter, not the pipeline.
- WGC capture alone costs about 0.1% CPU. The GPU's 3D engine use attributed to the recorder is under 1%; some capture work is billed to dwm.exe.
- 120 fps on a real monitor is untested: REMORSE's monitors run at 60 Hz. The open-source Virtual Display Driver (25.7.26, an indirect display driver) provided a 2560×1440 120 Hz screen. WGC delivered 115 fps there: 8.3 ms frame intervals with about 5 random gaps a second, no rhythm. A 4-buffer frame pool made no difference. The gaps may come from the virtual display driver, the test pattern, or WGC; this setup cannot tell them apart.
- A vsynced test pattern on a non-primary 120 Hz display runs at the primary's 60 Hz. The pattern now presents unthrottled so every composition has new content.

## Consequences

- Spike 2 passes at 30 and 60 fps on this machine. 120 fps is close (96% of frames) but fails the 0.5% loss gate on the virtual display. Next: repeat on a real 120 Hz+ monitor; if it still loses frames, try the DXGI Desktop Duplication fallback for full-display capture. The plan's "under 10% CPU" target needs a run on an ordinary laptop before it counts; this desktop says nothing about that.
- Audio (two WASAPI microphones on separate tracks, drift under one frame after 30 minutes) moves to spike 2b.
- CI does not build the encoder (`CANAWESOME_WITH_FFMPEG` is off there); capture and its unit tests do build.
- Gate and bench: `docs/dev/capture.md`.
