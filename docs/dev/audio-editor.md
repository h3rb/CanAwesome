# Audio editor

The pop-out waveform editor (user guide: [../user/audio-editor.md](../user/audio-editor.md)). Its engine is in `src/media`, Qt-free and unit-tested; the app holds the window and the devices.

## Code

| Path | What |
|---|---|
| `src/media/include/canawesome/media/SoundBuffer.hpp` | Interleaved float sound in memory, channel conversion, the windowed-sinc resampler (offline and streaming) |
| `src/media/include/canawesome/media/SoundDocument.hpp` | The sound being edited: every edit is one span replaced by other frames; undo keeps what was taken out. Live recording, crossfaded cuts, a 256-frame peak summary for drawing |
| `src/media/include/canawesome/media/SoundFx.hpp` | The effect and generator registry, with each one's parameters |
| `src/media/include/canawesome/media/BeatDetect.hpp` | Onsets (spectral flux), tempo (autocorrelation), beats (dynamic programming) |
| `src/media/include/canawesome/media/SoundFile.hpp` | WAV read and written directly; every other format through FFmpeg |
| `src/app/AudioEditor.*` | The window's model: cursor, selection, clipboard, playback, recording, saving |
| `src/app/WaveformView.*` | The waveform, ruler, beats, selection and playhead, drawn with QPainter |
| `src/app/qml/AudioEditorWindow.qml`, `AudioEffectsPanel.qml` | The window |
| `src/app/AudioTest.*` | `canawesome --audio-test <folder>` |

## How it works

- **One sound in memory**, 32-bit float at its own rate (mono or stereo). A ten-minute stereo sound at 48 kHz is 230 MB; undo history is capped at about 1 GB of samples and drops its oldest steps first.
- **Edits are replacements.** Cut, paste, effects, generators and recording each replace frames `[from, to)` with others, so one undo record (what was removed, how much went in) covers them all. Format changes keep the whole old sound.
- **Splices crossfade.** A cut blends the two sides over 5 ms, centred on the join, and the sound still gets exactly the cut's length shorter, so beat-aligned edits stay aligned.
- **Playback** pulls from the sound on `media::AudioOutput`'s thread. Every edit stops playback first, so that thread never reads a sound that is changing. No backend outside Windows yet.
- **Recording from several sources.** Each device's packets queue on its capture thread. Every 40 ms the UI thread resamples each source to the sound's rate, applies its level and pan, and mixes it into the take at the place its capture timestamp gives, all against the first packet's time. A source that goes quiet (computer sound while nothing plays) keeps its place from its timestamps. The take is handed to the sound 150 ms behind the newest data, so a source that is a packet late still lands, and all of it on stop.
- **Beats** move with edits: a cut or insert shifts the beats after it, and beats inside a span that changed length go.
- **Saving to the media** writes into `<Record tab folder>/Audio` and calls `ProjectController::stageFiles`. A file opened from elsewhere is never overwritten.

## Effects

Each effect is an `FxInfo` (id, name, group, parameters with ranges, units and choices) and a function from the selected frames to their replacement. The window builds its controls from the parameters, so a new effect needs no QML. `SoundFx::add` registers one at run time; that is the hook for effect plugins. The JavaScript plugin runtime (`plugins.md`) draws shapes only for now; an audio plugin kind would call `SoundFx::add` with a function that runs the plugin over the samples.

On the timeline a clip keeps its effects in `core::Clip::soundFx` (`[{id, params, off}]`, set with `clip.set-sound-fx` and `clip.add-sound-fx`). `AudioMixer` renders a clip that has effects whole when the clip is first heard: it reads the clip the usual way (noise removal, clarity, speed), runs the chain with `SoundFx::run`, cuts any tail to the clip's length, and plays from that buffer, adding volume and fades afterwards. Renders are kept in a process-wide cache (`AudioMixer::kRenderCacheBytes`, 768 MB, most recently used first), keyed by the file, its size and change time, the part played, the reading settings and the chain. Volume and fades are not part of the key, so the loudness pass of an export, the export itself and the preview share one render. `seek()` renders clips with effects that start within the next minute, so playback does not stop for them. Modifiers lists `ProjectController::soundEffects` (`AudioEditor::effectList(true)`: no generators, nothing that changes the length); `PaletteDrag` needs `clip:sound`, and `SoundFxEditor.qml` edits the chain of the selected clip.

Sources the effects follow:

- Filters: Robert Bristow-Johnson, *Audio EQ Cookbook*. Butterworth sections for the steeper low- and high-passes.
- Reverb: a Schroeder-Moorer reverb (8 damped combs, 4 all-passes a side) with the comb and all-pass lengths of Jezar's public-domain Freeverb, scaled to the rate.
- Change tempo and pitch: WSOLA, 40 ms Hann windows at half-window hops, each placed within 15 ms where it best continues the last (coarse then fine search).
- Pink noise: Paul Kellett's filter.
- Loudness normalize: `LoudnessMeter` (BS.1770) then `Limiter`. Noise reduction: `Denoiser`, with the profile from the quietest tenth of the selection.

## Formats

| Format | Encoder | In the pinned BtbN LGPL build (n9.1, checked 2026-12-15) |
|---|---|---|
| WAV 16/24/32f | our own (`SoundFileWav.cpp`), 16-bit with TPDF dither | always |
| FLAC | `flac` | yes |
| M4A (AAC) | `aac` (FFmpeg's own) | yes |
| M4A (Apple Lossless) | `alac` | yes |
| AIFF | `pcm_s16be`, `pcm_s24be` | yes |
| Opus | `libopus`, else FFmpeg's own `opus` | yes |
| Ogg Vorbis | `libvorbis`, else FFmpeg's own `vorbis` | yes |
| MP3 | `libmp3lame` | yes |

`soundFormats()` asks FFmpeg which encoders it has, and the Save dialog greys out the rest, so a build without LAME still runs and says why MP3 is missing. Builds without FFmpeg read and write WAV only.

## Tests

```bash
ctest --preset linux-gcc-debug -R "sound"
canawesome --audio-test /tmp/audio-shots
```

`SoundEditTest.cpp` covers edits and undo, the resampler, every effect on mono and stereo, beat detection on click tracks and WAV files. `SoundFileFfmpegTest.cpp` writes and reads back every format the FFmpeg build has. `--audio-test` drives the window: a click track, beats, a cut and undo, effects, zoom, saving to the media and slicing. Recording and playback need devices and are not covered in CI.
