#include "DcmAudioFile.h"

namespace dcm
{

namespace
{

struct SincTable
{
    static constexpr int numPhases = 512;
    int halfTaps = 0;
    int taps = 0;
    std::vector<float> table;

    void build (double ratio)   // output rate / input rate
    {
        const double cutoff = juce::jmin (1.0, ratio) * 0.95;
        halfTaps = (int) std::ceil (24.0 / cutoff);
        taps = 2 * halfTaps + 1;
        table.assign ((size_t) (numPhases + 1) * (size_t) taps, 0.0f);

        for (int p = 0; p <= numPhases; ++p)
        {
            const double frac = (double) p / (double) numPhases;
            double sum = 0.0;
            for (int k = -halfTaps; k <= halfTaps; ++k)
            {
                const double x = (double) k - frac;
                const double arg = cutoff * x;
                const double sinc = std::abs (arg) < 1.0e-9
                                        ? 1.0
                                        : std::sin (juce::MathConstants<double>::pi * arg)
                                              / (juce::MathConstants<double>::pi * arg);
                const double u = x / (double) halfTaps;
                double w = 0.0;
                if (std::abs (u) < 1.0)
                    w = 0.42 + 0.5 * std::cos (juce::MathConstants<double>::pi * u)
                        + 0.08 * std::cos (2.0 * juce::MathConstants<double>::pi * u);
                const double v = cutoff * sinc * w;
                table[(size_t) p * (size_t) taps + (size_t) (k + halfTaps)] = (float) v;
                sum += v;
            }
            if (std::abs (sum) > 1.0e-9)
                for (int j = 0; j < taps; ++j)
                    table[(size_t) p * (size_t) taps + (size_t) j] /= (float) sum;
        }
    }

    void processChannel (const float* in, int64_t inLen, float* out, int64_t outLen,
                         double ratio) const
    {
        const double step = 1.0 / ratio;   // input samples per output sample
        for (int64_t n = 0; n < outLen; ++n)
        {
            const double pos = (double) n * step;
            const int64_t i0 = (int64_t) std::floor (pos);
            const double frac = pos - (double) i0;
            const double ph = frac * (double) numPhases;
            const int p = juce::jlimit (0, numPhases - 1, (int) ph);
            const float a = (float) (ph - (double) p);
            const float* r0 = table.data() + (size_t) p * (size_t) taps;
            const float* r1 = r0 + taps;

            const int64_t first = i0 - halfTaps;
            const int64_t last = i0 + halfTaps;
            double acc = 0.0;

            if (first >= 0 && last < inLen)
            {
                const float* src = in + first;
                for (int j = 0; j < taps; ++j)
                    acc += (double) src[j] * (double) (r0[j] + a * (r1[j] - r0[j]));
            }
            else
            {
                for (int j = 0; j < taps; ++j)
                {
                    const int64_t idx = first + j;
                    if (idx >= 0 && idx < inLen)
                        acc += (double) in[idx] * (double) (r0[j] + a * (r1[j] - r0[j]));
                }
            }
            out[n] = (float) acc;
        }
    }
};

} // namespace

bool loadAudioFile (const juce::File& file, LoadedAudio& out, juce::String& error)
{
    out = LoadedAudio{};
    error.clear();

    if (! file.existsAsFile())
    {
        error = "File not found: " + file.getFullPathName();
        return false;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    std::unique_ptr<juce::InputStream> stream;
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        // JUCE 8: AudioFormatManager only accepts a File, so ask each registered
        // format directly; the readers sniff the header, which also decodes
        // files with a wrong or missing extension.
        stream.reset (file.createInputStream().release());
        if (stream != nullptr)
        {
            for (int i = 0; i < formats.getNumKnownFormats() && reader == nullptr; ++i)
            {
                if (auto* fmt = formats.getKnownFormat (i))
                    reader.reset (fmt->createReaderFor (stream.get(), false));
                if (reader == nullptr)
                    stream->setPosition (0);
            }
        }
    }

    if (reader == nullptr)
    {
        error = "Unsupported or unreadable audio file: " + file.getFileName();
        return false;
    }

    if (reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
    {
        error = "Audio file contains no samples: " + file.getFileName();
        return false;
    }

    const int channels = juce::jlimit (1, 2, (int) reader->numChannels);
    const int64_t length = juce::jmin ((int64_t) reader->lengthInSamples, (int64_t) 0x7fffffff);

    out.buffer.setSize (channels, (int) length);
    out.buffer.clear();

    const bool ok = reader->read (&out.buffer, 0, (int) length, 0, true, true);
    if (! ok && out.buffer.getMagnitude (0, (int) length) <= 0.0f)
    {
        error = "Failed to decode audio data from " + file.getFileName();
        out = LoadedAudio{};
        return false;
    }

    out.sampleRate = reader->sampleRate;
    out.numChannels = channels;
    out.numSamples = length;
    out.fileName = file.getFileName();
    out.filePath = file.getFullPathName();
    out.formatName = reader->getFormatName();

    const bool isLossy = out.formatName.containsIgnoreCase ("mp3")
                         || out.formatName.containsIgnoreCase ("ogg")
                         || out.formatName.containsIgnoreCase ("vorbis");
    out.lossy = isLossy;
    out.bitDepth = isLossy ? 0 : (int) reader->bitsPerSample;
    out.measurement = measureAudio (out.buffer, out.sampleRate);
    return true;
}

AudioFileMeasurement measureAudio (const juce::AudioBuffer<float>& buffer, double sampleRate)
{
    AudioFileMeasurement m;
    const int numCh = juce::jlimit (1, 2, buffer.getNumChannels());
    const int n = buffer.getNumSamples();
    if (n <= 0 || sampleRate <= 0.0)
        return m;

    LoudnessMeter meter;
    meter.prepare (sampleRate);

    constexpr int block = 4096;
    for (int pos = 0; pos < n; pos += block)
    {
        const int len = juce::jmin (block, n - pos);
        const float* chans[2] = { buffer.getReadPointer (0) + pos,
                                  buffer.getReadPointer (numCh > 1 ? 1 : 0) + pos };
        meter.process (chans, numCh, len);
    }

    m.lufs = meter.integrated();
    m.lraDb = meter.loudnessRange();
    m.truePeakDb = meter.maxTruePeak();
    m.rmsDb = meter.rmsDb();
    m.peakDb = meter.peakDb();
    return m;
}

bool resampleAudio (const juce::AudioBuffer<float>& in, double srIn, double srOut,
                    juce::AudioBuffer<float>& out)
{
    if (srIn <= 0.0 || srOut <= 0.0 || in.getNumSamples() <= 0)
        return false;

    const int numCh = in.getNumChannels();

    if (std::abs (srIn - srOut) < 0.5)
    {
        out = in;
        return true;
    }

    const double ratio = srOut / srIn;
    const int64_t inLen = in.getNumSamples();
    const int64_t outLen = juce::jmax ((int64_t) 1, (int64_t) std::llround ((double) inLen * ratio));

    SincTable sinc;
    sinc.build (ratio);

    out.setSize (numCh, (int) outLen);
    for (int c = 0; c < numCh; ++c)
        sinc.processChannel (in.getReadPointer (c), inLen, out.getWritePointer (c), outLen, ratio);

    return true;
}

namespace
{

bool isMp3ExportFormat (ExportFormat f) noexcept
{
    return f == ExportFormat::Mp3_128 || f == ExportFormat::Mp3_192
        || f == ExportFormat::Mp3_256 || f == ExportFormat::Mp3_320;
}

int mp3BitrateKbps (ExportFormat f) noexcept
{
    switch (f)
    {
        case ExportFormat::Mp3_128: return 128;
        case ExportFormat::Mp3_192: return 192;
        case ExportFormat::Mp3_256: return 256;
        case ExportFormat::Mp3_320: return 320;
        default:                    return 320;
    }
}

} // namespace

ExportFormat exportFormatFromIndex (int index)
{
    return (ExportFormat) juce::jlimit (0, numExportFormats - 1, index);
}

juce::String getExportExtension (ExportFormat f)
{
    if (isMp3ExportFormat (f))
        return ".mp3";
    if (f == ExportFormat::Flac16 || f == ExportFormat::Flac24)
        return ".flac";
    return ".wav";
}

juce::String getExportFormatName (ExportFormat f)
{
    switch (f)
    {
        case ExportFormat::Wav16:      return "WAV 16-bit";
        case ExportFormat::Wav24:      return "WAV 24-bit";
        case ExportFormat::Wav32Float: return "WAV 32-bit float";
        case ExportFormat::Mp3_128:    return "MP3 128 kbps";
        case ExportFormat::Mp3_192:    return "MP3 192 kbps";
        case ExportFormat::Mp3_256:    return "MP3 256 kbps";
        case ExportFormat::Mp3_320:    return "MP3 320 kbps";
        case ExportFormat::Flac16:     return "FLAC 16-bit";
        case ExportFormat::Flac24:     return "FLAC 24-bit";
    }
    return "WAV";
}

int getExportBitDepth (ExportFormat f)
{
    switch (f)
    {
        case ExportFormat::Wav16:      return 16;
        case ExportFormat::Wav24:      return 24;
        case ExportFormat::Wav32Float: return 32;
        case ExportFormat::Mp3_128:
        case ExportFormat::Mp3_192:
        case ExportFormat::Mp3_256:
        case ExportFormat::Mp3_320:    return 0;
        case ExportFormat::Flac16:     return 16;
        case ExportFormat::Flac24:     return 24;
    }
    return 16;
}

juce::Array<double> getSupportedExportRates (ExportFormat f)
{
    if (isMp3ExportFormat (f))
        return { 44100.0, 48000.0 };
    return { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
}

juce::File findLameExecutable()
{
   #if JUCE_WINDOWS
    const char* exeName = "lame.exe";
   #else
    const char* exeName = "lame";
   #endif

    const auto env = juce::SystemStats::getEnvironmentVariable ("DCM_LAME_PATH", {});
    if (env.isNotEmpty())
    {
        const juce::File f (env);
        if (f.existsAsFile())
            return f;
    }

    const juce::File appDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                                  .getParentDirectory();
    const juce::File candidates[] = {
        appDir.getChildFile (exeName),
        appDir.getChildFile ("lame").getChildFile (exeName),
        juce::File ("C:\\Program Files\\DCM MASTER AI").getChildFile (exeName),
        juce::File ("C:\\Program Files\\Common Files\\VST3\\DCM MASTER AI.vst3\\Contents\\Resources")
            .getChildFile (exeName)
    };
    for (const auto& c : candidates)
        if (c.existsAsFile())
            return c;

    // JUCE 8 has no File::findFileInDefaultPaths; search $PATH ourselves.
   #if JUCE_WINDOWS
    const char* listSep = ";";
   #else
    const char* listSep = ":";
   #endif
    const juce::StringArray pathDirs = juce::StringArray::fromTokens (
        juce::SystemStats::getEnvironmentVariable ("PATH", {}), listSep, "\"");
    for (const auto& dir : pathDirs)
    {
        if (dir.trim().isEmpty())
            continue;
        const juce::File f = juce::File (dir.trim()).getChildFile (exeName);
        if (f.existsAsFile())
            return f;
    }

    return {};
}

bool exportAudioFile (const juce::File& file,
                      const juce::AudioBuffer<float>& buffer,
                      double sourceSampleRate,
                      ExportFormat format,
                      double targetSampleRate,
                      const juce::String& title,
                      std::function<void (float)> progress,
                      juce::String& error,
                      const std::function<bool()>& shouldAbort)
{
    error.clear();
    auto report = [&progress] (float p) { if (progress) progress (juce::jlimit (0.0f, 1.0f, p)); };

    if (buffer.getNumSamples() <= 0 || buffer.getNumChannels() <= 0 || sourceSampleRate <= 0.0)
    {
        error = "Nothing to export.";
        return false;
    }

    if (file == juce::File{} || file.getFileName().isEmpty())
    {
        error = "Invalid export destination.";
        return false;
    }

    report (0.0f);

    double outRate = targetSampleRate > 0.0 ? targetSampleRate : sourceSampleRate;
    if (isMp3ExportFormat (format))
    {
        if (outRate != 44100.0 && outRate != 48000.0)
            outRate = juce::jmin (48000.0, juce::jmax (44100.0, outRate));
    }

    const int numCh = juce::jlimit (1, 2, buffer.getNumChannels());

    juce::AudioBuffer<float> resampled;
    const juce::AudioBuffer<float>* src = nullptr;
    if (std::abs (outRate - sourceSampleRate) > 0.5)
    {
        if (! resampleAudio (buffer, sourceSampleRate, outRate, resampled))
        {
            error = "Sample-rate conversion failed.";
            return false;
        }
        src = &resampled;
    }
    else
    {
        src = &buffer;
    }

    report (0.15f);

    /* The working buffer matches the writer's channel count exactly. */
    juce::AudioBuffer<float> work (numCh, src->getNumSamples());
    for (int c = 0; c < numCh; ++c)
        work.copyFrom (c, 0, *src, juce::jmin (c, src->getNumChannels() - 1), 0, src->getNumSamples());

    if (file.existsAsFile() && ! file.deleteFile())
    {
        error = "Cannot replace existing file: " + file.getFullPathName();
        return false;
    }
    if (! file.getParentDirectory().exists() && ! file.getParentDirectory().createDirectory())
    {
        error = "Cannot create folder: " + file.getParentDirectory().getFullPathName();
        return false;
    }

    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream().release());
    if (stream == nullptr)
    {
        error = "Cannot write to: " + file.getFullPathName();
        return false;
    }

    std::unique_ptr<juce::AudioFormatWriter> writer;

    if (isMp3ExportFormat (format))
    {
       #if JUCE_USE_LAME_AUDIO_FORMAT
        const juce::File lame = findLameExecutable();
        if (! lame.existsAsFile())
        {
            error = "MP3 export needs the LAME encoder (lame.exe). Place lame.exe next to the "
                    "application or install it from the DCM MASTER AI package.";
            return false;
        }
        juce::LAMEEncoderAudioFormat lameFormat (lame);
        const auto opts = lameFormat.getQualityOptions();
        const int kbps = mp3BitrateKbps (format);
        const juce::String wanted = juce::String (kbps) + " Kb/s CBR";
        int qualityIndex = -1;
        for (int i = 0; i < opts.size(); ++i)
            if (opts[i] == wanted)
                qualityIndex = i;
        if (qualityIndex < 0)
        {
            error = "The LAME encoder does not offer a " + juce::String (kbps) + " kbps mode.";
            return false;
        }
        auto options = juce::AudioFormatWriterOptions{}
                           .withSampleRate (outRate)
                           .withNumChannels (numCh)
                           .withBitsPerSample (16)
                           .withQualityOptionIndex (qualityIndex)
                           .withMetadataValues ({ { "id3title", title } });
        writer = lameFormat.createWriterFor (stream, options);
       #else
        error = "MP3 export is not enabled in this build.";
        return false;
       #endif
    }
    else if (format == ExportFormat::Flac16 || format == ExportFormat::Flac24)
    {
        juce::FlacAudioFormat flac;
        const auto options = juce::AudioFormatWriterOptions{}
                                 .withSampleRate (outRate)
                                 .withNumChannels (numCh)
                                 .withBitsPerSample (getExportBitDepth (format))
                                 .withMetadataValues ({ { "title", title } });
        writer = flac.createWriterFor (stream, options);
    }
    else
    {
        juce::WavAudioFormat wav;
        const int bits = getExportBitDepth (format);
        using SF = juce::AudioFormatWriterOptions::SampleFormat;
        const auto options = juce::AudioFormatWriterOptions{}
                                 .withSampleRate (outRate)
                                 .withNumChannels (numCh)
                                 .withBitsPerSample (bits)
                                 .withSampleFormat (format == ExportFormat::Wav32Float ? SF::floatingPoint
                                                                                      : SF::integral)
                                 .withMetadataValues ({ { "title", title } });
        writer = wav.createWriterFor (stream, options);
    }

    if (writer == nullptr)
    {
        error = "Failed to create the " + getExportFormatName (format) + " writer for "
                + file.getFileName();
        return false;
    }

    constexpr int chunk = 65536;
    const int total = work.getNumSamples();
    bool ok = true;

    bool aborted = false;
    for (int pos = 0; pos < total && ok; pos += chunk)
    {
        if (shouldAbort && shouldAbort())
        {
            aborted = true;
            ok = false;
            break;
        }
        const int len = juce::jmin (chunk, total - pos);
        ok = writer->writeFromAudioSampleBuffer (work, pos, len);
        report (0.15f + 0.8f * (float) (pos + len) / (float) total);
    }

    writer.reset();   // finalises the file (MP3: runs lame, FLAC: footer)
    stream.reset();

    if (aborted)
    {
        file.deleteFile();
        error = "Export cancelled.";
        return false;
    }

    if (! ok || ! file.existsAsFile() || file.getSize() == 0)
    {
        error = "Export failed while writing " + file.getFileName();
        return false;
    }

    report (1.0f);
    return true;
}

void computeWaveformPeaks (const juce::AudioBuffer<float>& buffer, int numBins,
                           std::vector<float>& minOut, std::vector<float>& maxOut)
{
    const int bins = juce::jmax (1, numBins);
    minOut.assign ((size_t) bins, 0.0f);
    maxOut.assign ((size_t) bins, 0.0f);

    const int n = buffer.getNumSamples();
    const int ch = juce::jlimit (1, 2, buffer.getNumChannels());
    if (n <= 0)
        return;

    for (int b = 0; b < bins; ++b)
    {
        const int s0 = (int) ((int64_t) b * n / bins);
        const int s1 = juce::jmax (s0 + 1, (int) ((int64_t) (b + 1) * n / bins));
        float lo = 0.0f, hi = 0.0f;
        for (int c = 0; c < ch; ++c)
        {
            const float* p = buffer.getReadPointer (c);
            for (int s = s0; s < s1 && s < n; ++s)
            {
                lo = juce::jmin (lo, p[s]);
                hi = juce::jmax (hi, p[s]);
            }
        }
        minOut[(size_t) b] = lo;
        maxOut[(size_t) b] = hi;
    }
}

juce::File makeSafeMasteredFile (const juce::File& original, ExportFormat format)
{
    const juce::File dir = original.getParentDirectory();
    const juce::String base = original.getFileNameWithoutExtension();
    const juce::String ext = getExportExtension (format);
    juce::File target = dir.getChildFile (base + "_MASTERED" + ext);

    int n = 2;
    while (target == original)
        target = dir.getChildFile (base + "_MASTERED_" + juce::String (n++) + ext);
    return target;
}

} // namespace dcm
