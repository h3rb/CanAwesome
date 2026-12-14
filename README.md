# CanAwesome

A stream recording tool that has cool transitions and annotations with an easy to use linear editor.

Status: 0.1, the first public release, for Windows 10 and 11. Linux builds are a preview until 0.2. It records the screen, microphones, computer sound and a webcam at up to 120 fps, and edits on a timeline with callouts, annotations, zooms, captions (with on-device transcription), transitions, keyframes and export to MP4. How to use it: [docs/user/getting-started.md](docs/user/getting-started.md). What changed: [CHANGELOG.md](CHANGELOG.md).

Made by the **CanAwesome Team**. Copyright (C) 2026 Entergalactic LC, a Wyoming limited liability company. See [NOTICE.md](NOTICE.md).

## What's with the name?

Old movies used to be put in a canister commonly referred to as a 'can', and when a crew wrapped they would say that a production was 'in the can' meaning completed. So, CanAwesome is not just the name of the software but a challenge to all indie filmmakers to 'can the awesome' and get their work captured and ready for shipping. CanAwesome is here to help them capture and polish their creativity.

## Hardware testers wanted

CanAwesome supports some hardware that its makers don't own, so that support is **untested**: prompters with their own screen (the Elgato Prompter and Prompter XL), and, as they arrive, Stream Deck and Logitech controls, MIDI controllers and jog and shuttle units. We're actively looking for collaborators willing to test CanAwesome with their hardware. If you have any of these, please [open an issue](https://github.com/h3rb/CanAwesome/issues) and tell us what works and what doesn't.

## Install

Download the installer (`CanAwesome-<version>-windows-x64-setup.exe`) or the portable ZIP from [GitHub Releases](https://github.com/h3rb/CanAwesome/releases), and check it against `SHA256SUMS-windows.txt`. Releases are not signed yet, so Windows SmartScreen may warn the first time. Details: [docs/user/getting-started.md](docs/user/getting-started.md#install).

## Controllers and hardware testers wanted

Every key CanAwesome uses can be changed (Preferences → Change keys…), and the same actions are on their way to MIDI controllers, jog and shuttle units, Stream Deck, Logitech MX Creative Console and other editing hardware. The team does not own most of these devices, so support for them will ship marked **untested** until someone has tried it.

**We are actively looking for collaborators willing to test CanAwesome with their own hardware.** If you have a MIDI controller, a ShuttlePRO or ShuttleXpress, a Speed Editor, an X-keys pad, a Mackie Control surface, a Stream Deck or a Logitech console, please open an issue saying what you have. Testing takes a few minutes and makes the device's profile trustworthy for everyone. Design: [docs/dev/controls.md](docs/dev/controls.md).

## Build

Requirements: CMake 3.28+, Ninja, Qt 6.8+ (6.12.1 pinned in CI), MSVC 2022+ on Windows, GCC 13+ or Clang 18+ on Linux.

```powershell
$env:QT_ROOT_DIR = "C:\Qt\6.12.1\msvc2022_64"
scripts\build.ps1 -Preset windows-msvc-debug
```

Linux in WSL2: run `scripts/setup-linux.sh` once inside the distro, then `scripts\build-wsl.ps1 -Preset linux-gcc-debug` from Windows. Full guide: [docs/dev/building.md](docs/dev/building.md).

## Layout

| Path | Purpose |
|---|---|
| `src/core/` | Qt-free core: model, commands, journal |
| `src/app/` | Qt Quick application |
| `src/cli/` | `canawesome-cli` |
| `tests/` | Unit tests (Catch2) |
| `cmake/` | CMake modules (warnings, FFmpeg, packaging) |
| `packaging/` | Installers, archives, winget manifests |
| `distribution/` | Store and venue configs; `distribution/secrets/` is local only |
| `scripts/` | Build, package and release helpers |
| `docs/` | User and developer documentation, including [development standards](docs/dev/standards.md) |
| `2nd/` | Project "second brain": a [Macusanite](https://github.com/h3rb/Macusanite) vault with history, dev log and decisions. CLI and MCP bundled in `2nd/.tools/`. |
| `2nd/raw/` | Datasets and reference material. Not committed by default. |
| `.freebuff/` | State from the Freebuff agent harness. Do not edit. |

Start at [`2nd/Home.md`](2nd/Home.md).

## License

[GPL-3.0-or-later](LICENSE). Contributors sign the [CLA](CLA.md) through CLA Assistant on their first pull request; see [CONTRIBUTING.md](CONTRIBUTING.md).
