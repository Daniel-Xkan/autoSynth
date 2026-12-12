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
| `EditorSession` | state that outlives the window: AiSession, transcript, stage, preset bookkeeping |
| `EditorRoot` | puts it together at 1440 x 840; the plugin editor scales it (resizable, fixed aspect) |

## Generated from the parameter list
Sections are discovered from ids (`osc{n}_*`, `filter{n}_*`, `env{n}_*`, `lfo{n}_*`, effect
prefixes such as `dist_`). Designed slots that name a missing id are skipped; every parameter that
has no designed slot appears on the **More controls** page, grouped as in the list, with a knob,
menu or switch chosen from its type. Effect sections take every parameter with their prefix, so
new effect parameters (e.g. `dist_mode`) show up in their section. `oversampling`, when present,
appears in the header. `UiTests` checks that every parameter has exactly one control.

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

## Phase 4 slot
"Reference audio" in the chat input is present but disabled (`PHASE 4 SLOT` in `ChatPanel.cpp`)
until the listen-and-refine work lands on this branch.
