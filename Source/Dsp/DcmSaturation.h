/*
    DcmSaturation.h — harmonic processing.

    - Saturator: tube (asymmetric triode-style) and tape (soft, hysteresis-
      flavoured) waveshapers with plan-driven drive; output-matched so level
      stays ~constant across drive settings.
    - Exciter: high band (5-14 kHz) harmonic generation (2nd+3rd order) mixed
      back at plan level — air without EQ boost.
*/
#pragma once

#include "DcmMath.h"
#include "../DcmDefinitions.h"

namespace dcm
{

struct SaturationPlan
{
    bool active = false;
    SaturationType type = SaturationType::Tube;
    float driveDb = 3.0f;      // 0..12
};

class Saturator
{
public:
    void prepare (double sampleRate) { fs = sampleRate; }
    void setPlan (const SaturationPlan& p) { plan = p; }
    void reset() {}
    void process (float* const* channels, int numChannels, int numSamples);
    float driveAmount() const noexcept { return driveAct.load(); }
private:
    SaturationPlan plan;
    double fs = 48000.0;
    std::atomic<float> driveAct { 0.0f };
    JUCE_LEAK_DETECTOR (Saturator)
};

struct ExciterPlan
{
    bool  active = false;
    float crossoverHz = 5000.0f;
    float amount = 0.25f;      // 0..1
    float upperHz = 14000.0f;
};

class Exciter
{
public:
    void prepare (double sampleRate);
    void setPlan (const ExciterPlan& p);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);
    float level() const noexcept { return levelAct.load(); }
private:
    ExciterPlan plan;
    double fs = 48000.0;
    Biquad hp[maxChannels], lp[maxChannels];
    std::atomic<float> levelAct { 0.0f };
    JUCE_LEAK_DETECTOR (Exciter)
};

/*============================================================================*/

inline void Saturator::process (float* const* channels, int numChannels, int numSamples)
{
    if (! plan.active || plan.driveDb < 0.05f) { driveAct = 0.0f; return; }
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    const float drive = dbToGain (plan.driveDb * 2.0f);          // pre-emphasis
    const float norm  = dbToGain (-plan.driveDb * 1.9f);         // level match
    driveAct = juce::jlimit (0.0f, 1.0f, plan.driveDb / 12.0f);

    for (int c = 0; c < chans; ++c)
    {
        auto* data = channels[c];
        for (int s = 0; s < numSamples; ++s)
        {
            const float x = data[s] * drive;
            float y;
            if (plan.type == SaturationType::Tube)
            {
                /* asymmetric: brighter positive flank (even harmonics) */
                const float xp = x * (1.0f + 0.18f);
                const float xn = x * (1.0f - 0.10f);
                y = 0.62f * std::tanh (xp) + 0.38f * std::tanh (xn * 0.85f);
            }
            else
            {
                /* tape: soft symmetric compression + gentle 2nd order */
                y = std::tanh (x * 0.9f) * 0.92f + 0.08f * std::sin (x);
            }
            data[s] = y * norm;
        }
    }
    juce::ignoreUnused (fs);
}

inline void Exciter::prepare (double sampleRate)
{
    fs = sampleRate;
    setPlan (plan);
}

inline void Exciter::setPlan (const ExciterPlan& p)
{
    plan = p;
    if (fs <= 0.0) return;
    for (int c = 0; c < maxChannels; ++c)
    {
        hp[c].makeHighPass (fs, plan.crossoverHz, 0.707);
        lp[c].makeLowPass  (fs, juce::jmin ((double) plan.upperHz, fs * 0.49), 0.707);
    }
}

inline void Exciter::reset()
{
    for (int c = 0; c < maxChannels; ++c) { hp[c].reset(); lp[c].reset(); }
}

inline void Exciter::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    if (! plan.active || plan.amount < 0.005f) { levelAct = 0.0f; return; }
    levelAct = plan.amount;

    for (int c = 0; c < chans; ++c)
    {
        auto* data = channels[c];
        for (int s = 0; s < numSamples; ++s)
        {
            const float high = lp[c].process (hp[c].process (data[s]));
            /* 2nd + 3rd order harmonics of the high band */
            const float h2 = high * std::abs (high);
            const float h3 = high * high * high * 0.6f;
            const float gen = (h2 * 1.6f + h3) * plan.amount * 3.0f;
            data[s] = data[s] + juce::jlimit (-0.5f, 0.5f, gen);
        }
    }
}

} // namespace dcm
