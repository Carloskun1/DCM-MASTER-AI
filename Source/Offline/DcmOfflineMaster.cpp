#include "DcmOfflineMaster.h"
#include <mutex>
#include <thread>

namespace dcm
{

namespace
{

constexpr int renderBlockSize = 4096;
constexpr int maxRenderChannels = 2;

ProblemReport buildReport (const juce::AudioBuffer<float>& audio, double fs,
                           const LoudnessMeter& meter, const AudioFeatures& f,
                           const GenreScores& gs)
{
    ProblemReport rep;
    const int chans = juce::jlimit (1, 2, audio.getNumChannels());
    const int n = audio.getNumSamples();

    int64_t clipped = 0;
    int64_t total = 0;
    double dc = 0.0;
    for (int c = 0; c < chans; ++c)
    {
        const float* p = audio.getReadPointer (c);
        for (int s = 0; s < n; ++s)
        {
            const float v = p[s];
            if (std::abs (v) > 0.995f) ++clipped;
            dc += (double) v;
            ++total;
        }
    }

    rep.truePeakDb = meter.maxTruePeak();
    rep.rmsDb = meter.rmsDb();
    rep.integratedLufs = meter.integrated();
    rep.shortTermLufs = meter.shortTerm();
    rep.loudnessRange = meter.loudnessRange();
    rep.crestDb = rep.truePeakDb - rep.rmsDb;
    rep.clippedFraction = total > 0 ? (float) clipped / (float) total : 0.0f;
    rep.clippingDetected = rep.clippedFraction > 0.0005f || rep.truePeakDb > -0.05f;
    rep.dcOffset = total > 0 && std::abs (dc / (double) total) > 0.01;
    rep.overCompressed = rep.crestDb < 6.0f;
    rep.tooQuiet = rep.integratedLufs < -20.0f;
    rep.tooLoud = rep.integratedLufs > -8.0f;
    rep.sampleRate = (int) fs;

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

    const float lowDb  = 0.5f * (f.bandEnergyDb[0] + f.bandEnergyDb[1]);
    const float highDb = 0.5f * (f.bandEnergyDb[7] + f.bandEnergyDb[8]);
    rep.tonalTilt = highDb - lowDb;
    rep.dullTopEnd  = f.airRatio < 0.008f && rep.tonalTilt < -6.0f;
    rep.lacksAir    = f.airRatio < 0.006f;
    rep.boomyBass   = f.subBassRatio > 0.16f || f.bandEnergyDb[0] > f.bandEnergyDb[4] + 4.5f;
    rep.muddyLowMid = f.mudRatio > 0.13f || f.bandEnergyDb[3] > f.bandEnergyDb[5] + 3.0f;
    rep.harshHighs  = f.harshRatio > 0.09f || f.bandEnergyDb[7] > f.bandEnergyDb[5] + 3.5f;

    rep.correlation = f.correlation;
    rep.stereoWidthPct = 100.0f * f.sideEnergyRatio * 2.0f;
    rep.phaseRisk = f.correlation < -0.2f;
    rep.bassNotMono = f.subPhaseSideRatio > 0.25f;
    rep.balanceDb = f.balanceDb;

    rep.vocalConfidence = f.vocalConfidence;
    rep.hasVocals = f.vocalConfidence > 0.35f;
    rep.sibilant = f.sibilanceRatio > 0.05f && rep.hasVocals;
    rep.noisy = f.noiseFloorDb > -52.0f;
    rep.vocalPresence = f.vocalPresence;
    rep.instrumentSeparation = juce::jlimit (0.0f, 1.0f,
        0.5f + 0.5f * (f.sideEnergyRatio - 0.25f) * 2.0f);

    rep.detectedGenre = gs.best;
    rep.genreConfidence = gs.confidence;

    rep.notes.clear();
    rep.notes.add ("LUFS I: " + juce::String (rep.integratedLufs, 1)
                   + " | LRA: " + juce::String (rep.loudnessRange, 1)
                   + " | TP: " + juce::String (rep.truePeakDb, 1) + " dBTP");
    rep.notes.add ("Crest: " + juce::String (rep.crestDb, 1)
                   + " dB | Centroid: " + juce::String (rep.spectralCentroid, 0) + " Hz");
    return rep;
}

/* Renders input [0, n) into out with one engine. If feedStart > 0 the engine
   runs from feedStart for warm-up, and output is captured for input positions
   [captureStart, captureEnd). Returns false only on abort. */
bool renderRange (const juce::AudioBuffer<float>& input, double fs,
                  const MasterPlan& plan, int warmupOrFeedStart,
                  int captureStart, int captureEnd,
                  juce::AudioBuffer<float>& out,   // sized (ch, captureEnd - captureStart)
                  const std::function<bool()>& shouldAbort,
                  const std::function<void (float)>& progress = {})
{
    const int ch = juce::jlimit (1, 2, input.getNumChannels());
    const int n = input.getNumSamples();

    MasterEngine engine;
    engine.prepare (fs, renderBlockSize);
    engine.setPlan (plan);
    engine.reset();

    const int lat = engine.latencySamples();
    const int feedStart = juce::jmax (0, warmupOrFeedStart);
    const int feedEnd = juce::jmin (n, captureEnd);
    const int64_t feedLen = (int64_t) (feedEnd - feedStart) + lat;

    juce::AudioBuffer<float> block (ch, renderBlockSize);

    int64_t fed = 0;
    while (fed < feedLen)
    {
        if (shouldAbort && shouldAbort())
            return false;

        block.clear();
        for (int s = 0; s < renderBlockSize; ++s)
        {
            const int64_t pos = feedStart + fed + s;
            if (pos < feedEnd)
                for (int c = 0; c < ch; ++c)
                    block.getWritePointer (c)[s] = input.getReadPointer (juce::jmin (c, input.getNumChannels() - 1))[(int) pos];
        }

        engine.process (block, false);

        for (int s = 0; s < renderBlockSize; ++s)
        {
            const int64_t inPos = (int64_t) feedStart + fed + s - lat;
            if (inPos >= captureStart && inPos < captureEnd)
            {
                const int dst = (int) (inPos - captureStart);
                for (int c = 0; c < ch; ++c)
                    out.getWritePointer (c)[dst] = block.getReadPointer (c)[s];
            }
        }

        fed += renderBlockSize;
        if (progress)
            progress ((float) juce::jmin (fed, feedLen) / (float) juce::jmax ((int64_t) 1, feedLen));
    }

    return true;
}

} // namespace

ProblemReport analyzeTrackOffline (const juce::AudioBuffer<float>& audio,
                                   double sampleRate,
                                   const UserIntent& intent,
                                   MasterPlan* planOut)
{
    ProblemReport rep;
    const int ch = juce::jlimit (1, 2, audio.getNumChannels());
    const int n = audio.getNumSamples();
    if (n <= 0 || sampleRate <= 0.0)
        return rep;

    LoudnessMeter meter;
    meter.prepare (sampleRate);

    constexpr int block = 4096;
    for (int pos = 0; pos < n; pos += block)
    {
        const int len = juce::jmin (block, n - pos);
        const float* chans[2] = { audio.getReadPointer (0) + pos,
                                  audio.getReadPointer (ch > 1 ? 1 : 0) + pos };
        meter.process (chans, ch, len);
    }

    FeatureExtractor extractor;
    extractor.prepare (sampleRate);
    const AudioFeatures f = computeFeatures (audio, sampleRate, extractor);
    const GenreScores gs = classifyGenre (f);

    rep = buildReport (audio, sampleRate, meter, f, gs);

    if (planOut != nullptr && intent.mode != Mode::Analyze)
        *planOut = MasterPlanner::build (rep, gs, intent, sampleRate);

    return rep;
}

bool renderMasterOffline (const juce::AudioBuffer<float>& input,
                          double sampleRate,
                          const MasterPlan& plan,
                          QualityMode mode,
                          int maxThreads,
                          juce::AudioBuffer<float>& output,
                          std::function<void (float)> progress,
                          const std::function<bool()>& shouldAbort,
                          int* threadsUsedOut)
{
    const int ch = juce::jlimit (1, 2, input.getNumChannels());
    const int n = input.getNumSamples();
    if (threadsUsedOut != nullptr)
        *threadsUsedOut = 1;
    if (n <= 0 || sampleRate <= 0.0)
    {
        output.setSize (ch, juce::jmax (1, n));
        output.clear();
        return true;
    }

    std::mutex progressMutex;
    auto report = [&] (float p)
    {
        if (progress)
        {
            const std::lock_guard<std::mutex> lk (progressMutex);
            progress (juce::jlimit (0.0f, 1.0f, p));
        }
    };

    output.setSize (ch, n);
    output.clear();

    int hw = (int) std::thread::hardware_concurrency();
    if (maxThreads > 0)
        hw = juce::jmin (hw > 0 ? hw : 1, maxThreads);
    else
        hw = hw > 0 ? hw : 1;

    const int warmup = (int) std::lround (sampleRate * 2.0);
    const int xfade = (int) std::lround (sampleRate * 0.05);   // 50 ms
    const int minSegLen = (int) std::lround (sampleRate * 8.0);

    int threads = mode == QualityMode::Pro ? juce::jlimit (1, 8, hw) : 1;
    if (mode == QualityMode::Pro)
        threads = juce::jmin (threads, juce::jmax (1, n / minSegLen));

    if (threads <= 1)
    {
        const bool ok = renderRange (input, sampleRate, plan, 0, 0, n, output, shouldAbort,
                                     [&] (float p) { report (p); });
        return ok;
    }

    /* -------- PRO: parallel segments with warm-up + crossfade -------- */
    struct Segment
    {
        int nominalStart = 0, nominalEnd = 0;
        int rStart = 0, rEnd = 0;
        juce::AudioBuffer<float> audio;
    };

    const int segLen = ((n + threads - 1) / threads);
    std::vector<Segment> segments;
    for (int k = 0; k < threads; ++k)
    {
        Segment s;
        s.nominalStart = k * segLen;
        s.nominalEnd = juce::jmin (n, s.nominalStart + segLen);
        if (s.nominalStart >= n)
            break;
        s.rStart = juce::jmax (0, s.nominalStart - xfade / 2);
        s.rEnd = juce::jmin (n, s.nominalEnd + xfade / 2);
        s.audio.setSize (ch, s.rEnd - s.rStart);
        s.audio.clear();
        segments.push_back (std::move (s));
    }

    const int numSegs = (int) segments.size();
    std::atomic<int64_t> done { 0 };
    std::atomic<int> nextSegment { 0 };
    std::atomic<bool> aborted { false };
    int64_t totalWork = 0;
    for (const auto& s : segments)
        totalWork += (int64_t) (s.rEnd - s.rStart) + warmup;

    auto worker = [&]()
    {
        for (;;)
        {
            const int idx = nextSegment.fetch_add (1);
            if (idx >= numSegs)
                return;
            if (aborted.load() || (shouldAbort && shouldAbort()))
            {
                aborted.store (true);
                return;
            }
            auto& s = segments[(size_t) idx];
            const int inStart = juce::jmax (0, s.rStart - warmup);
            int before = 0;
            if (! renderRange (input, sampleRate, plan, inStart, s.rStart, s.rEnd, s.audio,
                               [&] () { return aborted.load() || (shouldAbort && shouldAbort()); }))
            {
                aborted.store (true);
                return;
            }
            (void) before;
            const int64_t segWork = (int64_t) (s.rEnd - s.rStart) + (s.rStart - inStart);
            done.fetch_add (segWork, std::memory_order_relaxed);
            report ((float) done.load() / (float) juce::jmax ((int64_t) 1, totalWork));
        }
    };

    std::vector<std::thread> pool;
    const int workerCount = juce::jmin (threads, numSegs);
    for (int t = 0; t < workerCount; ++t)
        pool.emplace_back (worker);
    for (auto& th : pool)
        th.join();

    if (aborted.load())
        return false;

    if (threadsUsedOut != nullptr)
        *threadsUsedOut = workerCount;

    /* -------- assemble with linear crossfades over the segments -------- */
    auto copyRange = [&] (int dstStart, const Segment& s, int srcStart, int count)
    {
        for (int i = 0; i < count; ++i)
            for (int c = 0; c < ch; ++c)
                output.getWritePointer (c)[dstStart + i] = s.audio.getReadPointer (c)[srcStart + i];
    };

    int cursor = 0;
    for (int k = 0; k < numSegs; ++k)
    {
        const Segment& s = segments[(size_t) k];
        if (k == numSegs - 1)
        {
            copyRange (cursor, s, cursor - s.rStart, n - cursor);
            break;
        }

        const int boundary = s.nominalEnd;
        const int ovStart = juce::jmax (cursor, boundary - xfade / 2);
        const int ovEnd = juce::jmin (n, boundary + xfade / 2);

        if (ovStart > cursor)
            copyRange (cursor, s, cursor - s.rStart, ovStart - cursor);

        const Segment& nxt = segments[(size_t) k + 1];
        const int len = juce::jmax (0, ovEnd - ovStart);
        for (int i = 0; i < len; ++i)
        {
            const float t = len > 1 ? (float) (i + 1) / (float) (len + 1) : 0.5f;
            const int pos = ovStart + i;
            for (int c = 0; c < ch; ++c)
            {
                const float a = s.audio.getReadPointer (c)[pos - s.rStart];
                const float b = nxt.audio.getReadPointer (c)[pos - nxt.rStart];
                output.getWritePointer (c)[pos] = a * (1.0f - t) + b * t;
            }
        }
        cursor = ovEnd;
    }

    report (1.0f);
    return true;
}

OfflineMasterResult masterTrackOffline (const juce::AudioBuffer<float>& input,
                                        double sampleRate,
                                        const OfflineMasterOptions& options,
                                        std::function<void (float)> progress,
                                        const std::function<bool()>& shouldAbort)
{
    OfflineMasterResult res;
    res.proMode = options.mode == QualityMode::Pro;
    res.before = measureAudio (input, sampleRate);

    const double t0 = juce::Time::getMillisecondCounterHiRes();

    auto report = [&progress] (float p)
    {
        if (progress) progress (juce::jlimit (0.0f, 1.0f, p));
    };
    report (0.02f);

    MasterPlan plan;
    res.report = analyzeTrackOffline (input, sampleRate, options.intent, &plan);
    res.plan = plan;
    report (0.10f);

    if (options.intent.mode == Mode::Analyze)
    {
        res.mastered = input;
        res.after = res.before;
        res.elapsedMs = juce::Time::getMillisecondCounterHiRes() - t0;
        report (1.0f);
        return res;
    }

    const bool ok = renderMasterOffline (input, sampleRate, plan, options.mode, 0, res.mastered,
                                         [&] (float p) { report (0.10f + 0.80f * p); },
                                         shouldAbort, &res.threadsUsed);
    if (! ok)
    {
        res.aborted = true;
        res.mastered.clear();
        res.elapsedMs = juce::Time::getMillisecondCounterHiRes() - t0;
        return res;
    }

    res.after = measureAudio (res.mastered, sampleRate);

    /* PRO second pass: calibrate the rendered loudness to the target without
       exceeding the limiter ceiling. LITE stays single-pass. */
    if (options.mode == QualityMode::Pro)
    {
        const auto spec = loudnessSpec (plan.target);
        const float delta = spec.lufs - res.after.lufs;
        if (std::abs (delta) > 0.25f)
        {
            const float headroomDb = spec.truePeakCeiling - res.after.truePeakDb;
            float trim = juce::jlimit (-6.0f, 9.0f, delta);
            if (trim > 0.0f)
                trim = juce::jmin (trim, juce::jmax (0.0f, headroomDb));
            if (std::abs (trim) >= 0.1f)
            {
                res.mastered.applyGain (dbToGain (trim));
                res.calibrationTrimDb = trim;
                res.calibrated = true;
                res.after = measureAudio (res.mastered, sampleRate);
            }
        }
    }

    res.elapsedMs = juce::Time::getMillisecondCounterHiRes() - t0;
    report (1.0f);
    return res;
}

void computeLoudnessMatchGains (float originalLufs, float masteredLufs,
                                float& originalGainDb, float& masteredGainDb)
{
    const float target = juce::jmin (originalLufs, masteredLufs);
    originalGainDb = juce::jlimit (-24.0f, 0.0f, target - originalLufs);
    masteredGainDb = juce::jlimit (-24.0f, 0.0f, target - masteredLufs);
}

} // namespace dcm
