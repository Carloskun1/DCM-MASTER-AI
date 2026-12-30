/*
    DcmStandaloneSession.h — state of the standalone mastering workstation.

    Owns the imported (original) audio, the rendered master, playback transport
    (used directly from the processor's audio callback) and a single background
    worker thread that runs offline mastering and export jobs so the audio
    thread and UI never block.
*/
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include "../Offline/DcmOfflineMaster.h"
#include "../Offline/DcmAudioFile.h"

namespace dcm
{

struct WorkstationInfo
{
    bool hasAudio = false;
    bool hasMastered = false;
    juce::String fileName, formatName, filePath;
    double durationSec = 0.0;
    double sampleRate = 0.0;
    int bitDepth = 0;
    int numChannels = 0;
    int64_t numSamples = 0;
    bool lossy = false;

    AudioFileMeasurement original;
    AudioFileMeasurement mastered;

    juce::StringArray planNotes;
    juce::String detectedGenre;
    float genreConfidence = 0.0f;
    double masterElapsedMs = 0.0;
    int threadsUsed = 1;
    bool proMode = false;
    bool calibrated = false;
    float calibrationTrimDb = 0.0f;

    float origMatchGainDb = 0.0f;
    float masterMatchGainDb = 0.0f;
};

class StandaloneSession : private juce::Thread
{
public:
    static constexpr int waveformBins = 1024;

    StandaloneSession();
    ~StandaloneSession() override;

    /* ---- message thread API ---- */
    bool importAudio (const juce::File& file, juce::String& error);
    bool startMastering (QualityMode mode, const UserIntent& intent, juce::String& error);
    bool startExport (const juce::File& target, ExportFormat format, double targetSampleRate,
                      juce::String& error);
    void cancelCurrentJob();

    bool isBusy() const noexcept { return busy.load(); }
    bool isMastering() const noexcept { return busy.load() && jobKind.load() == 1; }
    bool isExporting() const noexcept { return busy.load() && jobKind.load() == 2; }
    float getProgress() const noexcept { return progress.load(); }
    juce::String getStatus() const;

    WorkstationInfo getInfo() const;
    void getPeaks (bool mastered, std::vector<float>& minOut, std::vector<float>& maxOut) const;

    /* ---- audio thread / transport ---- */
    bool hasAudio() const noexcept { return originalLoaded.load(); }
    bool hasMastered() const noexcept { return masteredLoaded.load(); }
    void preparePlayback (double deviceSampleRate, int maxBlockSamples);
    bool renderPlayback (juce::AudioBuffer<float>& buffer);

    void play();
    void pause();
    void stop();
    void restart();
    void seekToFraction (double fraction);
    void setVolume (float linearGain);
    float getVolume() const noexcept { return volume.load(); }
    bool isPlaying() const noexcept { return playing.load(); }
    double getPositionSeconds() const;
    double getDurationSeconds() const;

    void setMonitorMastered (bool mastered);
    bool isMonitorMastered() const noexcept { return monitorMastered.load(); }
    void setLoudnessMatch (bool enabled);
    bool isLoudnessMatchEnabled() const noexcept { return loudnessMatch.load(); }

    /* Raw buffers for the self-test / diagnostics (read-only, message thread). */
    const juce::AudioBuffer<float>& getOriginalBuffer() const noexcept { return originalBuffer; }
    const juce::AudioBuffer<float>& getMasteredBuffer() const noexcept { return masteredBuffer; }

private:
    enum class JobType { None, Master, Export };

    struct Job
    {
        JobType type = JobType::None;
        QualityMode mode = QualityMode::Lite;
        UserIntent intent;
        juce::File exportTarget, exportTemp;
        ExportFormat exportFormat = ExportFormat::Wav24;
        double exportRate = 48000.0;
        juce::String exportTitle;
    };

    void run() override;
    void runMasterJob (const Job& job);
    void runExportJob (const Job& job);
    void setStatus (const juce::String& s);
    void setJob (Job job);

    juce::WaitableEvent wake { false };
    juce::CriticalSection jobLock;
    Job pendingJob;

    std::atomic<bool> busy { false };
    std::atomic<int> jobKind { 0 };          // 0 idle, 1 master, 2 export
    std::atomic<bool> cancelRequested { false };
    std::atomic<float> progress { 0.0f };

    mutable juce::CriticalSection stateLock;
    juce::String statusText { "Import an audio file to begin." };
    WorkstationInfo info;
    std::vector<float> origMin, origMax, masterMin, masterMax;

    /* source buffers: replaced only while playback is stopped / via tryLock */
    juce::CriticalSection bufferLock;
    juce::AudioBuffer<float> originalBuffer, masteredBuffer;
    double originalRate = 48000.0, masteredRate = 48000.0;
    juce::File originalFile;

    std::atomic<bool> originalLoaded { false };
    std::atomic<bool> masteredLoaded { false };

    /* transport */
    std::atomic<bool> playing { false };
    std::atomic<bool> monitorMastered { false };
    std::atomic<bool> loudnessMatch { true };
    std::atomic<float> volume { 1.0f };
    std::atomic<float> origMatchGain { 1.0f };
    std::atomic<float> masterMatchGain { 1.0f };
    std::atomic<double> positionSamples { 0.0 };
    std::atomic<uint32_t> seekGeneration { 0 };
    std::atomic<int64_t> sourceLengthSamples { 0 };

    /* audio-thread only */
    double deviceRate = 48000.0;
    double playPos = 0.0;
    uint32_t lastSeekGen = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StandaloneSession)
};

} // namespace dcm
