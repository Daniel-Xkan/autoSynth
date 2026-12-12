#pragma once

#include "dsp/DspUtils.h"
#include "dsp/Wavetable.h"
#include "engine/ParamIndices.h"

#include <array>
#include <cstdint>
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
    kNumModSources = 19
};

constexpr int kControlBlock = 16;  // samples between modulation/control updates

struct ActiveModSlot
{
    int source;
    int destination;  // index into parameterList()
    float amount;
};

// Everything a voice needs from the engine for one control block.
struct VoiceContext
{
    const float* plain = nullptr;  // smoothed, unmodulated plain values (all params)
    const float* norm = nullptr;   // the same values, normalised 0..1
    const ActiveModSlot* slots = nullptr;
    int numSlots = 0;
    float sampleRate = 44100.0f;
    float pitchBend = 0.0f;   // -1..1
    float modWheel = 0.0f;    // 0..1
    float aftertouch = 0.0f;  // 0..1
    float lfoCyclesPerSecondSynced[kNumLfos] {};  // tempo-synced rates (cycles/s), used when sync is on
    float freeLfoValue[kNumLfos] {};              // shared value for LFOs in Free mode
};

class Voice
{
public:
    void prepare (float sampleRate, int numParams);
    void reset();

    // Start a new note. `glideFrom` < 0 means no glide.
    void start (int note, float velocity, float glideFrom, float glideTime, uint32_t seed, const VoiceContext& ctx);
    // Change pitch without retriggering (legato). Glide time 0 jumps immediately.
    void legatoTo (int note, float velocity, float glideTime);
    void release();
    void kill();

    // Adds `n` (<= kControlBlock) samples into out L/R.
    void render (float* outL, float* outR, int n, const VoiceContext& ctx);

    bool isActive() const noexcept { return active; }
    bool isReleasing() const noexcept { return releasing; }
    int getNote() const noexcept { return note; }
    float getCurrentPitch() const noexcept { return currentNote; }
    float getSource (int s) const noexcept { return sources[(size_t) s]; }

    uint64_t age = 0;       // order in which voices were started (for stealing)
    bool keyDown = false;   // key physically held
    bool sustained = false; // released while the sustain pedal is down

private:
    struct OscState
    {
        std::array<float, kMaxUnison> phase {};
        float lastLevel = 0.0f;
    };

    class VoiceFilter
    {
    public:
        void prepare (float sr);
        void reset();
        void update (int type, float cutoff, float resonance, float driveDb, float vowel);
        void process (float* L, float* R, int n, float mix);

    private:
        float sampleRate = 44100.0f;
        int type = 0;
        float drive = 1.0f, k1 = 1.4f, k2 = 0.77f, combDelay = 100.0f, combFeedback = 0.0f, formantK = 0.1f;
        bool useDrive = false;
        std::array<dsp::Svf, 2> s1, s2;
        std::array<std::array<dsp::Svf, 2>, 3> formant;
        std::array<dsp::DelayLine, 2> comb;
        template <typename Fn> void forEach (float* L, float* R, int n, float mix, Fn&& fn);
    };

    void updateSources (const VoiceContext& ctx, int n);
    void applyModulation (const VoiceContext& ctx);
    void renderOscillator (int index, float* busL[3], float* busR[3], int n, float pitch);
    void renderSub (float* busL[3], float* busR[3], int n, float pitch);
    void renderNoise (float* busL[3], float* busR[3], int n);
    static void routeTo (int destination, float*& l, float*& r, float* busL[3], float* busR[3], bool& both);

    const ParamIndices& P = ParamIndices::get();
    const WavetableBank* bank = nullptr;

    float sampleRate = 44100.0f;
    bool active = false, releasing = false;
    int note = 60;
    float velocity = 1.0f;
    float currentNote = 60.0f, targetNote = 60.0f, glideRate = 0.0f;
    float noteRandom = 0.0f;
    float secondsSinceStart = 0.0f;

    std::vector<float> vals;          // per-voice modulated plain values
    std::vector<float> modOffset;     // scratch: summed normalised offsets
    std::vector<int> touched;         // scratch: destinations touched this block (reserved capacity)
    std::array<float, kNumModSources> sources {};

    std::array<dsp::Envelope, kNumEnvelopes> envs;
    std::array<dsp::LfoState, kNumLfos> lfos;
    std::array<OscState, kNumOscillators> osc;
    float subPhase = 0.0f, subLastLevel = 0.0f, noiseLastLevel = 0.0f;
    dsp::Random rng;
    float pink[7] {};
    std::array<VoiceFilter, kNumFilters> filters;
    float lastAmp = 0.0f;
};

} // namespace autosynth
