#include "DcmStandaloneSession.h"
#include <cmath>

namespace dcm
{

namespace
{

juce::String formatTime (double seconds)
{
    const int total = juce::jmax (0, (int) std::floor (seconds));
    const int m = total / 60;
    const int s = total % 60;
    return juce::String (m) + ":" + juce::String (s).paddedLeft ('0', 2);
}

juce::String describeAudio (const LoadedAudio& a)
{
    juce::String s;
    s << a.fileName
      << "  |  " << formatTime (a.durationSeconds())
      << "  |  " << juce::String (a.sampleRate / 1000.0, 1) << " kHz"
      << "  |  " << (a.bitDepth > 0 ? juce::String (a.bitDepth) + "-bit" : juce::String ("bit depth n/a"))
      << "  |  " << (a.numChannels == 1 ? "mono" : "stereo")
      << "  |  Peak " << juce::String (a.measurement.peakDb, 1) << " dB"
      << "  |  " << juce::String (a.measurement.lufs, 1) << " LUFS";
    return s;
}

} // namespace

StandaloneSession::StandaloneSession()
    : juce::Thread ("DCM Offline Worker")
{
    startThread (juce::Thread::Priority::normal);
}

StandaloneSession::~StandaloneSession()
{
    cancelRequested.store (true);
    signalThreadShouldExit();
    wake.signal();
    stopThread (8000);
}

void StandaloneSession::setStatus (const juce::String& s)
{
    const juce::ScopedLock sl (stateLock);
    statusText = s;
}

juce::String StandaloneSession::getStatus() const
{
    const juce::ScopedLock sl (stateLock);
    return statusText;
}

WorkstationInfo StandaloneSession::getInfo() const
{
    const juce::ScopedLock sl (stateLock);
    return info;
}

void StandaloneSession::getPeaks (bool mastered, std::vector<float>& minOut, std::vector<float>& maxOut) const
{
    const juce::ScopedLock sl (stateLock);
    minOut = mastered ? masterMin : origMin;
    maxOut = mastered ? masterMax : origMax;
}

void StandaloneSession::setJob (Job job)
{
    {
        const juce::ScopedLock sl (jobLock);
        pendingJob = std::move (job);
    }
    wake.signal();
}

void StandaloneSession::run()
{
    while (! threadShouldExit())
    {
        wake.wait (100);

        Job job;
        {
            const juce::ScopedLock sl (jobLock);
            job = std::move (pendingJob);
            pendingJob = Job{};
        }

        if (job.type == JobType::None)
            continue;

        if (job.type == JobType::Master)
            runMasterJob (job);
        else if (job.type == JobType::Export)
            runExportJob (job);

        jobKind.store (0);
        cancelRequested.store (false);
        busy.store (false);
    }
}

bool StandaloneSession::importAudio (const juce::File& file, juce::String& error)
{
    if (busy.load())
    {
        error = "Wait for the current job to finish or cancel it first.";
        return false;
    }

    LoadedAudio loaded;
    if (! loadAudioFile (file, loaded, error))
        return false;

    stop();

    std::vector<float> mn, mx;
    computeWaveformPeaks (loaded.buffer, waveformBins, mn, mx);

    {
        const juce::ScopedLock bl (bufferLock);
        originalBuffer = loaded.buffer;
        originalRate = loaded.sampleRate;
        originalFile = file;
        originalLoaded.store (true);

        masteredBuffer.setSize (0, 0);
        masteredRate = loaded.sampleRate;
        masteredLoaded.store (false);
    }

    monitorMastered.store (false);
    origMatchGain.store (1.0f);
    masterMatchGain.store (1.0f);
    sourceLengthSamples.store ((int64_t) loaded.numSamples);
    positionSamples.store (0.0);

    {
        const juce::ScopedLock sl (stateLock);
        origMin = std::move (mn);
        origMax = std::move (mx);
        masterMin.clear();
        masterMax.clear();

        info = WorkstationInfo{};
        info.hasAudio = true;
        info.fileName = loaded.fileName;
        info.formatName = loaded.formatName;
        info.filePath = loaded.filePath;
        info.durationSec = loaded.durationSeconds();
        info.sampleRate = loaded.sampleRate;
        info.bitDepth = loaded.bitDepth;
        info.numChannels = loaded.numChannels;
        info.numSamples = loaded.numSamples;
        info.lossy = loaded.lossy;
        info.original = loaded.measurement;
        statusText = "Imported: " + describeAudio (loaded);
    }

    return true;
}

bool StandaloneSession::startMastering (QualityMode mode, const UserIntent& intent, juce::String& error)
{
    bool expected = false;
    if (! busy.compare_exchange_strong (expected, true))
    {
        error = "Another job is running.";
        return false;
    }

    if (! originalLoaded.load())
    {
        busy.store (false);
        error = "Import an audio file first.";
        return false;
    }

    pause();

    jobKind.store (1);
    cancelRequested.store (false);
    progress.store (0.0f);
    setStatus (mode == QualityMode::Pro ? "Mastering (PRO)..." : "Mastering (LITE)...");

    Job job;
    job.type = JobType::Master;
    job.mode = mode;
    job.intent = intent;
    setJob (std::move (job));
    return true;
}

bool StandaloneSession::startExport (const juce::File& target, ExportFormat format, double targetSampleRate,
                                     juce::String& error)
{
    if (busy.load())
    {
        error = "Another job is running.";
        return false;
    }
    if (! masteredLoaded.load())
    {
        error = "Press MASTER MY TRACK first: there is no mastered audio to export.";
        return false;
    }

    const auto rates = getSupportedExportRates (format);
    if (! rates.contains (targetSampleRate))
    {
        error = "Sample rate " + juce::String (targetSampleRate, 0) + " Hz is not supported for "
              + getExportFormatName (format) + ".";
        return false;
    }

    const auto ext = getExportExtension (format);
    juce::File out = target;
    if (! out.hasFileExtension (ext))
        out = out.withFileExtension (ext);

    {
        const juce::ScopedLock sl (stateLock);
        if (info.filePath.isNotEmpty() && out == juce::File (info.filePath))
        {
            error = "Choose a different destination: the original file is never overwritten.";
            return false;
        }
    }

    if (! out.getParentDirectory().createDirectory())
    {
        error = "Could not create the destination folder.";
        return false;
    }

    juce::File temp (out.getFullPathName() + ".part");
    temp.deleteFile();

    bool expected = false;
    if (! busy.compare_exchange_strong (expected, true))
    {
        error = "Another job is running.";
        return false;
    }

    jobKind.store (2);
    cancelRequested.store (false);
    progress.store (0.0f);
    setStatus ("Exporting " + out.getFileName() + " (" + getExportFormatName (format) + ")...");

    Job job;
    job.type = JobType::Export;
    job.exportTarget = out;
    job.exportTemp = temp;
    job.exportFormat = format;
    job.exportRate = targetSampleRate;
    job.exportTitle = out.getFileNameWithoutExtension();
    setJob (std::move (job));
    return true;
}

void StandaloneSession::cancelCurrentJob()
{
    if (busy.load())
    {
        cancelRequested.store (true);
        setStatus ("Cancelling...");
    }
}

void StandaloneSession::runMasterJob (const Job& job)
{
    auto abortCb = [this] { return threadShouldExit() || cancelRequested.load(); };
    auto progressCb = [this] (float p) { progress.store (juce::jlimit (0.0f, 1.0f, p)); };

    OfflineMasterOptions opts;
    opts.mode = job.mode;
    opts.intent = job.intent;

    OfflineMasterResult res;
    std::vector<float> mn, mx;
    bool haveInput = false;

    {
        const juce::ScopedLock bl (bufferLock);
        haveInput = originalLoaded.load() && originalBuffer.getNumSamples() > 0;
        if (haveInput)
        {
            res = masterTrackOffline (originalBuffer, originalRate, opts, progressCb, abortCb);
            if (! res.aborted && ! abortCb())
            {
                masteredBuffer = std::move (res.mastered);
                masteredRate = originalRate;
                computeWaveformPeaks (masteredBuffer, waveformBins, mn, mx);
                masteredLoaded.store (true);
            }
        }
    }

    if (! haveInput)
    {
        setStatus ("Mastering failed: no imported audio.");
        return;
    }
    if (res.aborted || abortCb())
    {
        setStatus ("Mastering cancelled.");
        return;
    }

    float og = 0.0f, mg = 0.0f;
    computeLoudnessMatchGains (res.before.lufs, res.after.lufs, og, mg);
    origMatchGain.store (dbToGain (og));
    masterMatchGain.store (dbToGain (mg));

    monitorMastered.store (true);
    pause();
    seekToFraction (0.0);

    juce::String status;
    status << "Mastered: " << juce::String (res.after.lufs, 1) << " LUFS"
           << " | TP " << juce::String (res.after.truePeakDb, 1) << " dBTP"
           << " | " << juce::String (res.elapsedMs / 1000.0, 1) << " s"
           << " | " << (res.proMode ? "PRO " + juce::String (res.threadsUsed) + " threads" : juce::String ("LITE"));
    if (res.calibrated)
        status << " | calibrated " << juce::String (res.calibrationTrimDb >= 0.0f ? "+" : "")
               << juce::String (res.calibrationTrimDb, 1) << " dB";

    {
        const juce::ScopedLock sl (stateLock);
        masterMin = std::move (mn);
        masterMax = std::move (mx);
        info.hasMastered = true;
        info.mastered = res.after;
        info.planNotes = res.report.notes;
        info.detectedGenre = genreName (res.report.detectedGenre);
        info.genreConfidence = res.report.genreConfidence;
        info.masterElapsedMs = res.elapsedMs;
        info.threadsUsed = res.threadsUsed;
        info.proMode = res.proMode;
        info.calibrated = res.calibrated;
        info.calibrationTrimDb = res.calibrationTrimDb;
        info.origMatchGainDb = og;
        info.masterMatchGainDb = mg;
        statusText = status;
    }
}

void StandaloneSession::runExportJob (const Job& job)
{
    auto abortCb = [this] { return threadShouldExit() || cancelRequested.load(); };
    auto progressCb = [this] (float p) { progress.store (juce::jlimit (0.0f, 1.0f, p)); };

    juce::String err;
    bool ok = false;

    {
        const juce::ScopedLock bl (bufferLock);
        if (! masteredLoaded.load() || masteredBuffer.getNumSamples() == 0)
        {
            setStatus ("Export failed: there is no mastered audio.");
            job.exportTemp.deleteFile();
            return;
        }

        ok = exportAudioFile (job.exportTemp, masteredBuffer, masteredRate,
                              job.exportFormat, job.exportRate, job.exportTitle,
                              progressCb, err, abortCb);
    }

    if (! ok)
    {
        job.exportTemp.deleteFile();
        setStatus (abortCb() ? "Export cancelled." : "Export failed: " + err);
        return;
    }

    if (job.exportTarget.existsAsFile())
        job.exportTarget.deleteFile();

    if (! job.exportTemp.moveFileTo (job.exportTarget))
    {
        job.exportTemp.deleteFile();
        setStatus ("Export failed: could not write " + job.exportTarget.getFullPathName());
        return;
    }

    progress.store (1.0f);
    setStatus ("Exported: " + job.exportTarget.getFileName()
               + " (" + getExportFormatName (job.exportFormat)
               + ", " + juce::String (job.exportRate / 1000.0, 1) + " kHz) -> "
               + job.exportTarget.getParentDirectory().getFullPathName());
}

/* ======================= transport ======================= */

void StandaloneSession::preparePlayback (double deviceSampleRate, int)
{
    deviceRate = deviceSampleRate > 1000.0 ? deviceSampleRate : 48000.0;
    lastSeekGen = seekGeneration.load();
    playPos = positionSamples.load();
}

bool StandaloneSession::renderPlayback (juce::AudioBuffer<float>& buffer)
{
    if (! originalLoaded.load())
        return false;

    const int n = buffer.getNumSamples();
    const int outCh = buffer.getNumChannels();
    if (n <= 0 || outCh <= 0)
        return true;

    const auto gen = seekGeneration.load();
    if (gen != lastSeekGen)
    {
        lastSeekGen = gen;
        playPos = positionSamples.load();
    }

    if (! playing.load())
    {
        buffer.clear();
        return true;
    }

    const juce::ScopedTryLock tl (bufferLock);
    if (! tl.isLocked())
    {
        buffer.clear();
        return true;
    }

    const bool useMaster = monitorMastered.load() && masteredLoaded.load();
    const auto& src = useMaster ? masteredBuffer : originalBuffer;
    const double srcRate = useMaster ? masteredRate : originalRate;
    const int srcCh = src.getNumChannels();
    const int64_t srcLen = src.getNumSamples();

    if (srcLen <= 1 || srcCh <= 0 || srcRate <= 0.0)
    {
        buffer.clear();
        playing.store (false);
        return true;
    }

    const float gain = volume.load()
                     * (loudnessMatch.load() ? (useMaster ? masterMatchGain.load() : origMatchGain.load())
                                             : 1.0f);
    const double ratio = srcRate / deviceRate;
    const float* srcPtrs[2] = { src.getReadPointer (0), src.getReadPointer (srcCh > 1 ? 1 : 0) };

    auto readAt = [srcLen] (const float* p, int64_t idx) -> float
    {
        if (idx < 0) idx = 0;
        if (idx >= srcLen) idx = srcLen - 1;
        return p[idx];
    };

    const bool sameRate = std::abs (ratio - 1.0) < 1e-9
                       && std::abs (playPos - std::floor (playPos)) < 1e-9;

    if (sameRate)
    {
        const int64_t pos = (int64_t) playPos;
        const int remaining = pos < srcLen ? (int) juce::jmin<int64_t> (n, srcLen - pos) : 0;

        for (int c = 0; c < outCh; ++c)
        {
            buffer.clear (c, 0, n);
            if (remaining <= 0)
                continue;

            if (outCh == 1 && srcCh > 1)
            {
                buffer.addFrom (c, 0, src, 0, (int) pos, remaining, 0.5f);
                buffer.addFrom (c, 0, src, 1, (int) pos, remaining, 0.5f);
            }
            else
            {
                const int sc = juce::jmin (c, srcCh - 1);
                buffer.copyFrom (c, 0, src, sc, (int) pos, remaining);
            }
            if (gain != 1.0f)
                buffer.applyGain (c, 0, remaining, gain);
        }

        playPos = (double) pos + (double) n;
        if (pos + remaining >= srcLen)
        {
            playing.store (false);
            playPos = 0.0;
            positionSamples.store (0.0);
        }
        else
        {
            positionSamples.store (playPos);
        }
        return true;
    }

    /* different source / device rate: 4-point Catmull-Rom interpolation */
    double p = playPos;
    int s = 0;
    for (; s < n; ++s)
    {
        if (p >= (double) (srcLen - 1))
            break;

        const int64_t i0 = (int64_t) std::floor (p);
        const float t = (float) (p - (double) i0);
        const float t2 = t * t;
        const float t3 = t2 * t;

        for (int c = 0; c < outCh; ++c)
        {
            float v = 0.0f;
            if (outCh == 1 && srcCh > 1)
            {
                for (int sc = 0; sc < 2; ++sc)
                {
                    const float* q = srcPtrs[sc];
                    const float xm1 = readAt (q, i0 - 1), x0 = readAt (q, i0);
                    const float x1 = readAt (q, i0 + 1), x2 = readAt (q, i0 + 2);
                    v += x0 + 0.5f * t * (x1 - xm1 + t * (2.0f * xm1 - 5.0f * x0 + 4.0f * x1 - x2
                              + t * (3.0f * (x0 - x1) + x2 - xm1)));
                }
                v *= 0.5f;
            }
            else
            {
                const float* q = srcPtrs[juce::jmin (c, srcCh - 1)];
                const float xm1 = readAt (q, i0 - 1), x0 = readAt (q, i0);
                const float x1 = readAt (q, i0 + 1), x2 = readAt (q, i0 + 2);
                v = x0 + 0.5f * t * (x1 - xm1 + t * (2.0f * xm1 - 5.0f * x0 + 4.0f * x1 - x2
                    + t * (3.0f * (x0 - x1) + x2 - xm1)));
            }
            buffer.setSample (c, s, v * gain);
        }
        p += ratio;
    }

    if (s < n)
        for (int c = 0; c < outCh; ++c)
            buffer.clear (c, s, n - s);

    if (p >= (double) (srcLen - 1))
    {
        playing.store (false);
        playPos = 0.0;
        positionSamples.store (0.0);
    }
    else
    {
        playPos = p;
        positionSamples.store (playPos);
    }
    return true;
}

void StandaloneSession::play()
{
    if (! originalLoaded.load())
        return;

    const double len = (double) sourceLengthSamples.load();
    if (positionSamples.load() >= len - 1.0)
    {
        positionSamples.store (0.0);
        seekGeneration.fetch_add (1);
    }
    playing.store (true);
}

void StandaloneSession::pause()
{
    playing.store (false);
    seekGeneration.fetch_add (1);
}

void StandaloneSession::stop()
{
    playing.store (false);
    positionSamples.store (0.0);
    seekGeneration.fetch_add (1);
}

void StandaloneSession::restart()
{
    if (! originalLoaded.load())
        return;

    positionSamples.store (0.0);
    seekGeneration.fetch_add (1);
    playing.store (true);
}

void StandaloneSession::seekToFraction (double fraction)
{
    const double len = (double) sourceLengthSamples.load();
    if (len <= 0.0)
        return;

    const double f = juce::jlimit (0.0, 1.0, fraction);
    const double pos = juce::jmin (f * len, juce::jmax (0.0, len - 1.0));
    positionSamples.store (pos);
    seekGeneration.fetch_add (1);
}

void StandaloneSession::setVolume (float linearGain)
{
    volume.store (juce::jlimit (0.0f, 1.5f, linearGain));
}

double StandaloneSession::getPositionSeconds() const
{
    const double rate = originalRate > 0.0 ? originalRate : 48000.0;
    return positionSamples.load() / rate;
}

double StandaloneSession::getDurationSeconds() const
{
    const double rate = originalRate > 0.0 ? originalRate : 48000.0;
    return (double) sourceLengthSamples.load() / rate;
}

void StandaloneSession::setMonitorMastered (bool mastered)
{
    monitorMastered.store (mastered && masteredLoaded.load());
}

void StandaloneSession::setLoudnessMatch (bool enabled)
{
    loudnessMatch.store (enabled);
}

} // namespace dcm
