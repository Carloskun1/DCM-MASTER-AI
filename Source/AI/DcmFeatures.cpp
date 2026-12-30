/*
    DcmFeatures.cpp — audio feature extraction from raw blocks.

    Works on a rolling buffer of up to ~6 s assembled by DcmAnalyzer. All
    features are honest measurements (FFT magnitudes, envelope statistics,
    peak counts) — no fabricated data.
*/
#include "DcmFeatures.h"
#include "../Dsp/DcmMath.h"
#include <numeric>

namespace dcm
{

void FeatureExtractor::prepare (double sampleRate)
{
    fs = sampleRate;
    fft = std::make_unique<juce::dsp::FFT> (fftOrder);
    window.resize ((size_t) fftSize);
    float acc = 0.0f;
    for (size_t i = 0; i < (size_t) fftSize; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi
                                               * (double) i / (double) (fftSize - 1));
        window[i] = (float) w;
        acc += (float) (w * w);
    }
    windowNorm = 2.0f / std::sqrt (acc);
    magBins.assign ((size_t) (fftSize / 2), 0.0f);
    frameCount = 0;
    fluxPrev.assign ((size_t) (fftSize / 2), 0.0f);
    fluxHistory.clear();
}

void FeatureExtractor::reset()
{
    std::fill (magBins.begin(), magBins.end(), 0.0f);
    std::fill (fluxPrev.begin(), fluxPrev.end(), 0.0f);
    fluxHistory.clear();
    frameCount = 0;
}

void FeatureExtractor::addFrame (const float* mono, int numSamples)
{
    std::array<float, fftSize> frame {};
    const int n = juce::jlimit (16, fftSize, numSamples);
    for (int i = 0; i < n; ++i)
        frame[(size_t) i] = mono[i] * window[(size_t) i];

    std::array<float, fftSize * 2> spectrum {};
    std::copy (frame.begin(), frame.end(), spectrum.begin());
    fft->performRealOnlyForwardTransform (spectrum.data());

    for (int bin = 0; bin < fftSize / 2; ++bin)
    {
        const float re = spectrum[(size_t) (2 * bin)];
        const float im = spectrum[(size_t) (2 * bin + 1)];
        magBins[(size_t) bin] = std::sqrt (re * re + im * im);
    }

    /* spectral flux for onset density */
    float flux = 0.0f;
    for (int bin = 0; bin < fftSize / 2; ++bin)
    {
        const float diff = magBins[(size_t) bin] - fluxPrev[(size_t) bin];
        flux += diff > 0.0f ? diff : 0.0f;
        fluxPrev[(size_t) bin] = magBins[(size_t) bin];
    }
    fluxHistory.push_back (flux);
    if (fluxHistory.size() > 512)
        fluxHistory.erase (fluxHistory.begin());

    ++frameCount;
}

void FeatureExtractor::averageSpectrum (std::vector<float>& out) const
{
    /* The extractor accumulates one frame per addFrame call; the caller
       averages across frames by re-adding magnitudes in the analyzer. */
    out = magBins;
}

float FeatureExtractor::binFreq (int bin) const
{
    return (float) fs * (float) bin / (float) fftSize;
}

/*==============================================================================
    Feature computation from the accumulated audio
==============================================================================*/

AudioFeatures computeFeatures (const juce::AudioBuffer<float>& audio, double fs,
                               FeatureExtractor& fft)
{
    AudioFeatures f {};
    f.sampleRate = fs;
    const int chans = audio.getNumChannels();
    const int n = audio.getNumSamples();
    if (n < 512) return f;

    /* mono sum */
    juce::AudioBuffer<float> mono (1, n);
    {
        auto* dst = mono.getWritePointer (0);
        for (int s = 0; s < n; ++s)
        {
            float acc = 0.0f;
            for (int c = 0; c < chans; ++c)
                acc += audio.getSample (c, s);
            dst[s] = acc / (float) chans;
        }
    }
    const auto* m = mono.getReadPointer (0);

    /* level statistics */
    double sumSq = 0.0;
    float peak = 0.0f, dc = 0.0f;
    int clipped = 0;
    for (int s = 0; s < n; ++s)
    {
        const float v = m[s];
        sumSq += (double) v * v;
        peak = juce::jmax (peak, std::abs (v));
        dc += (double) v;
        if (std::abs (v) > 0.995f) ++clipped;
    }
    f.rmsDb = gainToDb ((float) std::sqrt (sumSq / n));
    f.peakDb = gainToDb (peak);
    f.crestDb = f.peakDb - f.rmsDb;
    f.clippedFraction = (float) clipped / (float) n;
    f.dcOffset = std::abs (dc / n) > 0.01f;

    /* short-term RMS percentiles → noise floor + LRA proxy */
    const int frame = 2048;
    std::vector<float> frameRms;
    for (int s = 0; s + frame <= n; s += frame)
    {
        double sq = 0.0;
        for (int i = 0; i < frame; ++i) sq += (double) m[s + i] * m[s + i];
        frameRms.push_back (gainToDb ((float) std::sqrt (sq / frame)));
    }
    if (frameRms.size() > 3)
    {
        std::sort (frameRms.begin(), frameRms.end());
        f.noiseFloorDb = frameRms[(size_t) ((float) frameRms.size() * 0.05f)];
        f.lraDb = frameRms[(size_t) ((float) frameRms.size() * 0.95f)]
                - frameRms[(size_t) ((float) frameRms.size() * 0.10f)];
    }

    /* FFT band energies + centroid */
    fft.reset();
    const int hop = 2048;
    std::vector<float> avgMag (fft.bins(), 0.0f);
    int frames = 0;
    for (int s = 0; s + fft.frameSize() <= n; s += hop)
    {
        fft.addFrame (m + s, fft.frameSize());
        const auto& cur = fft.currentMagnitudes();
        for (int b = 0; b < fft.bins(); ++b) avgMag[(size_t) b] += cur[(size_t) b];
        ++frames;
    }
    if (frames == 0) return f;
    for (auto& v : avgMag) v /= (float) frames;

    double bandSum[BandEdges::numBands] {};
    double weighted = 0.0, total = 0.0;
    for (int b = 0; b < fft.bins(); ++b)
    {
        const double freq = (double) fft.binFreq (b);
        const double mag = (double) avgMag[(size_t) b] * (double) avgMag[(size_t) b];
        weighted += freq * mag;
        total += mag;
        for (int k = 0; k < BandEdges::numBands; ++k)
            if (freq >= BandEdges::edges[k] && freq < BandEdges::edges[k + 1])
                bandSum[k] += mag;
    }
    for (int k = 0; k < BandEdges::numBands; ++k)
        f.bandEnergyDb[k] = 10.0f * std::log10 (juce::jmax (bandSum[k], 1.0e-12) / juce::jmax (total, 1.0e-12)) + 60.0f;
    f.spectralCentroid = total > 1.0e-12 ? (float) (weighted / total) : 0.0f;

    auto bandFrac = [&] (double lo, double hi)
    {
        double acc = 0.0;
        for (int b = 0; b < fft.bins(); ++b)
        {
            const double fq = (double) fft.binFreq (b);
            if (fq >= lo && fq < hi) acc += (double) avgMag[(size_t) b] * (double) avgMag[(size_t) b];
        }
        return (float) (acc / juce::jmax (total, 1.0e-12));
    };
    f.subBassRatio   = bandFrac (20.0, 60.0);
    f.bassRatio      = bandFrac (60.0, 200.0);
    f.mudRatio       = bandFrac (200.0, 450.0);
    f.presenceRatio  = bandFrac (1000.0, 4000.0);
    f.harshRatio     = bandFrac (2500.0, 5500.0);
    f.sibilanceRatio = bandFrac (5500.0, 9000.0);
    f.airRatio       = bandFrac (10000.0, 20000.0);

    /* resonance detection: peak vs smoothed spectrum */
    std::vector<float> logMag;
    logMag.reserve ((size_t) fft.bins());
    for (int b = 0; b < fft.bins(); ++b)
        logMag.push_back (10.0f * std::log10 (avgMag[(size_t) b] * avgMag[(size_t) b] + 1.0e-18f));

    /* moving median-ish smoother over ~1/3 octave windows */
    std::vector<float> smooth (logMag.size());
    const int win = juce::jmax (2, (int) ((float) fft.bins() / 48.0f));
    for (int b = 0; b < (int) logMag.size(); ++b)
    {
        float acc = 0.0f; int cnt = 0;
        for (int k = juce::jmax (0, b - win); k <= juce::jmin ((int) logMag.size() - 1, b + win); ++k)
        { acc += logMag[(size_t) k]; ++cnt; }
        smooth[(size_t) b] = acc / (float) cnt;
    }

    struct Cand { float db; int bin; };
    std::vector<Cand> cands;
    for (int b = 2; b < (int) logMag.size() - 2; ++b)
    {
        const float excess = logMag[(size_t) b] - smooth[(size_t) b];
        const float fq = fft.binFreq (b);
        if (fq > 55.0f && fq < 16000.0f
            && logMag[(size_t) b] > logMag[(size_t) (b - 1)]
            && logMag[(size_t) b] >= logMag[(size_t) (b + 1)]
            && excess > 5.0f)
            cands.push_back ({ excess, b });
    }
    std::sort (cands.begin(), cands.end(), [] (const Cand& a, const Cand& b) { return a.db > b.db; });
    Cand resonances[3] = { {}, {}, {} };
    int rn = 0;
    for (auto& c : cands)
    {
        if (rn >= 3) break;
        bool tooClose = false;
        for (int k = 0; k < rn; ++k)
            if (std::abs (fft.binFreq (resonances[k].bin) - fft.binFreq (c.bin)) < 40.0f)
                tooClose = true;
        if (tooClose) continue;
        resonances[rn] = c;
        ++rn;
    }
    for (int k = 0; k < 3; ++k)
    {
        if (k < rn)
        {
            f.resonanceFreq[k] = fft.binFreq (resonances[k].bin);
            f.resonanceBoost[k] = resonances[k].db;
        }
        else
        {
            f.resonanceFreq[k] = 0.0f;
            f.resonanceBoost[k] = 0.0f;
        }
    }

    /* onset density from flux peaks */
    if (fft.fluxHistorySize() > 8)
    {
        const auto& flux = fft.fluxVector();
        const float mean = std::accumulate (flux.begin(), flux.end(), 0.0f) / (float) flux.size();
        float thr = mean * 1.6f;
        int onsets = 0;
        for (size_t i = 1; i + 1 < flux.size(); ++i)
            if (flux[i] > thr && flux[i] > flux[i - 1] && flux[i] >= flux[i + 1])
                ++onsets;
        const double seconds = (double) flux.size() * (double) hop / fs;
        f.transientDensity = seconds > 0.0 ? (float) ((double) onsets / seconds) : 0.0f;
    }

    /* stereo features */
    if (chans > 1)
    {
        const auto* l = audio.getReadPointer (0);
        const auto* r = audio.getReadPointer (1);
        double sll = 0.0, srr = 0.0, slr = 0.0, sside = 0.0;
        for (int s = 0; s < n; ++s)
        {
            sll += (double) l[s] * l[s];
            srr += (double) r[s] * r[s];
            slr += (double) l[s] * r[s];
            const double sd = 0.5 * ((double) l[s] - (double) r[s]);
            sside += sd * sd;
        }
        const double ll = sll / n, rr = srr / n, lr = slr / n;
        const double denom = std::sqrt (ll * rr);
        f.correlation = denom > 1.0e-12 ? (float) (lr / denom) : 1.0f;
        const double midE = (ll + rr) * 0.25;
        f.sideEnergyRatio = (float) (sside / n / juce::jmax (midE + sside / n, 1.0e-12));
        f.balanceDb = gainToDb ((float) std::sqrt (ll)) - gainToDb ((float) std::sqrt (rr));
    }
    else
    {
        f.correlation = 1.0f;
        f.sideEnergyRatio = 0.0f;
        f.balanceDb = 0.0f;
    }

    /* sub-bass phase check: side energy below 120 Hz */
    if (chans > 1)
    {
        const auto* l = audio.getReadPointer (0);
        const auto* r = audio.getReadPointer (1);
        double subSide = 0.0, subMid = 0.0;
        /* cheap low-pass at ~120 Hz with one-poles on both channels */
        float lpL = 0.0f, lpR = 0.0f;
        const float a = std::exp (-2.0 * juce::MathConstants<double>::pi * 120.0 / fs);
        for (int s = 0; s < n; ++s)
        {
            lpL = (float) ((1.0 - a) * l[s] + (double) lpL * a);
            lpR = (float) ((1.0 - a) * r[s] + (double) lpR * a);
            subSide += (double) (lpL - lpR) * (lpL - lpR);
            subMid  += (double) (lpL + lpR) * (lpL + lpR);
        }
        f.subPhaseSideRatio = (float) (subSide / juce::jmax (subMid + subSide, 1.0e-12));
    }

    /* vocal presence heuristic (documented as heuristic):
       mid-band harmonic energy with correlation — vocals sit centre and
       200 Hz-4 kHz; instruments dominate the very low and very high. */
    {
        const float midBand = bandFrac (200.0, 4000.0);
        const float lowHigh = f.subBassRatio + f.bassRatio + f.airRatio;
        float conf = juce::jlimit (0.0f, 1.0f,
            (midBand * 2.2f - lowHigh * 0.9f + (chans > 1 ? f.correlation * 0.25f : 0.2f)) * 1.6f);
        f.vocalConfidence = conf;
        f.vocalPresence = juce::jlimit (0.0f, 1.0f,
            bandFrac (1000.0, 4000.0) * 6.0f * (0.5f + 0.5f * conf));
    }

    f.frames = frames;
    f.valid = frames > 4;
    return f;
}

} // namespace dcm
