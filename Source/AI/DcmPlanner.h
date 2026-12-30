/*
    DcmPlanner.h — automatic parameter generation.

    Turns the ProblemReport (technical analysis), the genre classification and
    the user's macro controls into one concrete MasterPlan for the DSP engine.

    Safety rails (hard limits inside this planner):
      - EQ boosts capped at +4.5 dB, cuts at -8 dB
      - no boosts at all when phase risk or strong de-essing is needed
      - reverb wet ceiling -12 dB, delay wet ceiling -18 dB
      - limiter gain reduction budget 12 dB; above that AGC re-trims
      - no destructive notches below 60 Hz
*/
#pragma once

#include "../DcmDefinitions.h"
#include "../Dsp/DcmEQ.h"
#include "../Dsp/DcmDynamics.h"
#include "../Dsp/DcmSaturation.h"
#include "../Dsp/DcmSpace.h"
#include "../Dsp/DcmLimiter.h"
#include "DcmGenreModel.h"

namespace dcm
{

struct MasterPlan
{
    Mode mode = Mode::AutoMaster;
    LoudnessTarget target = LoudnessTarget::Streaming;

    EqPlan eq;
    CompPlan comp;
    MultibandPlan mb;
    SaturationPlan sat;
    ExciterPlan exciter;
    TransientPlan transient;
    ExpanderPlan expander;
    ReverbPlan reverb;
    DelayPlan delay;
    ImagePlan image;
    LimiterPlan limiter;

    float agcTargetRmsDb = -18.0f;
    float agcRangeDb = 6.0f;
    float inputTrimDb = 0.0f;
    float outputTrimDb = 0.0f;

    juce::StringArray notes;
};

/* User macro controls fed into the planner. */
struct UserIntent
{
    Mode mode = Mode::AutoMaster;
    LoudnessTarget target = LoudnessTarget::Streaming;
    float intensity = 0.7f;      // overall processing depth 0..1
    float inputGainDb = 0.0f;
    float outputGainDb = 0.0f;
    float vocalClarity = 0.5f;   // presence boost bias
    float warmth = 0.5f;         // low-mid/fullness bias
    float presence = 0.5f;       // high-mid/air bias
    float stereoWidth = 1.0f;    // 0..2
    float reverbAmount = 0.3f;   // 0..1 (plan may still veto)
    bool  allowEffects = true;   // AUTO MASTER/MIX ASSIST decide; VOCAL can force
};

class MasterPlanner
{
public:
    /* Build the plan. Pure function of (report, genre, intent) — no state. */
    static MasterPlan build (const ProblemReport& report,
                             const GenreScores& genreScores,
                             const UserIntent& intent,
                             double sampleRate);
};

} // namespace dcm
