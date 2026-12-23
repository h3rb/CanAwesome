# Changelog

User-visible changes, newest first. Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Versions: [SemVer](https://semver.org/). Rules: [docs/dev/standards.md](docs/dev/standards.md#changelog).

## [Unreleased]

### Added
- The face lamp: a window of light for your face at the webcam, left out of the recording. **Show Face Lamp**, under **While recording** on the Record tab, opens it when you press Record, and **Configure** opens it right away. Drag over it to change its hue, saturation or intensity; right-click it to pick a light bulb or any color, make it a circle, a ring or a square, or play a GIF or video in a loop. It goes full screen on any display and remembers where it was.
- The Record strip's level meters move before you press Record, for each microphone and computer audio that starts on, at the volume its slider is set to. A device that cannot be heard says why when you point at its button.
- A recording's mouse actions (cursor, clicks and right clicks) sit on a mouse track of their own, linked to the recording, and follow it on the picture wherever it is moved, scaled, turned, flipped or cropped, even when unlinked to slide them in time. Clicks and right clicks show as ticks along the mouse clip. Projects made before this get their mouse tracks when opened.
- Choose the cursor's shape (arrow, pointing hand, dot, ring, crosshair) and colour, and the shape and colour of the mark at each click and each right click (ring, ripple, burst, square, dot, or a small mouse with that button lit). Right clicks are marked now, in blue by default.
- The audio editor: a window of its own (**Audio editor** at the top, or right-click a sound in the Media palette) for recording and editing sound on a waveform. Record from several microphones and computer sound at once into one take, with a level and pan for each; zoom in to single samples; cut, copy, paste, mix paste, crop, silence and duplicate, with crossfaded splices and full undo. 48 effects and generators with preview: compressor, limiter, noise gate, loudness normalize, EQ and filters, echo, tempo-synced delay, reverb, chorus, flanger, phaser, tremolo, wah-wah, tempo and pitch change, noise reduction, tones, noise and click tracks. Find the tempo and beats, snap to them, and slice a loop into one file per beat. Saves to the project's media or a file as WAV, FLAC, MP3, Ogg Vorbis, Opus, M4A (AAC or Apple Lossless) or AIFF.
- Sound effects on timeline clips: the audio editor's effects (reverb, echo, delay, EQ, compressor, chorus, noise reduction and more) are in **Modifiers** under **Sound**. Drop one on a clip with sound, then set it, reorder it, turn it off or remove it with **Effects…** under the timeline. They are heard in the preview and in exports.
- The **Open Sound Editor…** button in the Media palette. In the audio editor, the **Sources** tab comes first and groups what you can record from: speakers and mixes, other inputs, microphones, then webcams.
- Agents connect straight to CanAwesome: **Preferences → Agents → Network Security** turns on a real-time socket on a port (47800 to start with) that is an MCP server at `http://127.0.0.1:47800/mcp`, takes JSON-RPC at `/rpc`, and speaks the local socket's JSON-RPC lines, so no helper program has to start first. **Copy Claude Code command** copies the line that adds it. Only this computer can connect unless you list other addresses or subnets (WSL, another computer); those always need the access token, which this computer can be asked for too. Web pages are turned away. `canawesome --agent-port N` turns it on for one run, and `canawesome-cli call` and `mcp` reach it with `--host` and `--token`.
- Agents can see and hear the project: `look.frame` and `look.frames` return pictures of the timeline as an export would show it (or of some tracks or one clip), frame by frame if asked, `listen.audio` its sound, and `look.video` saves a short MP4. Over MCP the pictures and sound come back as images and audio. `canawesome-cli call ... --save DIR` writes them to files.
- Every edit an agent makes goes in the project's history marked with the agent's name (its MCP client's, or canawesome-cli).
- Folding the Record tab leaves a small frameless window of just the Record strip, which you drag to move; unfolding brings back the window as it was. Record and Editor each keep their own window size, Editor's in the project, and Preferences can remember both.
- Change any keyboard shortcut: **Change keys…** in Preferences or in the F1 list opens a page with everything CanAwesome does and its keys. Press **Learn** and the new key; a key that did something else moves over, and the page says which. Export your keys to a file to share them, import someone else's, or reset. The F1 list always shows the keys in use. Agents get `actions.list`, `action.run`, `controls.profile`, `controls.bind` and `controls.simulate`, so a script can play, step, split at the playhead or open a dialog as a key would.
- The Record tab's count down can be 1 to 10 seconds, and a toggle at the Record strip's top right folds the rest of the window away.
- More ways to make an animation: GIF export now has a colour count (2 to 256), a palette per frame, one for the whole GIF or grays, five kinds of dithering, how many times it plays, frame rates from 5 to 50 fps and sizes from 320 px to full size. Pixels that did not change are left out, so each frame stores only what moved, with a threshold for what counts as a change, and frames that change nothing are merged. **Estimate** works out the file size before you export. Animated PNG and animated WebP join GIF in the Export dialog, and every export's message says how big the file came out. Agents get `animated` and `animation` on `export.start`.
- **When I stop** on the Record tab is a choice: add the recording to the end of the timeline (the default) or the beginning, save it to the Collected Media only, or insert it at the cursor frame.
- A volume slider for each microphone and computer audio on the control deck, from silent to twice as loud (`record.volume` for agents).
- The Record strip shows the screen, microphones, webcams and computer audio about to be recorded, like the control deck: click one to start it off, and while recording to switch it off and on. Count down, instant replay and what the window does while recording sit beside it, with a new **Keep this window open** choice, the default.

- Regions can be anywhere on the desktop: drag on any display, across two or more, or larger than one. Each display records its own part, so nothing outside the main display comes out black.
- A click in the region picker, without a drag, takes the whole display under the pointer.
- Record several webcams at once: the Record tab lists every webcam with a tick box, and each one goes on a track of its own in the file and on the timeline, side by side along the bottom of the picture. A webcam that cannot start (another app has it, or its USB port has no bandwidth left) is left out with a note saying why, and the rest still record; one that stops mid-recording is named too, and the recording goes on. `canawesome-cli capture --webcam` can be given more than once.
- The control deck: pick "Reduce this to a control deck until I stop" on the Record tab and the window gives way to a small one you can drag anywhere, kept out of the recording. It has a button for each source (the screen, named by what it records, each microphone, computer audio and each webcam): one click switches it off, and it records silence or black so every track keeps time, and another switches it on again. Recording, it has Pause and Stop and edit, which opens the recording on the Editor tab. In instant replay it has a clapperboard that saves the last stretch, says how long ago the last save was and what saved it, and shows what can save one (a click, Ctrl+Shift+F9, an agent).
- Pause a recording, from the Record tab or the control deck: the file plays straight through the pause, and markers and the cursor track leave it out. Agents and scripts get `record.pause`, `record.resume` and `record.track` (switch a source off or on).
- `canawesome-cli capture --area x,y,w,h` records a part of the desktop in desktop pixels, across displays if need be; `--list` marks displays that are connected but show nothing.
- Right-click a clip on the timeline for Cut, Copy, Paste, Duplicate, Delete, Ripple delete, Split at playhead, Separate audio, Remove transitions and Properties, each one undo step. Properties shows what the clip is and where it sits, and takes a typed start and length. Right-click empty space on a track to paste there. Ctrl+X cuts the selected clip, and a copied or cut clip still pastes after the original is gone (`clip.get` and `clip.paste` for agents).

### Changed
- The Preview tab is now the Editor tab, and **Remember Preview/Editor Size** in Preferences is now **Remember Editor Size**. The setting keeps its value.
- Each microphone and computer audio button on the Record strip has a live level meter and a volume slider inside it, at its right: green, amber from -12 dB, red from -3 dB; the slider runs from silent to twice as loud, with a mark at as captured, and a double-click sets it back. The screen and webcam buttons say in red how many frames were dropped, once any are.
- The Record strip's volume sliders work before recording (the volume to start at) and while a source is off, and a click or drag on one never switches its button. The mouse wheel over a microphone or computer audio button moves its volume, a middle-click sets it back to as captured, and taking it all the way down switches the source off; nothing else switches it on. The gain shows in dB beside the icon while it changes, and fades out.
- Stopping an instant replay that saved nothing keeps its last stretch as a replay, puts it on the timeline and opens it on the Editor tab, instead of losing the whole run.
- In Instant Replay Mode the Record strip says so in blue, the Record button says **Start**, and the clapperboard, **Save Replay to Timeline**, sits beside it. Each press places the last stretch as **Save Replay will** says; recording goes on and the tab stays.
- **Delay next** beside the replay length (5 seconds to start with) sets the least time between saved replays; the clapperboard is dimmed with the seconds left over it meanwhile, on the strip and the control deck. `record.save-replay` refuses until then.
- Control deck and Record strip buttons say "Mic" for "Microphone", cut long names in the middle so both ends show, and mark a webcam's own microphone with a small camera.
- The Record tab puts Screen Capture and Recording on the left and Peripherals on the right, so it fits a 1920 × 1080 screen with less empty space; the main window never opens bigger than its screen.

- The region picker covers every active display at once, labels each one, and shows its hint on the display chosen in the Display box. After a pick, the Display box moves to the display holding most of the region.
- The Display box lists only displays that show something: one still connected but switched off, in standby or mid-unplug is left out.
- The Record tab is in sections: Screen Capture at the top, then Peripherals, with microphones and webcams side by side and one Refresh button for both at the right end of its heading. "Minimize this window until I stop" is now one of two choices, with the control deck; pick either, or click the one picked to have neither.

### Fixed
- Closing CanAwesome closes everything it shows and ends it. The outline round a chosen window, the dimmer round a region and the control deck used to stay, and kept it running with no window. A recording still going is finished and saved, as before.
- GIFs on the timeline have the right colors in their thumbnails.
- The cursor in a window recording sat a few pixels off across (up and down was right): the window's invisible resize borders were recorded with it. They are cut away now, so the picture and the cursor line up.
- MP4 export and recording work on a PC without a hardware video encoder (a virtual machine, a remote desktop, an older or basic graphics card): CanAwesome encodes in software instead, with Windows' own H.264 encoder or OpenH264. It is slower than a graphics card's encoder, and a recording at a high frame rate may drop frames, but nothing refuses. The export message names the encoder, marked "(software)". HEVC still needs a hardware encoder or Windows' HEVC Video Extensions.
- On a PC whose graphics have no hardware video encoder (such as a virtual machine), recording now reports that instead of failing with an unknown error.
- The region picker opened on the main display whichever display was chosen.
- A region picked on one display while another was chosen recorded the pointer over a black picture.
- The cursor track of a region recording on a display other than the main one was drawn offset by that display's position.

## [0.1.0] - 2026-12-09

The first public release, for Windows 10 and 11 (x64).

### Known issues

- The Windows files are not signed yet, so SmartScreen may warn on first start. Check downloads against `SHA256SUMS-windows.txt`.
- The Linux `.deb` and `.tar.gz` are a preview: they are built and unit-tested, but recording has not been tried on a real Linux desktop yet. That comes with 0.2.
- 120 fps recording is offered but not yet verified on 120 Hz hardware; that check also comes with 0.2.
- Templates expect 16:9 clips; others are cropped to fit.
- Dropping from the sidebar can land a little off from where the item was let go (by up to about 65 pixels on a 3D model), and the drop line can show slightly off just after a track was added.
- After recovering from a crash, History lists the recovered changes one command at a time, timed at the recovery.

### Source code

CanAwesome is GPL-3.0-or-later; its source is at https://github.com/h3rb/CanAwesome under the tag of this release. Qt and FFmpeg ship as replaceable LGPL-3.0 libraries; where to get their source is in `THIRD_PARTY_NOTICES.md`, also shown under About.

### Added

- While the Record tab is open, a chosen region shows with everything outside it dimmed, and a chosen window has a line round it, each with a toggle. Neither shows in recordings.
- A sidebar with Media (recordings and staged files: video, pictures, sound, .srt, fonts, 3D models) and Modifiers, folding to icons. Drag from it to the timeline (a line shows where a new track goes) or the picture (tried live while held); back over the sidebar, letting go does nothing.
- A composite divider on the timeline: filters and fades under it act on the whole finished picture.
- Over 80 transitions, from dissolves, wipes and irises to cult classics, and your own as .json files with shader code.
- Entrances and exits for a clip's picture, flat or in 3D: drop in and out, slide through, drift in, paper fall, paper pile, roll in and out, fold and unfold.
- Decolor filter, with a VHS setting.
- Templates: webcam overlays, several webcams, split screens, picture in picture, 1960s and 1970s comic panels and a quad film split, with places you drag on the picture, a background colour or picture, and a gap.
- Spinning 3D models (.obj) on the picture, with tilt, size, colour and a move from one spot to another.
- Pictures, callouts and other objects on the canvas can be clicked, moved, stretched, warped, cropped (Alt) and rotated with handles, for one keyframe or the whole clip.
- The undo history is saved with the project, and Ctrl+H shows it.
- Transcribe only the selected clip or the marked part, and mark a clip to be ignored by transcription.
- Change the pointer's and the click rings' colour, or use your own picture (PNG or animated GIF) for either.
- Write your own filters as ShaderToy-style GLSL shaders, with a live code editor that colours the code, presets, and a plugins folder to share them; a line such as // p1: Wave count names a setting.
- Picture heightmap filter: bends the picture like textured glass, with a glare.
- Depth of field from a depth map, with depth maps (or, for moving shots, depth videos) made on your computer from the video.
- Face effects that follow up to eight faces: face blur, eye replacement or googly eyes, big eyes and lip colour.
- A filter's picture can be a video (MP4, MOV, MKV, WebM, AVI), which plays along with the filter clip.
- Key callouts: the keyboard shortcuts pressed while recording (Ctrl, Alt or Windows with a key, F-keys, Esc; never typing) shown as key caps.
- Voice clarity on any sound clip: rumble out, boominess down, consonants forward.
- Media list (Media…): every file in the project, how many clips use it, add one at the playhead again, remove the unused ones.
- Bring an export's sound to a loudness target (-14 LUFS for YouTube and the like).
- Cut filler words ("um", "uh" and others you choose) found in the captions, in one step.
- Sped-up and slowed-down sound keeps its pitch (it can still go up and down like a tape).
- Plain MP4 exports carry the markers as chapters.
- Loop playback of the marked part or the whole timeline (L).
- Turn timeline snapping off and on.
- Insert time at the playhead, and cut the marked range from every track (Ctrl+Shift+X).
- Cursor spotlight: dim everything but a circle round the pointer.
- Mirror a clip's picture or turn it upside down.
- Brightness, contrast and saturation per clip.
- Choose the codec (H.264 or HEVC) and quality of an export.
- Remove a green screen behind a webcam.
- Click sounds at a recording's mouse clicks.
- Delete and reorder tracks.
- Snap clip moves and trims to markers.
- Normalize a clip's volume.
- Export progress on the taskbar button.
- Jump between edits and nudge clips from the keyboard.
- A border round a clip's picture.
- Freeze frames.
- Close the gaps between a track's clips.
- Export the sound only, as a WAV file.
- Caption style: small, medium or large text, at the top or bottom, on a dark box or over a shadow, white or yellow (Captions… → Caption style).
- A clip's picture can be rounded or a circle: put a webcam on a second track and set it to Circle for a webcam bubble.
- Title cards and lower thirds (a name and a line under it), from the Annotate menu.
- Duck: a sound clip marked Duck turns down by itself while other sound is heard, for music under a voice-over.
- Crop a video clip's edges; what is left stays where it was.
- Cursor highlight: a soft yellow disc behind the recorded pointer.
- Separate audio: move a video clip's sound onto its own audio track.
- Export only part of the timeline: mark it with I and O, then tick Part in the Export dialog.
- Cut pauses: find the silences in a clip's speech and cut them out of the whole timeline in one step.
- Clip speed, from 25% to 1600%.
- Timeline markers (Ctrl+M, Ctrl+Left and Ctrl+Right), and copy them as YouTube chapters.
- Ripple delete (Shift+Delete): delete a clip and close the gap it leaves.
- Pictures (PNG, JPEG, BMP, WebP, TIFF) on the timeline, 5 s long to start with.
- Hide, mute and rename tracks.
- Duplicate, copy and paste clips.
- Export an animated GIF (no sound; small, medium or large, 10 to 20 fps), and save the frame at the playhead as a PNG or JPEG.
- An app icon for the program, its window, the portable launcher and the installer.
- The window opens where it was last time, maximized or not.
- The editor asks whether to save changes before New, Open or closing the window, instead of dropping them.
- A keyboard shortcuts list: press F1 or click Shortcuts. New shortcuts: Ctrl+N (new project), Ctrl+Shift+S (save as), Ctrl+I (add media), Ctrl+E (export), and Home and End (jump to the start or the end).
- An empty editor offers Record, Add media, Open project and your recent projects, and takes video files dropped on it.
- Ease for keyframes: smooth, steady or hold.
- Drag the picture in the preview to move a video clip; it sets a keyframe at the playhead.
- Export options (shape, frame rate, motion blur, captions) in one Export dialog.
- The Record tab remembers frame rate, sources, microphones, webcam and format, warns when the frame rate is above the display's refresh rate, and has a Browse button for the save folder.
- Motion presets: a slow zoom or pan over a whole clip in one click.
- Animate a video clip with keyframes: position, size, opacity and rotation.
- Motion blur in exports, as a camera shutter would show it.
- Cut single words out of the video by selecting them in a caption.
- Remove steady background noise (fans, hum, hiss) from a clip's sound.
- After a crash, the next start offers the crash report.
- Add your own plugins: install a plugin folder and add its clips to the timeline.
- Blur: pixelate the picture under a rectangle.
- Edit by transcript: cut a stretch out of the whole timeline from its captions.
- A look for the whole video: the picture on a background, with rounded corners and a shadow.
- An About dialog with the version and every license the app ships.
- Export vertical (9:16) and square videos, and at 120 fps.
- Step numbers, highlights and arrows.
- Transitions into and out of clips: dissolve, fade through black, slide, push and zoom.
- Add music and voice-over files; sound plays on past the last video.
- The preview plays the timeline's sound.
- Captions: add caption clips, open and save SubRip (.srt) files, and export captions as .srt, burned in, both or neither.
- Transcribe speech into captions on your computer (whisper.cpp); the speech model downloads from inside the app.
- The recorded cursor is drawn smoothly, with rings on clicks.
- Zoom clips, with panning between touching zooms, and auto zoom from a recording's clicks.
- Clip volume and fades, and waveforms on the timeline's sound clips.
- A Locate banner finds media that moved; projects save media paths relative to the project file too.
- Callouts: add them on the timeline and drag them on the preview.
- Timeline zoom, scrolling and a time ruler.
- Export the timeline to MP4 on the GPU, with the sound mixed in.
- AI agents can drive the editor: a local JSON-RPC socket, `canawesome-cli call`, and `canawesome-cli mcp` as an MCP server. Off until you turn it on.
- Autosave: after a crash, the next start offers to recover unsaved changes.
- New recordings land on the timeline.
- Edit on a timeline: select, delete, trim, split, move clips between tracks, with snapping and undo. Save and open projects.
- Portable Windows build: unzip `CanAwesome-<version>-windows-x64-portable.zip` anywhere and run `CanAwesome.exe`. Nothing is installed; settings stay in the folder's `data` subfolder, so it runs from a USB stick.
- A notification-area icon that turns red while recording; its menu starts and stops recording.
- Record counts down 3, 2, 1 first, and can minimize the window until you stop. Both are options on the Record tab.
- Ctrl+Shift+R starts and stops recording from any application (Windows).
- Record part of the screen: choose Region on the Record tab and drag a rectangle over the display.
- A Record tab in the app: pick a display or window, frame rate, microphones, computer audio and a webcam, then Record and Stop. Each source gets its own track. If the app stops mid-recording, the next start offers to repair the file.
- Webcam recording on Windows: `canawesome-cli capture --webcam NAME` records a camera on its own video track beside the screen and microphones, in step with them. `--list` shows the cameras.
- Recordings survive a crash: if the recorder is killed or the computer stops, the file keeps everything but the last second and plays. `canawesome-cli repair FILE` restores its length and seek index. MP4 recordings no longer become unreadable when cut off.
- JavaScript plugins that draw animated shapes and text over the video, run in a sandbox with no access to files or the network. The first is a Callout; `canawesome --callouts 50` draws fifty over the preview.
- Timeline preview in the app: open up to four video files (`canawesome a.mkv b.mkv ...`) to play them as layered tracks at full frame rate, step frame by frame, and scrub. `canawesome --bench` measures playback and scrubbing.
- Project scaffold: CMake presets for Windows (MSVC) and Linux (GCC, Clang), empty Qt Quick window, `canawesome-cli --version`.
- `canawesome-cli capture` on Linux (Wayland): screen through the desktop's screen-cast portal and PipeWire, microphones and system audio from PipeWire, encoded with VA-API, NVENC or a software fallback.
- `canawesome-cli capture` records microphones (`--mic`) and system audio (`--system-audio`) on separate tracks in the same file as the screen, kept in sync with the video over long recordings.

### Changed

- The app is now called CanAwesome (it was AwesomeCam, and CamAwesome before that). Projects are saved as `.canawesome`; `.awesomecam` and `.camawesome` projects still open.
- Exports are about six times faster.
- Edits in long projects are about four times faster, and jumping around recordings with few keyframes is quicker.
- Callouts, step numbers, highlights, arrows and plugin clips fade out over their last 0.3 s instead of vanishing.
- Data lives in `%APPDATA%\CanAwesome` instead of `%APPDATA%\AwesomeCam`, `%APPDATA%\CamAwesome` or `%APPDATA%\Entergalactic LC\CamAwesome`; settings, autosaves, plugins and speech models move over on the first start.
- Callouts and annotations added at a paused playhead show right away.
- The window title marks unsaved changes in a project that was never saved ("Untitled *").
- The Windows package no longer carries DLLs the app doesn't use (FFmpeg's avdevice and avfilter, Direct3D shader compilers, software OpenGL); it is about 77 MB smaller.
- The export mix is limited instead of clipped when it gets too loud.
- Recordings carry a keyframe every second instead of every two, so the editor can show any frame of them quickly.

### Fixed

- Choose region opens on the display picked, not always the first one.
- The preview showed black from the ninth video clip on.
- Playback no longer skips a frame when a filter you wrote first comes on screen.
- Dragging just off the frame, or around a rotated picture, no longer catches presses meant for what is underneath.
- Footage that is not 16:9 (region and window recordings, phone videos, 4:3 webcams, photos) keeps its shape instead of being stretched, and its recorded cursor stays on it.
