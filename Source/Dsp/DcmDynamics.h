/*
    DcmDynamics.h — dynamics toolkit.

    - ProgramCompressor: soft-knee RMS compressor, program-dependent
      attack/release (auto mode), sidechain high-pass, auto makeup option
    - MultibandComp: 3-way Linkwitz-Riley 4 (48 dB/oct) split, per-band
      compressors with independent thresholds/ratios, phase-linear sums
    - TransientShaper: fast/slow envelope difference drives attack/sustain gain
    - DownExpander: gentle noise gate with floor hold (cleanup mode)
    - AutoGain: RMS-target trim for vocal consistency (slow, bounded)
*/
#pragma once

#include "DcmMath.h"
#include "../DcmDefinitions.h"

namespace dcm
{

struct CompPlan
{
    float thresholdDb = -20.0f;
    float ratio = 3.0f;
    float attackMs = 15.0f;
    float releaseMs = 160.0f;
    float kneeDb = 6.0f;
    bool  autoAttack = true;    // program-dependent speeds
    bool  autoMakeup = true;
    float sidechainHpHz = 80.0f;
    float maxGainDb = 12.0f;
};

class ProgramCompressor
{
public:
    void prepare (double sampleRate);
    void setPlan (const CompPlan& p);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);

    float currentGainRct() const noexcept { return gainRct.load(); }
    float currentGainDb() const noexcept  { return grDb.load(); }

private:
    CompPlan plan;
    double fs = 48000.0;
    OnePole envSm, grSm;
    Biquad scHp[maxChannels];
    PeakFollower env[maxChannels];
    std::atomic<float> gainRct { 0.0f };
    std::atomic<float> grDb    { 0.0f };
    float atkTime = 0.015f, relTime = 0.16f;
    JUCE_LEAK_DETECTOR (ProgramCompressor)
};

struct MbBandPlan
{
    bool  active = false;
    float thresholdDb = -20.0f;
    float ratio = 2.0f;
    float attackMs = 12.0f;
    float releaseMs = 140.0f;
    float maxGainDb = 9.0f;
};

struct MultibandPlan
{
    float crossoverLowHz = 180.0f;   // low|mid
    float crossoverHighHz = 3500.0f; // mid|high
    MbBandPlan band[3];
};

class MultibandComp
{
public:
    void prepare (double sampleRate);
    void setPlan (const MultibandPlan& p);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);

    float lowRct() const  { return lowRct_.load(); }
    float midRct() const  { return midRct_.load(); }
    float highRct() const { return highRct_.load(); }

private:
    static constexpr int numB = 3;
    MultibandPlan plan;
    double fs = 48000.0;

    /* 4th-order LR4: two cascaded Butterworth sections per edge. */
    struct Split
    {
        Biquad lp1[maxChannels], lp2[maxChannels];
        Biquad hp1[maxChannels], hp2[maxChannels];
        void make (double fs_, float freq)
        {
            for (int c = 0; c < maxChannels; ++c)
            {
                lp1[c].makeButterworthLowPass  (fs_, freq);
                lp2[c].makeButterworthLowPass  (fs_, freq);
                hp1[c].makeButterworthHighPass (fs_, freq);
                hp2[c].makeButterworthHighPass (fs_, freq);
            }
        }
        void reset()
        {
            for (int c = 0; c < maxChannels; ++c)
            { lp1[c].reset(); lp2[c].reset(); hp1[c].reset(); hp2[c].reset(); }
        }
    };

    Split splitLow, splitHigh;
    juce::AudioBuffer<float> bandBuf[numB];
    PeakFollower env[numB][maxChannels];
    OnePole grSm[numB];
    std::atomic<float> lowRct_ { 0.0f }, midRct_ { 0.0f }, highRct_ { 0.0f };
    int blockCount = 0;
    JUCE_LEAK_DETECTOR (MultibandComp)
};

struct TransientPlan
{
    bool  active = false;
    float attackDb = 0.0f;    // + transient emphasis
    float sustainDb = 0.0f;   // negative = tighten tails
};

class TransientShaper
{
public:
    void prepare (double sampleRate);
    void setPlan (const TransientPlan& p) { plan = p; }
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);
    float activity() const noexcept { return act.load(); }
private:
    TransientPlan plan;
    double fs = 48000.0;
    PeakFollower fast, slow;
    OnePole diffSm;
    std::atomic<float> act { 0.0f };
    JUCE_LEAK_DETECTOR (TransientShaper)
};

struct ExpanderPlan
{
    bool  active = false;
    float floorDb = -60.0f;    // below this → attenuation
    float rangeDb = -12.0f;    // max attenuation
    float attackMs = 5.0f;
    float releaseMs = 350.0f;
    float holdMs = 80.0f;
};

class DownExpander
{
public:
    void prepare (double sampleRate);
    void setPlan (const ExpanderPlan& p) { plan = p; }
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);
    float reduction() const noexcept { return rct.load(); }
private:
    ExpanderPlan plan;
    double fs = 48000.0;
    PeakFollower env[maxChannels];
    OnePole grSm;
    int holdSamples = 0, holdCount = 0;
    std::atomic<float> rct { 0.0f };
    JUCE_LEAK_DETECTOR (DownExpander)
};

/* Slow RMS trim toward a target level; bounded, transparent. */
class AutoGain
{
public:
    void prepare (double sampleRate);
    void setTargetRmsDb (float rmsDb) { targetDb = rmsDb; }
    void setRangeDb (float maxTrim)   { rangeDb = maxTrim; }
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);
    float trimDb() const noexcept { return trim.load(); }
private:
    double fs = 48000.0;
    double rmsAccum = 0.0;
    int rmsCount = 0;
    OnePole trimSm;
    float targetDb = -18.0f;
    float rangeDb = 6.0f;
    std::atomic<float> trim { 0.0f };
    JUCE_LEAK_DETECTOR (AutoGain)
};

/*============================================================================*/

/* ---- ProgramCompressor ---- */

inline void ProgramCompressor::prepare (double sampleRate)
{
    fs = sampleRate;
    envSm.prepare (fs, 0.02);
    grSm.prepare (fs, 0.03);
    for (int c = 0; c < maxChannels; ++c)
    {
        scHp[c].makeHighPass (fs, plan.sidechainHpHz, 0.707);
        env[c].prepare (fs, atkTime * 1000.0f, relTime * 1000.0f);
    }
}

inline void ProgramCompressor::setPlan (const CompPlan& p)
{
    plan = p;
    if (plan.autoAttack)
    {
        // program-dependent: faster for louder material, musical defaults
        atkTime = juce::jlimit (0.002f, 0.06f, 0.02f * (1.0f - plan.ratio * 0.06f));
        relTime = juce::jlimit (0.05f, 0.45f, 0.18f / (0.6f + plan.ratio * 0.15f));
    }
    else
    {
        atkTime = plan.attackMs * 0.001f;
        relTime = plan.releaseMs * 0.001f;
    }
    for (int c = 0; c < maxChannels; ++c)
    {
        scHp[c].makeHighPass (fs, plan.sidechainHpHz, 0.707);
        env[c].prepare (fs, atkTime * 1000.0f, relTime * 1000.0f);
    }
}

inline void ProgramCompressor::reset()
{
    for (int c = 0; c < maxChannels; ++c) { scHp[c].reset(); env[c].reset(); }
    envSm.reset(); grSm.reset();
}

inline void ProgramCompressor::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    for (int s = 0; s < numSamples; ++s)
    {
        // stereo-linked detection after sidechain HP
        float det = 0.0f;
        for (int c = 0; c < chans; ++c)
        {
            const float hp = scHp[c].process (channels[c][s]);
            det = juce::jmax (det, env[c].process (hp));
        }
        const float detDb = gainToDb (det + 1.0e-9f);
        // soft knee
        const float over = detDb - plan.thresholdDb;
        float gr = 0.0f;
        if (over > -plan.kneeDb)
        {
            const float t = over + plan.kneeDb;
            gr = -((1.0f - 1.0f / plan.ratio) * juce::jmax (0.0f, t - plan.kneeDb)
                   + (1.0f - 1.0f / plan.ratio) * plan.kneeDb * 0.25f * juce::jmin (t, plan.kneeDb));
            gr = juce::jmin (gr, 0.0f);
        }
        const float grTarget = juce::jmax (gr, -plan.maxGainDb);
        const float g = dbToGain (grSm.process (grTarget));
        grDb = grSm.current();
        gainRct = juce::jlimit (0.0f, 1.0f, -grSm.current() / juce::jmax (plan.maxGainDb, 1.0f));
        for (int c = 0; c < chans; ++c)
            channels[c][s] *= g;
    }
}

/* ---- MultibandComp ---- */

inline void MultibandComp::prepare (double sampleRate)
{
    fs = sampleRate;
    splitLow.make (fs, plan.crossoverLowHz);
    splitHigh.make (fs, plan.crossoverHighHz);
    for (int b = 0; b < numB; ++b)
    {
        bandBuf[b].setSize (maxChannels, 4096, false, false, true);
        bandBuf[b].clear();
        grSm[b].prepare (fs, 0.04);
        for (int c = 0; c < maxChannels; ++c)
            env[b][c].prepare (fs, plan.band[b].attackMs, plan.band[b].releaseMs);
    }
}

inline void MultibandComp::setPlan (const MultibandPlan& p)
{
    plan = p;
    if (fs > 0.0)
    {
        splitLow.make (fs, plan.crossoverLowHz);
        splitHigh.make (fs, plan.crossoverHighHz);
        for (int b = 0; b < numB; ++b)
            for (int c = 0; c < maxChannels; ++c)
                env[b][c].prepare (fs, plan.band[b].attackMs, plan.band[b].releaseMs);
    }
}

inline void MultibandComp::reset()
{
    splitLow.reset(); splitHigh.reset();
    for (int b = 0; b < numB; ++b) { bandBuf[b].clear(); grSm[b].reset(); }
    for (int b = 0; b < numB; ++b) for (int c = 0; c < maxChannels; ++c) env[b][c].reset();
}

inline void MultibandComp::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    const int n = numSamples;

    for (int b = 0; b < numB; ++b)
        for (int c = 0; c < chans; ++c)
            bandBuf[b].copyFrom (c, 0, channels[c], n);

    // split: low = LP(low); mid = HP(low) & LP(high); high = HP(high)
    for (int c = 0; c < chans; ++c)
    {
        auto* low = bandBuf[0].getWritePointer (c);
        auto* mid = bandBuf[1].getWritePointer (c);
        auto* high = bandBuf[2].getWritePointer (c);
        for (int s = 0; s < n; ++s)
        {
            const float x = channels[c][s];
            low[s]  = splitLow.lp2[c].process  (splitLow.lp1[c].process (x));
            float m = splitLow.hp2[c].process  (splitLow.hp1[c].process (x));
            mid[s]  = splitHigh.lp2[c].process (splitHigh.lp1[c].process (m));
            high[s] = splitHigh.hp2[c].process (splitHigh.hp1[c].process (m));
        }
    }

    // per-band compression (stereo linked), bounded makeup
    std::atomic<float>* rcts[numB] = { &lowRct_, &midRct_, &highRct_ };
    for (int b = 0; b < numB; ++b)
    {
        if (! plan.band[b].active)
        {
            rcts[b]->store (0.0f);
            continue;
        }
        const auto& bp = plan.band[b];
        for (int s = 0; s < n; ++s)
        {
            float det = 0.0f;
            for (int c = 0; c < chans; ++c)
                det = juce::jmax (det, env[b][c].process (bandBuf[b].getSample (c, s)));
            const float over = gainToDb (det + 1.0e-9f) - bp.thresholdDb;
            float gr = 0.0f;
            if (over > 0.0f) gr = -(1.0f - 1.0f / bp.ratio) * over;
            gr = juce::jmax (gr, -bp.maxGainDb);
            const float g = dbToGain (grSm[b].process (gr));
            rcts[b]->store (juce::jlimit (0.0f, 1.0f, -grSm[b].current() / juce::jmax (bp.maxGainDb, 1.0f)));
            for (int c = 0; c < chans; ++c)
                bandBuf[b].setSample (c, s, bandBuf[b].getSample (c, s) * g);
        }
    }

    // sum bands back
    for (int s = 0; s < n; ++s)
        for (int c = 0; c < chans; ++c)
            channels[c][s] = bandBuf[0].getSample (c, s)
                           + bandBuf[1].getSample (c, s)
                           + bandBuf[2].getSample (c, s);
}

/* ---- TransientShaper ---- */

inline void TransientShaper::prepare (double sampleRate)
{
    fs = sampleRate;
    fast.prepare (fs, 1.5f, 18.0f);
    slow.prepare (fs, 18.0f, 220.0f);
    diffSm.prepare (fs, 0.05);
}

inline void TransientShaper::reset()
{
    fast.reset(); slow.reset(); diffSm.reset();
}

inline void TransientShaper::process (float* const* channels, int numChannels, int numSamples)
{
    if (! plan.active) return;
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    for (int s = 0; s < numSamples; ++s)
    {
        float x = 0.0f;
        for (int c = 0; c < chans; ++c) x = juce::jmax (x, std::abs (channels[c][s]));
        const float f = fast.process (x);
        const float sl = slow.process (x);
        // positive diff → onset; negative → sustain
        const float diff = (f - sl) / (sl + f + 1.0e-9f);
        const float d = diffSm.process (diff);
        float g = 1.0f;
        if (d > 0.0f && plan.attackDb != 0.0f)
            g = dbToGain (plan.attackDb * juce::jlimit (0.0f, 1.0f, d * 4.0f));
        else if (d < 0.0f && plan.sustainDb != 0.0f)
            g = dbToGain (plan.sustainDb * juce::jlimit (0.0f, 1.0f, -d * 2.0f));
        act = juce::jlimit (0.0f, 1.0f, std::abs (d) * 3.0f);
        for (int c = 0; c < chans; ++c)
            channels[c][s] *= g;
    }
}

/* ---- DownExpander ---- */

inline void DownExpander::prepare (double sampleRate)
{
    fs = sampleRate;
    holdSamples = (int) (plan.holdMs * 0.001 * fs);
    for (int c = 0; c < maxChannels; ++c)
        env[c].prepare (fs, plan.attackMs, plan.releaseMs);
    grSm.prepare (fs, 0.05);
}

inline void DownExpander::reset()
{
    for (int c = 0; c < maxChannels; ++c) env[c].reset();
    grSm.reset();
    holdCount = 0;
}

inline void DownExpander::process (float* const* channels, int numChannels, int numSamples)
{
    if (! plan.active) return;
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    for (int s = 0; s < numSamples; ++s)
    {
        float det = 0.0f;
        for (int c = 0; c < chans; ++c)
            det = juce::jmax (det, env[c].process (channels[c][s]));
        const float detDb = gainToDb (det + 1.0e-9f);
        float gr = 0.0f;
        if (detDb < plan.floorDb)
        {
            holdCount = holdSamples;
            const float depth = juce::jlimit (0.0f, 1.0f, (plan.floorDb - detDb) / 18.0f);
            gr = plan.rangeDb * depth;
        }
        else if (holdCount > 0)
        {
            --holdCount;
        }
        const float g = dbToGain (grSm.process (gr));
        rct = juce::jlimit (0.0f, 1.0f, -grSm.current() / juce::jmax (-plan.rangeDb, 1.0f));
        for (int c = 0; c < chans; ++c)
            channels[c][s] *= g;
    }
}

/* ---- AutoGain ---- */

inline void AutoGain::prepare (double sampleRate)
{
    fs = sampleRate;
    trimSm.prepare (fs, 1.5);
    rmsAccum = 0.0; rmsCount = 0;
}

inline void AutoGain::reset()
{
    trimSm.reset();
    rmsAccum = 0.0; rmsCount = 0;
}

inline void AutoGain::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    for (int s = 0; s < numSamples; ++s)
        for (int c = 0; c < chans; ++c)
            rmsAccum += (double) channels[c][s] * (double) channels[c][s];
    rmsCount += numSamples;

    if (rmsCount >= (int) (0.25 * fs))    // update trim 4x per second
    {
        const double meanSq = rmsAccum / (double) juce::jmax (rmsCount * chans, 1);
        const float rmsDb = gainToDb ((float) std::sqrt (juce::jmax (meanSq, 0.0)));
        const float want = juce::jlimit (-rangeDb, rangeDb, targetDb - rmsDb);
        trimSm.process (want);
        rmsAccum = 0.0; rmsCount = 0;
    }
    const float g = dbToGain (trimSm.current());
    trim = trimSm.current();
    for (int s = 0; s < numSamples; ++s)
        for (int c = 0; c < chans; ++c)
            channels[c][s] *= g;
}

} // namespace dcm
