/*
    DcmMath.h — small numeric helpers shared by DSP, AI and UI layers.
*/
#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

namespace dcm
{

inline float dbToGain (float db)  { return std::pow (10.0f, db / 20.0f); }
inline float gainToDb (float g)   { return 20.0f * std::log10 (juce::jmax (g, 1.0e-9f)); }

inline float clamp01 (float v)    { return juce::jlimit (0.0f, 1.0f, v); }

/* One-pole smoother for parameter values and envelopes. */
class OnePole
{
public:
    void prepare (double sampleRate, double timeSeconds)
    {
        const double t = juce::jmax (timeSeconds, 1.0e-4);
        coef = (float) std::exp (-1.0 / (sampleRate * t));
        reset();
    }
    void reset() { z = 0.0f; }
    void snap (float v) { z = v; }
    inline float process (float target)
    {
        z = target + coef * (z - target);
        return z;
    }
    float current() const { return z; }
private:
    float coef = 0.0f;
    float z = 0.0f;
};

/* Peak (max of abs) envelope follower with separate attack/release. */
class PeakFollower
{
public:
    void prepare (double sampleRate, float attackMs, float releaseMs)
    {
        aCoef = std::exp (-1.0 / (sampleRate * attackMs  * 0.001f));
        rCoef = std::exp (-1.0 / (sampleRate * releaseMs * 0.001f));
        env = 0.0f;
    }
    inline float process (float x)
    {
        const float ax = std::abs (x);
        const float c  = ax > env ? aCoef : rCoef;
        env = ax + c * (env - ax);
        return env;
    }
    float current() const { return env; }
    void reset() { env = 0.0f; }
private:
    float aCoef = 0.0f, rCoef = 0.0f, env = 0.0f;
};

/* RBJ audio-EQ-cookbook biquad section, double precision, TDF-II. */
struct Biquad
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 1.0;
    double z1 = 0.0, z2 = 0.0;

    void makeIdentity()
    {
        b0 = 1.0; b1 = 0.0; b2 = 0.0; a1 = 0.0; a2 = 1.0;
        reset();
    }

    void makePeak (double fs, double f0, double gainDb, double q)
    {
        const double A     = std::pow (10.0, gainDb / 40.0);
        const double w0    = 2.0 * juce::MathConstants<double>::pi * f0 / fs;
        const double cw    = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw / (2.0 * q);
        b0 = 1.0 + alpha * A;
        b1 = -2.0 * cw;
        b2 = 1.0 - alpha * A;
        const double a0 = 1.0 + alpha / A;
        a1 = -2.0 * cw;
        a2 = 1.0 - alpha / A;
        normalise (a0);
    }

    void makeLowShelf (double fs, double f0, double gainDb, double q)
    {
        const double A  = std::pow (10.0, gainDb / 40.0);
        const double w0 = 2.0 * juce::MathConstants<double>::pi * f0 / fs;
        const double cw = std::cos (w0), sw = std::sin (w0);
        const double sq = 2.0 * std::sqrt (A) * q * sw;    // slope-like S term
        b0 =        A * ( (A + 1.0) - (A - 1.0) * cw + sq );
        b1 = 2.0 * A * ( (A - 1.0) - (A + 1.0) * cw );
        b2 =        A * ( (A + 1.0) - (A - 1.0) * cw - sq );
        const double a0 =          (A + 1.0) + (A - 1.0) * cw + sq;
        a1 =     -2.0 * ( (A - 1.0) + (A + 1.0) * cw );
        a2 =          (A + 1.0) + (A - 1.0) * cw - sq;
        normalise (a0);
    }

    void makeHighShelf (double fs, double f0, double gainDb, double q)
    {
        const double A  = std::pow (10.0, gainDb / 40.0);
        const double w0 = 2.0 * juce::MathConstants<double>::pi * f0 / fs;
        const double cw = std::cos (w0), sw = std::sin (w0);
        const double sq = 2.0 * std::sqrt (A) * q * sw;
        b0 =        A * ( (A + 1.0) + (A - 1.0) * cw + sq );
        b1 = -2.0 * A * ( (A - 1.0) + (A + 1.0) * cw );
        b2 =        A * ( (A + 1.0) + (A - 1.0) * cw - sq );
        const double a0 =          (A + 1.0) - (A - 1.0) * cw + sq;
        a1 =      2.0 * ( (A - 1.0) - (A + 1.0) * cw );
        a2 =          (A + 1.0) - (A - 1.0) * cw - sq;
        normalise (a0);
    }

    void makeHighPass (double fs, double f0, double q)
    {
        const double w0    = 2.0 * juce::MathConstants<double>::pi * f0 / fs;
        const double cw    = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw / (2.0 * q);
        b0 =  (1.0 + cw) * 0.5;
        b1 = -(1.0 + cw);
        b2 =  (1.0 + cw) * 0.5;
        const double a0 = 1.0 + alpha;
        a1 = -2.0 * cw;
        a2 = 1.0 - alpha;
        normalise (a0);
    }

    void makeLowPass (double fs, double f0, double q)
    {
        const double w0    = 2.0 * juce::MathConstants<double>::pi * f0 / fs;
        const double cw    = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw / (2.0 * q);
        b0 = (1.0 - cw) * 0.5;
        b1 =  1.0 - cw;
        b2 = (1.0 - cw) * 0.5;
        const double a0 = 1.0 + alpha;
        a1 = -2.0 * cw;
        a2 = 1.0 - alpha;
        normalise (a0);
    }

    void makeNotch (double fs, double f0, double q)
    {
        const double w0    = 2.0 * juce::MathConstants<double>::pi * f0 / fs;
        const double cw    = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw / (2.0 * q);
        b0 = 1.0;
        b1 = -2.0 * cw;
        b2 = 1.0;
        const double a0 = 1.0 + alpha;
        a1 = -2.0 * cw;
        a2 = 1.0 - alpha;
        normalise (a0);
    }

    /* Linkwitz-Riley 4th-order sections (two cascaded Butterworth). */
    void makeButterworthLowPass (double fs, double f0)
    {
        makeLowPass (fs, f0, std::sqrt (2.0) * 0.5);
    }
    void makeButterworthHighPass (double fs, double f0)
    {
        makeHighPass (fs, f0, std::sqrt (2.0) * 0.5);
    }

    inline float process (float x)
    {
        const double y = (double) b0 * x + z1;
        z1 = (double) b1 * x - (double) a1 * y + z2;
        z2 = (double) b2 * x - (double) a2 * y;
        return (float) y;
    }

    void reset() { z1 = z2 = 0.0; }

private:
    void normalise (double a0)
    {
        b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
    }
};

/* 2:1 downsampling helper for cheap FFT analysis frames. */
inline float meanOf (const float* data, int n)
{
    if (n <= 0) return 0.0f;
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += data[i];
    return (float) (s / n);
}

} // namespace dcm
