#include "DcmPlanner.h"

namespace dcm
{

MasterPlan MasterPlanner::build (const ProblemReport& report,
                                 const GenreScores& genreScores,
                                 const UserIntent& intent,
                                 double sampleRate)
{
    MasterPlan plan;
    plan.mode = intent.mode;
    plan.target = intent.target;

    const Genre g = intent.mode == Mode::Analyze ? Genre::Unknown
                                                 : (genreScores.confidence > 0.30f
                                                      ? genreScores.best : Genre::Unknown);
    plan.notes.add ("Style: " + juce::String (genreName (g))
                    + " (" + juce::String ((int) std::round (genreScores.confidence * 100.0f)) + "%)");

    /* depth scale from INTENSITY: 0 = transparent, 1 = full correction */
    const float depth = juce::jlimit (0.15f, 1.0f, intent.intensity);
    const bool vocalMode  = intent.mode == Mode::VocalMaster || report.hasVocals;
    const bool cleanMode  = intent.mode == Mode::CleanAudio;
    const bool analyzeOnly= intent.mode == Mode::Analyze;
    const bool gentle     = intent.mode == Mode::MixAssistant;
    const bool proMode    = intent.mode == Mode::MasteringPro;

    /* loudness goal */
    const LoudnessSpec spec = loudnessSpec (intent.target);
    const float targetLufs = spec.lufs;
    plan.limiter.active = ! analyzeOnly && intent.mode != Mode::MixAssistant;
    plan.limiter.ceilingDb = spec.truePeakCeiling;
    plan.limiter.releaseMs = 120.0f + 80.0f * (1.0f - depth);
    plan.limiter.softClip = ! gentle;
    plan.limiter.deferToClipper = cleanMode;

    /* ================= EQ ================= */
    EqPlan eq;
    eq.highPassHz = cleanMode ? 28.0f : 22.0f;
    eq.lowPassHz = (float) juce::jmin (sampleRate * 0.475, 22000.0);

    const float boostCap = 4.5f * depth;
    const float cutCap   = -8.0f * depth;

    auto cap = [] (float v, float lo, float hi) { return juce::jlimit (lo, hi, v); };

    /* low shelf (warmth / boomy bass) */
    {
        float gain = 0.0f;
        if (report.boomyBass)          gain = cap (-(2.5f + 3.0f * report.subBassRatio * 4.0f) * depth, cutCap, 0.0f);
        if (intent.warmth > 0.5f && ! report.boomyBass)
            gain = cap ((intent.warmth - 0.5f) * 4.0f * depth, 0.0f, boostCap);
        eq.bands[0].freq = 95.0f;
        eq.bands[0].q = 0.7f;
        eq.bands[0].gainDb = gain;
        eq.bands[0].dynamic = false;
    }
    /* mud bands (dynamic cut, strongest on mud detection) */
    {
        float staticCut = report.muddyLowMid ? cap (-3.0f * depth, cutCap, 0.0f) : 0.0f;
        eq.bands[1].freq = 240.0f;
        eq.bands[1].q = 1.1f;
        eq.bands[1].gainDb = staticCut;
        eq.bands[1].dynamic = true;
        eq.bands[1].dynamicDb = cap ((-2.0f - 6.0f * report.mudRatio * 3.0f) * depth, cutCap, 0.0f);
    }
    {
        eq.bands[2].freq = 380.0f;
        eq.bands[2].q = 1.2f;
        eq.bands[2].gainDb = report.muddyLowMid ? cap (-2.0f * depth, cutCap, 0.0f) : 0.0f;
        eq.bands[2].dynamic = true;
        eq.bands[2].dynamicDb = cap (-1.5f * depth * report.mudRatio * 5.0f, cutCap, 0.0f);
    }
    /* vocal presence / boxiness around 500-800 */
    {
        float gain = 0.0f;
        if (report.hasVocals)
            gain = cap ((intent.vocalClarity - 0.5f) * 2.0f * depth
                        + (report.vocalPresence < 0.35f ? 1.5f * depth : 0.0f),
                        cutCap, boostCap);
        if (g == Genre::Trap || g == Genre::HipHop || g == Genre::Reggaeton)
            gain = cap (gain + 0.8f * depth, cutCap, boostCap);
        eq.bands[3].freq = 750.0f;
        eq.bands[3].q = 0.9f;
        eq.bands[3].gainDb = gain;
        eq.bands[3].dynamic = false;
    }
    /* harsh band */
    {
        float gain = 0.0f;
        if (report.harshHighs)
            gain = cap (-(2.0f + 6.0f * report.harshRatio * 6.0f) * depth, cutCap, 0.0f);
        if (intent.presence > 0.5f && ! report.harshHighs && ! report.sibilant)
            gain = cap ((intent.presence - 0.5f) * 3.0f * depth, 0.0f, boostCap);
        eq.bands[4].freq = 4200.0f;
        eq.bands[4].q = 1.0f;
        eq.bands[4].gainDb = gain;
        eq.bands[4].dynamic = true;
        eq.bands[4].dynamicDb = cap (-2.0f * depth, cutCap, 0.0f);
    }
    /* air */
    {
        float gain = 0.0f;
        if (report.lacksAir || intent.presence > 0.55f)
            gain = cap ((0.8f + (intent.presence - 0.5f) * 3.0f) * depth, 0.0f, boostCap);
        if (report.sibilant || report.harshHighs)
            gain = 0.0f;   // never push air into sibilance
        eq.bands[5].freq = 11500.0f;
        eq.bands[5].q = 0.6f;
        eq.bands[5].gainDb = gain;
        eq.bands[5].dynamic = false;
    }

    /* resonance suppression */
    eq.numNotches = 0;
    for (int k = 0; k < 3; ++k)
    {
        if (report.resonanceFreq[k] > 60.0f && report.resonanceBoost[k] > 5.5f)
        {
            eq.notchFreq[eq.numNotches]  = report.resonanceFreq[k];
            eq.notchQ[eq.numNotches]     = 9.0f;
            eq.notchGainDb[eq.numNotches]= juce::jmax (cutCap, -report.resonanceBoost[k] * 0.75f);
            ++eq.numNotches;
        }
    }

    /* de-esser */
    eq.deEssFreq = 6800.0f;
    if (report.sibilant && vocalMode)
    {
        eq.deEssReductionDb = juce::jmin (6.0f, 2.5f + report.sibilanceRatio * 25.0f) * depth;
        eq.deEssThresholdDb = -7.0f;
    }
    else if (report.sibilant)
    {
        eq.deEssReductionDb = 2.0f * depth;
        eq.deEssThresholdDb = -8.0f;
    }
    plan.eq = eq;

    /* ================= compressor ================= */
    if (! analyzeOnly)
    {
        CompPlan c;
        c.autoAttack = ! proMode;
        c.attackMs = 18.0f; c.releaseMs = 180.0f;
        /* louder material needs less lift: threshold tracks measured RMS */
        c.thresholdDb = cap (report.rmsDb + 6.0f, -34.0f, -10.0f);
        if (gentle) { c.thresholdDb -= 3.0f; }
        c.ratio = cap (1.6f + depth * 1.8f
                       + (report.overCompressed ? -0.5f : 0.0f)
                       + (vocalMode ? 0.4f : 0.0f),
                       1.5f, 4.0f);
        c.kneeDb = 6.0f;
        c.autoMakeup = false;    // AGC handles level; avoid double makeup
        c.sidechainHpHz = vocalMode ? 120.0f : 90.0f;
        c.maxGainDb = gentle ? 6.0f : 12.0f;
        plan.comp = c;

        /* multiband: active in Auto/Vocal/Pro, only where problems exist */
        MultibandPlan mb;
        mb.crossoverLowHz = g == Genre::Trap || g == Genre::HipHop ? 120.0f : 180.0f;
        mb.crossoverHighHz = 3800.0f;
        mb.band[0].active = plan.mode != Mode::MixAssistant && (report.boomyBass || g == Genre::Trap || g == Genre::HipHop || g == Genre::Reggaeton || g == Genre::Electronic);
        mb.band[0].thresholdDb = -22.0f; mb.band[0].ratio = 2.0f;
        mb.band[0].attackMs = 20.0f;     mb.band[0].releaseMs = 160.0f;
        mb.band[0].maxGainDb = 8.0f;
        mb.band[1].active = plan.mode != Mode::MixAssistant && (report.muddyLowMid || vocalMode);
        mb.band[1].thresholdDb = -20.0f; mb.band[1].ratio = 1.8f;
        mb.band[1].attackMs = 15.0f;     mb.band[1].releaseMs = 140.0f;
        mb.band[1].maxGainDb = 8.0f;
        mb.band[2].active = plan.mode != Mode::MixAssistant && (report.harshHighs || report.dullTopEnd);
        mb.band[2].thresholdDb = -18.0f; mb.band[2].ratio = 1.7f;
        mb.band[2].attackMs = 10.0f;     mb.band[2].releaseMs = 120.0f;
        mb.band[2].maxGainDb = 8.0f;
        plan.mb = mb;
    }

    /* ================= saturation / exciter ================= */
    plan.sat.active = ! analyzeOnly && ! cleanMode && ! report.clippingDetected;
    plan.sat.driveDb = 0.0f;
    if (plan.sat.active)
    {
        bool wantSat = false;
        float drive = 2.0f * depth;
        switch (g)
        {
            case Genre::Trap: case Genre::HipHop: case Genre::Reggaeton:
            case Genre::Electronic: case Genre::Hyperpop:
                wantSat = true; plan.sat.type = SaturationType::Tube; drive = 3.0f * depth; break;
            case Genre::Rock: case Genre::Acoustic:
                wantSat = true; plan.sat.type = SaturationType::Tape; drive = 2.2f * depth; break;
            case Genre::RnB: case Genre::TrapSoul: case Genre::TrapRomantico:
            case Genre::Ballad: case Genre::Worship:
                wantSat = intent.warmth > 0.45f; plan.sat.type = SaturationType::Tape; drive = 1.6f * depth; break;
            default:
                wantSat = intent.warmth > 0.6f; plan.sat.type = SaturationType::Tape; drive = 1.5f * depth; break;
        }
        plan.sat.active = wantSat && ! report.overCompressed;
        plan.sat.driveDb = cap (drive, 0.0f, 6.0f);
    }

    plan.exciter.active = ! analyzeOnly && ! cleanMode
                          && (report.dullTopEnd || intent.presence > 0.6f)
                          && ! report.sibilant;
    plan.exciter.amount = juce::jlimit (0.05f, 0.45f, 0.15f + (intent.presence - 0.5f) * 0.5f);
    plan.exciter.crossoverHz = 5200.0f;

    /* ================= transient shaper ================= */
    plan.transient.active = ! analyzeOnly && ! cleanMode
                            && (report.overCompressed || g == Genre::Rock || g == Genre::Acoustic);
    plan.transient.attackDb = report.overCompressed ? cap (1.8f * depth, 0.0f, 3.0f) : 1.0f * depth;
    plan.transient.sustainDb = report.overCompressed ? -1.2f * depth : 0.0f;

    /* ================= cleanup ================= */
    plan.expander.active = ! analyzeOnly && (cleanMode || report.noisy);
    plan.expander.floorDb = juce::jmin (report.noiseFloorDb + 8.0f, -45.0f);
    plan.expander.rangeDb = -10.0f;
    plan.expander.attackMs = 6.0f;
    plan.expander.releaseMs = 320.0f;
    plan.expander.holdMs = 90.0f;

    /* ================= reverb (intelligent, optional) ================= */
    plan.reverb.active = false;
    const bool effectsAllowed = intent.allowEffects
                                && (intent.mode == Mode::AutoMaster || intent.mode == Mode::VocalMaster)
                                && ! analyzeOnly && ! cleanMode;
    if (effectsAllowed && intent.reverbAmount > 0.05f)
    {
        plan.reverb.active = true;
        switch (g)
        {
            case Genre::Ballad: case Genre::Worship:
                plan.reverb.type = ReverbType::Hall;      break;
            case Genre::Acoustic:
                plan.reverb.type = ReverbType::Room;      break;
            case Genre::Trap: case Genre::HipHop: case Genre::Reggaeton:
                plan.reverb.type = ReverbType::Ambience;  break;
            case Genre::RnB: case Genre::TrapSoul: case Genre::TrapRomantico:
                plan.reverb.type = ReverbType::Plate;     break;
            case Genre::Electronic: case Genre::Hyperpop:
                plan.reverb.type = ReverbType::Plate;     break;
            case Genre::Pop:
                plan.reverb.type = ReverbType::Studio;    break;
            default:
                plan.reverb.type = ReverbType::Ambience;  break;
        }

        switch (plan.reverb.type)
        {
            case ReverbType::Hall:     plan.reverb.preDelayMs = 32.0f; plan.reverb.decaySeconds = 2.1f;
                                       plan.reverb.highDampHz = 5500.0f; plan.reverb.lowDampHz = 160.0f; break;
            case ReverbType::Plate:    plan.reverb.preDelayMs = 18.0f; plan.reverb.decaySeconds = 1.5f;
                                       plan.reverb.highDampHz = 7000.0f; plan.reverb.lowDampHz = 220.0f; break;
            case ReverbType::Room:     plan.reverb.preDelayMs = 12.0f; plan.reverb.decaySeconds = 0.8f;
                                       plan.reverb.highDampHz = 6500.0f; plan.reverb.lowDampHz = 200.0f; break;
            case ReverbType::Studio:   plan.reverb.preDelayMs = 15.0f; plan.reverb.decaySeconds = 1.0f;
                                       plan.reverb.highDampHz = 6800.0f; plan.reverb.lowDampHz = 200.0f; break;
            case ReverbType::Ambience: plan.reverb.preDelayMs = 8.0f;  plan.reverb.decaySeconds = 0.45f;
                                       plan.reverb.highDampHz = 7500.0f; plan.reverb.lowDampHz = 260.0f; break;
            default: break;
        }

        /* wet ceiling: never drown the vocal. Density, transient level and the
           user knob all pull it down. */
        const float dryRms = juce::jmax (report.rmsDb, -40.0f);
        float wetDb = -26.0f + intent.reverbAmount * 9.0f;
        wetDb -= (1.0f - depth) * 4.0f;
        if (report.hasVocals)      wetDb -= 2.0f;
        if (report.transientDensity > 4.0f) wetDb -= 2.5f;   // busy material
        if (report.loudnessRange < 3.0f)    wetDb -= 1.0f;   // already dense
        wetDb = juce::jmin (wetDb, -12.0f);                  // hard ceiling
        wetDb += dryRms * 0.15f;
        plan.reverb.wetDb = cap (wetDb, -34.0f, -12.0f);
        plan.reverb.width = 0.75f;

        /* delay only for spacious genres and slow material, always quiet */
        plan.delay.active = effectsAllowed
                            && (g == Genre::Ballad || g == Genre::Worship || g == Genre::RnB
                                || g == Genre::TrapSad || g == Genre::Pop
                                || report.transientDensity < 3.0f)
                            && intent.reverbAmount > 0.25f;
        plan.delay.timeMs = 240.0f;
        plan.delay.feedback = 0.25f;
        plan.delay.wetDb = juce::jmin (plan.reverb.wetDb - 8.0f, -18.0f);
        plan.delay.dampHz = 4200.0f;
    }

    /* ================= stereo imaging ================= */
    plan.image.active = ! analyzeOnly;
    plan.image.width = juce::jlimit (0.0f, 2.0f, intent.stereoWidth
                                     * (report.phaseRisk ? 0.6f : 1.0f));
    plan.image.monoBelowHz = (g == Genre::Trap || g == Genre::HipHop
                              || g == Genre::Reggaeton || g == Genre::Electronic)
                             ? 140.0f : 110.0f;
    plan.image.bassMono = true;

    /* ================= loudness routing ================= */
    const float gainToTarget = targetLufs - report.integratedLufs;
    if (report.tooLoud || gainToTarget < -2.0f)
    {
        /* material is louder than the target: attenuate, limiter only guards */
        plan.outputTrimDb = cap (gainToTarget, -24.0f, 0.0f);
        plan.limiter.active = true;
        plan.limiter.ceilingDb = spec.truePeakCeiling;
    }
    else
    {
        plan.outputTrimDb = cap (gainToTarget * depth, -3.0f, 12.0f);
    }
    plan.inputTrimDb = cap (intent.inputGainDb, -12.0f, 12.0f);
    plan.outputTrimDb = cap (plan.outputTrimDb + intent.outputGainDb, -24.0f, 12.0f);

    /* AGC for vocal consistency */
    if (vocalMode && ! analyzeOnly)
    {
        plan.agcTargetRmsDb = -16.0f;
        plan.agcRangeDb = 5.0f;
    }
    else
    {
        plan.agcTargetRmsDb = -18.0f;
        plan.agcRangeDb = 3.0f;
    }

    /* ================= notes (technical report lines) ================= */
    if (report.clippingDetected)
        plan.notes.add ("Clipping detected in source (" + juce::String (report.clippedFraction * 100.0f, 1) + "% of samples)");
    if (report.boomyBass)         plan.notes.add ("Excessive sub/bass energy");
    if (report.muddyLowMid)       plan.notes.add ("Muddy low-mids (200-450 Hz)");
    if (report.harshHighs)        plan.notes.add ("Harsh highs (2.5-5.5 kHz)");
    if (report.sibilant)          plan.notes.add ("Sibilance around 5.5-9 kHz");
    if (report.lacksAir)          plan.notes.add ("Top end lacks air");
    if (report.dullTopEnd)        plan.notes.add ("Dull top end");
    if (report.overCompressed)    plan.notes.add ("Over-compressed source, dynamics limited");
    if (report.phaseRisk)         plan.notes.add ("Phase risk: low correlation");
    if (report.bassNotMono)       plan.notes.add ("Sub-bass is not mono");
    if (report.noisy)             plan.notes.add ("Noise floor elevated (" + juce::String (report.noiseFloorDb, 1) + " dB)");
    for (int k = 0; k < 3; ++k)
        if (report.resonanceFreq[k] > 0.0f)
            plan.notes.add ("Resonance at " + juce::String (report.resonanceFreq[k], 0)
                            + " Hz (+" + juce::String (report.resonanceBoost[k], 1) + " dB)");
    plan.notes.add ("Target: " + juce::String (spec.name) + " "
                    + juce::String (spec.lufs, 1) + " LUFS / "
                    + juce::String (spec.truePeakCeiling, 1) + " dBTP");
    if (analyzeOnly)
        plan.notes.add ("ANALYZE mode: report only, no processing applied");

    return plan;
}

} // namespace dcm
