# autoSynth plugin UI: approved design (2026-12-12)

Approved by the owner. Canvas (owner-only link): https://claude.ai/artifact/KebMNpwBgcUVxkacxAaFPK
Mockup sources (HTML, with exact colours, sizes and copy): `mockups/` next to this file. `Main.dc.html` holds the main window and the light and dark colour tokens (see `renderVals()`).

## Style: plain architectural drawing
- Flat paper ground, ink hairline rules dividing sections. No cards, no rounded boxes, no shadows, gradients or glows. Corners 2 px at most.
- One typeface: **Barlow** (400/500/600, OFL, embed it in the plugin), tabular numerals for all values. No monospace, no Inter.
- Section labels: 12 px, weight 600, letter-spacing 0.08em, uppercase (OSC 1, FILTER 1, FX, SOUND DESIGNER).
- Colour has meaning only. **Red = AI proposal not yet applied** (a redline revision). **Blue = modulation.** Everything else is ink on paper.

## Colour tokens (both themes; the header has a Dark / Light button, remember the choice)
| role | light | dark |
|---|---|---|
| paper (ground) | #F2F0EB | #161615 |
| ink (text, value arcs, primary buttons) | #141414 | #E9E6DF |
| text2 | #2B2A27 | #D2CFC8 |
| muted (labels) | #5E5C57 | #A3A099 |
| faint | #8A8780 | #807D76 |
| dim (inactive wavetable frames) | #BDB9B1 | #4A4844 |
| rule (hairlines, knob track) | #C9C6BF | #3B3A37 |
| grid (graph grid) | #DEDBD4 | #2B2A27 |
| fill (selected tab) | #E3E0D9 | #26251F |
| red (AI proposal) | #C8371B | #F2643F |
| blue (modulation) | #2449A6 | #86A6FF |
Every control's text colour comes from a token. The primary button (Apply, Send, Load) is ink background with paper text, so it inverts in dark mode.

## Main window (1440 x 840 default, resizable)
- **Header (52 px)**, cells split by rules: name; preset prev / name (opens browser) / next, with "edited, not saved" in red after an AI apply; Save, Undo, Redo; Compare A | B; Dark/Light; voices, glide, CPU; master level.
- **Left, synth** (three bands split by hairlines):
  1. Oscillators: OSC 1-3 each with an on square, wavetable name (underlined menu), a stacked 3D wavetable view (9 frames, current frame heavy ink, others dim), and 8 knobs in a 4x2 grid: Position, Warp, Level, Pan, Unison, Detune, Spread, Semi. A narrow SUB / NOISE column: Sub, Noise, Color.
  2. Filter 1, Filter 2 (type menu, response curve on a light grid, knobs Cutoff, Reso, Drive, Key, Mix); then the mod source strip (ENV 1-4, LFO 1-4 as a segmented row; the selected one is filled ink; chips are draggable), its shape graph and its knobs (Attack, Decay, Sustain, Release, Velocity for envelopes).
  3. FX: a segmented row of Distortion, Chorus, Phaser, Delay, Reverb, EQ, Compressor (square on/off mark; drag to reorder), the selected effect's knobs, a link "Mod matrix, N routes", and a legend for red and blue.
- **Right, chat panel (400 px, separated by an ink rule)**: header SOUND DESIGNER + provider menu (Claude). Transcript as plain text with small "You" / "Claude" labels. Refine buttons (darker, more movement, wider, shorter attack). Input at the bottom: one-line text field, Reference audio button (phase 4), "Start from current patch", Send.

## On-screen keyboard (added after approval, in the same style)
An 84 px strip along the bottom of the window, below an ink rule: a 160 px label cell (KEYS, "Octave C4", "Z  X shift" in faint) then the whole piano, A0..C8 (88 keys), across the full width. White keys are paper with rule hairlines, black keys the faint token, pressed keys ink (C labels turn paper); hover is the fill token. The keys the computer keyboard reaches carry a short muted underline. A "Keys" toggle sits in the header next to Dark/Light (ink when on). Shown by default in the standalone, hidden by default in a plugin.

## Knob
40 px. Hairline 270° track (rule), value arc 2 px ink, ink pointer line and centre dot. Label 11 px muted under it, value 12 px ink. Hover shows the parameter's plain-English description from the shared parameter list (the same text the AI reads). Outer arc (radius about 1.3x) carries state: red arc from current value to the proposed value while a proposal is pending (value text turns red and shows the target); blue arc for modulation depth from the current value.
Motion (the only animation): after Apply, Undo, Redo or an A/B switch, knobs ease out to their new values over 220 ms (about the audio's parameter smoothing), drawing only; the parameters are written once. On Apply the red arc shrinks with the pointer and the red value text turns ink on arrival; blue arcs follow the pointer. Menus, toggles and on-marks switch halfway. Grabbing a knob stops its motion. Settings > Motion: Animate or Reduce motion (jump); until chosen it follows the system's Reduce motion setting.

## AI proposal flow (owner decision: changes always wait for Apply)
1. AI replies with a short sentence and a **Proposed revision** box (red 1 px border): header "Proposed revision · N changes", a table of the biggest changes (parameter, old → new in red), then collapsed group rows (Oscillators, Sub and noise, Filter and envelopes, Modulation, FX) with "N more". Red arcs appear on every affected knob; turned-on modules show a red on-mark.
2. Buttons: **Hold to audition** (plays the proposal while held), **Discard**, **Apply** (primary).
3. After Apply: knobs glide to the new values (no clicks); the box becomes "Applied N changes" + Undo, and a full-width A, before | B, revised switch (also in the header). Preset name shows "edited, not saved".
4. Undo or Discard: "Patch is as it was." with **Show proposal** to bring it back. Redo in the header does the same.
5. Refinements ("darker") produce a new proposal relative to the current patch.

## Drag to modulate (board 2)
Grab a source chip, every modulatable knob gets a dotted blue outline; drop on a knob adds a route at +25% and shows the blue arc; drag the arc to set depth (past zero = negative); right-click the arc for bipolar, curve, remove. The **Mod matrix** view is a ruled table: Source (blue), Destination, Amount (bipolar hairline bar with a centre tick), Scaled by, Curve, On, Added by (red "AI, this session" for AI-added routes). Add route button.

## Preset browser (board 3)
Full-window overlay. Top: Presets, a search field that matches names and descriptions, Close. Left filters as square checkboxes with counts: Type, Character, Source (Factory, Yours, Made with Claude). Centre: ruled table Name, Type, Character, Source (Claude-made in red); the selected row is inverted (ink background). Right: name, a level-over-time graph of a rendered test note, the AI-written description with "Explain in detail", measured traits (brightness, attack, stereo width), **Load** (primary) and **Load and ask Claude to change it**.
