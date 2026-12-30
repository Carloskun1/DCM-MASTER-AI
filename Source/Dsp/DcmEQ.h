/*
    DcmEQ.h — intelligent equaliser.

    - 6 parametric bands (2 shelves, 4 peaks) with plan-driven gains
    - dynamic mode on mud/harsh bands: band-energy sidechain deepens the cut
      only while energy is present (preserves natural character)
    - high pass / low cut
    - up to 3 automatic resonance suppression notches
    - de-esser: gain riding the 5.5-8.5 kHz sibilance band
    Coefficients update per block with slewed gains (per-block update is
    inaudible at sub-millisecond slews); analysis uses dedicated filters
    that are reset each block, so the audio path filters exactly once.
*/
#pragma once

#include "DcmMath.h"
#include "../DcmDefinitions.h"

namespace dcm
{

struct EqBandPlan
{
    float freq = 1000.0f;
    float gainDb = 0.0f;
    float q = 0.9f;
    bool  dynamic = false;
    float dynamicDb = 0.0f;   // extra cut when band is active (negative)
};

struct EqPlan
{
    float highPassHz = 24.0f;
    float lowPassHz = 20500.0f;
    EqBandPlan bands[6];
    int   numNotches = 0;
    float notchFreq[3] = { 0, 0, 0 };
    float notchGainDb[3] = { 0, 0, 0 };
    float notchQ[3] = { 8.0f, 8.0f, 8.0f };
    float deEssThresholdDb = -6.0f;
    float deEssReductionDb = 0.0f;    // 0 = off
    float deEssFreq = 6500.0f;
};

class IntelligentEQ
{
public:
    void prepare (double sampleRate);
    void setPlan (const EqPlan& plan);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);

    float deEssGainRct() const noexcept { return deEssRct.load(); }
    float dynamicRct() const noexcept   { return dynRct.load(); }

private:
    static constexpr int numBands = 6;

    struct FilterSet
    {
        Biquad hp, lp;
        Biquad band[numBands];
        Biquad notch[3];
        Biquad essHp, essLp;
        void reset()
        {
            hp.reset(); lp.reset();
            for (auto& b : band) b.reset();
            for (auto& n : notch) n.reset();
            essHp.reset(); essLp.reset();
        }
    };

    void buildFilters (FilterSet& f, const float gains[numBands]) const;

    FilterSet apply[maxChannels];   // audio path
    FilterSet probe;                // analysis path (reset each block)

    PeakFollower bandEnv[numBands];
    PeakFollower essEnv;

    EqPlan plan;
    double fs = 48000.0;
    float  slewedGain[numBands] {};
    std::atomic<float> deEssRct { 0.0f };
    std::atomic<float> dynRct   { 0.0f };
    bool enabled = false;

    static void buildBand (Biquad& bq, int index, double fs_, float freq,
                           float gainDb, float q);
    JUCE_LEAK_DETECTOR (IntelligentEQ)
};

/*============================================================================*/

inline void IntelligentEQ::buildBand (Biquad& bq, int index, double fs_,
                                      float freq, float gainDb, float q)
{
    if (index == 0)      bq.makeLowShelf  (fs_, freq, gainDb, q);
    else if (index == 5) bq.makeHighShelf (fs_, freq, gainDb, q);
    else                 bq.makePeak      (fs_, freq, gainDb, q);
}

inline void IntelligentEQ::buildFilters (FilterSet& f, const float gains[numBands]) const
{
    f.hp.makeHighPass (fs, plan.highPassHz, 0.707);
    f.lp.makeLowPass  (fs, juce::jmin ((double) plan.lowPassHz, fs * 0.49), 0.707);
    for (int b = 0; b < numBands; ++b)
        buildBand (f.band[b], b, fs, plan.bands[b].freq, gains[b], plan.bands[b].q);
    for (int n = 0; n < 3; ++n)
    {
        if (n < plan.numNotches && plan.notchGainDb[n] < -0.5f && plan.notchFreq[n] > 20.0f)
            f.notch[n].makePeak (fs, plan.notchFreq[n], plan.notchGainDb[n], plan.notchQ[n]);
        else
            f.notch[n].makeIdentity();
    }
    f.essHp.makeHighPass (fs, plan.deEssFreq * 0.75, 0.9);
    f.essLp.makeLowPass  (fs, juce::jmin ((double) plan.deEssFreq * 2.2, fs * 0.49), 0.9);
}

inline void IntelligentEQ::prepare (double sampleRate)
{
    fs = sampleRate;
    for (auto& g : slewedGain) g = 0.0f;
    for (int i = 0; i < numBands; ++i)
        bandEnv[i].prepare (fs, 20.0f, 120.0f);
    essEnv.prepare (fs, 1.0f, 60.0f);
    buildFilters (probe, slewedGain);
    for (int c = 0; c < maxChannels; ++c) buildFilters (apply[c], slewedGain);
}

inline void IntelligentEQ::setPlan (const EqPlan& p)
{
    plan = p;
    enabled = true;
    buildFilters (probe, slewedGain);
    for (int c = 0; c < maxChannels; ++c) buildFilters (apply[c], slewedGain);
}

inline void IntelligentEQ::reset()
{
    for (int c = 0; c < maxChannels; ++c) apply[c].reset();
    probe.reset();
    for (auto& e : bandEnv) e.reset();
    essEnv.reset();
    deEssRct = 0.0f;
    dynRct = 0.0f;
}

inline void IntelligentEQ::process (float* const* channels, int numChannels, int numSamples)
{
    if (! enabled) return;
    const int chans = juce::jlimit (1, maxChannels, numChannels);

    /* ---- 1. analysis: band + sibilance energies (probe reset per block) ---- */
    float bandE[numBands] {};
    float essE = 0.0f;
    for (int c = 0; c < chans; ++c)
        for (int s = 0; s < numSamples; ++s)
        {
            const float x = channels[c][s];
            for (int b = 0; b < numBands; ++b)
            {
                const float v = probe.band[b].process (x);
                bandE[b] += v * v;
            }
            essE += probe.essLp.process (probe.essHp.process (x));
        }
    probe.reset();

    const float norm = 1.0f / (float) juce::jmax (numSamples * chans, 1);
    for (int b = 0; b < numBands; ++b) bandE[b] *= norm;
    essE *= norm;

    /* ---- 2. decide effective band gains for this block ---- */
    float effGain[numBands];
    float totalDynCut = 0.0f;
    for (int b = 0; b < numBands; ++b)
    {
        effGain[b] = plan.bands[b].gainDb;
        if (plan.bands[b].dynamic && plan.bands[b].dynamicDb < -0.05f)
        {
            const float envDb = gainToDb (bandEnv[b].process (std::sqrt (bandE[b]) * 4.0f + 1.0e-9f));
            const float depth = juce::jlimit (0.0f, 1.0f, (envDb + 45.0f) / 30.0f);
            const float cut = plan.bands[b].dynamicDb * depth;
            effGain[b] += cut;
            totalDynCut += std::abs (cut);
        }
    }

    float essCutDb = 0.0f;
    if (plan.deEssReductionDb > 0.05f)
    {
        const float essDb = gainToDb (essEnv.process (std::sqrt (essE) * 4.0f + 1.0e-9f));
        essCutDb = juce::jlimit (0.0f, plan.deEssReductionDb,
                                 (essDb - plan.deEssThresholdDb) * 0.9f);
    }
    deEssRct = plan.deEssReductionDb > 0.01f
                 ? essCutDb / plan.deEssReductionDb : 0.0f;
    dynRct = juce::jlimit (0.0f, 1.0f, totalDynCut / 3.0f);

    /* ---- 3. rebuild apply filters with slewing gains, single audio pass ---- */
    for (int b = 0; b < numBands; ++b)
        slewedGain[b] += 0.25f * (effGain[b] - slewedGain[b]);

    for (int c = 0; c < chans; ++c)
    {
        auto& f = apply[c];
        buildFilters (f, slewedGain);
        auto* data = channels[c];
        const float essGain = dbToGain (-essCutDb);
        for (int s = 0; s < numSamples; ++s)
        {
            float x = data[s];
            x = f.hp.process (x);
            for (int b = 0; b < numBands; ++b) x = f.band[b].process (x);
            for (int n = 0; n < 3; ++n)        x = f.notch[n].process (x);
            x = f.lp.process (x);
            data[s] = x * essGain;
        }
    }
}

} // namespace dcm
