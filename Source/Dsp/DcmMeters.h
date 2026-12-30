/*
    DcmMeters.h — ITU-R BS.1770-4 loudness metering (K-weighted), 4x polyphase
    true-peak metering, correlation / balance / width. Real-time safe.
*/
#pragma once

#include "../DcmDefinitions.h"
#include "DcmMath.h"

namespace dcm
{

class LoudnessMeter
{
public:
    void prepare (double sampleRate);
    void reset();
    void process (const float* const* channels, int numChannels, int numSamples);

    float momentary() const noexcept     { return momentaryLufs.load(); }
    float shortTerm() const noexcept     { return shortTermLufs.load(); }
    float integrated() const noexcept    { return integratedLufs.load(); }
    float loudnessRange() const noexcept { return lraDb.load(); }
    float maxTruePeak() const noexcept   { return maxTruePeakDb.load(); }
    float truePeakNow() const noexcept   { return truePeakDbNow.load(); }
    float rmsDb() const noexcept         { return rmsDbNow.load(); }
    float peakDb() const noexcept        { return peakDbNow.load(); }

private:
    static constexpr int numChannelsMax = maxChannels;

    struct KFilter
    {
        Biquad shelf, hp;
        void prepare (double fs);
        inline float process (float x) { return hp.process (shelf.process (x)); }
        void reset() { shelf.reset(); hp.reset(); }
    };

    KFilter kFilter[numChannelsMax];

    struct BlockPower { float power[numChannelsMax] {}; };

    std::vector<BlockPower> blockHistory;   // rolling 3 s (short-term)
    std::vector<BlockPower> allBlocks;      // gated integrated (bounded)

    /* 4x polyphase interpolator for true-peak: 33 taps, 4 phases. */
    static constexpr int ppTaps = 33;
    float ppHist[numChannelsMax][ppTaps] {};
    int   ppPos = 0;
    double ppCoeffs[4][ppTaps] {};
    bool  ppBuilt = false;
    void buildPolyphase();

    int    blockSampleCount = 0;
    int    hopLength = 0;
    double blockPowerAccum[numChannelsMax] {};

    std::atomic<float> momentaryLufs  { -70.0f };
    std::atomic<float> shortTermLufs  { -70.0f };
    std::atomic<float> integratedLufs { -70.0f };
    std::atomic<float> lraDb          { 0.0f };
    std::atomic<float> maxTruePeakDb  { -70.0f };
    std::atomic<float> truePeakDbNow  { -70.0f };
    std::atomic<float> rmsDbNow       { -70.0f };
    std::atomic<float> peakDbNow      { -70.0f };

    double fs = 48000.0;
    double rmsAccum = 0.0;
    int    rmsCount = 0;
    float  peakAbs  = 0.0f;
    float  truePeakAbs = 0.0f;

    void publishBlock (const BlockPower& p);
    void recomputeIntegrated();
    JUCE_LEAK_DETECTOR (LoudnessMeter)
};

class StereoMeter
{
public:
    void prepare (double sampleRate);
    void reset();
    void process (const float* left, const float* right, int n, bool stereo);

    float correlation() const noexcept { return correlationNow.load(); }
    float balanceDb() const noexcept   { return balanceDbNow.load(); }
    float widthPct() const noexcept    { return widthPctNow.load(); }

private:
    std::atomic<float> correlationNow { 1.0f };
    std::atomic<float> balanceDbNow   { 0.0f };
    std::atomic<float> widthPctNow    { 0.0f };
    OnePole corrSm, widthSm, balSm;
    JUCE_LEAK_DETECTOR (StereoMeter)
};

} // namespace dcm
