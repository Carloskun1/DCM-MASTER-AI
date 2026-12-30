#include "DcmAnalyzer.h"

namespace dcm
{

MasterAnalyzer::MasterAnalyzer (MasterEngine& e)
    : juce::Thread ("DcmAnalyzer"), engine (e)
{
}

MasterAnalyzer::~MasterAnalyzer()
{
    release();
}

void MasterAnalyzer::prepare (double sampleRate, int maxBlockSize)
{
    fs = sampleRate;
    fifoCapacity = juce::jmax (1 << 16, (int) (2.0 * sampleRate) + maxBlockSize);
    fifo.setSize (maxChannels, fifoCapacity, false, false, true);
    fifo.clear();
    fifoRead = 0; fifoWrite = 0;

    const int window = (int) (4.0 * sampleRate);
    accumulate.setSize (maxChannels, window, false, false, true);
    accumulate.clear();
    accumulatePos = 0;
    accumulateFill = 0;

    extractor.prepare (sampleRate);
    reportReady = false;
    busy = false;
    requestPending = false;
    startThread (juce::Thread::Priority::normal);
}

void MasterAnalyzer::release()
{
    if (isThreadRunning())
        stopThread (2000);
}

bool MasterAnalyzer::pushAudio (const float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, maxChannels, numChannels);
    const int cap = fifo.getNumSamples();
    const int w = fifoWrite.load();
    const int r = fifoRead.load();
    const int used = (w - r + cap) % cap;
    const int free_ = cap - 1 - used;
    if (numSamples > free_)
        return false;   // drop silently: analysis is best-effort, RT safe

    for (int s = 0; s < numSamples; ++s)
        for (int c = 0; c < chans; ++c)
            fifo.setSample (c, (w + s) % cap, channels[c][s]);

    fifoWrite.store ((w + numSamples) % cap);
    return true;
}

void MasterAnalyzer::requestAnalysis (const UserIntent& intent)
{
    {
        const juce::ScopedLock sl (intentMutex);
        pendingIntent = intent;
    }
    reportReady = false;
    requestPending = true;
    notify();
}

ProblemReport MasterAnalyzer::lastReport() const
{
    const juce::ScopedLock sl (reportMutex);
    return report;
}

void MasterAnalyzer::run()
{
    while (! threadShouldExit())
    {
        if (! requestPending.load())
        {
            wait (-1);
            continue;
        }

        busy = true;
        requestPending = false;

        /* drain FIFO into accumulate (rolling, keep the latest 4 s) */
        const int cap = fifo.getNumSamples();
        int r = fifoRead.load();
        const int w = fifoWrite.load();
        int available = (w - r + cap) % cap;

        const int window = accumulate.getNumSamples();
        while (available > 0 && ! threadShouldExit())
        {
            const int chunk = juce::jmin (available, 4096);
            for (int c = 0; c < maxChannels; ++c)
                for (int s = 0; s < chunk; ++s)
                    accumulate.setSample (c, (accumulatePos + s) % window,
                                          fifo.getSample (c, (r + s) % cap));
            accumulatePos = (accumulatePos + chunk) % window;
            accumulateFill = juce::jmin (accumulateFill + chunk, window);
            r = (r + chunk) % cap;
            available -= chunk;
        }
        fifoRead.store (r);

        if (accumulateFill < (int) (1.5 * fs))
        {
            busy = false;
            continue;   // not enough audio yet; user can press again
        }

        performAnalysis();
        busy = false;
    }
}

void MasterAnalyzer::performAnalysis()
{
    ProblemReport rep;
    const int chans = accumulate.getNumChannels();
    const int ringSize = accumulate.getNumSamples();
    const int n = juce::jlimit (1, ringSize, accumulateFill);

    /* copy the filled part in chronological order so partial windows
       are analysed without trailing silence */
    juce::AudioBuffer<float> window (chans, n);
    for (int c = 0; c < chans; ++c)
    {
        const float* src = accumulate.getReadPointer (c);
        float* dst = window.getWritePointer (c);
        int pos = (accumulatePos - n + ringSize) % ringSize;
        for (int s = 0; s < n; ++s)
        {
            dst[s] = src[pos];
            pos = (pos + 1) % ringSize;
        }
    }

    /* ----- basic level / clip / DC measurements on the raw window ----- */
    const auto* l = window.getReadPointer (0);

    double sumSq = 0.0;
    float peak = 0.0f;
    int clipped = 0;
    double dc = 0.0;
    for (int s = 0; s < n; ++s)
    {
        const float v = l[s];
        sumSq += (double) v * v;
        peak = juce::jmax (peak, std::abs (v));
        dc += v;
        if (std::abs (v) > 0.995f) ++clipped;
    }
    rep.rmsDb = gainToDb ((float) std::sqrt (sumSq / (double) n));
    rep.truePeakDb = engine.loudness.maxTruePeak();
    rep.rmsDb = engine.loudness.rmsDb();
    rep.integratedLufs = engine.loudness.integrated();
    rep.shortTermLufs = engine.loudness.shortTerm();
    rep.loudnessRange = engine.loudness.loudnessRange();
    rep.crestDb = rep.truePeakDb - rep.rmsDb;
    rep.clippedFraction = (float) clipped / (float) n;
    (void) peak;
    rep.clippingDetected = rep.clippedFraction > 0.0005f || rep.truePeakDb > -0.05f;
    rep.dcOffset = std::abs (dc / (double) n) > 0.01f;
    rep.overCompressed = rep.crestDb < 6.0f;
    rep.tooQuiet = rep.integratedLufs < -20.0f;
    rep.tooLoud = rep.integratedLufs > -8.0f;
    rep.sampleRate = (int) fs;

    /* ----- full feature extraction ----- */
    const AudioFeatures f = computeFeatures (window, fs, extractor);

    for (int k = 0; k < BandEdges::numBands; ++k)
        rep.bandEnergyDb[k] = f.bandEnergyDb[k];
    rep.spectralCentroid = f.spectralCentroid;
    rep.subBassRatio = f.subBassRatio;
    rep.mudRatio = f.mudRatio;
    rep.harshRatio = f.harshRatio;
    rep.sibilanceRatio = f.sibilanceRatio;
    rep.airRatio = f.airRatio;
    rep.noiseFloorDb = f.noiseFloorDb;
    rep.transientDensity = f.transientDensity;
    for (int k = 0; k < 3; ++k)
    {
        rep.resonanceFreq[k] = f.resonanceFreq[k];
        rep.resonanceBoost[k] = f.resonanceBoost[k];
    }

    /* tonal balance statistics → flags */
    const float lowDb  = 0.5f * (f.bandEnergyDb[0] + f.bandEnergyDb[1]);
    const float highDb = 0.5f * (f.bandEnergyDb[7] + f.bandEnergyDb[8]);
    rep.tonalTilt = highDb - lowDb;
    rep.dullTopEnd  = f.airRatio < 0.008f && rep.tonalTilt < -6.0f;
    rep.lacksAir    = f.airRatio < 0.006f;
    rep.boomyBass   = f.subBassRatio > 0.16f || f.bandEnergyDb[0] > f.bandEnergyDb[4] + 4.5f;
    rep.muddyLowMid = f.mudRatio > 0.13f || f.bandEnergyDb[3] > f.bandEnergyDb[5] + 3.0f;
    rep.harshHighs  = f.harshRatio > 0.09f || f.bandEnergyDb[7] > f.bandEnergyDb[5] + 3.5f;
    rep.sibilant    = f.sibilanceRatio > 0.05f && rep.hasVocals;
    rep.noisy       = f.noiseFloorDb > -52.0f;

    /* stereo */
    rep.correlation = f.correlation;
    rep.stereoWidthPct = 100.0f * f.sideEnergyRatio * 2.0f;
    rep.phaseRisk = f.correlation < -0.2f;
    rep.bassNotMono = f.subPhaseSideRatio > 0.25f;
    rep.balanceDb = f.balanceDb;

    /* vocals */
    rep.vocalConfidence = f.vocalConfidence;
    rep.hasVocals = f.vocalConfidence > 0.35f;
    rep.vocalPresence = f.vocalPresence;
    rep.instrumentSeparation = juce::jlimit (0.0f, 1.0f,
        0.5f + 0.5f * (f.sideEnergyRatio - 0.25f) * 2.0f);

    /* ----- genre ----- */
    const GenreScores gs = classifyGenre (f);
    rep.detectedGenre = gs.best;
    rep.genreConfidence = gs.confidence;

    /* ----- summary notes ----- */
    rep.notes.clear();
    rep.notes.add ("LUFS I: " + juce::String (rep.integratedLufs, 1)
                   + " | LRA: " + juce::String (rep.loudnessRange, 1)
                   + " | TP: " + juce::String (rep.truePeakDb, 1) + " dBTP");
    rep.notes.add ("Crest: " + juce::String (rep.crestDb, 1)
                   + " dB | Centroid: " + juce::String (rep.spectralCentroid, 0) + " Hz");

    /* ----- plan (unless ANALYZE-only request) ----- */
    UserIntent intent;
    {
        const juce::ScopedLock sl (intentMutex);
        intent = pendingIntent;
    }
    if (intent.mode != Mode::Analyze)
    {
        const MasterPlan plan = MasterPlanner::build (rep, gs, intent, fs);
        engine.setPlan (plan);
        for (auto& note : plan.notes)
            rep.notes.add (note);
    }

    {
        const juce::ScopedLock sl (reportMutex);
        report = rep;
    }
    reportReady = true;

    if (onReportReady)
        onReportReady (rep);
}

} // namespace dcm
