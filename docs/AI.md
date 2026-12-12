# AI sound designer (phase 3a: engine, no UI)

The AI engine turns a text prompt ("a warm analog pad with gentle movement") into parameter
changes. The model never touches the running synth directly: it works on a copy of the patch
through a small set of tools, and the result becomes a **proposal** (a list of
`old -> new` values) that is applied or discarded, with undo/redo and A/B comparison.

The chat panel that drives this from the plugin is phase 3b. This phase ships the engine,
a command-line harness and tests.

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
tool call and result), `--print-system-prompt`.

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
  (see `tests/data/mock_session.json`). CTest runs the harness this way.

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
  "max_tool_rounds": 12
}
```

- `model`: default Claude Sonnet 5.5. Any Messages API model id works (`claude-opus-5-5`, `claude-haiku-5-5`, ...).
- `effort`: `output_config.effort` (`low`…`max`; empty = API default). `medium` balances quality and speed for tool use.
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
| `get_patch` | Non-default values (choices as text) and active modulation slots; optional group filter |
| `set_parameters` | Batch `{id: value}`; clamps to range, rounds stepped values, rejects unknown ids/options; reports each |
| `add_modulation` / `remove_modulation` | Mod matrix by source/destination (finds a free slot, updates an existing route) |
| `load_wavetable` | Oscillator wavetable (+ optional position), turns the oscillator on |
| `load_preset` | Replaces the patch with a factory preset from `presets/` (offered only when presets are found) |

The system prompt carries a compact catalogue of every parameter (id, range, unit, mid-point of
skewed ranges, default, description; repeated descriptions such as osc2/osc3 point to osc1),
built from the same `ParamSpec` list that writes `params/parameters.json` — a test checks the
committed JSON produces the identical prompt. It is about 24 KB (~6k tokens) and is marked for
prompt caching together with the tool list.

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
next prompt still works. A model refusal (`stop_reason: "refusal"`) is reported as an error. A turn is
capped at 12 tool rounds.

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
source/ai/AiAgent        conversation loop (AiAgent) and background runner (AiSession)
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
