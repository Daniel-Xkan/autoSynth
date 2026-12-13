#pragma once

#include "dsp/Distortion.h"
#include "dsp/MultiFilter.h"
#include "dsp/DspUtils.h"
#include "dsp/Oversampling.h"
#include "dsp/Wavetable.h"
#include "engine/ParamIndices.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace autosynth
{

// Mod sources, in the same order as choices::modSources().
enum ModSource
{
    kSrcNone = 0,
    kSrcEnv1 = 1,   // .. kSrcEnv1 + 3
    kSrcLfo1 = 5,   // .. kSrcLfo1 + 3
    kSrcVelocity = 9,
    kSrcNote = 10,
    kSrcModWheel = 11,
    kSrcPitchBend = 12,
    kSrcAftertouch = 13,
    kSrcRandom = 14,
    kSrcMacro1 = 15,  // .. kSrcMacro1 + 3
    kSrcNoteInOctave = 19,
    kSrcStereo = 20,  // +1 left, -1 right (per channel; 0 where a destination has no channels)
    kSrcSlide = 21,   // CC 74
    kSrcLift = 22,    // release velocity
    kNumModSources = 23
};

// Sources whose range is 0..1 (the rest are -1..1).
inline bool isUnipolarSource (int s) noexcept
{
    return (s >= kSrcEnv1 && s < kSrcLfo1) || s == kSrcVelocity || s == kSrcModWheel || s == kSrcAftertouch
           || (s >= kSrcMacro1 && s < kSrcMacro1 + 4) || s == kSrcNoteInOctave || s == kSrcSlide || s == kSrcLift;
}

constexpr int kControlBlock = 16;  // host-rate samples between modulation/control updates
constexpr int kMaxVoiceBlock = kControlBlock * dsp::kMaxOversampling;  // voice samples per control block

struct ActiveModSlot
{
    int source;
    int destination;  // index into parameterList()
    float amount;
    int scaleSource = kSrcNone;  // "Scaled by": multiplies the amount (None = 1)
    float exponent = 1.0f;       // curve, see dsp::modCurveExponent()
    bool bipolar = false;        // centre a 0..1 source to -1..1
    bool stereo = false;         // source or scale is Stereo: differs per channel

    // The slot's offset (normalised) for source values `src`, with the Stereo source at `stereo`.
    float value (const float* src, float stereoValue) const noexcept
    {
        float x = source == kSrcStereo ? stereoValue : src[source];
        x = dsp::applyModCurve (x, exponent);
        if (bipolar && isUnipolarSource (source))
            x = 2.0f * x - 1.0f;
        const float scale = scaleSource <= kSrcNone ? 1.0f : (scaleSource == kSrcStereo ? stereoValue : src[scaleSource]);
        return x * amount * scale;
    }
};

// Everything a voice needs from the engine for one control block.
struct VoiceContext
{
    const float* plain = nullptr;  // smoothed, unmodulated plain values (all params)
    const float* norm = nullptr;   // the same values, normalised 0..1
    const ActiveModSlot* slots = nullptr;
    int numSlots = 0;
    float sampleRate = 44100.0f;  // voice (oversampled) rate
    int oversampling = 1;         // voice rate / host rate
    float controlSeconds = 0.0f;  // duration of this control block
    float pitchBend = 0.0f;   // -1..1
    float modWheel = 0.0f;    // 0..1
    float aftertouch = 0.0f;  // 0..1
    float slide = 0.0f;       // 0..1 (CC 74)
    float lfoCyclesPerSecondSynced[kNumLfos] {};  // tempo-synced rates (cycles/s), used when sync is on
    float freeLfoValue[kNumLfos] {};              // shared value for LFOs in Free mode
    const dsp::LfoState* freeLfosBefore = nullptr; // shared Free-mode LFO states before this block's advance
    const std::atomic<float>* lfoTables[kNumLfos] {};  // table of each LFO's current drawn shape (nullptr = not drawn)
    std::array<TableView, kNumOscillators> userTables {};  // imported tables (invalid view = none)
    bool perVoiceDistortion = false;
    float distortionFade = 0.0f;  // enable fade of the distortion (0 = off)
};

class Voice
{
public:
    // sampleRate is the host rate; buffers are sized for the highest oversampling factor.
    void prepare (float sampleRate, int numParams);
    // Changes the voice rate to host rate * factor (no allocation).
    void setOversampling (int factor) noexcept;
    void reset();

    // Start a new note. `glideFrom` < 0 means no glide. `pitch` is the key's tuned pitch in MIDI
    // note units (microtuning); NaN = the key number itself (12-tone equal temperament).
    void start (int note, float velocity, float glideFrom, float glideTime, uint32_t seed, const VoiceContext& ctx,
                float pitch = std::numeric_limits<float>::quiet_NaN());
    // Change pitch without retriggering (legato). Glide time 0 jumps immediately.
    void legatoTo (int note, float velocity, float glideTime, float pitch = std::numeric_limits<float>::quiet_NaN());
    // Key released; `liftVelocity` (0..1) is the note-off velocity (the Lift source).
    void release (float liftVelocity = 0.0f);
    void kill();

    // Adds `n` (<= kMaxVoiceBlock) samples at the voice rate into out L/R.
    void render (float* outL, float* outR, int n, const VoiceContext& ctx);

    bool isActive() const noexcept { return active; }
    bool isReleasing() const noexcept { return releasing; }
    int getNote() const noexcept { return note; }
    float getCurrentPitch() const noexcept { return currentNote; }
    float getSource (int s) const noexcept { return sources[(size_t) s]; }
    // Current loudness weight (amp envelope x velocity gain), for combining per-note sources.
    float getAmplitude() const noexcept { return lastAmp; }

    uint64_t age = 0;       // order in which voices were started (for stealing)
    bool keyDown = false;   // key physically held
    bool sustained = false; // released while the sustain pedal is down

private:
    struct OscState
    {
        std::array<float, kMaxUnison> phase {};
        std::array<float, kMaxUnison> phaseR {};  // right channel while split by the Stereo source
        std::array<float, 2> lastLevel {};
        bool split = false;
        // Hard sync: the output runs one sample late so a restart's step can be smoothed on both
        // sides (polyBLEP). Per channel: the held sample (before level) and its level.
        std::array<float, 2> heldRaw {}, heldGain {};
    };

    // A destination modulated differently per channel by the Stereo source.
    struct StereoValue
    {
        int param;
        float centre, left, right;
    };

    using VoiceFilter = dsp::StereoMultiFilter;

    void updateSources (const VoiceContext& ctx, int n);
    void applyModulation (const VoiceContext& ctx);
    // channels: 1 = left only, 2 = right only, 3 = both.
    void renderOscillator (int index, float* busL[3], float* busR[3], int n, float pitch, const VoiceContext& ctx, int channels = 3);
    float computePitch (const VoiceContext& ctx) const noexcept;
    void patchStereo (int channel) noexcept;  // 0 left, 1 right, -1 back to centre
    void renderSub (float* busL[3], float* busR[3], int n, float pitch);
    void renderNoise (float* busL[3], float* busR[3], int n);
    // Order in which the oscillators render this block: FM, RM and sync sources first. In a loop
    // (osc 1 from osc 2 and osc 2 from osc 1) the later one hears the other's previous block.
    int renderOrder (std::array<int, kNumOscillators>& order) const noexcept;
    static void routeTo (int destination, float*& l, float*& r, float* busL[3], float* busR[3], bool& both);

    const ParamIndices& P = ParamIndices::get();
    const WavetableBank* bank = nullptr;

    float baseRate = 44100.0f, sampleRate = 44100.0f;
    int factor = 1;
    bool active = false, releasing = false;
    int note = 60;
    float velocity = 1.0f;
    float currentNote = 60.0f, targetNote = 60.0f;
    float glideFrom = 60.0f, glideDuration = 0.0f, glideElapsed = 0.0f;
    float lift = 0.0f;
    float noteRandom = 0.0f;
    float secondsSinceStart = 0.0f;

    std::vector<float> vals;          // per-voice modulated plain values
    std::vector<float> modOffset;     // scratch: summed normalised offsets
    std::vector<float> stereoOffsetL, stereoOffsetR;  // scratch: extra offsets per channel (Stereo source)
    std::vector<int> stereoTouched;   // scratch: destinations with a per-channel offset
    std::vector<StereoValue> stereoValues;  // this block's per-channel values (capacity reserved)
    std::array<bool, kNumOscillators> oscSplit {};
    std::array<bool, kNumFilters> filterSplit {};
    std::vector<int> touched;         // scratch: destinations touched this block (reserved capacity)
    std::array<float, kNumModSources> sources {};

    std::array<dsp::Envelope, kNumEnvelopes> envs;
    std::array<dsp::LfoState, kNumLfos> lfos;
    std::array<bool, kNumLfos> lfoFollowsFree {};  // Free mode: state copied from the shared LFO
    std::array<OscState, kNumOscillators> osc;
    float subPhase = 0.0f, subLastLevel = 0.0f, noiseLastLevel = 0.0f;

    // Oscillator cross-modulation (FM, RM, hard sync). Each source's raw wave (before level and
    // pan; mono) for this block: osc 1-3, sub, noise. A source that is off leaves zeros.
    static constexpr int kSrcBufSub = kNumOscillators, kSrcBufNoise = kNumOscillators + 1, kNumSrcBufs = kNumOscillators + 2;
    std::array<std::array<float, kMaxVoiceBlock>, kNumSrcBufs> srcBuf {};
    std::array<float, kNumSrcBufs> srcInc {};  // each source's phase increment per sample (0 = off)
    // Hard sync masters: for every sample, how long ago (0..1 sample) the oscillator's cycle
    // restarted in that sample, or -1. Tracked at the oscillator's own pitch (no unison detune).
    std::array<std::array<float, kMaxVoiceBlock>, kNumOscillators> restartAt {};
    std::array<float, kNumOscillators> syncPhase {};
    dsp::Random rng;
    float pink[7] {};
    float pinkPole[3] {}, pinkIn[3] {}, noiseGain = 1.0f;
    dsp::Distortion dist;
    bool distActive = false;
    float lastMasterRatio = 1.0f;
    std::array<VoiceFilter, kNumFilters> filters;
    float lastAmp = 0.0f;
};

} // namespace autosynth
