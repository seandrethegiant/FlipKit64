# FlipKit64

**A free 64-pad drum sampler, slicer and step sequencer (VST3 + standalone, Windows).**
By seandrethegiant · Version 0.9.18 beta

FlipKit64 is a pad instrument in the spirit of classic sampling drum machines: drop your samples onto an 8×8 grid of pads, chop loops and records into slices, shape each pad, and sequence it all in sync with your DAW. It works with any MIDI pad controller or keyboard, and the grid follows the common 64-pad "drum rack" note layout (notes 36–99) used by 8×8 pad controllers such as the Synido TempoPAD.

FlipKit64 is free. If it's useful to you, you can support it on [Ko-fi](https://ko-fi.com/seandrethegiant).

Source code and downloads: https://github.com/seandrethegiant/FlipKit64

> **Beta:** it has been tested by its author in UA LUNA on Windows. Please report anything odd.

## Features

**Pads**
- 64 pads; drag samples from the built-in browser or Windows Explorer onto a pad
- **Fill many pads at once**: drop several samples or a whole folder on a pad and they fill the pads from there, or right-click a folder in the browser and choose **Load folder as kit**. **Sort by sound type** puts kicks, snares, hats and percussion each on their own row (bass and keys on the right half). Ctrl+Z on the Pads tab puts the pads back. Shift+drop adds layers instead.
- Several samples per pad: round-robin, velocity layers or random
- Per pad: level, pan, tune/fine, start/end, low-pass filter with resonance, reverse, mono, choke groups (1–8)
- **Time stretch** per pad: turn on **Stretch** to change a sample's length without changing its pitch. **Length** plays it x0.25 to x4 as long; **Sync** plays it at the project's tempo (set the pad's **Sample BPM**; it multiplies with Length). With Stretch on, Tune and Keys notes change the pitch only, not the length. Up to 16 stretched sounds play at once; more than that play the normal way.
- **Split stems** (Windows): **Split stems...** in the Sampler (or **Split into stems...** in the browser's player) separates a song or loop into **drums, bass, other and vocals** with Meta's HTDemucs model, running on your own computer (a few minutes per song). The first time, it downloads the model (about 91 MB) once. The stems are saved as WAVs in `Recordings\Edits\<name> stems` and open straight into the Sampler for chopping.
- **Stop sounds** buttons on the Sampler and Sequencer too (or press Esc)
- **Envelope** (attack, decay, sustain, release) you shape by dragging: the attack peak, the decay-to-sustain point and the release end, plus a diamond on each part to bend its curve. Drawn over the pad's waveform; **Pluck / Keys / Swell** presets, **Hear it** (plays the pad and lets go so you hear the release, with a dot following along), **Reset**, double-click a point to put it back. The release plays when a Hold pad is let go, a Toggle pad is stopped or a Keys note ends; one-shots play out. Kits from earlier versions sound the same.
- **Play mode** per pad: **One-shot** (plays to the end, for drum hits), **Hold** (plays only while you hold the pad; one step long from the sequencer) **Toggle** (one press starts it, the next stops it, for long loops and records) or **Scratch** (see below)
- **Decks** (the DECKS tab): two whole tracks side by side like a pair of turntables and a mixer, for mashups. Each deck spins up on Play and brakes on Stop, and its platter (or its close-up waveform) scratches it. **Sync** plays it at the master tempo (LUNA's, or FlipKit64's own) with its beats locked in time; **Keylock** keeps the key while the tempo changes, and **-/+** shifts the key to fit the other track. **TAP** along with a playing track sets its tempo and where its beats fall (for tracks the auto-detection gets wrong); x2 and /2 fix half or double tempos. **CUE** sets a cue point while stopped and goes back to it while playing. **Beat grids**: each track's grid (the lines on the close-up waveform, numbered by bar, with a Bar.Beat counter) is worked out when it loads; the GRID row fixes it: **Beat 1** makes the line at the playhead the start of a bar (Shift: exactly at the playhead), **< >** slides the grid 5 ms (Shift: 1 ms) until the lines sit on the kicks, **- +** squeezes or widens it by 0.01 BPM (Shift: 0.1) for a grid that drifts, keeping the lines at the playhead in place, **Auto** throws the grid away and works the tempo and beats out from the audio again (for a grid that was tapped or nudged wrong), and **Lock** stops further changes. Fixed grids are remembered with the track. **Stems**: **Split stems** on a deck separates its track into drums, bass, vocals, other, guitar and piano (Windows; a few minutes, then remembered, so the stems come back whenever the track is loaded), and the deck then plays the six stems instead of the track. The STEMS buttons mute and unmute each one instantly, in time, with keylock on or off. On the Decks tab the TempoPAD's top three rows drive the decks, left half deck A, right half deck B: row 1 drums / bass / vocals / other, row 2 guitar / piano / **instrumental** (everything but the vocals) / **acapella** (only the vocals), row 3 play / cue / sync, **TAP** (taps the tempo of the deck you last clicked, or the master tempo) and **Pad mixer**; the pads light in each stem's colour (dim when muted), and the rows below still play your pads. **Pad mixer** (that pad, or the Pad mixer button on screen) turns the whole TempoPAD into a mixer: each column is a fader, deck A's volume, filter, vocals and music (the other stems), then deck B's; press a pad to send the fader there (it glides), and the lowest pad again turns it off. The filter columns light out from the middle (off): up high-passes, down low-passes. The bottom row is the crossfader (A on the left, B on the right), and its last pad goes back to the deck controls. The vocals and music faders let you blend an acapella in and out, rather than only mute it. Synced decks line up their bars (downbeat on downbeat) when they start or when beat 1 changes, and stay on the beat after a jump or a scratch; **<< 4 >>** jumps by 1-32 beats. **Quantize** puts cues and clicks on the waveform on the beat. **Hot cues**: 8 per deck (the numbered buttons under the stems): click an empty one to set it at the playhead (on the beat with Quantize), click a set one to jump there and play, right-click to clear it; they show on the waveforms in their colours and are remembered with the track. **Loops**: 1, 2, 4 or 8 beats from the playhead, on the beat (shaded on the waveforms); another size changes the length from the same start, the same size again carries on out of the loop. On the TempoPAD, rows 4-5 are each deck's 8 hot cues (lit in their colours once set) and row 6 its loops; rows 7-8 still play the pads. The mixer has a volume and a DJ filter per deck, the master tempo (with its own TAP), and a crossfader with a Smooth or sharp Scratch curve. Clicking a deck gives it the learned scratch controls (knob, strip, jog wheel, Cut). Each deck can also have **its own** controls (**Controller...** > Deck A only / Deck B only): a DJ controller's left jog always scratches deck A and the right one deck B, or two keyboard knobs search one deck each. For a DJ controller's jog wheel, **Controller...** can also learn its **touch sensor** (the record is held exactly while you touch the jog and spins again the moment you let go) and **match one turn** (turn the jog once and FlipKit64 counts its steps, so one turn of your jog is one turn of the record). Without a touch sensor, you can choose how soon a jog that stops moving counts as let go. **Several monitors**: any tab can open in **its own window** (the button next to the tabs, or right-click a tab): the Decks full screen on one monitor, the Pads on another, the Sequencer on a third, all live at once. Closing a window brings the tab back; windows that were open come back with FlipKit64, where they were (on the main screen if that monitor is gone). F11 makes a window full screen, and on a big window the decks' waveforms grow with it. The TempoPAD follows the window you used last. **Song sections**: once a track's stems are split, FlipKit64 finds its **intro, verses, choruses, bridge and outro** with a built-in AI model (All-In-One, running on your computer; under a minute, then remembered with the track). They show as coloured, named bands along both waveforms, and the deck says where you are ("[Chorus 2, 6 bars left]"). Click a band on the overview to go to that section, Ctrl + mouse wheel moves a section at a time, and **Controller...** teaches a **section knob**. While playing, a section jump lands at the same place in the bar, so a synced deck stays in time. **Searching through a song**: **Controller...** (in the mixer) also teaches a **search knob**, an endless knob such as a MiniLab encoder, or an ordinary knob, that moves the deck you last clicked a bar per click, forwards or back, staying in time when it's synced. The mouse wheel over a waveform moves a beat per notch (a bar with Shift), and clicking the overview jumps straight to a spot. Load tracks with Load..., by dragging from the samples list, or from the **track finder**: pick a folder and FlipKit64 works out every song's tempo and key (shown as Camelot numbers, e.g. 8A = A minor) and remembers them; sort by tempo or key, search, and turn on **Fits A / Fits B** to see only tracks within mixing range of a deck (tempo within 6 %, counting half / double time, and a key that fits: the same, its relative major / minor, or one step round the wheel). **Mashups** (the button next to Folder...): instead of the track list, the finder shows the **best pairs** in your folder for a mashup, best first: a match score, the two tempos with how much B is sped up or slowed down (counting half / double time, up to 8 %), and the two keys on the Camelot wheel (the same key, its relative major / minor, or one step round the wheel, moving B by up to 2 semitones if that's what it takes). Type in the search box to see only pairs with one song (it becomes track A). **Try it** (or double-click a pair) puts A on deck A and B on deck B, both synced with keylock at A's own tempo, moves B's key to fit and mutes B's vocals (as soon as B's stems are split), so pressing Play on both is the mashup: A's vocals over B's music. Decks are saved with the project.
- **Scratch**: set a pad's Play mode to Scratch and it becomes a record on a turntable. Hitting the pad plays it from the start (the cue); on the Pads tab the envelope turns into a **turntable** you drag round to scratch, forwards and backwards at any speed, and the record stops under your hand like real vinyl. Let go and it's back up to speed. Hold **CUT** to chop the sound, like pulling the crossfader. **Controller...** teaches a knob, touch strip or pitch bend (or a jog wheel / endless knob) to move the record and a fader, pad or button to Cut, so you can scratch with the platter on a MiniLab strip and cut with a TempoPAD pad. Grab the platter with nothing playing and the record goes on at its cue. Reversed pads scratch from their end.
- **Stop sounds** (or Esc) silences everything still playing; stopping the transport (Stop on screen, on the TempoPAD or in LUNA) fades out pad sounds too
- **Clear all...** clears every pad or starts a new kit (pads, patterns and Keys tracks), and offers to save your kit first
- Click a pad to hear it (lower on the pad = softer)
- **MIDI learn** (any pad controller): right-click a pad and choose **Learn this pad...**, then hit the pad on your controller that should play it, or **Learn this pad and the ones after it, in order...** to teach a whole row or grid in one go. **Back to the TempoPAD layout** undoes it. Your layout is remembered for every project.

**Sampler**
- **Song to kit** (Windows): turn a whole song into a kit in one go. Load the song in the Sampler and press **Song to kit...**: it splits the song into its six stems (or reuses them if you split it before, here or on a deck), finds its tempo, beat grid and sections, and asks which part you want (Intro, Verse 1, Chorus 2...; with the time, bar and length). Each stem's first 8 bars of that part then go on a row of pads, one bar per pad, from the top: **drums, bass, vocals, other, guitar, piano**, and the two bottom rows get **single drum hits** cut from the drum stem, from the lowest (kicks, bottom-left) to the brightest (hats). The bar pads play in sync with your project's tempo (Stretch + Sync, in the song's key), each row is its own choke group so the next bar cuts the last one, like an MPC chop, and bars where a stem is silent are left empty, so a pad's place still tells you which bar it is. The bars are saved as WAVs in `Recordings\Edits\<song> kit`. It replaces the pads; Ctrl+Z on the Pads tab puts them back.
- Chop by transients, equal slices, **beat grid** (1 bar, 1/4, 1/8 or 1/16 at the loop's tempo, found from the file name like "88bpm" or from the audio; type it to change it) or by hand
- Select a slice to **nudge its start and end** (10 ms, snapping to zero crossings so there are no clicks), set its **gain, fade in, fade out** and **reverse**, and **loop it** while you edit. Already-assigned pads follow your changes.
- **Tune** the slices up or down, **Normalize** and **Trim silence** (each saves a copy in `Recordings\Edits`), and **Undo / Redo** for all of it
- **Assign slices to pads** (in order from the selected pad, shown on a little pad map), **Chop to pattern** (puts them on the pads and writes the current pattern playing them in order, in time) or **Send to Keys track** (one slice per key from C3 up, played from the piano roll or the TempoPAD's Key mode)
- Tap chop: play the sample and hit pads to drop markers, or to chop each slice straight onto the pad you hit
- Waveform zoom and scroll; loads samples up to 12 minutes
- Resample FlipKit64's own output (or an audio input, if your DAW provides one); recordings are saved as WAV to `Documents\FlipKit64\Recordings`

**Sequencer**
- 8 patterns, up to 64 steps, 1/4 to 1/32 and triplets
- Per step: velocity, ratchets (2–4 hits per step), **chance** (plays only some of the time), **conditions** (1st of every 2 or 4 loops, only in fills, not in fills) and **timing** (nudge up to half a step early or late). Click a step to select it and set these in the panel on the right, or right-click it.
- **Fill** button: fill-only steps play and not-in-fill steps rest while it's on
- **Capture**: press it after jamming on the pads while the pattern loops, and the last loop of what you played becomes part of the pattern, even with Rec off
- **Roll** (note repeat): hold a pad and it repeats at 1/8, 1/16 or 1/32, in time with the pattern
- **Undo / Redo** for every sequencer change (Ctrl+Z, Ctrl+Shift+Z)
- **Keys tracks**: four melodic tracks next to the drums (Drums / Keys 1 / Bass / Keys 3 / Keys 4 at the top of the Sequencer). Each plays one pad's sound pitched across the keyboard, keeping that pad's tuning, envelope and filter, so a chop or a one-shot becomes an instrument. Set the **Sound** (the pad), the **Root** note the sample plays at, and **Mono** with **Glide** for bass lines and slides.
- **Piano roll** for each Keys track: click to add a note (drag right to make it longer), drag notes to move them, drag their right edge to resize, click a selected note again to remove it; velocity lane underneath; key and scale highlighting with **Snap to scale**; the other Keys tracks show faintly behind
- Each Keys track has its **own length and step size** (drums 1 bar, keys 2 or 4 bars...) and all of it switches with the pattern; a strip under the drum grid shows every Keys track in time with the drums
- **Pads play this track**: while a Keys track is shown, the TempoPAD plays it (Key mode gives you a keyboard layout); arm Rec to record notes with their lengths
- **MIDI out**: send a Keys track to a hardware synth (e.g. an M-Vave FM-1 on USB). Click **MIDI out** on the track row, pick the **device** and a **MIDI channel**; the track's notes (sequenced, auditioned or played from the pads) go straight to the synth, in time. Optional: **Play the pad's sound too**, **Send MIDI clock** (Start / Stop / 24 per beat, so the synth's arp or sequencer follows the tempo) and a **Timing** nudge. Stop sends note-offs for anything still sounding. If the device won't open, switch it off in LUNA's MIDI settings (FlipKit64 talks to it directly).
- Swing, live recording from your pads (quantized), pattern switching at the bar line
- **Song mode**: chain patterns into a whole track in the **Song** tab (next to Drums and the Keys tracks). Each row plays a pattern a number of times (x1 to x16), top to bottom: click a row's pattern number to change it, **-** / **+** (or the mouse wheel) for repeats, **Add pattern 1-8** to add rows, **Duplicate**, **Move up / down** and **Delete** to arrange them. Turn on **Song mode** (in the Song tab or the **Song mode** button by the pattern settings) and the rows play in order; **Loop** starts the song again at the end, or with Loop off the sequencer stops. In LUNA the song follows the timeline (bar 1 is row 1), so you can scrub, jump or loop a section and it always lands in the right place; on its own, Play starts from the selected row (double-click a row's number to play from it). The song is saved with the kit; drums, Keys tracks, live recording and Capture all work in the row that's playing.
- Follows your DAW's transport, or runs on its own

**Look**
- **Themes**: the **Theme** button (top right) switches the window's colours: **Purple Night** (the original), **MPC Classic**, **Midnight Blue**, **Forest**, **Daylight** (light) and **High Contrast**. **Custom colours...** lets you pick each colour (background, panels, text, accents and the pad colours) and shows the changes as you go. Your theme is remembered for every project; the TempoPAD's lights keep their own colours.

**Browser**
- Saved locations for your sample folders and music library ("Add a folder...")
- **Search** (Ctrl+F): finds samples in the location and all its folders by name or folder words ("808 kick"). Click to hear, double-click or Enter to put it on the selected pad, drag to any pad, right-click for "Show in its folder".
- Preview player: click a sample to hear it (click again to replay), or use the player under the browser for long tracks: waveform you can click to jump around, play/pause, stop, loop, and "Chop it" to send it to the Sampler. Space plays/pauses, Esc stops.
- Network locations: browse a PC's shared folders directly ("Add a network location...", on Linux and Chromebook). Samples download once into a local cache, so they play instantly and kits keep working; if the cache is cleared, kits fetch their samples again. On Windows, add a share with "Add a folder..." and a path like `\\PC-NAME\Music`.
- Formats: WAV, AIFF, FLAC, OGG, MP3

**Synido TempoPAD**
FlipKit64 follows the TempoPAD's own mode buttons, so you can build a beat from the controller:
- **Drum** (or Key): play the pads.
- **User**: each pad turns a step on or off for the pad you last hit (top-left pad = step 1, reading across like a page). The Sequencer opens on that pad; switch back to Drum, hit another pad, and come back to program that one.
- **Easy**: the top row of pads picks patterns 1-8 (changing at the end of the bar while playing); the other pads play. In the **TempoPAD...** menu you can make Easy mode's pads all play, or turn steps on and off for a sound picked in the bottom half.
- **Pad lights** (Easy mode): the pads light up in FlipKit64's colours: loaded pads, hits, the current and queued pattern, steps and the playhead. On the Sampler tab they show the slice map (press a pad to hear its slice) and tap-chop progress. While the Sampler records, the pads turn dim red (top row pulsing while it waits for sound), then show a scrolling input level meter with the recording time across the top row. On a Chromebook the lights go through the MIDI bridge.
- **Play / Stop / Record**: work with the TempoPAD's **MMC** button on, and in any mode without it: Stop works out of the box, and **TempoPAD... > Teach Play / Stop / Record** learns whatever a button sends. Play starts FlipKit64's sequencer, Record arms live recording (and starts playing if stopped), Stop stops both.
- **Velocity** (TempoPAD... menu): **As played**, **Lighter touch** (soft hits count louder, good for Key mode) or **Full level** (every hit at full volume).
- Keys tracks played from the pads sound like the pad itself: the same velocity layer, and One-shot pads (chops, drums) play to the end. Set a pad to Hold if you want notes to stop when you let go.
- Turn it off with **TempoPAD modes** in the Sequencer tab. The other buttons (Mood, Octave, Transpose, Velocity, Light) only change the controller's own settings. If your pads play the wrong sounds, Octave or Transpose has probably shifted them.

## Install (Windows)

1. Download and unzip the release.
2. Double-click `Install FlipKit64.bat` (Windows asks for admin permission because plugins go into `C:\Program Files\Common Files\VST3`). Or copy the `FlipKit64.vst3` folder there yourself.
3. Restart your DAW and add FlipKit64 as an instrument.

`FlipKit64.exe` is the standalone version (no DAW needed; choose your audio and MIDI devices under Options).

Windows may warn that the installer/app is from an unknown publisher, because it isn't code-signed. Choose "More info" → "Run anyway" if you trust the download.

## Chromebook (Linux)

FlipKit64 runs on Chromebooks through the Linux development environment (tested on ARM). Turn on Linux in ChromeOS settings, download `chromebook/install-flipkit64-chromebook.sh` from this repository into your Linux files, and run:

```
bash install-flipkit64-chromebook.sh
```

It builds FlipKit64 on the Chromebook (15-30 minutes the first time) and adds it to the launcher. ChromeOS doesn't pass USB MIDI controllers to Linux apps, so the installer also sets up a small relay: when FlipKit64 opens, a "FlipKit64 MIDI bridge" tab opens in Chrome. Allow MIDI there (including "control and reprogram your MIDI devices", which carries the TempoPAD's transport buttons and Easy mode), keep the tab open, and choose "Chromebook MIDI" in FlipKit64's Options > Audio/MIDI Settings.

Already installed? `chromebook/update-flipkit64-bridge.sh` updates just the MIDI bridge without rebuilding. The bridge also has a button tester at `http://localhost:8765/monitor` that shows exactly what each pad and button on your controller sends.

## Quick start

1. In **PADS**, pick a folder in the browser and drag a few drum hits onto pads.
2. Play them from your controller (notes 36–99) or click them.
3. In **SEQUENCER**, click steps to make a beat; press play in your DAW (or the Play button).
4. In **SAMPLER**, load a loop, press **Chop**, select a starting pad and press **Assign slices to pads**.

Kits and patterns are saved with your DAW project. **Save kit / Load kit** saves `.flipkit` files to reuse elsewhere (kits reference your sample files, so keep them where they are).

## Known limitations

- Windows (VST3 and standalone) and Chromebook / Linux (standalone); no Mac version yet.
- No built-in effects yet. With Stretch off, a Keys note pitched up plays faster, so it's shorter (an octave up is half as long); turn Stretch on for that pad to keep the length.
- Sample BPM isn't filled in automatically yet; set it on the pad for Sync to work.
- Search works in folders on your computer, not network locations yet.
- Split stems is Windows only for now (not on Chromebook / Linux).
- M4A/AAC files aren't supported.
- Tracks that are set to receive "All" MIDI inputs may also hear other controllers' knobs and faders; set the track's MIDI input to your pad controller if that happens.

## Building from source

FlipKit64 is built with [JUCE](https://juce.com) 7 (tested with 7.0.12) and CMake.

```
git clone --branch 7.0.12 https://github.com/juce-framework/JUCE.git
git clone https://github.com/seandrethegiant/FlipKit64.git
cmake -S FlipKit64 -B build -DJUCE_DIR=JUCE -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The release binaries are cross-compiled from Linux with MinGW-w64 (`mingw.cmake` toolchain file included). `-DPADROMPLER_TESTS=ON` builds the offline audio test suite (`tests/test.cpp`). Stem splitting is built in on Windows (`-DFLIPKIT_STEMS=ON` elsewhere); it loads the ONNX Runtime library (`onnxruntime.dll` / `libonnxruntime.so`) at run time from next to FlipKit64 or from FlipKit64's stems folder, and runs without it, just without stems.

## License

FlipKit64 is free software, released under the **GNU General Public License v3 or later** (see `LICENSE`). It uses the JUCE framework under its GPLv3 option, and the VST3 SDK (MIT license). VST is a registered trademark of Steinberg Media Technologies GmbH.

Song sections use **All-In-One** by Taejun Kim and Juhan Nam ([code](https://github.com/mir-aidj/all-in-one), [weights](https://huggingface.co/taejunkim/allinone), MIT license): its trained models are built into FlipKit64 (`ThirdParty/allin1`), run by a C++ port of its inference; the neighbourhood attention follows Bo-Yu Chen's pure-PyTorch version in all-in-one-infer (MIT).

Time stretch uses [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) and its [linear](https://github.com/Signalsmith-Audio/linear) helper by Geraint Luff / Signalsmith Audio (MIT license), included under `ThirdParty/`.

Stem splitting uses [ONNX Runtime](https://github.com/microsoft/onnxruntime) by Microsoft (MIT license; `onnxruntime.dll` is included in the Windows download, with its licence and notices). The HTDemucs model is not included: it's downloaded on first use from Hugging Face (HRSadeghi/demucs-onnx). Its weights come from Meta's Demucs, and that page lists them as non-commercial (CC BY-NC 4.0), so check the terms before using stems in anything you sell.

Network locations use [libsmb2](https://github.com/sahlberg/libsmb2) by Ronnie Sahlberg (LGPL 2.1 or later), downloaded and built automatically on Linux and ChromeOS.

This program comes with ABSOLUTELY NO WARRANTY.
