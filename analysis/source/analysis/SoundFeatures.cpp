#include "analysis/SoundFeatures.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

namespace autosynth::analysis
{

namespace
{
using cd = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;

bool isNum (double x) noexcept { return std::isfinite (x); }

int nextPow2 (int n)
{
    int p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

// In-place iterative radix-2 FFT; a.size() must be a power of two.
void fft (std::vector<cd>& a, bool inverse)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = 2.0 * kPi / (double) len * (inverse ? 1.0 : -1.0);
        const cd wl (std::cos (ang), std::sin (ang));
        for (size_t i = 0; i < n; i += len)
        {
            cd w (1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k)
            {
                const cd u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse)
        for (auto& x : a)
            x /= (double) n;
}

double percentile (std::vector<double> v, double p)
{
    if (v.empty())
        return SoundFeatures::na;
    std::sort (v.begin(), v.end());
    const double pos = p * (double) (v.size() - 1);
    const auto lo = (size_t) std::floor (pos);
    const auto hi = std::min (v.size() - 1, lo + 1);
    return v[lo] + (v[hi] - v[lo]) * (pos - (double) lo);
}

double stddev (const std::vector<double>& v)
{
    if (v.size() < 2)
        return SoundFeatures::na;
    const double mean = std::accumulate (v.begin(), v.end(), 0.0) / (double) v.size();
    double s = 0.0;
    for (double x : v)
        s += (x - mean) * (x - mean);
    return std::sqrt (s / (double) (v.size() - 1));
}

// Standard deviation of the residual after a least-squares straight-line fit.
double detrendedStddev (const std::vector<double>& v)
{
    const size_t n = v.size();
    if (n < 3)
        return SoundFeatures::na;
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double x = (double) i;
        sx += x; sy += v[i]; sxx += x * x; sxy += x * v[i];
    }
    const double den = (double) n * sxx - sx * sx;
    const double slope = den != 0.0 ? ((double) n * sxy - sx * sy) / den : 0.0;
    const double icpt = (sy - slope * sx) / (double) n;
    double s = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double r = v[i] - (icpt + slope * (double) i);
        s += r * r;
    }
    return std::sqrt (s / (double) (n - 2));
}

double toDb (double power) { return 10.0 * std::log10 (std::max (power, 1e-20)); }

//==============================================================================
// ITU-R BS.1770-4 integrated loudness. K-weighting uses the RBJ-cookbook designs that
// pyloudnorm uses (high shelf +4 dB at 1500 Hz, high-pass at 38 Hz), valid at any rate.
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double process (double x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

Biquad highShelf (double sr, double fc, double q, double gainDb)
{
    const double A = std::pow (10.0, gainDb / 40.0), w0 = 2 * kPi * fc / sr;
    const double c = std::cos (w0), alpha = std::sin (w0) / (2 * q), sA = std::sqrt (A);
    const double a0 = (A + 1) - (A - 1) * c + 2 * sA * alpha;
    Biquad b;
    b.b0 = A * ((A + 1) + (A - 1) * c + 2 * sA * alpha) / a0;
    b.b1 = -2 * A * ((A - 1) + (A + 1) * c) / a0;
    b.b2 = A * ((A + 1) + (A - 1) * c - 2 * sA * alpha) / a0;
    b.a1 = 2 * ((A - 1) - (A + 1) * c) / a0;
    b.a2 = ((A + 1) - (A - 1) * c - 2 * sA * alpha) / a0;
    return b;
}

Biquad highPass (double sr, double fc, double q)
{
    const double w0 = 2 * kPi * fc / sr, c = std::cos (w0), alpha = std::sin (w0) / (2 * q);
    const double a0 = 1 + alpha;
    Biquad b;
    b.b0 = (1 + c) / 2 / a0;
    b.b1 = -(1 + c) / a0;
    b.b2 = (1 + c) / 2 / a0;
    b.a1 = -2 * c / a0;
    b.a2 = (1 - alpha) / a0;
    return b;
}

double integratedLoudness (const AudioClip& clip)
{
    const int n = clip.numSamples();
    const double sr = clip.sampleRate;
    std::vector<double> kpow ((size_t) n, 0.0);  // K-weighted power summed over channels
    for (const auto* ch : { &clip.left, &clip.right })
    {
        auto shelf = highShelf (sr, 1500.0, 1.0 / std::sqrt (2.0), 4.0);
        auto hp = highPass (sr, 38.0, 0.5);
        for (int i = 0; i < n; ++i)
        {
            const double y = hp.process (shelf.process ((double) (*ch)[(size_t) i]));
            kpow[(size_t) i] += y * y;
        }
    }
    std::vector<double> prefix ((size_t) n + 1, 0.0);
    for (int i = 0; i < n; ++i)
        prefix[(size_t) i + 1] = prefix[(size_t) i] + kpow[(size_t) i];

    const int block = (int) std::lround (0.4 * sr), step = (int) std::lround (0.1 * sr);
    std::vector<double> z;
    if (n < block)
        z.push_back (prefix[(size_t) n] / std::max (1, n));
    else
        for (int s = 0; s + block <= n; s += step)
            z.push_back ((prefix[(size_t) (s + block)] - prefix[(size_t) s]) / block);

    auto lufs = [] (double ms) { return -0.691 + 10.0 * std::log10 (std::max (ms, 1e-20)); };
    auto gatedMean = [&] (double gateLufs)
    {
        double sum = 0.0;
        int count = 0;
        for (double v : z)
            if (lufs (v) > gateLufs)
            {
                sum += v;
                ++count;
            }
        return count > 0 ? sum / count : -1.0;
    };
    const double absMean = gatedMean (-70.0);
    if (absMean < 0.0)
        return SoundFeatures::na;
    const double relMean = gatedMean (lufs (absMean) - 10.0);
    return relMean < 0.0 ? SoundFeatures::na : lufs (relMean);
}

//==============================================================================
// YIN pitch for one frame. Returns the period in samples, or 0 if no clear pitch.
struct Yin
{
    int W, half, tauMin, tauMax;
    std::vector<cd> a, b;
    std::vector<double> prefix, d;

    Yin (int frame, int tMin, int tMax)
        : W (frame), half (frame / 2), tauMin (std::max (2, tMin)), tauMax (std::min (frame / 2 - 1, tMax)),
          a ((size_t) frame * 2), b ((size_t) frame * 2), prefix ((size_t) frame + 1), d ((size_t) frame / 2 + 1)
    {}

    double period (const float* x)
    {
        if (tauMax <= tauMin + 2)
            return 0.0;
        std::fill (a.begin(), a.end(), cd {});
        std::fill (b.begin(), b.end(), cd {});
        for (int i = 0; i < W; ++i)
        {
            b[(size_t) i] = x[i];
            if (i < half)
                a[(size_t) i] = x[i];
        }
        fft (a, false);
        fft (b, false);
        for (size_t k = 0; k < a.size(); ++k)
            a[k] = std::conj (a[k]) * b[k];
        fft (a, true);  // a[tau].real() = sum_{j<half} x_j x_{j+tau}

        prefix[0] = 0.0;
        for (int i = 0; i < W; ++i)
            prefix[(size_t) i + 1] = prefix[(size_t) i] + (double) x[i] * x[i];
        const double e0 = prefix[(size_t) half];
        if (e0 <= 1e-12)
            return 0.0;

        // Cumulative-mean-normalised difference function.
        d[0] = 1.0;
        double running = 0.0;
        for (int tau = 1; tau <= tauMax + 1 && tau < half; ++tau)
        {
            const double et = prefix[(size_t) (tau + half)] - prefix[(size_t) tau];
            const double diff = std::max (0.0, e0 + et - 2.0 * a[(size_t) tau].real());
            running += diff;
            d[(size_t) tau] = running > 0.0 ? diff * tau / running : 1.0;
        }

        constexpr double threshold = 0.15;
        for (int tau = tauMin; tau <= tauMax; ++tau)
        {
            if (d[(size_t) tau] < threshold)
            {
                while (tau + 1 <= tauMax && d[(size_t) tau + 1] < d[(size_t) tau])
                    ++tau;
                // Parabolic interpolation around the minimum.
                const double y0 = d[(size_t) tau - 1], y1 = d[(size_t) tau], y2 = d[(size_t) tau + 1];
                const double den = y0 - 2 * y1 + y2;
                const double shift = std::abs (den) > 1e-12 ? std::clamp (0.5 * (y0 - y2) / den, -0.5, 0.5) : 0.0;
                return tau + shift;
            }
        }
        return 0.0;
    }
};

// RMS envelope on a 1 ms grid, centred windows of `windowSec`, from prefix sums of power.
std::vector<double> rmsEnvelope (const std::vector<double>& powerPrefix, double sr, double windowSec, double hopSec)
{
    const int n = (int) powerPrefix.size() - 1;
    const int hop = std::max (1, (int) std::lround (hopSec * sr));
    const int halfW = std::max (1, (int) std::lround (windowSec * sr * 0.5));
    std::vector<double> env;
    for (int c = 0; c < n; c += hop)
    {
        const int lo = std::max (0, c - halfW), hi = std::min (n, c + halfW);
        env.push_back (std::sqrt ((powerPrefix[(size_t) hi] - powerPrefix[(size_t) lo]) / std::max (1, hi - lo)));
    }
    return env;
}

std::string fmt (double v, int decimals)
{
    char buf[64];
    std::snprintf (buf, sizeof (buf), "%.*f", decimals, v);
    return buf;
}

} // namespace

//==============================================================================
SoundFeatures analyse (const AudioClip& clip, const AnalysisOptions& options)
{
    SoundFeatures f;
    const int n = clip.numSamples();
    const double sr = clip.sampleRate;
    f.duration = clip.durationSeconds();
    if (n < 16 || sr <= 0.0 || clip.right.size() != clip.left.size())
        return f;

    const auto& L = clip.left;
    const auto& R = clip.right;

    // Peak and the power envelope.
    double peak = 0.0;
    std::vector<double> powerPrefix ((size_t) n + 1, 0.0);
    for (int i = 0; i < n; ++i)
    {
        const double l = L[(size_t) i], r = R[(size_t) i];
        peak = std::max ({ peak, std::abs (l), std::abs (r) });
        powerPrefix[(size_t) i + 1] = powerPrefix[(size_t) i] + 0.5 * (l * l + r * r);
    }
    if (peak < 1e-5 || ! std::isfinite (peak))
        return f;  // silent (below -100 dBFS) or broken
    f.silent = false;
    f.peakDb = 20.0 * std::log10 (peak);
    f.loudnessLufs = integratedLoudness (clip);

    // Stereo image over the whole clip.
    {
        double sl = 0, srr = 0, slr = 0;
        for (int i = 0; i < n; ++i)
        {
            const double l = L[(size_t) i], r = R[(size_t) i];
            sl += l * l; srr += r * r; slr += l * r;
        }
        const double tot = sl + srr;
        f.width = std::clamp ((tot - 2.0 * slr) / (2.0 * tot), 0.0, 1.0);
        const double quiet = 1e-9 * tot;
        f.correlation = (sl > quiet && srr > quiet) ? std::clamp (slr / std::sqrt (sl * srr), -1.0, 1.0) : 0.0;
        const double rl = std::sqrt (sl), rr = std::sqrt (srr);
        f.balance = (rr - rl) / (rr + rl);
    }

    //==========================================================================
    // Spectral frames (both channels at once: z = L + iR).
    const int N = std::max (256, nextPow2 ((int) std::ceil (options.frameSeconds * sr)));
    const int hop = N / 4;
    const int half = N / 2;
    const double binHz = sr / N;
    const int kLo = std::max (1, (int) std::ceil (20.0 / binHz));
    const int kHi = std::min (half, (int) std::floor (20000.0 / binHz));

    std::vector<double> window ((size_t) N);
    for (int i = 0; i < N; ++i)
        window[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * kPi * i / N);

    struct Frame { double energy, centroid, rolloff, flatness, flux; };  // flux: change from the previous frame
    std::vector<Frame> frames;
    std::vector<cd> z ((size_t) N);
    std::vector<double> mag ((size_t) (kHi - kLo + 1)), prevMag (mag.size(), 0.0);
    std::vector<double> p (mag.size());
    for (int start = 0; start < n; start += hop)
    {
        for (int i = 0; i < N; ++i)
        {
            const int s = start + i;
            const double w = window[(size_t) i];
            z[(size_t) i] = s < n ? cd (L[(size_t) s] * w, R[(size_t) s] * w) : cd {};
        }
        fft (z, false);
        Frame fr {};
        double sumP = 0, sumM = 0, sumFM = 0;
        for (int k = kLo; k <= kHi; ++k)
        {
            const cd zk = z[(size_t) k], zn = std::conj (z[(size_t) ((N - k) % N)]);
            const cd X = 0.5 * (zk + zn), Y = cd (0, -0.5) * (zk - zn);
            const double pk = 0.5 * (std::norm (X) + std::norm (Y));
            const double mk = std::sqrt (pk);
            p[(size_t) (k - kLo)] = pk;
            mag[(size_t) (k - kLo)] = mk;
            sumP += pk; sumM += mk; sumFM += mk * k * binHz;
        }
        fr.energy = sumP;
        if (sumP > 0.0)
        {
            fr.centroid = sumFM / sumM;
            double acc = 0.0;
            fr.rolloff = kHi * binHz;
            for (int k = kLo; k <= kHi; ++k)
            {
                acc += p[(size_t) (k - kLo)];
                if (acc >= 0.85 * sumP)
                {
                    fr.rolloff = k * binHz;
                    break;
                }
            }
            const double mean = sumP / (double) p.size();
            const double eps = 1e-12 * mean + 1e-30;
            double logSum = 0.0;
            for (double pk : p)
                logSum += std::log (pk + eps);
            fr.flatness = std::exp (logSum / (double) p.size()) / (mean + eps);
        }
        double ab = 0, aa = 0, bb = 0;
        for (size_t k = 0; k < mag.size(); ++k)
        {
            ab += prevMag[k] * mag[k]; aa += prevMag[k] * prevMag[k]; bb += mag[k] * mag[k];
        }
        fr.flux = (aa > 0 && bb > 0) ? std::clamp (1.0 - ab / std::sqrt (aa * bb), 0.0, 1.0) : -1.0;
        std::swap (prevMag, mag);
        frames.push_back (fr);
    }

    double maxEnergy = 0.0;
    for (const auto& fr : frames)
        maxEnergy = std::max (maxEnergy, fr.energy);
    const double activeGate = maxEnergy * std::pow (10.0, -options.activeRangeDb / 10.0);
    const double coreGate = maxEnergy * 0.01;  // within 20 dB of the loudest frame

    double wSum = 0, cSum = 0, rSum = 0, flSum = 0;
    std::vector<double> coreLogCentroid, flux;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        const auto& fr = frames[i];
        if (fr.energy <= activeGate || fr.energy <= 0.0)
            continue;
        wSum += fr.energy;
        cSum += fr.energy * fr.centroid;
        rSum += fr.energy * fr.rolloff;
        flSum += fr.energy * fr.flatness;
        if (fr.energy >= coreGate)
        {
            coreLogCentroid.push_back (std::log2 (std::max (fr.centroid, 1.0)));
            if (i > 0 && frames[i - 1].energy >= coreGate && fr.flux >= 0.0)
                flux.push_back (fr.flux);
        }
    }
    if (wSum > 0.0)
    {
        f.centroidHz = cSum / wSum;
        f.rolloffHz = rSum / wSum;
        f.flatness = std::clamp (flSum / wSum, 0.0, 1.0);
    }
    f.brightnessMovementOct = coreLogCentroid.size() >= 3 ? stddev (coreLogCentroid) : 0.0;
    f.spectralFlux = flux.empty() ? 0.0
                                  : std::accumulate (flux.begin(), flux.end(), 0.0) / (double) flux.size();

    //==========================================================================
    // Pitch (YIN) on the mid signal, or the louder side if the mid cancels out.
    {
        const int W = nextPow2 ((int) std::ceil (2.0 * sr / options.minPitchHz));
        const int pHop = W / 4;
        double sMid = 0, sL = 0, sR = 0;
        for (int i = 0; i < n; ++i)
        {
            const double m = 0.5 * (L[(size_t) i] + R[(size_t) i]);
            sMid += m * m; sL += (double) L[(size_t) i] * L[(size_t) i]; sR += (double) R[(size_t) i] * R[(size_t) i];
        }
        std::vector<float> mono ((size_t) n + (size_t) W, 0.0f);
        for (int i = 0; i < n; ++i)
            mono[(size_t) i] = sMid >= 0.1 * std::max (sL, sR) ? 0.5f * (L[(size_t) i] + R[(size_t) i])
                                                                : (sL >= sR ? L[(size_t) i] : R[(size_t) i]);

        std::vector<double> frameRms;
        for (int start = 0; start < n; start += pHop)
        {
            double s = 0;
            for (int i = 0; i < W; ++i)
                s += (double) mono[(size_t) (start + i)] * mono[(size_t) (start + i)];
            frameRms.push_back (std::sqrt (s / W));
        }
        const double maxRms = frameRms.empty() ? 0.0 : *std::max_element (frameRms.begin(), frameRms.end());
        Yin yin (W, (int) std::floor (sr / options.maxPitchHz), (int) std::ceil (sr / options.minPitchHz));
        std::vector<double> hz;
        int audible = 0;
        for (size_t fi = 0; fi < frameRms.size(); ++fi)
        {
            if (frameRms[fi] < maxRms * 0.01)  // more than 40 dB down: ignore
                continue;
            ++audible;
            const double period = yin.period (mono.data() + fi * (size_t) pHop);
            if (period > 0.0)
                hz.push_back (sr / period);
        }
        if (audible > 0)
            f.pitchClarity = (double) hz.size() / audible;
        if (hz.size() >= 2 && f.pitchClarity >= 0.25)
        {
            const double med = percentile (hz, 0.5);
            std::vector<double> cents;
            for (double h : hz)
            {
                const double c = 1200.0 * std::log2 (h / med);
                if (std::abs (c) <= 600.0)  // drop octave errors
                    cents.push_back (c);
            }
            f.pitchHz = med;
            f.pitchMovementCents = cents.size() >= 2 ? stddev (cents) : 0.0;
            f.pitchRangeCents = cents.size() >= 2 ? percentile (cents, 0.95) - percentile (cents, 0.05) : 0.0;
        }
    }

    //==========================================================================
    // Envelope: attack, release, RMS, volume movement.
    {
        const double hopSec = 0.001;
        const double period = isNum (f.pitchHz) ? 1.0 / f.pitchHz : 0.0;
        const auto env = rmsEnvelope (powerPrefix, sr, std::clamp (2.0 * period, 0.005, 0.04), hopSec);
        const double envPeak = *std::max_element (env.begin(), env.end());
        const int m = (int) env.size();
        int i10 = 0;
        while (i10 < m && env[(size_t) i10] < 0.1 * envPeak)
            ++i10;
        int i90 = i10;
        while (i90 < m && env[(size_t) i90] < 0.9 * envPeak)
            ++i90;
        f.attackSeconds = (i90 - i10) * hopSec;

        const double lastLevel = envPeak * std::pow (10.0, -12.0 / 20.0);
        const double endLevel = envPeak * std::pow (10.0, -52.0 / 20.0);
        int iLast = m - 1;
        while (iLast > 0 && env[(size_t) iLast] < lastLevel)
            --iLast;
        int iEnd = iLast;
        while (iEnd < m && env[(size_t) iEnd] >= endLevel)
            ++iEnd;
        f.releaseTruncated = iEnd >= m;
        f.releaseSeconds = (std::min (iEnd, m - 1) - iLast) * hopSec;

        // RMS of the audible span (within 50 dB of the envelope peak), louder channel.
        const double audibleLevel = envPeak * std::pow (10.0, -50.0 / 20.0);
        int a0 = 0, a1 = m - 1;
        while (a0 < m - 1 && env[(size_t) a0] < audibleLevel)
            ++a0;
        while (a1 > a0 && env[(size_t) a1] < audibleLevel)
            --a1;
        const int s0 = std::clamp ((int) std::lround (a0 * hopSec * sr), 0, n - 1);
        const int s1 = std::clamp ((int) std::lround ((a1 + 1) * hopSec * sr), s0 + 1, n);
        double sl = 0, srr = 0;
        for (int i = s0; i < s1; ++i)
        {
            sl += (double) L[(size_t) i] * L[(size_t) i];
            srr += (double) R[(size_t) i] * R[(size_t) i];
        }
        f.rmsDb = toDb (std::max (sl, srr) / (s1 - s0));

        // Volume movement: detrended level in dB between the end of the attack and the start
        // of the release, on a smoother envelope so waveform ripple does not count.
        const double slowHop = 0.005;
        const auto slow = rmsEnvelope (powerPrefix, sr, std::clamp (3.0 * period, 0.03, 0.08), slowHop);
        int b0 = (int) std::lround (i90 * hopSec / slowHop), b1 = (int) std::lround (iLast * hopSec / slowHop);
        if (b1 - b0 < (int) (0.1 / slowHop))  // shorter than 100 ms: use the whole audible span
        {
            b0 = (int) std::lround (a0 * hopSec / slowHop);
            b1 = (int) std::lround (a1 * hopSec / slowHop);
        }
        b0 = std::clamp (b0, 0, (int) slow.size() - 1);
        b1 = std::clamp (b1, b0, (int) slow.size() - 1);
        std::vector<double> db;
        for (int i = b0; i <= b1; ++i)
            db.push_back (20.0 * std::log10 (std::max (slow[(size_t) i], envPeak * 1e-3)));
        const double sd = detrendedStddev (db);
        f.ampMovementDb = isNum (sd) ? sd : 0.0;
    }
    return f;
}

//==============================================================================
std::string SoundFeatures::pitchNoteName() const
{
    if (! isNum (pitchHz) || pitchHz <= 0.0)
        return {};
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const double midi = 69.0 + 12.0 * std::log2 (pitchHz / 440.0);
    const int nearest = (int) std::lround (midi);
    const int cents = (int) std::lround ((midi - nearest) * 100.0);
    std::string s = std::string (names[((nearest % 12) + 12) % 12]) + std::to_string (nearest / 12 - 1);
    if (cents != 0)
        s += (cents > 0 ? " +" : " ") + std::to_string (cents) + "c";
    return s;
}

std::string SoundFeatures::summary() const
{
    if (silent)
        return "silent";
    std::vector<std::string> parts;
    if (isNum (centroidHz))
        parts.push_back (centroidHz < 500 ? "dark" : centroidHz < 1500 ? "warm" : centroidHz < 3500 ? "bright" : "very bright");
    if (isNum (flatness))
        parts.push_back (flatness < 0.05 ? "tonal" : flatness < 0.2 ? "slightly noisy" : flatness < 0.4 ? "noisy" : "noise-like");
    if (isNum (pitchHz))
        parts.push_back ("pitched at " + pitchNoteName());
    else
        parts.push_back ("no clear pitch");
    if (isNum (attackSeconds))
        parts.push_back (attackSeconds < 0.01 ? "instant attack" : attackSeconds < 0.05 ? "fast attack"
                         : attackSeconds < 0.3 ? "medium attack" : "slow attack");
    if (isNum (releaseSeconds))
        parts.push_back (releaseTruncated ? "still sounding when the clip ends"
                         : releaseSeconds < 0.1 ? "short release" : releaseSeconds < 0.6 ? "medium release" : "long release");
    if (isNum (width))
    {
        if (isNum (balance) && std::abs (balance) > 0.5)
            parts.push_back (balance < 0 ? "panned left" : "panned right");
        else
            parts.push_back (width < 0.02 ? "mono" : width < 0.15 ? "slightly wide" : width < 0.35 ? "wide" : "very wide");
    }
    const bool moving = (isNum (ampMovementDb) && ampMovementDb > 2.0)
                        || (isNum (brightnessMovementOct) && brightnessMovementOct > 0.2)
                        || (isNum (pitchMovementCents) && pitchMovementCents > 25.0);
    parts.push_back (moving ? "animated" : "static");
    if (isNum (loudnessLufs))
        parts.push_back (fmt (loudnessLufs, 0) + " LUFS");
    std::string s;
    for (size_t i = 0; i < parts.size(); ++i)
        s += (i ? ", " : "") + parts[i];
    return s;
}

//==============================================================================
const std::vector<MeasurementDef>& measurementDefinitions()
{
    using S = SoundFeatures;
    using C = CompareScale;
    static const std::vector<MeasurementDef> defs {
        { "loudness_lufs", "LUFS", "loudness: integrated, ITU-R BS.1770 (K-weighted, gated)", &S::loudnessLufs, 1, C::Linear, 1.5, 0,
          "reference is louder", "reference is quieter" },
        { "rms_db", "dBFS", "RMS level while sounding (louder channel)", &S::rmsDb, 1, C::Linear, 1.5, 0,
          "reference has a higher RMS level", "reference has a lower RMS level" },
        { "peak_db", "dBFS", "sample peak", &S::peakDb, 1, C::Linear, 2.0, 0,
          "reference peaks higher", "reference peaks lower" },
        { "centroid_hz", "Hz", "brightness: spectral centroid", &S::centroidHz, 0, C::Octaves, 0.15, 0,
          "reference is brighter", "reference is darker" },
        { "rolloff_hz", "Hz", "brightness: 85% of the energy is below this", &S::rolloffHz, 0, C::Octaves, 0.25, 0,
          "reference has more high-frequency content", "reference has less high-frequency content" },
        { "flatness", "0..1", "noisiness: spectral flatness (0 pure tones, about 0.56 white noise)", &S::flatness, 3, C::Ratio, 1.0, 0.01,
          "reference is noisier", "reference is more tonal (less noisy)" },
        { "attack_s", "s", "attack: time from 10% to 90% of peak level", &S::attackSeconds, 3, C::Ratio, 0.585, 0.01,
          "reference has a slower attack", "reference has a faster attack" },
        { "release_s", "s", "release: from the last moment within 12 dB of peak until 52 dB below peak", &S::releaseSeconds, 3, C::Ratio, 0.585, 0.05,
          "reference rings out longer", "reference dies away sooner" },
        { "width", "0..1", "stereo width: side / (mid + side) energy; 0 mono, 0.5 uncorrelated or one-sided, 1 out of phase", &S::width, 3, C::Linear, 0.08, 0,
          "reference is wider", "reference is narrower" },
        { "correlation", "-1..1", "left/right correlation: 1 mono, 0 unrelated or one side silent, -1 out of phase", &S::correlation, 2, C::Linear, 0.2, 0,
          "reference's channels are more alike", "reference's channels are less alike" },
        { "balance", "-1..1", "left/right balance: -1 all left, +1 all right", &S::balance, 2, C::Linear, 0.15, 0,
          "reference leans further right", "reference leans further left" },
        { "pitch_hz", "Hz", "pitch: median fundamental frequency", &S::pitchHz, 2, C::Cents, 30.0, 0,
          "reference is pitched higher", "reference is pitched lower" },
        { "pitch_clarity", "0..1", "how much of the sound has a clear pitch", &S::pitchClarity, 2, C::Linear, 0.25, 0,
          "reference has a clearer pitch", "reference is less clearly pitched" },
        { "pitch_movement_cents", "cents", "pitch movement: standard deviation around the median (vibrato, glide, drift)", &S::pitchMovementCents, 1, C::Linear, 10.0, 0,
          "reference has more pitch movement", "reference has steadier pitch" },
        { "pitch_range_cents", "cents", "pitch range: 5th to 95th percentile", &S::pitchRangeCents, 0, C::Linear, 30.0, 0,
          "reference covers a wider pitch range", "reference covers a narrower pitch range" },
        { "amp_movement_db", "dB", "volume movement while sounding (tremolo, pumping): detrended standard deviation", &S::ampMovementDb, 2, C::Linear, 1.0, 0,
          "reference has more volume movement", "reference has steadier volume" },
        { "brightness_movement_oct", "oct", "tone movement: standard deviation of brightness over time (filter sweeps, wobble, wavetable motion)", &S::brightnessMovementOct, 3, C::Linear, 0.08, 0,
          "reference's tone moves more over time", "reference's tone is more static" },
        { "spectral_flux", "0..1", "moment-to-moment spectral change (0 static; noise and fast modulation are high)", &S::spectralFlux, 3, C::Linear, 0.03, 0,
          "reference's spectrum changes more from moment to moment", "reference's spectrum is steadier from moment to moment" },
    };
    return defs;
}

} // namespace autosynth::analysis
