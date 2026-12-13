# Plugin UI

The editor follows the approved design in `docs/design/` (DESIGN.md and the HTML mockups):
plain architectural drawing, Barlow only (embedded from `resources/fonts`, OFL), square corners,
red = AI proposal not yet applied, blue = modulation. Light and dark themes switch from the header
and the choice is remembered (`~/Library/Application Support/autoSynth/ui-settings.json`).

## Structure (`source/ui`)
| file | what |
|---|---|
| `Theme` | colour tokens (tested against DESIGN.md and the mockup) and the saved theme choice |
| `Fonts`, `LookAndFeel` | Barlow, flat buttons, menus, tooltips |
| `ParamLayout` | where each parameter goes, generated from the parameter list (see below) |
| `Controls` | knob (red proposal arc, blue modulation arc, drop target), menus, on-squares, cells |
| `MainPage` | oscillators + sub/noise, filters + ENV/LFO strip, FX band |
| `Header`, `ChatPanel` | header; AI chat with the proposal box, Apply / Discard / Undo / A-B |
| `ModMatrixPage` | mod matrix table, and the generated "More controls" page |
| `PresetBrowser`, `PresetStore` | browser overlay; factory + user presets with type/character/source |
| `SettingsPanel` | provider, model, API key (macOS Keychain) |
| `EditorSession` | state that outlives the window: AiSession (with its listener and reference clip), transcript, stage, listening progress, preset bookkeeping |
| `KeysPanel` | the on-screen keyboard strip (84 px) and the computer-key mapping |
| `EditorRoot` | puts it together at 1440 x 840 (924 with the keyboard); the plugin editor scales it (resizable, fixed aspect) |

## Generated from the parameter list
Sections are discovered from ids (`osc{n}_*`, `filter{n}_*`, `env{n}_*`, `lfo{n}_*`, effect
prefixes such as `dist_`). Designed slots that name a missing id are skipped; every parameter that
has no designed slot appears on the **More controls** page, grouped as in the list, with a knob,
menu or switch chosen from its type. Effect sections take every parameter with their prefix, so
new effect parameters show up in their section: the distortion's *Mode* (`dist_mode`, Global or
Per Voice) sits in the Distortion panel. `oversampling` is the 1x / 2x / 4x menu next to the CPU
readout in the header. `UiTests` checks that every parameter has exactly one control.

## On-screen keyboard
A keyboard strip covering the whole piano (A0 to C8, 88 keys) along the bottom lets you play without MIDI hardware. It is shown by
default in the standalone app and hidden by default in a plugin; **Keys** in the header toggles
it, the window grows or shrinks by the strip (width kept), and the choice is saved in the plugin
state (an `"editor": { "keyboard": true }` object next to the preset in the state JSON; preset
files never carry it).

- Mouse: click or drag across keys. Pressed keys are ink; nothing else changes colour.
- Computer keys, while the editor has focus: `A W S E D F T G Y H U J K O L P ;` play from the
  base note up (A = C4 at start, W E T Y U are the black keys, as in JUCE); **Z** / **X** shift an
  octave (C1 to C7). The keys the computer reaches are underlined on the keyboard. Keys with Cmd,
  Ctrl or Alt are left alone. A focused text field (chat input, preset search, API key) keeps its
  keys: it consumes them before they reach the editor, and the editor also checks for a focused
  text field. Notes stop when their key is released, also if the release lands elsewhere.
- MIDI path: the keyboard writes to the processor's `juce::MidiKeyboardState` on the message
  thread; `processBlock` merges its pending events with the host's MIDI in a preallocated buffer,
  so keyboard notes take the same path as a MIDI device's (no allocation; tested).

## Threads
The UI never touches the audio thread. Controls are attached to the plugin parameters; a 30 Hz
timer on the message thread re-reads values (atomics) and the session. AI turns run on
AiSession's worker thread and come back through the message queue. The header's CPU readout is a
relaxed atomic written at the end of `processBlock` (no locks). The preset browser renders its
level graph on its own thread with a separate processor instance.

## Try it
- Build, open `build/AutoSynth_artefacts/Release/Standalone/AutoSynth.app`.
- No key yet: choose "Offline mock" from the provider menu (top right of the chat) to try the
  proposal flow, or add your Anthropic key under Settings.
- `build/autosynth_ui_snapshot --out snaps` renders every state in both themes to PNGs
  (`main-keys` is the main window with the on-screen keyboard).
- No MIDI keyboard? The standalone shows the on-screen keyboard: click the editor, press A to K.
- Wavetable editor: click OSC 1's stacked frames, draw with Curve / Line / Freehand, hold
  "Hold to play C3" to hear it, try Harmonics and From audio (drop any audio file), then Cancel or
  Done. `wavetable-draw`, `-harmonics` and `-audio` in the snapshot tool show it.

## Engine upgrades in the editor
- **User wavetables**: each oscillator's wavetable menu ends with *Import wavetable...* (a `.wav`,
  single cycle or multi-frame). It calls `AutoSynthProcessor::loadUserWavetableFile` on the message
  thread (decoding and mip-mapping never run on the audio thread); the oscillator switches to
  "User", the menu shows the table's name and the wavetable view draws its frames.
- **Voices and glide** (mode, polyphony, voice priority, glide time, slope, per-octave, always): click Voices or Glide in the header for a pop-over.
- **Oversampling**: header menu. **Distortion mode**: Distortion panel.

## Batch 2: effects order, filters, favourites, MIDI learn, scope
- **FX tab strip** lists the effects in chain order. Drag a tab sideways to move the effect; an ink
  marker shows where it lands, and the release writes every `fxorder_*` position in one undo step.
  New panels: Flanger and Filter FX (its *Type* menu has every filter type).
- **Filters** have six slots: Cutoff, Reso, Blend, Drive, Key, Mix. With *Notch Spread* the Blend
  slot becomes Spread (octaves). The filter curve draws the blended response.
- **Preset browser**: a star column (click to toggle a favourite; kept in `favourites.txt` in the
  user preset folder), *Show: Favourites* in the side bar, and "by author" in the detail line. The
  save dialog has an author field (remembered; the search covers authors).
- **MIDI learn**: right-click any knob, menu or switch: *MIDI learn* (the value reads "Learn CC"
  until a controller moves; *Cancel MIDI learn* stops), *Forget MIDI (CC n)*. Host and device MIDI
  only: the on-screen keyboard's events are merged after the learn pass. The audio thread writes
  the value and queues the parameter in a lock-free FIFO; the editor timer tells the host, so
  automation recording sees CC moves only while the editor is open. The map is saved in the plugin
  state (`"midi_map": {"filter1_cutoff": 74}`), not in presets.
- **Scope** (switch at the bottom of the FX band, saved in the plugin state): the audio thread
  pushes a mono sum into a lock-free FIFO (8192 samples, dropped when full, only while enabled);
  the panel reads it at 30 Hz while visible and draws about 20 ms of waveform from a rising zero
  crossing and a 4096-point Hann FFT spectrum (20 Hz-20 kHz, -84..0 dB, 3 dB per frame fall-back).
- Known limits: a global distortion moved after another effect runs at the host rate (no
  oversampling); Per Voice distortion always comes first.
- Screenshots: `main-batch2`, `main-filterfx`, `preset-browser-favourites` in
  `docs/design/screenshots/`.

## Wavetable editor
Design: [design/wavetable-editor/WAVETABLE_EDITOR.md](design/wavetable-editor/WAVETABLE_EDITOR.md),
screenshots in `design/wavetable-editor/screenshots/`. Open it from an oscillator: the wavetable
menu's *Edit wavetable...*, or click the oscillator's stacked frames. It covers the whole window
(the on-screen keyboard stays below it when shown).
- Code: `source/wavetable/` (no UI: `FrameDsp` partials, shaping tools and starting shapes;
  `WavetableDocument` frames, selection and undo; `AudioSlicer` audio to frames, with YIN pitch
  from the analysis library in `PitchDetect.cpp`), `source/ui/draw/` (the reusable drawing tools:
  `DrawMath` and `DrawCanvas`, freehand / line / curve with snap, meant for a drawable LFO too) and
  `source/ui/wavetable/` (`WavetableEditSession` links the document to an oscillator;
  `WavetableEditor` and `WavetablePanels` are the screen).
- Live sound: the first edit switches the oscillator to "User"; changes are pushed about 30 times
  a second, rebuilding only the frames that changed (`UserWavetable::createIncremental`), on the
  message thread. `SynthEngine` takes the new table at the next block and fades the old one out
  over 20 ms (no click, no allocation on the audio thread); old tables are freed only once the
  audio thread no longer lists them as playing or fading. **Cancel** puts back the table and the
  wavetable choice from when the editor opened; **Done**, "← OSC n", Esc or closing the window
  keep the edits.
- Between frames: Crossfade (default), Step (nearest frame) and Spectral (at build time, up to 8
  frames generated between each pair by blending the levels and phases of every partial, so the
  oscillator crossfades through them). Saved with the table.
- Frame model for later engines: frames are plain 2048-sample vectors (`WavetableDocument::frame`)
  and `wt::analyse` gives levels and phases of partials 1 to 1024, so a spectral morph engine can
  read either.

## Reference audio and listening (phase 4)
*Reference audio* in the chat input picks a `.wav` for the AI to match
(`AiSession::setReferenceAudio`; the session owns an `AnalysisListener`). While a clip is loaded
the button shows its name; clicking it again offers *Choose another clip...* and *Clear reference*.
With a clip, every request runs listen-and-refine (`listen_rounds` from the AI settings, default
3); without one it runs only when `listen` is on in the AI settings file. While listening the chat
shows "Listening, round n of N" with **Finish** (stop listening and propose the patch as it is)
and **Stop** (cancel, nothing proposed). When the turn ends a note says how many rounds ran, why
listening ended and, with a clip, how many clear differences remain. Rendering for listening
runs on the AI worker thread with its own engine, never touching the live synth.
