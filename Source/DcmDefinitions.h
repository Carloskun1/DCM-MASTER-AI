/*
    DcmDefinitions.h — shared constants, enums and small value types for
    DCM MASTER AI (DCM Records).

    Pure C++/JUCE-core: no GUI headers here so the DSP/AI layer compiles into
    the headless self-test harness as well as the plugin.
*/
#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>

namespace dcm
{

constexpr const char* productName  = "DCM MASTER AI";
constexpr const char* companyName  = "DCM Records";
constexpr const char* versionString = "1.0.0";

constexpr int    maxChannels        = 2;
constexpr double pi                 = juce::MathConstants<double>::pi;

/* Ordered processing modes (exposed as a parameter choice). */
enum class Mode
{
    AutoMaster   = 0,   // full automatic mastering
    VocalMaster  = 1,   // vocal-focused processing
    MixAssistant = 2,   // gentle mixing help, no limiting by default
    MasteringPro = 3,   // advanced mastering, manual controls lead
    CleanAudio   = 4,   // cleanup and correction only
    Analyze      = 5    // report only, no processing
};
constexpr int numModes = 6;

inline const char* modeName (Mode m)
{
    switch (m)
    {
        case Mode::AutoMaster:   return "AUTO MASTER";
        case Mode::VocalMaster:  return "VOCAL MASTER";
        case Mode::MixAssistant: return "MIX ASSISTANT";
        case Mode::MasteringPro: return "MASTERING PRO";
        case Mode::CleanAudio:   return "CLEAN AUDIO";
        case Mode::Analyze:      return "ANALYZE";
    }
    return "AUTO MASTER";
}

/* Musical style templates the engine adapts to. */
enum class Genre
{
    Trap          = 0,
    TrapSad       = 1,
    TrapSoul      = 2,
    TrapRomantico = 3,
    RnB           = 4,
    HipHop        = 5,
    Pop           = 6,
    Reggaeton     = 7,
    Electronic    = 8,
    Hyperpop      = 9,
    Rock          = 10,
    Acoustic      = 11,
    Ballad        = 12,
    Worship       = 13,
    Unknown       = 14
};
constexpr int numGenres = 15;

inline const char* genreName (Genre g)
{
    switch (g)
    {
        case Genre::Trap:          return "Trap";
        case Genre::TrapSad:       return "Trap Sad";
        case Genre::TrapSoul:      return "Trap Soul";
        case Genre::TrapRomantico: return "Trap Romantico";
        case Genre::RnB:           return "R&B";
        case Genre::HipHop:        return "Hip-Hop";
        case Genre::Pop:           return "Pop";
        case Genre::Reggaeton:     return "Reggaeton";
        case Genre::Electronic:    return "Electronic";
        case Genre::Hyperpop:      return "Hyperpop";
        case Genre::Rock:          return "Rock";
        case Genre::Acoustic:      return "Acoustic";
        case Genre::Ballad:        return "Ballads";
        case Genre::Worship:       return "Worship";
        case Genre::Unknown:       return "General";
    }
    return "General";
}

/* Loudness / delivery targets (integrated LUFS, max true peak dBTP). */
enum class LoudnessTarget
{
    Streaming    = 0,   // -14 LUFS / -1.0 dBTP
    Spotify      = 1,
    YouTube      = 2,
    AppleMusic   = 3,   // -16 LUFS / -1.0 dBTP
    Distribution = 4    // competitive digital master
};

struct LoudnessSpec
{
    float lufs = -14.0f;
    float truePeakCeiling = -1.0f;
    const char* name = "Streaming";
};

inline LoudnessSpec loudnessSpec (LoudnessTarget t)
{
    switch (t)
    {
        case LoudnessTarget::Spotify:      return { -14.0f, -1.0f, "Spotify" };
        case LoudnessTarget::YouTube:      return { -14.0f, -1.0f, "YouTube" };
        case LoudnessTarget::AppleMusic:   return { -16.0f, -1.0f, "Apple Music" };
        case LoudnessTarget::Distribution: return { -10.0f, -0.8f, "Distribution" };
        case LoudnessTarget::Streaming:
        default:                           return { -14.0f, -1.0f, "Streaming" };
    }
}

/* Reverb engine program selection. */
enum class ReverbType { Off = 0, Room = 1, Studio = 2, Plate = 3, Hall = 4, Ambience = 5 };
constexpr int numReverbTypes = 6;

inline const char* reverbTypeName (ReverbType t)
{
    switch (t)
    {
        case ReverbType::Off:      return "Off";
        case ReverbType::Room:     return "Room";
        case ReverbType::Studio:   return "Studio";
        case ReverbType::Plate:    return "Plate";
        case ReverbType::Hall:     return "Hall";
        case ReverbType::Ambience: return "Vocal Ambience";
    }
    return "Off";
}

/* Saturation colour. */
enum class SaturationType { Off = 0, Tube = 1, Tape = 2 };

/* Analysis octave bands (edges in Hz, 10 bands covering 20 Hz .. 20 kHz). */
struct BandEdges
{
    static constexpr int numBands = 10;
    static constexpr double edges[numBands + 1] =
        { 20.0, 60.0, 120.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 12000.0, 20000.0 };
    static const char* names[numBands];
};

/* Technical diagnosis produced by the analysis engine. */
struct ProblemReport
{
    // loudness / level
    float integratedLufs = -70.0f;
    float shortTermLufs  = -70.0f;
    float truePeakDb     = -70.0f;
    float rmsDb          = -70.0f;
    float crestDb        = 0.0f;      // peak - rms
    float loudnessRange  = 0.0f;      // LRA approximation (dB)

    // tonal balance (band energies, dB SPL-ish relative to full scale)
    float bandEnergyDb[BandEdges::numBands] {};
    float spectralCentroid = 0.0f;
    float subBassRatio     = 0.0f;   // 20-60 Hz energy fraction
    float mudRatio         = 0.0f;   // 200-450 Hz energy fraction
    float harshRatio       = 0.0f;   // 2.5-5.5 kHz energy fraction
    float sibilanceRatio   = 0.0f;   // 5.5-9 kHz energy fraction
    float airRatio         = 0.0f;   // 10-20 kHz energy fraction
    float tonalTilt        = 0.0f;   // dB difference high(4k+) vs low(250-)

    // dynamics
    bool  overCompressed   = false;
    float transientDensity = 0.0f;    // onsets per second

    // peaks / clipping / noise
    bool  clippingDetected = false;
    float clippedFraction  = 0.0f;    // fraction of samples at/above 0.995
    bool  dcOffset         = false;
    bool  humDetected      = false;
    float noiseFloorDb     = -70.0f;
    bool  noisy            = false;

    // resonances
    float  resonanceFreq[3]  = { 0.0f, 0.0f, 0.0f };
    float  resonanceBoost[3] = { 0.0f, 0.0f, 0.0f };  // dB above local median

    // stereo / phase
    float correlation    = 1.0f;
    float stereoWidthPct = 100.0f;
    bool  phaseRisk      = false;     // correlation < -0.2 sustained
    bool  bassNotMono    = false;     // sub energy largely out of phase
    float balanceDb      = 0.0f;      // L - R level

    // vocals / material
    bool  hasVocals        = false;
    float vocalConfidence  = 0.0f;
    float vocalPresence    = 0.5f;    // 0..1 perceived clarity/presence
    float instrumentSeparation = 0.5f;
    bool  dullTopEnd       = false;
    bool  boomyBass        = false;
    bool  muddyLowMid      = false;
    bool  harshHighs       = false;
    bool  sibilant         = false;
    bool  lacksAir         = false;
    bool  tooQuiet         = false;
    bool  tooLoud          = false;

    Genre  detectedGenre   = Genre::Unknown;
    float  genreConfidence = 0.0f;
    int    sampleRate      = 48000;

    juce::StringArray notes;   // human readable summary lines
};

/* Per-module activity snapshot for the UI chain view (all 0..1). */
struct EngineActivity
{
    float inputLevel   = 0.0f;
    float eqReduction  = 0.0f;
    float deEssReduction = 0.0f;
    float compGainRct  = 0.0f;
    float mbLowRct     = 0.0f;
    float mbMidRct     = 0.0f;
    float mbHighRct    = 0.0f;
    float satDrive     = 0.0f;
    float exciterLevel = 0.0f;
    float transientAmt = 0.0f;
    float stereoAmt    = 0.0f;
    float reverbLevel  = 0.0f;
    float delayLevel   = 0.0f;
    float gateRct      = 0.0f;
    float limiterRct   = 0.0f;
    float outputLevel  = 0.0f;
};

} // namespace dcm
