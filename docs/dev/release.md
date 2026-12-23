# Release checklist

The steps for cutting a release, in order, with the command for each check. The policy behind them is in [standards.md § Releases](standards.md#releases); this page is what to tick off. Copy it into the release PR's description and tick as you go.

## 1. Before the release PR

- [ ] Every PR meant for the release is merged and `main` is green on Windows and Linux.
- [ ] Gap list for the release is reviewed (vault: the latest `2nd/log/` entry). Anything unfinished is cut or behind a flag.
- [ ] **From 0.2: 120 fps capture works on real hardware** (moved out of 0.1 on 2026-12-09, with the laptop CPU-load check). On a 120 Hz or faster display, record 60 s at 120 fps and check the report. First find that display's number (the line ends in "120 Hz" or more):

  ```powershell
  build\windows-msvc-release\src\cli\canawesome-cli.exe capture --list
  ```

  Then record it with the test pattern, which changes the picture on every refresh. Without `--pattern` (which `--gate` turns on) an idle desktop sends few frames and the rate means nothing, and without `--display` the capture takes display 0, which may be a 60 Hz one:

  ```powershell
  build\windows-msvc-release\src\cli\canawesome-cli.exe capture --display N --fps 120 --seconds 60 --gate --out $env:TEMP\fps120.mkv
  ```

  Pass: the `source` line says "expected 120 fps", the `rate` line shows at least 118 fps, the `gate` line says PASS (fewer than 0.5% of frames lost), and the file plays back smooth. Delete the test file afterwards. A virtual 120 Hz display is a stand-in, not proof ([capture.md](capture.md)).

## 2. Release PR

- [ ] Version bumped in the top-level `CMakeLists.txt` (`project(... VERSION X.Y.Z)`), and `CANAWESOME_VERSION_SUFFIX` set for a pre-release (`-beta.1`, `-rc.1`) or left empty for stable.
- [ ] `CHANGELOG.md`: the Unreleased section becomes `## [X.Y.Z] - YYYY-MM-DD` (the release workflow looks for `## [X.Y.Z]` and drafts the notes from that section, Known issues included), with the date the tag is pushed.
- [ ] `THIRD_PARTY_NOTICES.md` matches the dependencies that ship (Qt, FFmpeg, whisper.cpp, QuickJS and anything added since the last release).
- [ ] Plugin API: if `kPluginApi` changed, [plugins.md](plugins.md) says what changed and old plugins still load or get a clear message.
- [ ] CI green on both platforms.

## 3. Smoke tests on Windows

Run these on the CI-built package, not a local build: download the portable ZIP from the CI run, unzip it to an empty folder and run `bin\canawesome.exe` from there. To get that package before tagging, start a dry run of the release workflow, which builds the Windows package from a branch and drafts nothing:

```powershell
gh workflow run release.yml --ref main
gh run list --workflow release.yml --limit 1
gh run download <run id> -n windows -D $env:TEMP\canawesome-dry-run
```

Each check below prints its steps and exits non-zero on failure. `a.mp4` and `b.mp4` are videos with sound, each at least 30 seconds long: the timeline test clicks and drags at fixed times up to 25 s, so shorter clips fail it. Without x264 in the LGPL FFmpeg, the NVIDIA encoder makes them:

```powershell
third_party\ffmpeg\bin\ffmpeg.exe -f lavfi -i testsrc2=size=1920x1080:rate=30 -f lavfi -i sine=frequency=440 -t 30 -c:v h264_nvenc -c:a aac a.mp4
third_party\ffmpeg\bin\ffmpeg.exe -f lavfi -i smptebars=size=1280x720:rate=60 -f lavfi -i sine=frequency=660 -t 30 -c:v h264_nvenc -c:a aac b.mp4
```

| Check | Command | Pass |
|---|---|---|
| App starts | `CanAwesome.exe` | Window opens, title ends in "(portable)" |
| Timeline editing | `bin\canawesome.exe --strip-test strip.png a.mp4 b.mp4` | Every step prints ok; the PNG shows the strip |
| Project save and load | `bin\canawesome.exe --edit-test edit.canawesome a.mp4` | Split, move, save and reopen all print ok |
| Record marks | `bin\canawesome.exe --marks-test` | The region picker and dimmer land on each display, the window outline round the window, and it ends "marks test passed" |
| Closing | `bin\canawesome.exe --close-test <which>`, for `outline`, `dimmer`, `deck`, `lamp`, `prompter` and `audio` | Each ends with "closing the main window ends CanAwesome: ok" |
| Sidebar and modifiers | `bin\canawesome.exe --sidebar-test shots a.mp4 b.mp4 model.obj` (an empty `shots` folder) | Every step prints ok and it ends "sidebar test passed"; the PNGs show the new-track line, the "no" ring and the template. Delete the folder. |
| Crash recovery | `--journal-crash j.canawesome a.mp4 b.mp4`, then `--journal-recover j.canawesome` | The recovered project matches ("same project: yes"; the history list is rebuilt by the replay and is not compared) |
| Crash reports | `bin\canawesome.exe --crash-test` | A `.dmp` appears in `data\crashes\`; the next start shows the crash banner. Delete the dump. |
| Recording survives a kill | `scripts\crash-test.ps1` | The repaired file holds the recording up to the kill |
| Export | `bin\canawesome.exe --export out.mp4 a.mp4` | `out.mp4` plays; length matches |
| Installer | Run the setup `.exe` on a clean VM, start the app from the Start menu, uninstall | Installs, runs and uninstalls cleanly |

Then the hands-on check on REMORSE: record the screen with mic and system audio, edit (split, trim, caption, callout), export, and watch the result. Capture cannot be tested in CI.

Delete every test recording and export when done.

## 4. Tag, sign and publish

- [ ] Tag the merged commit `vX.Y.Z` and push the tag. `release.yml` builds, tests, packages, writes `SHA256SUMS-*.txt` and drafts the GitHub Release.
- [ ] Signing (once the certificate exists): `canawesome.exe`, `canawesome-cli.exe`, the uninstaller and the setup `.exe` are signed before the checksums. Check one with `Get-AuthenticodeSignature`. Until then, releases are unsigned and SmartScreen warns; say so in the release notes.
- [ ] `SHA256SUMS-windows.txt` matches the downloaded files: `Get-FileHash -Algorithm SHA256 <file>`.
- [ ] Release notes: the CHANGELOG section, known issues, and the source offer for the LGPL/GPL parts.
- [ ] A person publishes the draft. Automation never does.

## 5. After publishing

- [ ] Update feed entry for the `github` channel.
- [ ] winget (stable only): `scripts\winget-manifest.ps1`, then validate, install-test and submit per `distribution/venues/winget/README.md`.
- [ ] Store builds per venue README, same version string.
- [ ] Vault: a History line for the release and a dev log entry.

A bad release is never deleted or re-tagged; follow it with a fixed one.
