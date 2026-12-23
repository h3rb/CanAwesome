# Recorder

The app's Record tab: what a person uses to make a recording, and the code behind it. The pipeline underneath is the one `canawesome-cli capture` measures ([capture.md](capture.md), [audio.md](audio.md)). Why it is built this way: [decision 0016](../../2nd/decisions/0016%20Recorder%20session%20and%20window.md).

## Using it

1. Pick the screen: a display, a region of a display, a window, or none (audio and webcam only), and the frame rate (30, 60 or 120). For a region, "Choose region…" covers the display; drag a rectangle (Esc or a right click cancels). Recording with no region chosen opens the picker first and starts once you let go.
2. Tick the microphones to record. Each goes on its own track, named after the device. The default microphone starts ticked.
3. Choose whether Record counts down 3, 2, 1 on the screen being recorded (on by default; the count closes before the first frame) and whether the window minimizes until you stop (it comes back once the file is saved). Both are remembered.
4. Optionally record what the speakers play (its own track) and any number of webcams (a video track each). A webcam that cannot start is left out, and the message under the tracks says why.
5. Record (or Ctrl+Shift+R, which works from any application on Windows), then Stop. The window stays responsive while the file is closed ("Saving…"). Files go to `Videos/CanAwesome` by default, named `Recording <date> <time>.mkv`; the folder is remembered. MKV keeps track names and survives crashes best; MP4 is offered for players that need it.
6. "Open in editor" loads the recording in the Editor tab.

The notification-area icon is a grey ring when idle and a red dot while recording, with the elapsed time in its tooltip. Clicking it shows the window, and its menu starts or stops a recording or quits. Quitting mid-recording still closes the file properly.

While recording, each track shows frames written and dropped, or how loud it has been. If the app or the computer stops mid-recording, the next start shows a banner: the file plays already, and Repair gives it its length and seek index (the cut-off original is kept as `<name>.cut-off.mkv`).

## Code

| Path | What |
|---|---|
| `src/recorder/` | `recorder::Session`: one recording (screen, webcams, microphones, system audio, cursor data) on `capture` and `media`. `findUnfinished()`, `recoverUnfinished()`. Qt-free |
| `src/app/RecorderController.*` | The Record tab's model: device lists, start/stop, live track status, unfinished recordings |
| `src/app/qml/RecorderPage.qml` | The Record tab |
| `src/app/GlobalShortcut.*` | QML `GlobalShortcut`: a shortcut that fires while other applications have focus (Windows `RegisterHotKey`; Linux the desktop's GlobalShortcuts portal through `PortalShortcuts.*`; elsewhere, or without the portal, `registered` is false and the window `Shortcut` takes over) |
| `src/app/RecordTray.*` | QML `RecordTray`: the notification-area icon (`QSystemTrayIcon`, so the app runs on `QApplication` and links Qt Widgets). `available` is false on desktops without a tray |
| `src/app/qml/Countdown.qml` | The 3-2-1 overlay; closes, then waits 200 ms before `finished` so the count is not captured |
| `src/app/qml/RegionPicker.qml` | Full-screen overlay to drag a region; reports it in the display's physical pixels, sizes rounded down to even (4:2:0) and at least 16 px |

- **Unfinished marker:** `Session::start()` writes `<file>.recording` before the first byte of the recording and `stop()` removes it. A marker left behind means the writer never closed the file. A marker whose file does not exist is removed when found.
- **Cursor data:** `<file>.input.jsonl`, the same format as `canawesome-cli capture --input`, written at stop (a crash loses it; the video is what matters).
- `canawesome-cli capture` runs every capture through `Session` too, adding its CPU and GPU meters, pass gates and logs around it (`SessionOptions` observers `onScreenFrame` and `onAudioPacket`, and `Session::report()` after stop). Without `--out` the session measures only (empty `path`: no file, no encoders); `--synthetic` swaps in its own frame source through `SessionOptions::screenSource`. There is one pipeline to change.

## Smoke test

```powershell
build\windows-msvc-release\canawesome.exe --record 6 --grab rec.png
```

Records the main display and the default microphone for 6 s through the Record tab, saves a screenshot of the window halfway, prints the file and each track's frames, and exits. It records the real screen: delete the file afterwards.

```powershell
build\windows-msvc-release\canawesome.exe --region-test picker.png
```

Opens the region picker on the main display, selects 640 × 360 logical pixels at (200, 150), saves the overlay, prints the region in physical pixels (250,188,800,450 at 125 % scaling) and exits. Records nothing.

```powershell
build\windows-msvc-release\canawesome.exe --marks-test
```

For each display, opens the region picker and checks it covers that display, picks a region and checks the dimmer covers the same display, and turns **Dim outside** off; then picks a window and checks the outline sits just outside it. It reads window places only and records nothing, but the marks show on the desktop for a moment. Qt names screens by monitor model and capture by device (`\\.\DISPLAY1`), so `ScreenMarks::screenAt` matches them by position: on Windows a screen's origin is in physical pixels and its size in logical ones. The marks (`RecordMarks.qml`) are click-through windows kept out of capture with `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)` and put just under the app's window; where Windows cannot keep them out (before 10 2004) they hide while recording.

```powershell
build\windows-msvc-release\canawesome.exe --lamp-test <folder>
```

Drives the face lamp (`FaceLampWindow.qml`, `FaceLamp.cpp`): its shapes, dragging, full screen and back, its place after closing, the menu and the colour dialog, `<folder>/loop.gif` and `loop.mp4` in a loop if they are there, and when recording opens and closes it. It records the main display for a second or two, three times, and leaves those files and pictures of the lamp in the folder. `RecorderPage.lampForRecording()` decides what pressing Record does to the lamp.

```powershell
build\windows-msvc-release\canawesome.exe --close-test outline
```

Shows one of the windows that stand apart from the main one (`outline`, `dimmer`, `deck`, `lamp`, `prompter` or `audio`), closes the main window and checks that ends CanAwesome; if not, it names the windows still showing. Qt quits when the last window without a transient parent closes, so a new window with `transientParent: null` must go in `RecorderPage.closeWindows()` (or follow `RecorderPage.closing`). `deck` records the main display for a few seconds into `canawesome-close-test` in the temporary folder: delete it afterwards.

```powershell
build\windows-msvc-release\canawesome.exe --hotkey-test
```

Checks the record hotkey registered and the tray icon is shown, presses Ctrl+Shift+F24 system-wide through `SendInput` and reports whether it arrived. Records nothing.

On Linux no application may press keys for another, so a stand-in for the desktop's portal sends the key instead (needs `python3-dbus` and `python3-gi`; a private bus keeps it away from a real portal):

```bash
dbus-run-session -- bash -c 'python3 scripts/test-portal-shortcuts.py --activate Ctrl+Shift+F24 & sleep 1
    QT_QPA_PLATFORM=offscreen build/linux-gcc-debug/src/app/canawesome --hotkey-test'
```

The stand-in prints each shortcut the app binds and its trigger (`CTRL+SHIFT+r`). `--deny` answers as if the user refused the desktop's dialog: the hotkeys then stay unregistered and the window shortcuts work. On a real desktop the portal is KDE Plasma 6, GNOME 48 or later, or Hyprland; it may show a dialog the first time, and the user can give each shortcut other keys in the desktop's settings. Linux keeps a binding while the shortcut is disabled (the replay and marker keys) and drops its activations, because binding again can mean another dialog.

```powershell
build\windows-msvc-release\canawesome.exe --countdown-test count.png
```

Runs the countdown on the main display, saves it mid-count, and prints how long it took and whether it had closed (3.24 s, closed). Records nothing.
