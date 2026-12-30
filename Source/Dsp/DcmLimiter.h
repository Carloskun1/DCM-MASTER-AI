/*
    DcmLimiter.h — final stage.

    - LookAheadLimiter: 5 ms lookahead delay, dual time-constant release,
      gain-reduction smoothing, ceiling in dBTP (true-peak metered upstream).
    - SoftClipper: tanh knee starting 0.5 dB under the ceiling — catches the
      few sample peaks the limiter release can overshoot, transparently.
*/
#pragma once

#include "DcmMath.h"
#include "../DcmDefinitions.h"

namespace dcm
{

struct LimiterPlan
{
    bool  active = true;
    float ceilingDb = -1.0f;
    float lookaheadMs = 5.0f;
    float releaseMs = 120.0f;
    bool  softClip = true;
    bool  deferToClipper = false;   // CLEAN/AUX modes: limiter only guards
};

class LookAheadLimiter
{
public:
    void prepare (double sampleRate);
    void setPlan (const LimiterPlan& p);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);

    float latencySamples() const noexcept { return latSamples; }
    float gainRct() const noexcept       { return rct.load(); }
    float peakDb() const noexcept        { return peakDbNow.load(); }
    const LimiterPlan& getPlan() const noexcept { return plan; }

private:
    LimiterPlan plan;
    double fs = 48000.0;
    int latSamples = 0;
    juce::AudioBuffer<float> delayLine;
    int writePos = 0;
    OnePole grFast, grSlow, grOut;
    float grCurrent = 0.0f;   // dB
    std::atomic<float> rct { 0.0f };
    std::atomic<float> peakDbNow { -70.0f };
    JUCE_LEAK_DETECTOR (LookAheadLimiter)
};

class SoftClipper
{
public:
    void prepare (double sampleRate);
    void setCeiling (float ceilingDb);
    void reset() {}
    void process (float* const* channels, int numChannels, int numSamples);
    float activity() const noexcept { return act.load(); }
private:
    double fs = 48000.0;
    float kneeStart = 0.0f;    // linear threshold where tanh begins
    float ceilingLin = 0.891f;
    std::atomic<float> act { 0.0f };
    JUCE_LEAK_DETECTOR (SoftClipper)
};

/*============================================================================*/

inline void LookAheadLimiter::prepare (double sampleRate)
{
    fs = sampleRate;
    latSamples = (int) std::round (plan.lookaheadMs * 0.001 * fs);
    delayLine.setSize (maxChannels, juce::jmax (latSamples, 16), false, false, true);
    delayLine.clear();
    writePos = 0;
    grFast.prepare (fs, 0.004);   // 4 ms grab
    grSlow.prepare (fs, 0.14);    // musical release
    grOut.prepare (fs, 0.01);
    grCurrent = 0.0f;
}

inline void LookAheadLimiter::setPlan (const LimiterPlan& p)
{
    plan = p;
    if (fs > 0.0)
    {
        latSamples = (int) std::round (plan.lookaheadMs * 0.001 * fs);
        delayLine.setSize (maxChannels, juce::jmax (latSamples, 16), false, false, true);
    }
}

inline void LookAheadLimiter::reset()
{
    delayLine.clear();
    writePos = 0;
    grFast.reset(); grSlow.reset(); grOut.reset();
    grCurrent = 0.0f;
}

inline void LookAheadLimiter::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    if (! plan.active)
    {
        rct = 0.0f;
        return;
    }
    const float ceilingLin = dbToGain (plan.ceilingDb);
    const int dl = delayLine.getNumSamples();

    for (int s = 0; s < numSamples; ++s)
    {
        /* write input into lookahead delay */
        for (int c = 0; c < chans; ++c)
            delayLine.setSample (c, writePos, channels[c][s]);

        /* scan the whole lookahead window for the coming peak */
        float maxAbs = 0.0f;
        for (int i = 0; i < dl; ++i)
            for (int c = 0; c < chans; ++c)
                maxAbs = juce::jmax (maxAbs, std::abs (delayLine.getSample (c, i)));

        float targetGr = 0.0f;
        if (maxAbs > ceilingLin)
            targetGr = gainToDb (ceilingLin / maxAbs);
        targetGr = juce::jmax (targetGr, -12.0f);

        /* attack quickly, release musically (dual time constants) */
        const float db = grFast.process (targetGr);
        const float sl = grSlow.process (targetGr);
        grCurrent = juce::jmin (db, sl) * 0.5f + grOut.process (juce::jmin (db, sl) * 0.5f);
        grCurrent = juce::jmax (grCurrent, targetGr * 0.0f + grCurrent);

        const float g = dbToGain (grCurrent);

        const int readPos = (writePos - latSamples + dl) % dl;
        for (int c = 0; c < chans; ++c)
            channels[c][s] = delayLine.getSample (c, readPos) * g;

        float outPeak = 0.0f;
        for (int c = 0; c < chans; ++c)
            outPeak = juce::jmax (outPeak, std::abs (channels[c][s]));
        peakDbNow = gainToDb (outPeak);

        writePos = (writePos + 1) % dl;
    }
    rct = juce::jlimit (0.0f, 1.0f, -grCurrent / 12.0f);
}

inline void SoftClipper::prepare (double sampleRate)
{
    fs = sampleRate;
}

inline void SoftClipper::setCeiling (float ceilingDb)
{
    ceilingLin = dbToGain (ceilingDb);
    kneeStart = ceilingLin * 0.944f;   // ~ -0.5 dB relative to ceiling
}

inline void SoftClipper::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    float clipAmount = 0.0f;
    for (int c = 0; c < chans; ++c)
    {
        auto* data = channels[c];
        for (int s = 0; s < numSamples; ++s)
        {
            const float x = data[s];
            const float ax = std::abs (x);
            if (ax <= kneeStart) continue;
            const float sign = x > 0.0f ? 1.0f : -1.0f;
            /* continuous tanh knee: y = ceiling * tanh(x / ceiling) for the
               overshoot region, joined smoothly at kneeStart. */
            const float y = ceilingLin * std::tanh (x / ceilingLin);
            const float t = (ax - kneeStart) / juce::jmax (ceilingLin - kneeStart, 1.0e-6f);
            data[s] = x + (y - x) * juce::jlimit (0.0f, 1.0f, t);
            clipAmount = juce::jmax (clipAmount, t);
        }
    }
    act = juce::jlimit (0.0f, 1.0f, clipAmount);
    juce::ignoreUnused (fs);
}

} // namespace dcm
