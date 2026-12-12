#!/usr/bin/env bash
# Batch-runs the listening-check prompts in ai/sound_prompts.json through the AI harness.
# Each sound gets <name>.json (preset), <name>.wav (test note) and <name>.log.json
# (conversation, tool calls, proposal, token use) in the output folder.
#
#   scripts/run_sound_prompts.sh                    # Claude (needs a key), output in ai-out/prompts
#   scripts/run_sound_prompts.sh --provider mock    # offline keyword mock, no key
#   scripts/run_sound_prompts.sh --only reese_bass,glassy_bell --model claude-opus-5-5
#
# Extra arguments are passed to autosynth_ai. BUILD_DIR (default: build) and OUT_DIR
# (default: ai-out/prompts) can be overridden from the environment.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
build="${BUILD_DIR:-$root/build}"
out="${OUT_DIR:-$root/ai-out/prompts}"
bin="$build/autosynth_ai"

if [[ ! -x "$bin" ]]; then
  echo "Building autosynth_ai in $build ..."
  cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build "$build" --target AutoSynthAI -j8 >/dev/null
fi

cd "$root"
"$bin" --batch ai/sound_prompts.json --out "$out" "$@"
echo "Listen: open \"$out\""
