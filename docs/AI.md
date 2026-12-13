# AI sound designer (phase 3a: engine, no UI; phase 4: listening)

The AI engine turns a text prompt ("a warm analog pad with gentle movement") into parameter
changes. The model never touches the running synth directly: it works on a copy of the patch
through a small set of tools, and the result becomes a **proposal** (a list of
`old -> new` values) that is applied or discarded, with undo/redo and A/B comparison.

The chat panel that drives this from the plugin is phase 3b. Phase 3a shipped the engine,
a command-line harness and tests. Phase 4 lets the model **listen**: it renders its proposal
offline, reads the measurements from the sound analysis module (`analysis/`), and refines the
proposal before the user sees it, optionally against a reference clip (see [Listening](#listening)).

## Set your API key

v1 uses your own Anthropic API key; there is no autoSynth server. Create a key in the
[Claude Console](https://platform.claude.com/) (*Settings → API keys*).

Store it in the macOS Keychain (service `com.autosynth.ai`, account `claude`):

```sh
build/autosynth_ai --set-key        # prompts without echo; or: echo "$KEY" | build/autosynth_ai --set-key
build/autosynth_ai --key-status     # shows where the key comes from (prints only its first characters)
build/autosynth_ai --delete-key
```

Or set an environment variable, which overrides the Keychain (handy for the harness and CI):

```sh
export ANTHROPIC_API_KEY=sk-ant-...
```

The key is never written to the settings file, presets or logs.

## Run the harness

```sh
cmake --build build --target AutoSynthAI

# One sound, plus refinements in the same conversation:
build/autosynth_ai "a dark Reese bass for drum and bass" "more grit" "shorter release" --note 36

# Output (default folder ai-out/):
#   ai-out/a_dark_reese_bass_for_drum_and_bass.json      preset (loadable in the plugin)
#   ai-out/a_dark_reese_bass_for_drum_and_bass.wav       test note
#   ai-out/a_dark_reese_bass_for_drum_and_bass.log.json  prompts, tool calls, proposals, clamps, tokens
```

Each turn prints the model's explanation and the proposal, then applies it:

```
> a dark Reese bass for drum and bass
Two detuned saws an octave down, low-pass at 900 Hz with some drive ...
  osc1_octave: 0 oct -> -1 oct
  filter1_cutoff: 8000 Hz -> 900 Hz
  ...
  9 change(s), 3 request(s), 6.2 s, tokens in/out 14210/412 (cache read 6890)
```

Useful options (`--help` for all): `--model claude-opus-5-5`, `--effort high`, `--base presets/vowel_pad.json`
(start from a preset), `--out DIR`, `--name NAME`, `--note/--hold/--tail`, `--verbose` (print every
tool call and result), `--print-system-prompt`, and for listening `--listen`, `--listen-rounds N`,
`--reference CLIP.wav`.

### Listen and refine

```sh
# The model hears its draft and may adjust it, up to 3 rounds (default):
build/autosynth_ai --listen "a soft, warm pad with a slow attack"

# Match a reference clip (implies --listen). Play it at the same note and length as the test
# note (--note/--hold/--tail, default C4 held 1.5 s + 1.5 s tail) for the closest comparison:
build/autosynth_ai --reference my_clip.wav --listen-rounds 4 "make it sound like this"
```

Each render is logged as it happens, so convergence is visible; with a reference, the gap score
and the biggest gaps follow on the next line:

```
reference: listen_reference.wav (dark, tonal, pitched at C4, medium attack, short release, mono, static, -21 LUFS)
> match the reference
  [listen draft] bright, tonal, ... | -19.9 LUFS, centroid 2307 Hz, attack 0.006 s, release 0.096 s, width 0
      gap score 0.86, 4 significant: reference is darker (-2.53 oct: 399 vs 2307 Hz); reference has a slower attack (0.119 vs 0.006 s); ...
  [listen round 1] 2 parameter(s) changed | warm, ... | -20.1 LUFS, centroid 1162 Hz, attack 0.032 s, ...
      gap score 0.73, 4 significant: reference is darker (-1.54 oct: 399 vs 1162 Hz); ...
  [listen round 2] 2 parameter(s) changed | ...
      gap score 0.40, 2 significant: ...
  [listen round 3] 2 parameter(s) changed | dark, ... | -21.1 LUFS, centroid 399 Hz, attack 0.119 s, ...
      gap score 0.00, 0 significant
A dark saw with a soft attack, matched to the reference.
  osc1_position: 0 -> 0.66
  filter1_cutoff: 8000 Hz -> 600 Hz
  env1_attack: 0.005 s -> 0.15 s
  listening ended: round limit after 3 refinement round(s)
```

(That is the offline CTest run, `ai_harness_mock_listen`, with a scripted model.) The log JSON gets
a `listen` entry per turn: every round's `measurements`, `gap_score`, `significant_gaps` and
per-measurement `gaps`, and how the loop ended.

### Listening checks (30 prompts)

`ai/sound_prompts.json` holds 30 prompts covering pads, basses, leads, plucks, keys, FX and two
multi-turn refinements. Run them all:

```sh
scripts/run_sound_prompts.sh                                   # with Claude
scripts/run_sound_prompts.sh --only reese_bass,glassy_bell     # a subset
scripts/run_sound_prompts.sh --provider mock                   # offline keyword mock (no key, not a sound designer)
open ai-out/prompts
```

A full Claude run is about 30 conversations of 2–4 requests each; the parameter catalogue is
prompt-cached, so most input tokens are cache reads.

### Offline / CI

- `--provider mock` uses a keyword mock (maps words like "bass", "pad", "darker", "wobble" to tool
  calls). It exercises the whole pipeline without a key.
- `--mock-script FILE` replays scripted responses in the Messages API shape
  (see `tests/data/mock_session.json`, and `tests/data/mock_listen.json` for listening). CTest runs
  the harness this way.

## Settings

`~/Library/Application Support/autoSynth/ai-settings.json` (all optional; harness flags override):

```json
{
  "provider": "claude",
  "model": "claude-sonnet-5-5",
  "base_url": "",
  "timeout_seconds": 120,
  "max_retries": 2,
  "anthropic_version": "2023-06-01",
  "effort": "medium",
  "refusal_fallback": true,
  "max_tool_rounds": 12,
  "listen": false,
  "listen_rounds": 3
}
```

- `model`: default Claude Sonnet 5.5. Any Messages API model id works (`claude-opus-5-5`, `claude-haiku-5-5`, ...).
- `effort`: `output_config.effort` (`low`…`max`; empty = API default). `medium` balances quality and speed for tool use.
- `listen`: run the listen-and-refine loop on every request (the harness's `--listen`). `listen_rounds`:
  refinement rounds per request, 0–10 (`--listen-rounds`).
- `refusal_fallback`: sends `fallbacks: "default"` (beta `server-side-fallback-2026-07-01`) so the API
  can retry a safety-classifier decline on a fallback model. Set to `false` if your account or proxy rejects it.

## How it works

```
prompt ─▶ AiSession (worker thread) ─▶ AiAgent loop ─▶ LlmProvider (Claude / mock)
                                          │  tool_use
                                          ▼
                                   PatchToolbox (copy of the patch, validates + clamps)
                                          │  tool_result (applied / adjusted / rejected)
                                          ▼
                              final text + working patch
                                          ▼
              ProposalController: pending proposal ─ apply / discard ─ undo / redo ─ A/B
                                          ▼
                    plugin parameters (atomics) ─▶ audio thread ─▶ smoothing ─▶ sound
```

### Tools (generated from the parameter list)

| Tool | What it does |
|------|--------------|
| `get_patch` | Non-default values (choices as text) and active modulation slots; optional group filter. When oscillators have their own tables (wavetable editor or import), a short `user_wavetables` list with each one's oscillator, name, description and frame count (no samples) |
| `set_parameters` | Batch `{id: value}`; clamps to range, rounds stepped values, rejects unknown ids/options; reports each |
| `add_modulation` / `remove_modulation` | Mod matrix by source/destination (finds a free slot among 64, updates an existing route); optional `scaled_by`, `curve` and `bipolar` |
| `load_wavetable` | Oscillator wavetable (+ optional position), turns the oscillator on. "User" plays the oscillator's own table; the table's name is accepted too |
| `load_preset` | Replaces the patch with a factory preset from `presets/` (offered only when presets are found) |
| `analyze_sound` | Renders a test note of the `proposed` (default) or `current` patch and returns the measurements; with a reference clip, also the gaps to close. Offered only when a listener is attached |

The system prompt carries a compact catalogue of every parameter (id, range, unit, mid-point of
skewed ranges, default, description). A section that repeats another one exactly (osc2/osc3,
env2-4, lfo2-4, filter2, ...) collapses to one line, "osc2_*: same parameters as Oscillator 1 with
osc2_ for osc1_", plus the defaults that differ; a choice list already printed is referenced as
"options as filter1_type". It is built from the same `ParamSpec` list that writes
`params/parameters.json` — a test checks the committed JSON produces the identical prompt. It is
about 27 KB (~6.8k tokens; it was 30 KB before the flanger, Filter FX and effect order were added
and the repeated sections collapsed) and is marked for prompt caching together with the tool
list (about 3 KB).

The effect order is ordinary parameters (`fxorder_dist` ... `fxorder_reverb`, a position 1-9 per
effect), so the model reorders with `set_parameters`; the catalogue describes them in one line.
`get_patch` adds `"effect_order": "Reverb > Flanger > ..."` only when the order is not the
default.

### Wavetable names and descriptions
Tables made in the wavetable editor carry a name and a plain-English description (saved in the
preset). `AiSession::sendPrompt` passes them to the tools (`PatchToolbox::setUserTables`), so the
model can read them with `get_patch` and pick a table by name or by what its description says.
"Describe with Claude" in the editor (`source/ai/WavetableDescriber`) sends one small request with
no tools: the table's name and a ~60-token summary (brightness, odd/even balance and partial count
at up to five frames), and gets one sentence back.

### Listening

A `SoundListener` (interface in `source/ai/Listening.h`) renders a patch and measures it. The
implementation, `AnalysisListener` (`source/ai/listen/`, library `AutoSynthAiListen`), renders
through the real engine offline with the analysis library's `renderValues`, then runs `analyse`
and, with a reference, `compare`. It runs on the AI worker thread on the model's working copy:
never on the audio thread, and the running synth is not touched. A render of the default 3 s test
note takes tens of milliseconds. The render hears what the plugin's offline render would: the
engine runs at 4x oversampling whatever the patch's `oversampling` parameter says, and oscillators
set to User play the live patch's imported wavetables (`AiSession::sendPrompt` copies them from
`PatchTarget::getUserWavetables` on the caller's thread; the mip levels are built on the worker).

Attach it with `AiSession::setListener (std::make_unique<AnalysisListener>())`. That adds the
`analyze_sound` tool and a short *Listening* section to the system prompt.

**What the model reads.** The analysis JSON trimmed for the model (about 2.5 KB with a reference):
the summary, then one string per measurement with value, unit and label, measurements that could
not be taken listed by id, and, with a reference, the gaps:

```json
{"rendered": "proposed patch", "test_note": "C4, velocity 100, held 1.5 s + 1.5 s tail",
 "summary": "warm, tonal, pitched at C4, fast attack, short release, mono, static, -20 LUFS",
 "measurements": {"centroid_hz": "1162 Hz - brightness: spectral centroid",
                  "attack_s": "0.032 s - attack: time from 10% to 90% of peak level", "...": "..."},
 "reference_gaps": {"clip": "my_clip.wav", "diff_is": "reference minus patch", "gap_score": 0.73,
                    "significant_gaps": ["centroid_hz: reference is darker (-1.54 oct: 399 vs 1162 Hz)", "..."],
                    "close_match": ["loudness_lufs", "release_s", "..."]}}
```

The **gap score** is the mean gap size over all measurements, each as a multiple of its "just
noticeable" threshold from the comparison (capped at 5): 0 is identical, below 1 is close.

**The listen-and-refine loop** (`ListenSettings`: `enabled`, `maxRounds` default 3, test note):

1. The model makes its draft with the tools as usual.
2. The agent renders the draft and sends the measurements (and reference gaps) back as a
   `[Listening round k of N]` message, asking the model to adjust or to reply without tool calls.
3. If the model changed nothing, the loop ends (`model satisfied`). Otherwise the result is
   rendered again and the next round starts, up to `maxRounds` (`round limit`; the last render is
   logged but not sent).
4. The turn ends with exactly **one** proposal: the final working copy diffed against the patch
   from before the turn (`old -> new`, nothing intermediate). The explanation is the model's latest
   one, which it is asked to write for the whole change.

The model can also call `analyze_sound` itself at any time, with or without the loop.
`TurnResult::listenRounds` holds every render (round 0 is the draft) and `listenEnd` how the loop
ended; `AiAgent::onListenRound` reports each render as it happens.

**Cancelling.** `AiSession::cancel()` works at any point, mid-request or mid-loop: the turn is
discarded (no proposal) and rolled back out of the conversation, as for any cancelled turn.
`AiSession::stopListening()` instead ends the loop after the round in progress and proposes the
patch as it is then (`stopped by user`).

**Reference audio.** `AiSession::setReferenceAudio (file, error)` loads a WAV/AIFF/FLAC clip and
measures it once (`clearReferenceAudio()` removes it; both are refused while a turn runs). On each
request the prompt gets a note that a reference is loaded, its measurements and the gaps between
it and the current patch; every listen round and `analyze_sound` call then reports the gaps for
the changed patch. With an empty prompt the request becomes "Make the patch sound like the
reference clip."

### Proposals, undo, A/B

- A turn's result is a pending proposal: the diff between the live patch and the model's working
  copy. Nothing changes until `apply()`.
- A follow-up prompt ("darker") starts from the pending proposal if there is one, otherwise from
  the live patch, and the conversation history is kept so the model knows what it did.
- `apply()` re-reads the live values first, so `undo()` restores what was really playing even if
  knobs moved after the proposal was made. A new apply clears the redo branch. History depth: 100.
- After an apply (or redo), `selectAB(A)` / `selectAB(B)` switch between the before and after snapshots.

### Threading

- Network calls run on `AiSession`'s worker thread (`std::thread`), never the audio or message thread.
  Results come back through a dispatcher (`MessageManager::callAsync` in the plugin).
- The worker only sees a copy of the patch. Applying a proposal, undo, redo and A/B run on the
  message thread and write the plugin parameters through `setValueNotifyingHost` (host automation
  stays in sync). The audio thread already reads those atomics every block, so `processBlock` is
  unchanged: no locks, no allocation (tested by counting `operator new` while proposals are applied).
- Continuous parameters glide through the engine's 30 ms smoothing (tested: no clicks when a
  proposal moves volume, level, pan and cutoff at once). Switches and choices change at the next block.

### Errors

Timeouts (default 120 s), connection failures, HTTP 429 / 529 / 5xx are retried twice with backoff
(honouring `retry-after`); 400/401/403 are reported at once. `AiSession::cancel()` aborts an in-flight
request or a backoff wait. A failed or cancelled turn is rolled back out of the conversation, so the
next prompt still works. A model refusal (`stop_reason: "refusal"`) is reported as an error. Each model
exchange (the draft, and each listening round) is capped at 12 tool rounds.

### Providers

`LlmProvider` takes provider-neutral requests: messages of text / tool-use / tool-result blocks,
tools as JSON Schema, an optional streaming callback, and a `ProviderConfig` with model, base URL,
optional API key and timeouts. Claude-only blocks (thinking, fallback) are kept in
`Message::providerRaw` and echoed back unchanged. Adding an OpenAI-compatible endpoint or Ollama
means one new class that maps these to `/v1/chat/completions` (tool calls ↔ `tool_calls`,
results ↔ `role: tool` messages) and a case in `createProvider`; the agent, tools and proposals do
not change. `"openai"` and `"ollama"` are reserved and currently report "not implemented".

## Code

```
source/ai/AiTypes        neutral messages, content blocks, errors, cancellation
source/ai/HttpTransport  blocking POST on juce::WebInputStream (swappable for tests)
source/ai/LlmProvider    provider interface, config, factory, retry helper
source/ai/ClaudeProvider Anthropic Messages API with tool use and prompt caching
source/ai/MockProvider   ScriptedProvider (replays JSON) and KeywordMockProvider
source/ai/PatchTools     tool definitions, validation/clamping, system prompt catalogue, preset library
source/ai/Proposal       proposals, PatchTarget, ProposalController (apply/undo/redo/A-B)
source/ai/AiAgent        conversation loop, listen-and-refine loop (AiAgent) and background runner (AiSession)
source/ai/Listening      SoundListener interface, ListenSettings, Hearing, ListenRound
source/ai/listen/        AnalysisListener (library AutoSynthAiListen, links analysis/)
source/ai/AiSettings     settings file, Keychain + environment key lookup
source/render/           offline note rendering shared by the tools and tests
tools/ai_harness.cpp     autosynth_ai
ai/sound_prompts.json    30 listening prompts; scripts/run_sound_prompts.sh runs them
```

## Known simplifications

- Non-streaming requests (the interface has a streaming hook; the chat UI may want it later).
- No conversation trimming or compaction: a very long chat grows until the context limit.
- Keychain access uses the login keychain without an access group; the plugin and the harness
  read the same item. Windows/Linux have no secure store yet (environment variable only).
- Choice and switch changes are instant (smoothing covers continuous parameters only).
- The keyword mock is for plumbing tests, not sound quality.
- Listening measures one test note (by default C4, velocity 100). A reference clip compares best when
  it plays the same note for about the same time; a chord, a phrase or a clip with a different
  note still gives envelope, stereo and brightness gaps, but pitch gaps then mean little.
- The model hears numbers, not audio: no audio is sent to the model.
- `stopListening()` takes effect between rounds; a request already in flight finishes first.
- The plugin itself does not attach a listener yet (there is no AI UI in the plugin until phase 3b);
  the harness and tests do. The plugin target will need to link `AutoSynthAiListen` then.
