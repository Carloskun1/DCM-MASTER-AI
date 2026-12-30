#include "DcmMeters.h"

namespace dcm
{

/*==============================================================================
    LoudnessMeter
==============================================================================*/

void LoudnessMeter::KFilter::prepare (double fs_)
{
    /* BS.1770 K-weighting: stage 1 high shelf, stage 2 high pass.
       Exact coefficients from the ITU specification (bilinear design). */
    const double f0s = 1681.974450955533;
    const double G   = 3.999843853973347;
    const double Q   = 0.7071752369554196;

    const double K  = std::tan (juce::MathConstants<double>::pi * f0s / fs_);
    const double Vh = std::pow (10.0, G / 20.0);
    const double Vb = std::pow (Vh, 0.4996667741545416);

    const double a0_ = 1.0 + K / Q + K * K;
    shelf.b0 = (Vh + Vb * K / Q + K * K) / a0_;
    shelf.b1 = 2.0 * (K * K - Vh) / a0_;
    shelf.b2 = (Vh - Vb * K / Q + K * K) / a0_;
    shelf.a1 = 2.0 * (K * K - 1.0) / a0_;
    shelf.a2 = (1.0 - K / Q + K * K) / a0_;

    const double f0p = 38.13547087602444;
    const double Qp  = 0.5003270373238773;
    hp.makeHighPass (fs_, f0p, Qp);
}

void LoudnessMeter::buildPolyphase()
{
    if (ppBuilt) return;
    /* 4-phase interpolation filter: cutoff at original Nyquist, Blackman
       window, 33 taps. Phase k has fractional delay k/4 samples. */
    for (int k = 0; k < 4; ++k)
    {
        const double frac = (double) k / 4.0;
        for (int m = 0; m < ppTaps; ++m)
        {
            const double x = (double) m - ((double) (ppTaps - 1) / 2.0) - frac;
            double sinc;
            if (std::abs (x) < 1.0e-9) sinc = 1.0;
            else
            {
                const double pn = juce::MathConstants<double>::pi * x;
                sinc = std::sin (pn) / pn;
            }
            const double wPos = (2.0 * (double) m / (double) (ppTaps - 1)) - 1.0;
            const double w = 0.42 - 0.5 * std::cos (juce::MathConstants<double>::pi * (wPos + 1.0))
                             + 0.08 * std::cos (2.0 * juce::MathConstants<double>::pi * (wPos + 1.0));
            ppCoeffs[k][m] = sinc * w;
        }
        /* normalise DC gain */
        double sum = 0.0;
        for (int m = 0; m < ppTaps; ++m) sum += ppCoeffs[k][m];
        for (int m = 0; m < ppTaps; ++m) ppCoeffs[k][m] /= sum;
    }
    ppBuilt = true;
}

void LoudnessMeter::prepare (double sampleRate)
{
    fs = sampleRate;
    for (auto& f : kFilter) f.prepare (fs);
    buildPolyphase();

    const int blockLen = (int) std::round (0.4 * fs);
    hopLength = blockLen / 4;
    blockSampleCount = 0;
    for (int c = 0; c < numChannelsMax; ++c) blockPowerAccum[c] = 0.0;
    blockHistory.assign (12, BlockPower{});
    allBlocks.clear();
    allBlocks.reserve (4096);

    for (int c = 0; c < numChannelsMax; ++c)
        juce::zeromem (ppHist[c], sizeof (ppHist[c]));
    ppPos = 0;
    rmsAccum = 0.0; rmsCount = 0; peakAbs = 0.0f; truePeakAbs = 0.0f;
}

void LoudnessMeter::reset()
{
    for (auto& f : kFilter) f.reset();
    std::fill (blockHistory.begin(), blockHistory.end(), BlockPower{});
    allBlocks.clear();
    for (int c = 0; c < numChannelsMax; ++c)
        juce::zeromem (ppHist[c], sizeof (ppHist[c]));
    ppPos = 0;
    rmsAccum = 0.0; rmsCount = 0; peakAbs = 0.0f; truePeakAbs = 0.0f;
}

void LoudnessMeter::process (const float* const* channels, int numChannels, int numSamples)
{
    const int chans = juce::jlimit (1, numChannelsMax, numChannels);

    for (int s = 0; s < numSamples; ++s)
    {
        float tp = 0.0f;

        for (int c = 0; c < chans; ++c)
        {
            const float x = channels[c][s];
            const float y = kFilter[c].process (x);
            blockPowerAccum[c] += (double) y * y;

            ppHist[c][ppPos] = x;
            for (int k = 0; k < 4; ++k)
            {
                double acc = 0.0;
                for (int m = 0; m < ppTaps; ++m)
                {
                    int idx = ppPos - m;
                    if (idx < 0) idx += ppTaps;
                    acc += ppCoeffs[k][m] * (double) ppHist[c][idx];
                }
                tp = juce::jmax (tp, (float) std::abs (acc));
            }
            peakAbs   = juce::jmax (peakAbs, std::abs (x));
            rmsAccum += (double) x * x;
        }
        ppPos = (ppPos + 1) % ppTaps;
        truePeakAbs = juce::jmax (truePeakAbs, tp);
        ++rmsCount;

        /* 400 ms block bookkeeping on a 100 ms hop */
        blockSampleCount += 1;
        if (blockSampleCount >= hopLength)
        {
            blockSampleCount = 0;
            BlockPower p {};
            for (int c = 0; c < chans; ++c)
                p.power[c] = (float) (blockPowerAccum[c] / (double) hopLength);
            publishBlock (p);
            for (int c = 0; c < numChannelsMax; ++c) blockPowerAccum[c] = 0.0;
        }
    }

    /* publish instantaneous values once per block */
    const double meanSq = rmsAccum / (double) juce::jmax (rmsCount, 1);
    rmsDbNow  = gainToDb ((float) std::sqrt (juce::jmax (meanSq, 0.0)));
    peakDbNow = gainToDb (peakAbs);
    truePeakDbNow = gainToDb (truePeakAbs);
    maxTruePeakDb = juce::jmax (maxTruePeakDb.load(), truePeakDbNow.load());
}

void LoudnessMeter::publishBlock (const BlockPower& p)
{
    auto lufsFromPower = [] (const BlockPower& b, int chans)
    {
        double sum = 0.0;
        for (int c = 0; c < chans; ++c) sum += (double) b.power[c];
        return (float) (-0.691 + 10.0 * std::log10 (juce::jmax (sum, 1.0e-12)));
    };
    const int chans = 2;

    momentaryLufs = lufsFromPower (p, chans);

    blockHistory.insert (blockHistory.begin(), p);
    if ((int) blockHistory.size() > 12) blockHistory.pop_back();

    BlockPower st {};
    for (auto& b : blockHistory)
        for (int c = 0; c < numChannelsMax; ++c)
            st.power[c] += b.power[c] / (float) blockHistory.size();
    shortTermLufs = lufsFromPower (st, chans);

    allBlocks.push_back (p);
    if (allBlocks.size() > 4096)
        allBlocks.erase (allBlocks.begin(), allBlocks.begin() + 2048);

    recomputeIntegrated();
}

void LoudnessMeter::recomputeIntegrated()
{
    if (allBlocks.empty()) return;

    std::vector<double> powers;
    powers.reserve (allBlocks.size());
    for (auto& b : allBlocks)
    {
        const double sum = (double) b.power[0] + (double) b.power[1];
        if (-0.691 + 10.0 * std::log10 (juce::jmax (sum, 1.0e-12)) > -70.0f)
            powers.push_back (sum);
    }
    if (powers.empty()) return;

    double mean = 0.0;
    for (auto v : powers) mean += v;
    mean /= (double) powers.size();
    const double relThresh = mean * std::pow (10.0, -1.0);

    double sum2 = 0.0; int count = 0;
    std::vector<double> kept;
    for (auto v : powers)
        if (v > relThresh) { sum2 += v; ++count; kept.push_back (v); }
    if (count == 0) return;

    integratedLufs = (float) (-0.691 + 10.0 * std::log10 (sum2 / (double) count));

    std::vector<float> stL;
    stL.reserve (kept.size());
    for (auto v : kept)
        stL.push_back ((float) (-0.691 + 10.0 * std::log10 (juce::jmax (v, 1.0e-12))));
    std::sort (stL.begin(), stL.end());
    if (stL.size() > 4)
    {
        const auto pct = [&] (double p)
        {
            const int idx = juce::jlimit (0, (int) stL.size() - 1,
                                          (int) std::round (p * (stL.size() - 1)));
            return stL[(size_t) idx];
        };
        lraDb = pct (0.95) - pct (0.10);
    }
}

/*==============================================================================
    StereoMeter
==============================================================================*/

void StereoMeter::prepare (double sampleRate)
{
    corrSm.prepare (sampleRate, 0.08);
    widthSm.prepare (sampleRate, 0.15);
    balSm.prepare (sampleRate, 0.15);
}

void StereoMeter::reset()
{
    corrSm.reset(); widthSm.reset(); balSm.reset();
}

void StereoMeter::process (const float* left, const float* right, int n, bool stereo)
{
    double sll = 0.0, srr = 0.0, slr = 0.0, smid = 0.0, sside = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const float l = left[i];
        const float r = stereo ? right[i] : l;
        sll += (double) l * l;
        srr += (double) r * r;
        slr += (double) l * r;
        const double mid  = 0.5 * ((double) l + (double) r);
        const double side = 0.5 * ((double) l - (double) r);
        smid  += mid * mid;
        sside += side * side;
    }
    const double nf = (double) juce::jmax (n, 1);
    const double ll = sll / nf, rr = srr / nf, lr = slr / nf;

    const double denom = std::sqrt (ll * rr);
    const float corr = denom > 1.0e-9 ? (float) (lr / denom) : 1.0f;
    correlationNow = corrSm.process (corr);

    const double midRms  = std::sqrt (smid / nf);
    const double sideRms = std::sqrt (sside / nf);
    const float width = (float) (200.0 * sideRms / (midRms + sideRms + 1.0e-12));
    widthPctNow = widthSm.process (juce::jlimit (0.0f, 400.0f, width));

    balSm.process (gainToDb ((float) std::sqrt (ll)) - gainToDb ((float) std::sqrt (rr)));
    balanceDbNow = balSm.current();
}

} // namespace dcm
