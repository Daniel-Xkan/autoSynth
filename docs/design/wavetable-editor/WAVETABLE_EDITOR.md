# autoSynth wavetable editor: approved design (2026-12-12)

The owner approved this design. The canvas is on the "Wavetable editor" page of https://claude.ai/artifact/KebMNpwBgcUVxkacxAaFPK (only the owner can open that link).
The mockups are in `mockups/`: `WavetableEditor.dc.html` holds all the markup, the logic and the light and dark tokens, and the Wt*.dc.html files are its variants for each mode and theme.
Style and colour tokens are the same as the main UI (docs/design/DESIGN.md): paper and ink, Barlow, square corners, hairline rules, blue for selection or the active handle. No new colours.

## Owner decisions
- It opens **full-window over the synth** from the wavetable name on any oscillator.
- Tables have **2048 samples per frame and up to 256 frames**.
- **The sound changes live while editing.** Cancel restores the table as it was when the editor opened, and Done keeps the edits.
- Edited tables are **saved inside the preset**.
- Vital (GPLv3) may be studied for UX but not copied. Write your own code.

## Layout (1440 x 840)
- **Header, 52 px**:
  - "← OSC n" goes back; it means the same as Done.
  - Editable table name, labelled "Wavetable, saved inside the preset".
  - Mode tabs: Draw | Harmonics | From audio.
  - Undo and Redo, covering editor history.
  - Dark/Light.
  - Export .wav.
  - Cancel.
  - Done (primary: ink fill).
- **Main area (left)**: a toolbar for the current mode, the mode's editor surface, then two rows that are always shown:
  - **SHAPE**: Normalize, Remove DC, Mirror, Invert, Reverse, Smooth, Crossfade. These act on the selected frames, shown as "Applies to: selected frames (12 to 20)".
  - **FRAMES strip**: one thumbnail per frame, scrolling when there are many. Click to edit a frame, Shift-click to select a range. The current frame has an ink border on a fill background; selected frames have blue borders. Buttons: Add, Duplicate, Remove, Interpolate selection (fills the frames between the first and last selected), Clear.
- **Right column, 340 px**:
  - TABLE header with "Frame n of N".
  - A 3D stacked view of every frame, with the current frame drawn heavy.
  - Morph position: a hairline slider, the same parameter as the oscillator's Position knob, also draggable in the 3D view.
  - "Between frames": Step | Crossfade | Spectral.
  - "Hold to play C3": edits are heard while it is held.
  - "Description, read by Claude": a text field stored with the table, plus a "Describe with Claude" button.

## Draw mode
- Tools: Freehand, Line, Curve.
  - Curve: square points that you drag to move; a blue handle bends each segment.
  - Shift ignores snap.
- Snap: across (off, 8, 16, 32, 64 divisions) and up/down (off, 4, 8, 16).
- "Show previous frame" draws the frame before it dashed in the dim colour.
- "Start from": icon buttons for sine, triangle, saw, square, pulse and noise. Each replaces the current frame.
- Grid: major lines in rule colour every 4 divisions, minor lines in grid colour, the centre line in rule colour. The waveform is a 2 px ink line.
- Footer: the hint text and "2048 samples".

## Harmonics mode
- Edits the same frame as Draw, kept in sync both ways: painting bars runs an inverse FFT to redraw the wave, and drawing runs an FFT to recompute the bars.
- Level bars for partials 1 to 64 on a linear scale. The readout shows the hovered partial, for example "partial 5: 0.20 (−14 dB)"; the hovered or selected bar is blue.
- Phase bars below, from −180° to +180°. Alt-drag edits phase.
- Buttons: Odd only, Clear above 32, Reset phases.

## From audio mode
- Choose file, or drop any audio file. The file line shows name, length, sample rate and channels.
- Waveform with draggable Start and End; areas outside them are shaded with the fill colour; frame boundaries are blue lines.
- SLICING: Pitch-detected (shows the detected Hz and note; one cycle per frame) or Fixed size (2048 samples).
- FRAMES: the count (64 by default, up to 256), evenly spaced, each slice resampled to 2048 samples.
- CLEAN UP: Normalize each frame; Remove DC and fix the loop seam.
- Primary button: "Replace table with N frames". It can be undone.

## AI
The AI can choose a table by name or by its description, and it can write the description ("Describe with Claude"). Expose the table name and description in what the AI reads.
