#pragma once

// Maths on single wavetable frames (2048 samples, one cycle) for the wavetable editor:
// partials (FFT / inverse FFT), the shaping tools, starting shapes and in-between frames.
// Written for this project from textbook DSP (discrete Fourier series of one period); no
// third-party synth code. Everything here allocates and runs on the message thread.

#include "dsp/Wavetable.h"

#include <cstdint>
#include <vector>

namespace autosynth::wt
{

constexpr int kFrameSize = TableView::kFrameSize;   // 2048
constexpr int kMaxFrames = 256;
constexpr int kNumPartials = kFrameSize / 2;        // 1..1024 (the Nyquist bin is not used)

using Frame = std::vector<float>;  // kFrameSize samples

// Harmonic content of a frame: partial n (1-based, index n - 1) is
//   level[n-1] * sin (2 pi n t + phase[n-1]),  t = 0..1 over the cycle.
// A sine of peak 1 is partial 1 at level 1, phase 0. Phase is in radians, -pi..pi.
struct Partials
{
    std::vector<float> level, phase;  // kNumPartials each
    float dc = 0.0f;

    Partials() : level ((size_t) kNumPartials, 0.0f), phase ((size_t) kNumPartials, 0.0f) {}
};

Partials analyse (const float* frame);
// Writes kFrameSize samples. Partials above `maxPartial` are left out (band limit).
void synthesise (const Partials& p, float* frame, int maxPartial = kNumPartials, bool keepDc = false);
Frame synthesise (const Partials& p, int maxPartial = kNumPartials);

//==============================================================================
// Starting shapes ("Start from"): naive, full-range shapes as drawn; the engine band-limits
// them per octave when it builds the mip levels.
enum class Shape
{
    Sine,
    Triangle,
    Saw,
    Square,
    Pulse,  // 25% duty
    Noise
};
Frame makeShape (Shape s, uint32_t seed = 1);

//==============================================================================
// Shaping tools (in place, on one frame).
void normalize (Frame& f, float peak = 1.0f);  // scale to the given peak (silent frames stay silent)
void removeDc (Frame& f);
void invert (Frame& f);                         // upside down
void reverse (Frame& f);                        // back to front
// Second half becomes the first half played backwards and upside down, so the cycle is
// point-symmetric (odd harmonics only, like a square or triangle).
void mirror (Frame& f);
// Low-pass on the cycle: harmonic n is scaled by a raised-cosine roll-off reaching zero at
// `cutoffPartial` (default 64).
void smooth (Frame& f, int cutoffPartial = 64);
// Crossfades the end of the cycle into its start over `fadeSamples`, so it loops without a step.
void fixLoopSeam (Frame& f, int fadeSamples = 64);

// Normalizes a group of frames together (same gain for all, loudest peak -> `peak`).
void normalizeTogether (std::vector<Frame*> frames, float peak = 1.0f);

//==============================================================================
// In-between frames.
enum class Blend
{
    Crossfade,  // sample by sample
    Spectral    // levels and phases of each partial (shortest way round)
};
// Frame at t (0 = a, 1 = b).
Frame blendFrames (const Frame& a, const Frame& b, float t, Blend mode);
Frame blendPartials (const Partials& a, const Partials& b, float t);

// Peak absolute sample.
float peakOf (const Frame& f);

} // namespace autosynth::wt
