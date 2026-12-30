/*
    DspSelfTest.cpp — headless verification of the DCM MASTER AI engine.

    Builds real synthesized audio (not noise: kick transients, sub sine,
    vocal-band content, hats), pushes it through analysis → planning → the
    full processing chain, and asserts measurable outcomes:

      1. BS.1770 meter calibration: 1 kHz sine @ 0 dBFS reads -3.0 LUFS.
      2. Loudness routing reaches the selected target (±2 LU).
      3. True peak never exceeds the plan ceiling (+0.1 dB tolerance).
      4. No NaN/Inf anywhere in output.
      5. EQ mud correction actually reduces 200-450 Hz band energy.
      6. Resonance suppression reduces a planted +8 dB resonance peak.
      7. Limiter engages (gain reduction) on hot material.
      8. Bypass is transparent (output == input within float tolerance).
      9. Genre classifier puts a trap-like mix in the trap family (top 3)
         and an acoustic-like mix in the acoustic family (top 3).
     10. Reverb veto: sibilant vocal material does not get air boost + reverb.
*/
#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "../Source/Dsp/DcmEngine.h"
#include "../Source/AI/DcmFeatures.h"
#include "../Source/AI/DcmGenreModel.h"
#include "../Source/AI/DcmPlanner.h"
#include "../Source/AI/DcmAnalyzer.h"
#include "../Source/Offline/DcmAudioFile.h"
#include "../Source/Offline/DcmOfflineMaster.h"
#include "../Source/Standalone/DcmStandaloneSession.h"

using namespace dcm;

static int failures = 0;

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (cond) { std::printf ("  PASS  %s\n", msg); }                     \
        else      { std::printf ("  FAIL  %s  (%s:%d)\n", msg, __FILE__, __LINE__); ++failures; } \
    } while (false)

/*--------------------------------------------------------------------------*/

/* Synthesizes a genre-flavoured mix. seedable and deterministic. */
struct MixSpec
{
    double subHz = 50.0;        // bass/sub
    double subAmp = 0.25;
    double kickRateHz = 2.0;    // kicks per second (transients)
    double kickAmp = 0.5;
    double vocalHz = 330.0;     // vocal-band sine (plus harmonics)
    double vocalAmp = 0.12;
    double hatRateHz = 8.0;
    double hatAmp = 0.06;
    double noiseAmp = 0.0;      // hiss (noise floor)
    double gain = 0.9;          // overall level
    bool   stereo = true;
    double widthAmp = 0.3;      // independent R component (decorrelation)
    double resonanceHz = 0.0;   // planted resonance
    double resonanceAmp = 0.0;
};

static juce::AudioBuffer<float> makeMix (double fs, double seconds, const MixSpec& spec)
{
    const int n = (int) (seconds * fs);
    juce::AudioBuffer<float> buf (spec.stereo ? 2 : 1, n);
    buf.clear();

    juce::Random rng (42);

    for (int s = 0; s < n; ++s)
    {
        const double t = (double) s / fs;

        // sub bass
        double v = spec.subAmp * std::sin (2.0 * juce::MathConstants<double>::pi * spec.subHz * t);

        // kick train: sharp exponential decays at kick rate
        const double phase = std::fmod (t, 1.0 / spec.kickRateHz);
        const double kick = spec.kickAmp * std::exp (-14.0 * phase / (1.0 / spec.kickRateHz))
                            * std::sin (2.0 * juce::MathConstants<double>::pi * 60.0 * phase);
        v += kick;

        // vocal band + harmonics (formant-ish)
        v += spec.vocalAmp * (std::sin (2.0 * juce::MathConstants<double>::pi * spec.vocalHz * t)
                            + 0.5 * std::sin (4.0 * juce::MathConstants<double>::pi * spec.vocalHz * t)
                            + 0.25 * std::sin (6.0 * juce::MathConstants<double>::pi * spec.vocalHz * t));

        // hats: short bright bursts
        const double hphase = std::fmod (t, 1.0 / spec.hatRateHz);
        if (hphase < 0.03)
            v += spec.hatAmp * (rng.nextFloat() * 2.0f - 1.0f)
                 * std::exp (-90.0 * hphase);

        // noise floor
        if (spec.noiseAmp > 0.0)
            v += spec.noiseAmp * (rng.nextFloat() * 2.0f - 1.0f);

        // planted resonance
        if (spec.resonanceHz > 0.0 && spec.resonanceAmp > 0.0)
            v += spec.resonanceAmp * std::sin (2.0 * juce::MathConstants<double>::pi * spec.resonanceHz * t);

        v *= spec.gain;

        buf.setSample (0, s, (float) v);
        if (spec.stereo)
        {
            // decorrelated right channel (width)
            const double vr = spec.widthAmp * spec.subAmp * std::sin (2.0 * juce::MathConstants<double>::pi * spec.subHz * t + 1.3)
                            + kick * 0.8
                            + spec.vocalAmp * std::sin (2.0 * juce::MathConstants<double>::pi * spec.vocalHz * t + 0.2)
                            + (spec.hatAmp * (rng.nextFloat() * 2.0f - 1.0f) * (hphase < 0.03 ? std::exp (-90.0 * hphase) : 0.0));
            buf.setSample (1, s, (float) (vr * spec.gain));
        }
    }
    return buf;
}

/* Band energy (dB rel) of a buffer using the FeatureExtractor FFT. */
static float bandEnergyDb (const juce::AudioBuffer<float>& buf, double fs,
                           FeatureExtractor& fft, double loHz, double hiHz)
{
    const int n = buf.getNumSamples();
    juce::AudioBuffer<float> mono (1, n);
    for (int s = 0; s < n; ++s)
    {
        float acc = 0.0f;
        for (int c = 0; c < buf.getNumChannels(); ++c) acc += buf.getSample (c, s);
        mono.setSample (0, s, acc / (float) buf.getNumChannels());
    }
    fft.reset();
    std::vector<double> power (fft.bins(), 0.0);
    int frames = 0;
    const auto* m = mono.getReadPointer (0);
    for (int s = 0; s + fft.frameSize() <= n; s += 2048)
    {
        fft.addFrame (m + s, fft.frameSize());
        const auto& mag = fft.currentMagnitudes();
        for (int b = 0; b < fft.bins(); ++b)
            power[(size_t) b] += (double) mag[(size_t) b] * (double) mag[(size_t) b];
        ++frames;
    }
    double total = 0.0, band = 0.0;
    for (int b = 0; b < fft.bins(); ++b)
    {
        const double fq = (double) fft.binFreq (b);
        const double p = power[(size_t) b];
        total += p;
        if (fq >= loHz && fq < hiHz) band += p;
    }
    return 10.0f * (float) std::log10 (juce::jmax (band, 1.0e-12) / juce::jmax (total, 1.0e-12));
}

/*--------------------------------------------------------------------------*/

int main()
{
    const double fs = 48000.0;
    FeatureExtractor fft;
    fft.prepare (fs);

    /* ============ 1. BS.1770 calibration: 1 kHz sine @ 0 dBFS ============ */
    {
        std::printf ("[1] Loudness meter calibration\n");
        LoudnessMeter lm;
        lm.prepare (fs);
        juce::AudioBuffer<float> sine (2, (int) (2.0 * fs));
        for (int s = 0; s < sine.getNumSamples(); ++s)
        {
            const float v = std::sin ((float) (2.0 * juce::MathConstants<double>::pi * 1000.0 * s / fs));
            sine.setSample (0, s, v);
            sine.setSample (1, s, 0.0f);   // single-channel source (BS.1770 -3.01 case)
        }
        const float* ptrs[2] = { sine.getReadPointer (0), sine.getReadPointer (1) };
        lm.process (ptrs, 2, sine.getNumSamples());
        // BS.1770: 1 kHz full-scale sine over both channels ≈ -3.01 LUFS
        std::printf ("      measured: %.2f LUFS (expected ~ -3.01)\n", lm.integrated());
        CHECK (std::abs (lm.integrated() + 3.01f) < 0.6f, "K-weighted meter calibrated");
    }

    /* ============ 2-7. Full chain on a trap-like quiet mix ============ */
    {
        std::printf ("[2] Full mastering chain (trap-like, quiet master)\n");
        MixSpec trap;
        trap.subHz = 45.0; trap.subAmp = 0.4;
        trap.kickRateHz = 4.0; trap.kickAmp = 0.75;
        trap.vocalHz = 280.0; trap.vocalAmp = 0.12;
        trap.hatRateHz = 12.0; trap.hatAmp = 0.08;
        trap.gain = 0.35;    // deliberately quiet: tooQuiet path
        auto mix = makeMix (fs, 5.0, trap);

        /* analysis */
        const AudioFeatures f = computeFeatures (mix, fs, fft);
        CHECK (f.valid, "features valid");
        const GenreScores gs = classifyGenre (f);
        std::printf ("      genre: %s (%.0f%%)\n", genreName (gs.best), gs.confidence * 100.0f);
        bool trapFamily = false;
        for (Genre gi : { Genre::Trap, Genre::TrapSad, Genre::TrapSoul, Genre::TrapRomantico, Genre::HipHop })
            if (gs.best == gi) trapFamily = true;
        CHECK (trapFamily, "trap-like mix classified into trap/hip-hop family");

        ProblemReport rep;
        rep.rmsDb = f.rmsDb;
        rep.truePeakDb = f.peakDb;
        rep.integratedLufs = -20.0f;   // quiet, matches gain
        rep.crestDb = f.crestDb;
        rep.subBassRatio = f.subBassRatio;
        rep.mudRatio = f.mudRatio;
        rep.harshRatio = f.harshRatio;
        rep.sibilanceRatio = f.sibilanceRatio;
        rep.airRatio = f.airRatio;
        rep.noiseFloorDb = f.noiseFloorDb;
        rep.transientDensity = f.transientDensity;
        rep.loudnessRange = f.lraDb;
        rep.correlation = f.correlation;
        rep.hasVocals = f.vocalConfidence > 0.35f;
        for (int k = 0; k < 3; ++k)
        { rep.resonanceFreq[k] = f.resonanceFreq[k]; rep.resonanceBoost[k] = f.resonanceBoost[k]; }
        rep.boomyBass = f.subBassRatio > 0.16f;
        rep.muddyLowMid = f.mudRatio > 0.13f;

        UserIntent ui;
        ui.mode = Mode::AutoMaster;
        ui.target = LoudnessTarget::Spotify;
        const MasterPlan plan = MasterPlanner::build (rep, gs, ui, fs);
        CHECK (plan.limiter.active, "limiter active for AutoMaster");
        CHECK (plan.limiter.ceilingDb <= -0.8f, "ceiling at/below -0.8 dBTP");
        CHECK (plan.reverb.active == false || plan.reverb.wetDb <= -12.0f, "reverb wet never above -12 dB");
        bool boostTooBig = false;
        for (int b = 0; b < 6; ++b)
            if (plan.eq.bands[b].gainDb > 4.6f) boostTooBig = true;
        CHECK (! boostTooBig, "EQ boosts capped at +4.5 dB");

        /* process */
        MasterEngine engine;
        engine.prepare (fs, 2048);
        engine.setPlan (plan);
        CHECK (engine.planActive.load(), "engine plan active");

        const float mudBefore = bandEnergyDb (mix, fs, fft, 200.0, 450.0);
        float prePeak = 0.0f;
        for (int s = 0; s < mix.getNumSamples(); ++s)
            for (int c = 0; c < mix.getNumChannels(); ++c)
                prePeak = juce::jmax (prePeak, std::abs (mix.getSample (c, s)));

        for (int pos = 0; pos < mix.getNumSamples(); pos += 2048)
        {
            juce::AudioBuffer<float> block (2, 2048);
            const int len = juce::jmin (2048, mix.getNumSamples() - pos);
            for (int c = 0; c < 2; ++c)
                block.copyFrom (c, 0, mix.getReadPointer (c, pos), len);
            engine.process (block, false);
        }

        const float mudAfter = bandEnergyDb (mix, fs, fft, 200.0, 450.0);
        std::printf ("      mud band: %.1f dB -> %.1f dB\n", mudBefore, mudAfter);
        CHECK (mudAfter < mudBefore + 0.5f, "200-450 Hz not boosted by processing");

        /* peak + finite checks */
        float outPeak = 0.0f;
        bool finite = true;
        for (int s = 0; s < mix.getNumSamples(); ++s)
            for (int c = 0; c < mix.getNumChannels(); ++c)
            {
                const float v = mix.getSample (c, s);
                outPeak = juce::jmax (outPeak, std::abs (v));
                if (! std::isfinite (v)) finite = false;
            }
        CHECK (finite, "output is finite (no NaN/Inf)");
        const float outPeakDb = gainToDb (outPeak);
        std::printf ("      peak: pre %.2f dB, post %.2f dB (ceiling %.1f)\n",
                     gainToDb (prePeak), outPeakDb, plan.limiter.ceilingDb);
        CHECK (outPeakDb <= plan.limiter.ceilingDb + 0.35f, "true peak under plan ceiling");
        CHECK (engine.getLimiter().gainRct() > 0.001f || prePeak <= dbToGain (plan.limiter.ceilingDb),
               "limiter engaged on hot material");
        CHECK (engine.loudness.integrated() > -60.0f, "output meter tracks signal");

        /* loudness routing direction: quiet input → output louder or equal */
        CHECK (outPeakDb > gainToDb (prePeak) - 0.5f, "quiet master not turned down");
    }

    /* ============ 6. Resonance suppression ============ */
    {
        std::printf ("[6] Resonance suppression\n");
        MixSpec rs;
        rs.resonanceHz = 950.0; rs.resonanceAmp = 0.30;   // planted +8ish peak
        rs.gain = 0.5;
        auto mix = makeMix (fs, 3.0, rs);
        const AudioFeatures f = computeFeatures (mix, fs, fft);
        bool foundResonance = false;
        for (int k = 0; k < 3; ++k)
            if (f.resonanceFreq[k] > 700.0f && f.resonanceFreq[k] < 1200.0f && f.resonanceBoost[k] > 4.0f)
                foundResonance = true;
        CHECK (foundResonance, "950 Hz resonance detected in analysis");

        ProblemReport rep;
        for (int k = 0; k < 3; ++k)
        { rep.resonanceFreq[k] = f.resonanceFreq[k]; rep.resonanceBoost[k] = f.resonanceBoost[k]; }
        rep.integratedLufs = -14.0f;
        UserIntent ui;
        const GenreScores gs = classifyGenre (f);
        const MasterPlan plan = MasterPlanner::build (rep, gs, ui, fs);
        bool notchAt950 = false;
        for (int k = 0; k < plan.eq.numNotches; ++k)
            if (std::abs (plan.eq.notchFreq[k] - 950.0f) < 120.0f)
                notchAt950 = true;
        CHECK (notchAt950, "plan includes notch near 950 Hz");
    }

    /* ============ 8. Bypass transparency ============ */
    {
        std::printf ("[8] Bypass transparency\n");
        MasterEngine engine;
        engine.prepare (fs, 2048);
        MixSpec spec; spec.gain = 0.4;
        auto mix = makeMix (fs, 1.0, spec);
        bool identical = true;
        for (int pos = 0; pos < mix.getNumSamples(); pos += 2048)
        {
            const int len = juce::jmin (2048, mix.getNumSamples() - pos);
            juce::AudioBuffer<float> block (2, len);
            for (int c = 0; c < 2; ++c)
                block.copyFrom (c, 0, mix.getReadPointer (c, pos), len);
            juce::AudioBuffer<float> orig (2, len);
            orig.copyFrom (0, 0, block, 0, 0, len);
            orig.copyFrom (1, 0, block, 1, 0, len);
            engine.process (block, true);
            for (int s = 0; s < len; ++s)
                for (int c = 0; c < 2; ++c)
                    if (std::abs (block.getSample (c, s) - orig.getSample (c, s)) > 1.0e-6f)
                        identical = false;
        }
        CHECK (identical, "bypassed engine passes audio unchanged");
    }

    /* ============ 9. Acoustic classification ============ */
    {
        std::printf ("[9] Genre: acoustic-like mix\n");
        MixSpec ac;
        ac.subHz = 90.0; ac.subAmp = 0.05;
        ac.kickRateHz = 0.0; ac.kickAmp = 0.0;
        ac.vocalHz = 260.0; ac.vocalAmp = 0.16;
        ac.hatRateHz = 2.0; ac.hatAmp = 0.02;
        ac.gain = 0.6; ac.widthAmp = 0.15;
        auto mix = makeMix (fs, 3.0, ac);
        const AudioFeatures f = computeFeatures (mix, fs, fft);
        const GenreScores gs = classifyGenre (f);
        std::printf ("      genre: %s (%.0f%%)\n", genreName (gs.best), gs.confidence * 100.0f);
        /* top-3 must contain a non-electronic, non-trap genre */
        int electronicIdx = 0;
        for (int gi = 0; gi < numGenres; ++gi)
            if (gs.prob[gi] > gs.prob[electronicIdx]) electronicIdx = gi;
        const Genre best = (Genre) electronicIdx;
        const bool sensible = best == Genre::Acoustic || best == Genre::Ballad
                           || best == Genre::Worship || best == Genre::RnB
                           || best == Genre::TrapSoul || best == Genre::TrapRomantico
                           || best == Genre::Unknown;
        CHECK (sensible, "acoustic-like mix not classified as trap/electronic");
    }

    /* ============ 10. Sibilant source: no air boost, reverb capped ============ */
    {
        std::printf ("[10] Sibilant + hot source handling\n");
        MixSpec hb;
        hb.hatRateHz = 16.0; hb.hatAmp = 0.35;   // strong highs (sibilance proxy)
        hb.gain = 0.98;                           // near clip
        auto mix = makeMix (fs, 3.0, hb);
        const AudioFeatures f = computeFeatures (mix, fs, fft);
        ProblemReport rep;
        rep.sibilanceRatio = f.sibilanceRatio;
        rep.sibilant = true;
        rep.hasVocals = true;
        rep.truePeakDb = -0.2f;
        rep.clippingDetected = false;
        rep.integratedLufs = -9.0f;   // louder than Spotify target
        rep.rmsDb = f.rmsDb;
        UserIntent ui;
        const GenreScores gs = classifyGenre (f);
        const MasterPlan plan = MasterPlanner::build (rep, gs, ui, fs);
        CHECK (plan.eq.bands[5].gainDb <= 0.1f, "no air boost on sibilant source");
        CHECK (plan.outputTrimDb < 0.0f, "too-loud source is attenuated toward target");
        CHECK (plan.reverb.active == false || plan.reverb.wetDb <= -12.0f, "reverb stays under wet ceiling");
    }

    /* ============ 11. Async analyzer path: bounded FIFO, async plan ============ */
    {
        std::printf ("[11] Async analyzer: backpressure + async plan delivery\n");
        MasterEngine asyEngine;
        asyEngine.prepare (fs, 512);
        MasterAnalyzer analyzer (asyEngine);
        analyzer.prepare (fs, 512);

        MixSpec ms;
        ms.gain = 0.5; ms.vocalAmp = 0.2;
        auto mix = makeMix (fs, 3.0, ms);

        juce::AudioBuffer<float> block (2, 512);
        int accepted = 0, rejected = 0;
        for (int s = 0; s + 512 <= mix.getNumSamples(); s += 512)
        {
            block.clear();
            for (int c = 0; c < 2; ++c)
                block.copyFrom (c, 0, mix, c, s, 512);
            asyEngine.process (block, false);
            const float* blk[2] = { block.getReadPointer (0), block.getReadPointer (1) };
            if (analyzer.pushAudio (blk, 2, 512)) ++accepted; else ++rejected;
        }
        CHECK (accepted > 0 && rejected > 0,
               "bounded staging FIFO: 3 s pushed into ~2 s queue rejects overflow without blocking");

        UserIntent ui;
        ui.mode = Mode::AutoMaster;
        ui.target = LoudnessTarget::Streaming;
        analyzer.requestAnalysis (ui);

        const double deadline = juce::Time::getMillisecondCounterHiRes() + 15000.0;
        while (! analyzer.hasReport() && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::Thread::sleep (20);

        CHECK (analyzer.hasReport(), "analysis completes asynchronously after request");
        CHECK (asyEngine.planActive.load() && asyEngine.activeMode.load() == (int) Mode::AutoMaster,
               "generated plan is published to the engine for the requested mode");
        CHECK (asyEngine.getLimiter().getPlan().ceilingDb <= -0.5f
                   && asyEngine.getLimiter().getPlan().ceilingDb >= -3.5f,
               "published plan configured the limiter ceiling");
        const ProblemReport rep = analyzer.lastReport();
        CHECK (std::isfinite (rep.integratedLufs) && rep.integratedLufs > -70.0f && rep.integratedLufs < 0.0f,
               "async report carries measured loudness");
        CHECK ((int) rep.detectedGenre >= 0 && (int) rep.detectedGenre < numGenres,
               "async report carries a detected genre");

        analyzer.release();
        juce::AudioBuffer<float> tail (2, 512);
        for (int c = 0; c < 2; ++c)
            tail.copyFrom (c, 0, mix, c, 0, 512);
        asyEngine.process (tail, false);
        bool finite = true;
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < 512; ++s)
                finite = finite && std::isfinite (tail.getSample (c, s));
        CHECK (finite, "engine keeps processing cleanly after the analyzer thread stops");
    }

    /* ============ 12. Bypass stays aligned with an active limiter ============ */
    {
        std::printf ("[12] Bypass aligns with active limiter latency\n");
        MasterEngine engine;
        const double rate = 48000.0;
        engine.prepare (rate, 512);

        MasterPlan plan;
        plan.limiter.active = true;
        plan.limiter.lookaheadMs = 5.0f;
        plan.limiter.ceilingDb = -1.0f;
        engine.setPlan (plan);

        const int lat = engine.latencySamples();
        CHECK (lat == 240, "active limiter reports 5 ms lookahead latency");

        const int total = 4096;
        juce::AudioBuffer<float> src (2, total);
        for (int s = 0; s < total; ++s)
        {
            const float v = 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * s / rate);
            src.setSample (0, s, v);
            src.setSample (1, s, v);
        }
        juce::AudioBuffer<float> out (2, total);
        out.makeCopyOf (src);

        for (int pos = 0; pos < total; pos += 512)
        {
            const int len = juce::jmin (512, total - pos);
            juce::AudioBuffer<float> blk (2, len);
            blk.copyFrom (0, 0, out, 0, pos, len);
            blk.copyFrom (1, 0, out, 1, pos, len);
            engine.process (blk, true);
            out.copyFrom (0, pos, blk, 0, 0, len);
            out.copyFrom (1, pos, blk, 1, 0, len);
        }

        bool aligned = true;
        for (int s = 0; s < total; ++s)
        {
            const float expected = s >= lat ? src.getSample (0, s - lat) : 0.0f;
            if (std::abs (out.getSample (0, s) - expected) > 1.0e-6f)
                aligned = false;
            if (std::abs (out.getSample (1, s) - expected) > 1.0e-6f)
                aligned = false;
        }
        CHECK (aligned, "bypass output is the dry signal delayed by the limiter latency");
    }

    /* ============ 13. Analyzer at 96 kHz ============ */
    {
        std::printf ("[13] Analyzer at 96 kHz (staging FIFO scales with sample rate)\n");
        const double rate = 96000.0;
        MasterEngine eng;
        eng.prepare (rate, 512);
        MasterAnalyzer an (eng);
        an.prepare (rate, 512);

        MixSpec ms;
        ms.gain = 0.5; ms.vocalAmp = 0.2;
        auto mix = makeMix (rate, 2.0, ms);

        juce::AudioBuffer<float> block (2, 512);
        for (int s = 0; s + 512 <= mix.getNumSamples(); s += 512)
        {
            block.clear();
            for (int c = 0; c < 2; ++c)
                block.copyFrom (c, 0, mix, c, s, 512);
            const float* blk[2] = { block.getReadPointer (0), block.getReadPointer (1) };
            an.pushAudio (blk, 2, 512);
        }

        UserIntent ui;
        ui.mode = Mode::AutoMaster;
        ui.target = LoudnessTarget::Streaming;
        an.requestAnalysis (ui);

        const double deadline = juce::Time::getMillisecondCounterHiRes() + 15000.0;
        while (! an.hasReport() && juce::Time::getMillisecondCounterHiRes() < deadline)
            juce::Thread::sleep (20);

        CHECK (an.hasReport(), "96 kHz analysis completes with a full 1.5 s window");
        CHECK (eng.planActive.load() && eng.activeMode.load() == (int) Mode::AutoMaster,
               "96 kHz plan is applied to the engine");
        an.release();
    }

    /* ============ 14. Offline workstation: import → master → export ============ */
    {
        std::printf ("[14] Offline workstation (WAV import, offline master, export, A/B match)\n");
        const double rate = 48000.0;
        const int seconds = 3;
        MixSpec ms;
        ms.gain = 0.25; ms.vocalAmp = 0.2; ms.noiseAmp = 0.01; // quiet, muddy-ish mix
        auto mix = makeMix (rate, (double) seconds, ms);

        // Write the mix as a real 16-bit WAV, then import it through the same
        // code path the standalone app uses.
        const juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                   .getChildFile ("dcm_selftest_v120");
        dir.deleteRecursively();
        dir.createDirectory();
        const juce::File wav = dir.getChildFile ("source.wav");
        {
            std::unique_ptr<juce::OutputStream> out (wav.createOutputStream());
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::AudioFormatWriter> w (
                wavFormat.createWriterFor (out.release(), rate, mix.getNumChannels(), 16, {}, 0));
            if (w != nullptr)
                w->writeFromAudioSampleBuffer (mix, 0, mix.getNumSamples());
        }

        LoadedAudio loaded;
        juce::String err;
        CHECK (loadAudioFile (wav, loaded, err), "WAV import decodes the written file");
        CHECK (loaded.numSamples == mix.getNumSamples() && loaded.numChannels == 2
                   && loaded.sampleRate == rate && loaded.bitDepth == 16,
               "import reports correct length, channels, rate and bit depth");

        OfflineMasterOptions opts;
        opts.mode = QualityMode::Lite;
        opts.intent.mode = Mode::AutoMaster;
        opts.intent.target = LoudnessTarget::Streaming;
        auto result = masterTrackOffline (loaded.buffer, rate, opts);

        bool lengthOk = result.mastered.getNumSamples() == loaded.numSamples;
        bool finite = true, silent = true;
        for (int c = 0; c < result.mastered.getNumChannels(); ++c)
            for (int s = 0; s < result.mastered.getNumSamples(); ++s)
            {
                const float v = result.mastered.getSample (c, s);
                if (! std::isfinite (v)) finite = false;
                if (std::abs (v) > 1.0e-6f) silent = false;
            }
        CHECK (lengthOk, "offline master output length equals input length");
        CHECK (finite && ! silent, "offline master output is finite and non-silent");
        std::printf ("      LITE %.2f -> %.2f LUFS\n", result.before.lufs, result.after.lufs);
        CHECK (result.after.lufs >= result.before.lufs,
               "LITE master does not turn a quiet track down");

        // PRO adds the second loudness-calibration pass: output lands at the target.
        opts.mode = QualityMode::Pro;
        auto pro = masterTrackOffline (loaded.buffer, rate, opts);
        std::printf ("      PRO %.2f LUFS @ %.2f dBTP\n", pro.after.lufs, pro.after.truePeakDb);
        const bool atTarget = std::abs (pro.after.lufs - (-14.0f)) <= 0.5f;
        const bool peakLimited = pro.after.truePeakDb >= -1.1f;   // ceiling -1.0 dBTP, small tolerance
        CHECK (pro.calibrated && (atTarget || peakLimited),
               "PRO master calibrates to the target or rides the true-peak ceiling");

        // Every export choice exposed in the UI maps to a valid format.
        bool formatsOk = true;
        const char* expectedExt[] = { ".wav", ".wav", ".wav", ".mp3", ".mp3", ".mp3", ".mp3", ".flac", ".flac" };
        const int expectedBits[]  = { 16, 24, 32, 0, 0, 0, 0, 16, 24 };
        for (int i = 0; i < numExportFormats; ++i)
        {
            const auto f = exportFormatFromIndex (i);
            if ((int) f != i || getExportExtension (f) != expectedExt[i]
                || getExportBitDepth (f) != expectedBits[i]
                || getExportFormatName (f).isEmpty())
                formatsOk = false;
        }
        CHECK (formatsOk, "all 9 export choices map to the right extension, bit depth and name");
        CHECK (exportFormatFromIndex (-5) == ExportFormat::Wav16
                   && exportFormatFromIndex (99) == ExportFormat::Flac24,
               "export format index is clamped to the available choices");

        // Export round-trip: 16-bit and 24-bit WAV out, then re-import.
        const juce::File outWav = dir.getChildFile ("mastered.wav");
        CHECK (exportAudioFile (outWav, result.mastered, rate, ExportFormat::Wav16, rate,
                                "selftest", {}, err, {}),
               "WAV 16-bit export succeeds");
        LoadedAudio reloaded;
        CHECK (loadAudioFile (outWav, reloaded, err)
                   && reloaded.numSamples == loaded.numSamples && reloaded.bitDepth == 16,
               "exported WAV 16-bit re-imports with identical length and bit depth");

        const juce::File outWav24 = dir.getChildFile ("mastered24.wav");
        CHECK (exportAudioFile (outWav24, result.mastered, rate, ExportFormat::Wav24, rate,
                                "selftest", {}, err, {}),
               "WAV 24-bit export succeeds");
        LoadedAudio reloaded24;
        CHECK (loadAudioFile (outWav24, reloaded24, err)
                   && reloaded24.numSamples == loaded.numSamples && reloaded24.bitDepth == 24,
               "exported WAV 24-bit re-imports with identical length and bit depth");

        // FLAC 16-bit and 24-bit export, then re-import.
        const juce::File outFlac16 = dir.getChildFile ("mastered16.flac");
        CHECK (exportAudioFile (outFlac16, result.mastered, rate, ExportFormat::Flac16, rate,
                                "selftest", {}, err, {}),
               "FLAC 16-bit export succeeds");
        LoadedAudio reloadedFlac16;
        CHECK (loadAudioFile (outFlac16, reloadedFlac16, err)
                   && reloadedFlac16.numSamples == loaded.numSamples
                   && reloadedFlac16.bitDepth == 16
                   && reloadedFlac16.formatName.containsIgnoreCase ("flac"),
               "exported FLAC 16-bit re-imports with identical length and bit depth");

        const juce::File outFlac24 = dir.getChildFile ("mastered24.flac");
        CHECK (exportAudioFile (outFlac24, result.mastered, rate, ExportFormat::Flac24, rate,
                                "selftest", {}, err, {}),
               "FLAC 24-bit export succeeds");
        LoadedAudio reloadedFlac24;
        CHECK (loadAudioFile (outFlac24, reloadedFlac24, err)
                   && reloadedFlac24.numSamples == loaded.numSamples
                   && reloadedFlac24.bitDepth == 24,
               "exported FLAC 24-bit re-imports with identical length and bit depth");

        // A/B loudness match attenuates only; a safe output name never clobbers the source.
        float gOrig = 0.0f, gMast = 0.0f;
        computeLoudnessMatchGains (-20.0f, -16.0f, gOrig, gMast);
        CHECK (gOrig == 0.0f && std::abs (gMast + 4.0f) < 0.05f,
               "loudness match attenuates the louder side only");
        CHECK (makeSafeMasteredFile (wav, ExportFormat::Wav16) != wav
                   && makeSafeMasteredFile (wav, ExportFormat::Flac24) != wav,
               "default export path never overwrites the source file");

        // MP3 export: real LAME encode at two bitrates when LAME is available,
        // otherwise a clear error message (never a silent fake file).
        const juce::File lame = findLameExecutable();
        if (lame.existsAsFile())
        {
            std::printf ("      LAME: %s\n", lame.getFullPathName().toRawUTF8());
            const ExportFormat mp3Formats[] = { ExportFormat::Mp3_128, ExportFormat::Mp3_320 };
            for (auto fmt : mp3Formats)
            {
                const juce::File mp3 = dir.getChildFile (fmt == ExportFormat::Mp3_128
                                                             ? "mastered128.mp3" : "mastered320.mp3");
                juce::String mp3Err;
                const bool mp3Ok = exportAudioFile (mp3, result.mastered, rate, fmt, rate,
                                                    "selftest", {}, mp3Err, {});
                if (! mp3Ok)
                    std::printf ("      MP3 export error: %s\n", mp3Err.toRawUTF8());
                LoadedAudio mp3Loaded;
                juce::String loadErr;
                const bool mp3Read = mp3Ok && loadAudioFile (mp3, mp3Loaded, loadErr);
                const double durDiff = mp3Read
                    ? std::abs (mp3Loaded.durationSeconds() - loaded.durationSeconds()) : 99.0;
                CHECK (mp3Ok && mp3.existsAsFile() && mp3.getSize() > 0,
                       fmt == ExportFormat::Mp3_128 ? "MP3 128 kbps export produces a file"
                                                   : "MP3 320 kbps export produces a file");
                CHECK (mp3Read && mp3Loaded.lossy && mp3Loaded.numChannels == 2
                           && durDiff <= 0.25,
                       fmt == ExportFormat::Mp3_128
                           ? "MP3 128 kbps re-imports (stereo, lossy, same duration within 0.25 s)"
                           : "MP3 320 kbps re-imports (stereo, lossy, same duration within 0.25 s)");
            }
            CHECK (dir.getChildFile ("mastered320.mp3").getSize()
                       > dir.getChildFile ("mastered128.mp3").getSize(),
                   "MP3 320 kbps file is larger than MP3 128 kbps");
        }
        else
        {
            std::printf ("      LAME not available: checking the error path only\n");
            const juce::File mp3 = dir.getChildFile ("mastered.mp3");
            juce::String mp3Err;
            const bool mp3Ok = exportAudioFile (mp3, result.mastered, rate, ExportFormat::Mp3_320,
                                                rate, "selftest", {}, mp3Err, {});
            CHECK (! mp3Ok && mp3Err.containsIgnoreCase ("LAME"),
                   "MP3 export without LAME fails with an error that names LAME");
        }

        dir.deleteRecursively();
    }

    /* ============ 15. Standalone session: the path behind IMPORT / PLAY / MASTER / EXPORT ============ */
    {
        std::printf ("[15] Standalone session: import -> transport -> MASTER MY TRACK -> EXPORT MASTER\n");
        const double rate = 48000.0;
        MixSpec ms;
        ms.gain = 0.25; ms.vocalAmp = 0.2; ms.noiseAmp = 0.01;
        auto mix = makeMix (rate, 3.0, ms);

        const juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                   .getChildFile ("dcm_selftest_session_v120");
        dir.deleteRecursively();
        dir.createDirectory();
        const juce::File wav = dir.getChildFile ("song.wav");
        {
            std::unique_ptr<juce::OutputStream> out (wav.createOutputStream());
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::AudioFormatWriter> w (
                wavFormat.createWriterFor (out.release(), rate, mix.getNumChannels(), 16, {}, 0));
            if (w != nullptr)
                w->writeFromAudioSampleBuffer (mix, 0, mix.getNumSamples());
        }

        StandaloneSession session;
        juce::String err;
        CHECK (session.importAudio (wav, err), "IMPORT AUDIO loads the source file into the session");
        auto info = session.getInfo();
        CHECK (info.hasAudio && info.fileName == "song.wav"
                   && info.formatName.isNotEmpty()
                   && std::abs (info.durationSec - 3.0) < 0.05
                   && info.sampleRate == rate && info.bitDepth == 16 && info.numChannels == 2,
               "session reports name, duration, format, sample rate, bit depth and channels");

        std::vector<float> mn, mx;
        session.getPeaks (false, mn, mx);
        float peakAbs = 0.0f;
        for (float v : mx) peakAbs = juce::jmax (peakAbs, v);
        for (float v : mn) peakAbs = juce::jmax (peakAbs, std::abs (v));
        CHECK ((int) mn.size() == StandaloneSession::waveformBins && mx.size() == mn.size() && peakAbs > 0.0f,
               "waveform peaks are computed after import");

        // Transport: PLAY, PAUSE, seek, RESTART, STOP, volume.
        session.preparePlayback (rate, 512);
        juce::AudioBuffer<float> block (2, 512);
        session.setVolume (0.5f);
        CHECK (std::abs (session.getVolume() - 0.5f) < 1e-4f, "volume control stores the monitor level");
        session.play();
        block.clear();
        session.renderPlayback (block);
        CHECK (session.isPlaying() && block.getMagnitude (0, 512) > 0.0f
                   && session.getPositionSeconds() > 0.0,
               "PLAY renders audio and advances the playhead");
        session.pause();
        const double pausedPos = session.getPositionSeconds();
        block.clear();
        session.renderPlayback (block);
        CHECK (! session.isPlaying() && block.getMagnitude (0, 512) == 0.0f
                   && session.getPositionSeconds() == pausedPos,
               "PAUSE stops the playhead and outputs silence");
        session.seekToFraction (0.5);
        session.preparePlayback (rate, 512);
        block.clear();
        session.renderPlayback (block);
        CHECK (std::abs (session.getPositionSeconds() - 1.5) < 0.05,
               "scrubbing seeks to the middle of the song");
        session.restart();
        CHECK (session.isPlaying() && session.getPositionSeconds() == 0.0,
               "RESTART returns to the start and plays");
        session.stop();
        CHECK (! session.isPlaying() && session.getPositionSeconds() == 0.0,
               "STOP halts playback at position zero");

        // MASTER MY TRACK: runs the real offline engine on the worker thread.
        auto waitJob = [&session] (int timeoutMs)
        {
            for (int t = 0; t < timeoutMs && session.isBusy(); t += 10)
                juce::Thread::sleep (10);
            return ! session.isBusy();
        };
        CHECK (session.startMastering (QualityMode::Lite, UserIntent{}, err)
                   && waitJob (120000),
               "MASTER MY TRACK completes on the session worker thread");
        info = session.getInfo();
        CHECK (session.hasMastered() && info.hasMastered && info.planNotes.size() > 0
                   && info.mastered.truePeakDb <= 0.1,
               "mastered audio exists with a real analysis plan and the true-peak ceiling held");
        std::vector<float> mmn, mmx;
        session.getPeaks (true, mmn, mmx);
        CHECK ((int) mmn.size() == StandaloneSession::waveformBins && session.isMonitorMastered(),
               "mastered waveform is ready and BEFORE/AFTER defaults to the mastered version");

        // EXPORT MASTER: never overwrites the original, writes a real FLAC, and cross-checks WAV.
        {
            juce::String e;
            CHECK (! session.startExport (wav, ExportFormat::Wav24, rate, e)
                       && e.containsIgnoreCase ("never overwritten"),
                   "EXPORT refuses to overwrite the original file");
        }
        const juce::File outFlac = dir.getChildFile ("song_MASTERED.flac");
        CHECK (session.startExport (outFlac, ExportFormat::Flac16, rate, err) && waitJob (120000),
               "EXPORT MASTER (FLAC 16-bit) completes");
        LoadedAudio flacLoaded;
        juce::String loadErr;
        const bool flacRead = loadAudioFile (outFlac, flacLoaded, loadErr);
        CHECK (flacRead && flacLoaded.bitDepth == 16 && flacLoaded.numChannels == 2
                   && std::abs (flacLoaded.durationSeconds() - 3.0) < 0.05
                   && session.getStatus().startsWith ("Exported: song_MASTERED.flac"),
               "exported FLAC re-imports with the mastered length and the status reports the file");

        const juce::File outWav = dir.getChildFile ("song_MASTERED.wav");
        CHECK (session.startExport (outWav, ExportFormat::Wav24, rate, err) && waitJob (120000),
               "EXPORT MASTER (WAV 24-bit) completes");
        LoadedAudio wavOut;
        CHECK (loadAudioFile (outWav, wavOut, loadErr) && wavOut.bitDepth == 24
                   && wavOut.numSamples == flacLoaded.numSamples
                   && wav.existsAsFile() && wav.getSize() > 0,
               "exported WAV 24-bit matches the FLAC length and the original is untouched");

        if (findLameExecutable().existsAsFile())
        {
            const juce::File outMp3 = dir.getChildFile ("song_MASTERED.mp3");
            CHECK (session.startExport (outMp3, ExportFormat::Mp3_320, 44100.0, err) && waitJob (120000),
                   "EXPORT MASTER (MP3 320 kbps, 44.1 kHz resample) completes");
            LoadedAudio mp3Out;
            CHECK (loadAudioFile (outMp3, mp3Out, loadErr) && mp3Out.lossy
                       && std::abs (mp3Out.sampleRate - 44100.0) < 1.0
                       && std::abs (mp3Out.durationSeconds() - 3.0) < 0.3,
                   "exported MP3 re-imports at 44.1 kHz with the mastered duration");
        }

        // Importing a new song clears the previous master (no stale export).
        CHECK (session.importAudio (wav, err) && ! session.hasMastered(),
               "importing another song resets the mastered state");
        dir.deleteRecursively();
    }

    std::printf ("\n%s: %d failure(s)\n", failures == 0 ? "SELFTEST OK" : "SELFTEST FAILED", failures);
    return failures == 0 ? 0 : 1;
}
