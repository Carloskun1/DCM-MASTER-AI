/*
    DcmEngine.h — DCM MASTER AI processing engine.

    Owns every DSP module and applies the current MasterPlan produced by the
    AI planner. Real-time safe: setPlan() swaps atomically-prepared module
    plans; the plan itself is built off-thread. Provides meter taps and a
    spectrum tap for the UI.
*/
#pragma once

#include "DcmMath.h"
#include "DcmEQ.h"
#include "DcmDynamics.h"
#include "DcmSaturation.h"
#include "DcmSpace.h"
#include "DcmLimiter.h"
#include "DcmMeters.h"
#include "../AI/DcmPlanner.h"

namespace dcm
{

class MasterEngine
{
public:
    void prepare (double sampleRate, int maxBlockSize);
    void reset();
    void setPlan (const MasterPlan& plan);      // safe from any thread
    void clearPlan();                            // back to neutral

    void process (juce::AudioBuffer<float>& buffer, bool bypassed);

    /* meters (atomic, thread-safe reads) */
    LoudnessMeter loudness;
    StereoMeter   stereoField;

    /* UI taps */
    EngineActivity activity;
    std::atomic<bool> planActive { false };
    std::atomic<int>  activeMode { 0 };
    mutable juce::CriticalSection planMutex;

    int latencySamples() const noexcept;
    const LookAheadLimiter& getLimiter() const noexcept { return limiter; }

private:
    double fs = 48000.0;
    int    blockSize = 512;

    IntelligentEQ   eq;
    ProgramCompressor comp;
    MultibandComp   mbcomp;
    Saturator       sat;
    Exciter         exciter;
    TransientShaper transient;
    DownExpander    expander;
    Reverb          reverb;
    IntelligentDelay delay;
    StereoImager    imager;
    AutoGain        agc;
    LookAheadLimiter limiter;
    SoftClipper     clipper;

    MasterPlan plan;
    std::atomic<int> latencyAtomic { 0 };
    juce::AudioBuffer<float> bypassDelay;
    int bypassDelayPos = 0;
    juce::AudioBuffer<float> workBuf;
    juce::AudioBuffer<float> dryBuf;
    juce::SmoothedValue<float> inGainSm, outGainSm;

    JUCE_LEAK_DETECTOR (MasterEngine)
};

} // namespace dcm
