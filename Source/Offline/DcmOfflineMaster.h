/*
    DcmOfflineMaster.h — whole-file mastering for the standalone workstation.

    Uses the exact same DCM MASTER AI DSP engine and AI planner as the plugin:
      LITE mode: single-threaded, single-pass, lowest RAM/CPU footprint.
      PRO mode : multi-threaded segment rendering (per-segment engine warm-up
                 and crossfade), plus a second loudness-calibration pass.
*/
#pragma once

#include <juce_core/juce_core.h>
#include "../AI/DcmAnalyzer.h"
#include "../AI/DcmPlanner.h"
#include "../Dsp/DcmEngine.h"
#include "DcmAudioFile.h"

namespace dcm
{

enum class QualityMode
{
    Lite = 0,
    Pro  = 1
};

struct OfflineMasterOptions
{
    QualityMode mode = QualityMode::Lite;
    UserIntent intent;
};

struct OfflineMasterResult
{
    ProblemReport report;
    MasterPlan plan;
    AudioFileMeasurement before;
    AudioFileMeasurement after;
    double elapsedMs = 0.0;
    int threadsUsed = 1;
    bool proMode = false;
    bool calibrated = false;
    bool aborted = false;
    float calibrationTrimDb = 0.0f;
    juce::AudioBuffer<float> mastered;
};

/* Full-track analysis: loudness (BS.1770), true peak, clipping, tonal balance,
   dynamics, stereo field, genre classification and plan generation. */
ProblemReport analyzeTrackOffline (const juce::AudioBuffer<float>& audio,
                                   double sampleRate,
                                   const UserIntent& intent,
                                   MasterPlan* planOut);

/* Renders the full buffer through the shared MasterEngine. Output length
   always equals input length; limiter latency is compensated. Returns false
   when shouldAbort() requested a stop. progress (0..1) may be called from
   worker threads in PRO mode. */
bool renderMasterOffline (const juce::AudioBuffer<float>& input,
                          double sampleRate,
                          const MasterPlan& plan,
                          QualityMode mode,
                          int maxThreads,
                          juce::AudioBuffer<float>& output,
                          std::function<void (float)> progress = {},
                          const std::function<bool()>& shouldAbort = {},
                          int* threadsUsedOut = nullptr);

/* Analyze + render in one call. */
OfflineMasterResult masterTrackOffline (const juce::AudioBuffer<float>& input,
                                        double sampleRate,
                                        const OfflineMasterOptions& options,
                                        std::function<void (float)> progress = {},
                                        const std::function<bool()>& shouldAbort = {});

/* Loudness-matched A/B gains: both sides are brought to the quieter side's
   LUFS (attenuation only, never boost) so the comparison cannot clip. */
void computeLoudnessMatchGains (float originalLufs, float masteredLufs,
                                float& originalGainDb, float& masteredGainDb);

} // namespace dcm
