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
| `EditorRoot` | puts it together at 1440 x 840; the plugin editor scales it (resizable, fixed aspect) |

## Generated from the parameter list
Sections are discovered from ids (`osc{n}_*`, `filter{n}_*`, `env{n}_*`, `lfo{n}_*`, effect
prefixes such as `dist_`). Designed slots that name a missing id are skipped; every parameter that
has no designed slot appears on the **More controls** page, grouped as in the list, with a knob,
menu or switch chosen from its type. Effect sections take every parameter with their prefix, so
new effect parameters show up in their section: the distortion's *Mode* (`dist_mode`, Global or
Per Voice) sits in the Distortion panel. `oversampling` is the 1x / 2x / 4x menu next to the CPU
readout in the header. `UiTests` checks that every parameter has exactly one control.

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
- `build/autosynth_ui_snapshot --out snaps` renders every state in both themes to PNGs.

## Engine upgrades in the editor
- **User wavetables**: each oscillator's wavetable menu ends with *Import wavetable...* (a `.wav`,
  single cycle or multi-frame). It calls `AutoSynthProcessor::loadUserWavetableFile` on the message
  thread (decoding and mip-mapping never run on the audio thread); the oscillator switches to
  "User", the menu shows the table's name and the wavetable view draws its frames.
- **Oversampling**: header menu. **Distortion mode**: Distortion panel.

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
