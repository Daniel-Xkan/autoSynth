#pragma once

#include "dsp/Distortion.h"
#include "dsp/DspUtils.h"
#include "dsp/Oversampling.h"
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

constexpr int kControlBlock = 16;  // host-rate samples between modulation/control updates
constexpr int kMaxVoiceBlock = kControlBlock * dsp::kMaxOversampling;  // voice samples per control block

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
    float sampleRate = 44100.0f;  // voice (oversampled) rate
    int oversampling = 1;         // voice rate / host rate
    float controlSeconds = 0.0f;  // duration of this control block
    float pitchBend = 0.0f;   // -1..1
    float modWheel = 0.0f;    // 0..1
    float aftertouch = 0.0f;  // 0..1
    float lfoCyclesPerSecondSynced[kNumLfos] {};  // tempo-synced rates (cycles/s), used when sync is on
    float freeLfoValue[kNumLfos] {};              // shared value for LFOs in Free mode
    const dsp::LfoState* freeLfosBefore = nullptr; // shared Free-mode LFO states before this block's advance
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

    // Start a new note. `glideFrom` < 0 means no glide.
    void start (int note, float velocity, float glideFrom, float glideTime, uint32_t seed, const VoiceContext& ctx);
    // Change pitch without retriggering (legato). Glide time 0 jumps immediately.
    void legatoTo (int note, float velocity, float glideTime);
    void release();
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
        float lastLevel = 0.0f;
    };

    class VoiceFilter
    {
    public:
        void prepare (float maxSampleRate);
        void setSampleRate (float sr);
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
    void renderOscillator (int index, float* busL[3], float* busR[3], int n, float pitch, const VoiceContext& ctx);
    void renderSub (float* busL[3], float* busR[3], int n, float pitch);
    void renderNoise (float* busL[3], float* busR[3], int n);
    static void routeTo (int destination, float*& l, float*& r, float* busL[3], float* busR[3], bool& both);

    const ParamIndices& P = ParamIndices::get();
    const WavetableBank* bank = nullptr;

    float baseRate = 44100.0f, sampleRate = 44100.0f;
    int factor = 1;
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
    std::array<bool, kNumLfos> lfoFollowsFree {};  // Free mode: state copied from the shared LFO
    std::array<OscState, kNumOscillators> osc;
    float subPhase = 0.0f, subLastLevel = 0.0f, noiseLastLevel = 0.0f;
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
