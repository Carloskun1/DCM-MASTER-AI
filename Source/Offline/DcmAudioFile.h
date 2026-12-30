/*
    DcmAudioFile.h — audio file import, measurement, resampling and export for
    the DCM MASTER AI standalone workstation.

    Headless: JUCE audio formats / dsp only (no GUI, no plugin wrapper), so it
    is shared by the standalone editor, the background job thread and the
    self-test.
*/
#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <functional>
#include "../Dsp/DcmMeters.h"

namespace dcm
{

enum class ExportFormat
{
    Wav16 = 0,
    Wav24,
    Wav32Float,
    Mp3_128,
    Mp3_192,
    Mp3_256,
    Mp3_320,
    Flac16,
    Flac24
};

constexpr int numExportFormats = 9;
ExportFormat exportFormatFromIndex (int index);

struct AudioFileMeasurement
{
    float peakDb = -70.0f;
    float truePeakDb = -70.0f;
    float lufs = -70.0f;
    float lraDb = 0.0f;
    float rmsDb = -70.0f;
};

struct LoadedAudio
{
    juce::AudioBuffer<float> buffer;      // float, 1 (mono) or 2 (stereo) channels
    double sampleRate = 48000.0;
    int bitDepth = 0;                      // 0 = unknown (lossy compressed source)
    int numChannels = 0;
    int64_t numSamples = 0;
    juce::String fileName;
    juce::String filePath;
    juce::String formatName;
    bool lossy = false;
    AudioFileMeasurement measurement;

    double durationSeconds() const noexcept
    {
        return sampleRate > 0.0 ? (double) numSamples / sampleRate : 0.0;
    }
};

/* Decodes WAV, AIFF, FLAC, OGG Vorbis and MP3 into a float buffer. */
bool loadAudioFile (const juce::File& file, LoadedAudio& out, juce::String& error);

AudioFileMeasurement measureAudio (const juce::AudioBuffer<float>& buffer, double sampleRate);

/* Band-limited windowed-sinc sample rate conversion (offline export and tests). */
bool resampleAudio (const juce::AudioBuffer<float>& in, double srIn, double srOut,
                    juce::AudioBuffer<float>& out);

/* Export helpers. */
juce::String getExportExtension (ExportFormat f);
juce::String getExportFormatName (ExportFormat f);
int getExportBitDepth (ExportFormat f);           // 0 = defined by format (MP3)
juce::Array<double> getSupportedExportRates (ExportFormat f);

/* Writes the buffer (resampling when targetSampleRate differs) as the chosen
   format. progress receives 0..1. Never called on the audio thread. */
bool exportAudioFile (const juce::File& file,
                      const juce::AudioBuffer<float>& buffer,
                      double sourceSampleRate,
                      ExportFormat format,
                      double targetSampleRate,
                      const juce::String& title,
                      std::function<void (float)> progress,
                      juce::String& error,
                      const std::function<bool()>& shouldAbort = {});

/* Locates the LAME encoder used for MP3 export (bundled lame.exe, app folder,
   Program Files or PATH). Returns an invalid File when unavailable. */
juce::File findLameExecutable();

/* Min/max envelope for waveform drawing (numBins bins over the whole file). */
void computeWaveformPeaks (const juce::AudioBuffer<float>& buffer, int numBins,
                           std::vector<float>& minOut, std::vector<float>& maxOut);

/* A default output file next to the source that never equals the original. */
juce::File makeSafeMasteredFile (const juce::File& original, ExportFormat format);

} // namespace dcm
