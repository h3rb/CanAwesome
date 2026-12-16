# Audio editor

The audio editor records and edits one sound at a time on a waveform, in a window of its own. Open it with **Audio editor** at the top of the main window or **Open Sound Editor…** under **Add files…** in the Media palette, or right-click a sound or video in the Media palette and choose **Edit in the audio editor**. The original file is never changed: what you save is a new file.

## Record

1. Open the **Sources** tab, the first on the right, and tick one or more sources. They are grouped: speakers and mixes (what the computer plays), other inputs (line in, digital, virtual cables), microphones, then webcams.
2. Set each source's **Level**, and on a stereo sound its **Pan**. Two microphones panned left and right make a stereo pair.
3. Choose **Insert at the cursor**, which pushes what follows later, or **Record over**, which writes over what is there from the cursor (or the selection) onward.
4. Press **R** or the red button. Every ticked source records at once into one take, in time with the others, and the waveform grows as you record. Press **R** again to stop. The whole take is one undo step.

A new sound is stereo at 48 kHz. **New** (Ctrl+N) offers mono and other rates, and the gear menu converts the sound you have.

## Select and edit

- Click to place the cursor; drag to select; Shift+click stretches the selection.
- **Ctrl+wheel** zooms at the pointer, as far in as single samples. The wheel scrolls. **Alt+wheel** makes the waveform taller, for quiet sound. The strip above the waveform shows the whole sound: drag in it to move the view.
- Cut, copy, paste and delete work as everywhere (Ctrl+X, Ctrl+C, Ctrl+V, Delete). **Mix paste** (Ctrl+Shift+V) lays the clipboard over the sound at the cursor instead of pushing it later. **Crop** (Ctrl+T) keeps only the selection, **Silence** (Ctrl+L) quiets it, and **Duplicate** (Ctrl+D) repeats it right after itself, for loops.
- Deleting joins the two sides with a 5 ms crossfade so the splice does not click. The gear menu turns that off.
- Ctrl+Z undoes and Ctrl+Y redoes, as far back as the sound was opened.

## Effects

The **Effects** tab lists every effect by group. Pick one, set it, press **Preview** to hear up to 15 seconds of the selection through it, then **Apply**. With nothing selected an effect works on the whole sound. Double-click an effect to apply it as it is set.

| Group | Effects |
|---|---|
| Volume | Amplify, Normalize, Loudness normalize (EBU R128), Fade in, Fade out, Compressor, Limiter, Noise gate, Invert |
| Time and pitch | Reverse, Change speed, Change tempo (keeps the pitch), Change pitch (keeps the length), Shorten silences |
| Delay and space | Echo, Delay (tempo sync, ping-pong, tone), Reverb |
| Modulation | Chorus, Flanger, Vibrato, Phaser, Tremolo, Auto-pan, Wah-wah |
| EQ and filters | Low-pass, High-pass, Band-pass, Notch, Hum removal, Parametric EQ band, Bass and treble, 10-band EQ, Telephone |
| Character | Overdrive, Bitcrusher, Robot voice |
| Stereo | Stereo width, Pan, Swap left and right, Make mono |
| Repair | Noise reduction, Remove DC offset, Soft clip |
| Generate | Silence, Tone, Chirp, Noise (white, pink, brown), Click track |

Echo, Delay and Reverb can **Let it ring**, which makes the sound longer by its tail. Generators go in at the cursor, or replace the selection with sound as long as the selection.

## Effects on timeline clips

The same effects work on clips in the timeline, without opening the audio editor. In **Modifiers**, the **Sound** sections list them by group. Drag one onto a clip with sound, either an audio clip or a video clip that has sound, or double-click one to add it to the selected clip. Generators and effects that change the length (speed, tempo, shorten silences) are not in the list, because a timeline clip keeps its length.

With the clip selected, **Effects…** under the timeline, next to the volume, opens the clip's effects. You can change their settings, turn one off without losing its settings, change their order, or remove them. Every change is one undo step. The effects run in order on the clip's whole sound, after noise removal, voice clarity and speed and before its volume and fades, both in the preview and in exports. When an effect such as reverb or echo has a tail, the tail stops at the end of the clip. After a change, a long clip takes a moment to render the first time it plays.

## Beats

The **Beats** tab finds the tempo and every beat, in the selection or the whole sound. Beats show as amber lines.

- Double-click the waveform to select one beat, or a bar with **Double-click selects a bar of**.
- **Snap the cursor and selection to beats** makes clicks and drags land on the nearest beat.
- **Delay in time with the beat** opens the Delay effect set to the tempo.
- **Slice at beats into project media** saves one file per beat, for loops and one-shots in a game.

When no steady beat is found, the hits (drums, claps, plucks) are still marked on the ruler.

## Save

- **Add to the project's media** (Ctrl+S) saves a new file next to your recordings, in an `Audio` folder, and adds it to the Media palette, ready to drag to the timeline.
- **Save** (Ctrl+Shift+S) picks the format and its quality first, then the project's media or any file. **Only the selection** saves just that part.

Formats: WAV (16-bit, 24-bit, 32-bit float), FLAC, MP3, Ogg Vorbis, Opus, M4A (AAC), M4A (Apple Lossless) and AIFF. The editor opens these and the sound of any video CanAwesome reads.

## Keys

| Key | Does |
|---|---|
| Space | Play the selection, or from the cursor; again to stop |
| R | Record; again to stop |
| L | Loop the selection while playing |
| B | Find beats |
| Home, End | Cursor to the start or the end |
| Ctrl+=, Ctrl+- | Zoom in, out |
| Ctrl+F | Show it all |
| Ctrl+E | Zoom to the selection |
| Escape | Stop, or select nothing |

Playback is Windows only for now; on Linux the editor records, edits and saves.
