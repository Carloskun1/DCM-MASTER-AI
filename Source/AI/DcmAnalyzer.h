/*
    DcmAnalyzer.h — asynchronous analysis orchestrator.

    - Audio thread pushes copies into a lock-free FIFO (never blocks, never
      allocates on the audio thread).
    - Background thread drains the FIFO, accumulates ~4 s of audio, computes
      features + ProblemReport + genre scores, calls the planner and publishes
      the resulting MasterPlan to the engine atomically.
    - UI can request analysis (MASTER MY TRACK) and read the latest report.
*/
#pragma once

#include "../DcmDefinitions.h"
#include "../Dsp/DcmEngine.h"
#include "DcmFeatures.h"
#include "DcmGenreModel.h"
#include "DcmPlanner.h"

namespace dcm
{

class MasterAnalyzer : private juce::Thread
{
public:
    explicit MasterAnalyzer (MasterEngine& engine);
    ~MasterAnalyzer() override;

    void prepare (double sampleRate, int maxBlockSize);
    void release();

    /* audio thread: copy block into FIFO (returns false if full) */
    bool pushAudio (const float* const* channels, int numChannels, int numSamples);

    /* any thread */
    void requestAnalysis (const UserIntent& intent);
    bool isBusy() const noexcept { return busy.load(); }
    bool hasReport() const noexcept { return reportReady.load(); }

    /* last completed report (any thread, mutex-guarded) */
    ProblemReport lastReport() const;

    std::function<void (const ProblemReport&)> onReportReady;  // message thread callback

private:
    int fifoCapacity = 96000;   // 4 s per channel of staging, set in prepare()

    void run() override;
    void performAnalysis();

    MasterEngine& engine;
    double fs = 48000.0;

    juce::AudioBuffer<float> fifo;
    std::atomic<int> fifoRead { 0 }, fifoWrite { 0 };

    juce::AudioBuffer<float> accumulate;            // analysis window (~4 s)
    int accumulatePos = 0;
    int accumulateFill = 0;

    FeatureExtractor extractor;

    juce::CriticalSection reportMutex;
    ProblemReport report;
    std::atomic<bool> reportReady { false };
    std::atomic<bool> busy { false };
    std::atomic<bool> requestPending { false };

    juce::CriticalSection intentMutex;
    UserIntent pendingIntent;

    JUCE_LEAK_DETECTOR (MasterAnalyzer)
};

} // namespace dcm
