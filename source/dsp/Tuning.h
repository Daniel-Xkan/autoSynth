#pragma once

// Microtuning: Scala scales (.scl) with optional keyboard mappings (.kbm), and AnaMark .tun
// files. A tuning is kept as its source text (so presets store it and reload it exactly) and is
// turned into a note -> pitch table that the voices use instead of 12-tone equal temperament.
//
// Pitches are in "MIDI note" units: 69 = 440 Hz, one unit = one equal-tempered semitone, so
// glide, pitch bend, transpose and master tune keep working on tuned notes.
//
// Formats (from the published Scala and AnaMark specifications):
// - .scl: lines starting with '!' are comments; the first other line is a description, the next
//   the number of notes, then one pitch per line: a value with a '.' is cents, otherwise a ratio
//   "a/b" or a whole number. The last pitch is the period (usually 2/1, the octave). Degree 0 (the
//   1/1) is implied.
// - .kbm: map size, first and last note to retune, middle note (where degree 0 sits), reference
//   note, reference frequency, the scale degree that is the formal octave, then one entry per key
//   of the map (a degree, or 'x' for an unmapped key). Map size 0 = linear (one key per degree).
// - .tun: "[Tuning]" / "[Exact Tuning]" sections with "note N = cents" (cents above MIDI note 0,
//   8.1758 Hz; "BaseFreq" overrides that base). ';' starts a comment.
// Without a .kbm, note 60 is degree 0 at 261.63 Hz (middle C), so a 12-note equal scale gives
// the standard tuning.

#include <juce_core/juce_core.h>

#include <array>
#include <cmath>
#include <vector>

namespace autosynth
{

// A tuning as stored in a preset. Empty texts = standard 12-tone equal temperament.
struct TuningData
{
    juce::String name;         // shown in the menu and read by the AI, e.g. "Just Intonation"
    juce::String scl, kbm;     // Scala scale (+ optional keyboard mapping)
    juce::String tun;          // or an AnaMark .tun file

    bool isStandard() const noexcept { return scl.isEmpty() && tun.isEmpty(); }
    bool operator== (const TuningData& o) const noexcept { return name == o.name && scl == o.scl && kbm == o.kbm && tun == o.tun; }
    bool operator!= (const TuningData& o) const noexcept { return ! operator== (o); }
};

namespace tuning
{
constexpr int kNumNotes = 128;
using PitchTable = std::array<float, kNumNotes>;  // NaN = unmapped key (not played)

struct Scale
{
    juce::String description;
    std::vector<double> cents;  // degrees 1..n; the last is the period
};

struct KeyboardMap
{
    int size = 0;            // 0 = linear
    int firstNote = 0, lastNote = 127;
    int middleNote = 60;     // degree 0
    int referenceNote = 60;
    double referenceFreq = 261.6255653005986;
    int octaveDegree = 0;    // 0 = the scale's own period
    std::vector<int> map;    // degree per key of the map, -1 = unmapped
};

bool parseScl (const juce::String& text, Scale& out, juce::String& error);
bool parseKbm (const juce::String& text, KeyboardMap& out, juce::String& error);
// Frequencies (Hz) of all 128 notes from a .tun file.
bool parseTun (const juce::String& text, std::array<double, kNumNotes>& freqs, juce::String& name, juce::String& error);

PitchTable standardTable();
PitchTable buildTable (const Scale& scale, const KeyboardMap& map);
// Builds the table for a stored tuning (standard when empty). Returns false (and the standard
// table) if the texts do not parse.
bool tableFor (const TuningData& data, PitchTable& out, juce::String& error);

// Reads a file into a tuning: .scl and .tun replace the tuning (keeping no mapping), .kbm adds a
// mapping to the current Scala scale. The name is the file name without its extension.
bool loadFile (const juce::File& file, TuningData& inOut, juce::String& error);

// Built-in tunings for the menu: Scala texts written here.
struct BuiltIn
{
    const char* name;
    const char* scl;
};
const std::vector<BuiltIn>& builtIns();

inline float hzForPitch (float pitch) noexcept { return 440.0f * std::exp2 ((pitch - 69.0f) / 12.0f); }
} // namespace tuning

} // namespace autosynth
