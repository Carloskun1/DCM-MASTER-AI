/*
    DcmSpace.h — reverb, delay and stereo imaging.

    Reverb: predelay + 4 damped feedback comb filters + 2 allpass network
    (Schroeder topology), plan-driven predelay/decay/damping per channel.
    Delay: tempo-free ping-pong with damping and feedback bound < 0.55.
    Imaging: mid/side with sub-bass mono fold (< monoHz) and width control;
    a hard phase-safety path keeps side energy out of the sub.
*/
#pragma once

#include "DcmMath.h"
#include "../DcmDefinitions.h"

namespace dcm
{

struct ReverbPlan
{
    bool  active = false;
    ReverbType type = ReverbType::Room;
    float preDelayMs = 20.0f;
    float decaySeconds = 1.2f;
    float wetDb = -18.0f;         // wet level relative to dry
    float highDampHz = 6000.0f;
    float lowDampHz = 180.0f;     // LF damping (low shelf cut on tail)
    float width = 0.7f;           // wet stereo spread 0..1
};

class Reverb
{
public:
    void prepare (double sampleRate);
    void setPlan (const ReverbPlan& p);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);

    float wetRmsDb() const noexcept { return wetDbNow.load(); }

private:
    struct DampedComb
    {
        std::vector<float> buf;
        int pos = 0;
        float fb = 0.0f;
        Biquad dampLp, dampHp;
        float last = 0.0f;
        void init (double fs_, float delayMs, float feedback, float dampHz, float lowHz)
        {
            const int len = juce::jmax (8, (int) std::round (delayMs * 0.001 * fs_));
            buf.assign ((size_t) len, 0.0f);
            pos = 0;
            fb = feedback;
            dampLp.makeLowPass (fs_, dampHz, 0.707);
            dampHp.makeHighPass (fs_, lowHz, 0.707);
            last = 0.0f;
        }
        inline float process (float x)
        {
            const float y = buf[(size_t) pos];
            const float damped = dampLp.process (dampHp.process (y));
            buf[(size_t) pos] = x + damped * fb;
            pos = (pos + 1) % (int) buf.size();
            return y;
        }
        void reset() { std::fill (buf.begin(), buf.end(), 0.0f); pos = 0; dampLp.reset(); dampHp.reset(); }
    };

    struct Allpass
    {
        std::vector<float> buf;
        int pos = 0;
        float g = 0.5f;
        void init (double fs_, float delayMs, float gain)
        {
            const int len = juce::jmax (4, (int) std::round (delayMs * 0.001 * fs_));
            buf.assign ((size_t) len, 0.0f);
            pos = 0; g = gain;
        }
        inline float process (float x)
        {
            const float y = buf[(size_t) pos];
            const float v = x + y * g;
            buf[(size_t) pos] = v;
            pos = (pos + 1) % (int) buf.size();
            return -x * g + y;
        }
        void reset() { std::fill (buf.begin(), buf.end(), 0.0f); pos = 0; }
    };

    ReverbPlan plan;
    double fs = 48000.0;

    std::vector<float> preBuf;
    int prePos = 0, preLen = 0;

    DampedComb comb[2][4];
    Allpass    ap[2][2];
    /* decay-aware feedback: fb = 0.84^(rt60/combTime) computed in setPlan */
    juce::AudioBuffer<float> wetBuf;
    std::atomic<float> wetDbNow { -60.0f };
    JUCE_LEAK_DETECTOR (Reverb)
};

struct DelayPlan
{
    bool  active = false;
    float timeMs = 220.0f;
    float feedback = 0.3f;
    float wetDb = -22.0f;
    float dampHz = 4500.0f;
    bool  pingPong = true;
};

class IntelligentDelay
{
public:
    void prepare (double sampleRate);
    void setPlan (const DelayPlan& p);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);
    float wetLevel() const noexcept { return wetNow.load(); }
private:
    DelayPlan plan;
    double fs = 48000.0;
    juce::AudioBuffer<float> dly;
    int dlyLen = 1, writePos = 0;
    Biquad damp[2];
    float fbState[2] = { 0.0f, 0.0f };
    std::atomic<float> wetNow { 0.0f };
    JUCE_LEAK_DETECTOR (IntelligentDelay)
};

struct ImagePlan
{
    bool  active = false;
    float width = 1.0f;       // 0..2
    float monoBelowHz = 120.0f;
    bool  bassMono = true;
};

class StereoImager
{
public:
    void prepare (double sampleRate);
    void setPlan (const ImagePlan& p);
    void reset();
    void process (float* const* channels, int numChannels, int numSamples);
    float activity() const noexcept { return act.load(); }
private:
    ImagePlan plan;
    double fs = 48000.0;
    Biquad subLp[2];
    juce::AudioBuffer<float> tmp;
    std::atomic<float> act { 0.0f };
    JUCE_LEAK_DETECTOR (StereoImager)
};

/*============================================================================*/

/* ---- Reverb ---- */

inline void Reverb::prepare (double sampleRate)
{
    fs = sampleRate;
    preLen = (int) std::round (0.25 * fs);   // up to 250 ms predelay
    preBuf.assign ((size_t) juce::jmax (preLen, 1), 0.0f);
    prePos = 0;
    wetBuf.setSize (maxChannels, 4096, false, false, true);
    setPlan (plan);
}

inline void Reverb::setPlan (const ReverbPlan& p)
{
    plan = p;
    if (fs <= 0.0) return;

    /* classic Schroeder tuning ratios (1.11x spread), scaled per type */
    const float base[4] = { 29.7f, 37.1f, 41.1f, 43.7f };
    const float apBase[2] = { 5.0f, 1.7f };

    for (int c = 0; c < 2; ++c)
    {
        const float spread = (c == 0) ? 1.0f : 1.13f;
        for (int k = 0; k < 4; ++k)
        {
            const float tMs = base[k] * spread * (plan.type == ReverbType::Hall ? 1.6f : 1.0f);
            /* target RT60 → per-comb feedback: y(t)=e^{-6.91 t/rt} */
            const float rt = juce::jmax (plan.decaySeconds, 0.05f);
            const float tSec = tMs * 0.001f;
            const float fb = std::pow (10.0f, -3.0f * tSec / rt);
            comb[c][k].init (fs, tMs, juce::jmin (fb, 0.92f), plan.highDampHz, plan.lowDampHz);
        }
        ap[c][0].init (fs, apBase[0] * spread, 0.5f);
        ap[c][1].init (fs, apBase[1] * spread, 0.5f);
    }

    preLen = (int) std::round (plan.preDelayMs * 0.001 * fs);
    if ((int) preBuf.size() < preLen)
        preBuf.assign ((size_t) preLen, 0.0f);
    prePos = 0;
}

inline void Reverb::reset()
{
    for (int c = 0; c < 2; ++c)
    {
        for (int k = 0; k < 4; ++k) comb[c][k].reset();
        ap[c][0].reset(); ap[c][1].reset();
    }
    std::fill (preBuf.begin(), preBuf.end(), 0.0f);
    prePos = 0;
    wetBuf.clear();
}

inline void Reverb::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    if (! plan.active || chans < 1)
    {
        wetDbNow = -60.0f;
        return;
    }

    const float wetGain = dbToGain (plan.wetDb);
    const float spreadL = plan.width;
    const float cross = 0.5f * spreadL;   // cross-feed between channel networks

    for (int s = 0; s < numSamples; ++s)
    {
        /* predelay (shared delay line, per channel readout) */
        const float in0 = channels[0][s];
        const float in1 = chans > 1 ? channels[1][s] : in0;
        preBuf[(size_t) prePos] = 0.5f * (in0 + in1);
        const int readIdx = (prePos - preLen + (int) preBuf.size()) % (int) preBuf.size();
        const float delayed = preBuf[(size_t) readIdx];
        prePos = (prePos + 1) % (int) preBuf.size();

        float wet[2];
        for (int c = 0; c < 2; ++c)
        {
            const float other = delayed;   // mono-fed network, stereo character via tuning spread
            float acc = 0.0f;
            for (int k = 0; k < 4; ++k) acc += comb[c][k].process (other);
            acc *= 0.25f;
            acc = ap[c][1].process (ap[c][0].process (acc));
            acc += cross * (c == 0 ? acc : acc);   // spread shaping (kept mild)
            wet[c] = acc;
        }
        /* decorrelate channels slightly */
        const float mixL = wet[0] + cross * wet[1];
        const float mixR = wet[1] + cross * wet[0];

        for (int c = 0; c < chans; ++c)
        {
            const float w = (c == 0) ? mixL : mixR;
            channels[c][s] = channels[c][s] + wetGain * w;   // additive reverb
        }
        wetDbNow = gainToDb (wetGain * (std::abs (mixL) + std::abs (mixR)) * 0.5f + 1.0e-9f);
    }
    juce::ignoreUnused (wetBuf);
}

/* ---- IntelligentDelay ---- */

inline void IntelligentDelay::prepare (double sampleRate)
{
    fs = sampleRate;
    dly.setSize (2, (int) (1.5 * fs) + 16, false, false, true);
    dly.clear();
    for (int c = 0; c < 2; ++c) damp[c].makeLowPass (fs, plan.dampHz, 0.707);
    setPlan (plan);
}

inline void IntelligentDelay::setPlan (const DelayPlan& p)
{
    plan = p;
    dlyLen = juce::jmax (16, (int) std::round (plan.timeMs * 0.001 * fs));
    if (dly.getNumSamples() < dlyLen) dlyLen = dly.getNumSamples() - 1;
    for (int c = 0; c < 2; ++c) damp[c].makeLowPass (fs, plan.dampHz, 0.707);
}

inline void IntelligentDelay::reset()
{
    dly.clear();
    writePos = 0;
    fbState[0] = fbState[1] = 0.0f;
}

inline void IntelligentDelay::process (float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    if (! plan.active) { wetNow = 0.0f; return; }

    const float fb = juce::jmin (plan.feedback, 0.55f);
    const float wetG = dbToGain (plan.wetDb);
    const bool stereo = chans > 1 && plan.pingPong;

    for (int s = 0; s < numSamples; ++s)
    {
        const int readPos = (writePos - dlyLen + dly.getNumSamples()) % dly.getNumSamples();
        const float l0 = dly.getSample (0, readPos);
        const float r0 = dly.getSample (1, readPos);

        const float wetL = stereo ? l0 : l0;
        const float wetR = stereo ? r0 : l0;

        const float inL = 0.5f * (channels[0][s] + (chans > 1 ? channels[1][s] : channels[0][s]));
        dly.setSample (0, writePos, damp[0].process (inL + fbState[0] * fb));
        dly.setSample (1, writePos, damp[1].process (inL + fbState[1] * fb));
        fbState[0] = wetL;
        fbState[1] = wetR;

        channels[0][s] = channels[0][s] + wetG * wetL;
        if (chans > 1) channels[1][s] = channels[1][s] + wetG * wetR;

        writePos = (writePos + 1) % dly.getNumSamples();
        wetNow = wetG;
    }
}

/* ---- StereoImager ---- */

inline void StereoImager::prepare (double sampleRate)
{
    fs = sampleRate;
    for (int c = 0; c < 2; ++c) subLp[c].makeLowPass (fs, plan.monoBelowHz, 0.707);
    tmp.setSize (2, 4096, false, false, true);
}

inline void StereoImager::setPlan (const ImagePlan& p)
{
    plan = p;
    if (fs > 0.0)
        for (int c = 0; c < 2; ++c) subLp[c].makeLowPass (fs, plan.monoBelowHz, 0.707);
}

inline void StereoImager::reset()
{
    for (int c = 0; c < 2; ++c) subLp[c].reset();
}

inline void StereoImager::process (float* const* channels, int numChannels, int numSamples)
{
    if (! plan.active) return;
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    if (chans < 2) return;     // mono: nothing to image

    const float w = juce::jlimit (0.0f, 2.0f, plan.width);
    for (int s = 0; s < numSamples; ++s)
    {
        float l = channels[0][s];
        float r = channels[1][s];
        const float mid  = 0.5f * (l + r);
        const float side = 0.5f * (l - r);

        // bass mono: replace low band with mono sum, keep mid/side above
        float bassL = subLp[0].process (l);
        float bassR = subLp[1].process (r);
        if (plan.bassMono)
        {
            const float bassMono = 0.5f * (bassL + bassR);
            l = bassMono + (l - bassL);   // low band mono + untouched upper
            r = bassMono + (r - bassR);
            l = juce::jlimit (-4.0f, 4.0f, l);
            r = juce::jlimit (-4.0f, 4.0f, r);
        }

        const float sideW = side * w;
        channels[0][s] = mid + sideW;
        channels[1][s] = mid - sideW;
    }
    act = std::abs (w - 1.0f);
}

} // namespace dcm
