/*
    DcmFeatures.h — feature extraction API.
*/
#pragma once

#include "../DcmDefinitions.h"
#include "../Dsp/DcmMath.h"
#include <juce_dsp/juce_dsp.h>

namespace dcm
{

/* FFT front-end used by the analyzer and the UI spectrum tap. */
class FeatureExtractor
{
public:
    static constexpr int fftOrder = 11;          // 2048
    static constexpr int fftSize = 1 << fftOrder;

    void prepare (double sampleRate);
    void reset();

    /* mono frame of up to frameSize() samples */
    void addFrame (const float* mono, int numSamples);

    void averageSpectrum (std::vector<float>& out) const;
    float binFreq (int bin) const;

    int  frameSize() const noexcept { return fftSize; }
    int  bins() const noexcept      { return fftSize / 2; }
    const std::vector<float>& currentMagnitudes() const noexcept { return magBins; }
    const std::vector<float>& fluxVector() const noexcept        { return fluxHistory; }
    int   fluxHistorySize() const noexcept                       { return (int) fluxHistory.size(); }

private:
    double fs = 48000.0;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window;
    std::vector<float> magBins;
    std::vector<float> fluxPrev;
    std::vector<float> fluxHistory;
    float windowNorm = 1.0f;
    int frameCount = 0;
    JUCE_LEAK_DETECTOR (FeatureExtractor)
};

/* Measured audio characteristics (all real measurements, no fabrication). */
struct AudioFeatures
{
    bool valid = false;
    double sampleRate = 48000.0;
    int frames = 0;

    float rmsDb = -70.0f, peakDb = -70.0f, crestDb = 0.0f;
    float clippedFraction = 0.0f;
    bool  dcOffset = false;
    float noiseFloorDb = -70.0f;
    float lraDb = 0.0f;

    float bandEnergyDb[BandEdges::numBands] {};
    float spectralCentroid = 0.0f;
    float subBassRatio = 0.0f, bassRatio = 0.0f, mudRatio = 0.0f;
    float presenceRatio = 0.0f, harshRatio = 0.0f, sibilanceRatio = 0.0f;
    float airRatio = 0.0f;
    float resonanceFreq[3] = { 0, 0, 0 };
    float resonanceBoost[3] = { 0, 0, 0 };
    float transientDensity = 0.0f;

    float correlation = 1.0f;
    float sideEnergyRatio = 0.0f;
    float subPhaseSideRatio = 0.0f;
    float balanceDb = 0.0f;

    float vocalConfidence = 0.0f;    // heuristic, see DcmFeatures.cpp
    float vocalPresence = 0.0f;
};

AudioFeatures computeFeatures (const juce::AudioBuffer<float>& audio, double fs,
                               FeatureExtractor& fft);

} // namespace dcm
