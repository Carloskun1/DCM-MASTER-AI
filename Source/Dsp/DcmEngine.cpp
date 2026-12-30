#include "DcmEngine.h"

namespace dcm
{

void MasterEngine::prepare (double sampleRate, int maxBlockSize)
{
    fs = sampleRate;
    blockSize = maxBlockSize;

    eq.prepare (fs);
    comp.prepare (fs);
    mbcomp.prepare (fs);
    sat.prepare (fs);
    exciter.prepare (fs);
    transient.prepare (fs);
    expander.prepare (fs);
    reverb.prepare (fs);
    delay.prepare (fs);
    imager.prepare (fs);
    agc.prepare (fs);
    limiter.prepare (fs);
    clipper.prepare (fs);
    loudness.prepare (fs);
    stereoField.prepare (fs);

    workBuf.setSize (maxChannels, maxBlockSize, false, false, true);
    dryBuf.setSize (maxChannels, maxBlockSize, false, false, true);
    inGainSm.reset (fs, 0.02);
    outGainSm.reset (fs, 0.03);
    inGainSm.setCurrentAndTargetValue (1.0f);
    outGainSm.setCurrentAndTargetValue (1.0f);
}

void MasterEngine::reset()
{
    eq.reset(); comp.reset(); mbcomp.reset(); sat.reset();
    exciter.reset(); transient.reset(); expander.reset();
    reverb.reset(); delay.reset(); imager.reset(); agc.reset();
    limiter.reset(); clipper.reset();
    loudness.reset(); stereoField.reset();
}

void MasterEngine::setPlan (const MasterPlan& p)
{
    {
        const juce::ScopedLock sl (planMutex);
        plan = p;
    }
    eq.setPlan (p.eq);
    comp.setPlan (p.comp);
    mbcomp.setPlan (p.mb);
    sat.setPlan (p.sat);
    exciter.setPlan (p.exciter);
    transient.setPlan (p.transient);
    expander.setPlan (p.expander);
    reverb.setPlan (p.reverb);
    delay.setPlan (p.delay);
    imager.setPlan (p.image);
    agc.setTargetRmsDb (p.agcTargetRmsDb);
    agc.setRangeDb (p.agcRangeDb);
    limiter.setPlan (p.limiter);
    clipper.setCeiling (p.limiter.ceilingDb);
    planActive = true;
    activeMode = (int) p.mode;
}

void MasterEngine::clearPlan()
{
    planActive = false;
    eq.reset(); comp.reset(); mbcomp.reset(); sat.reset();
    exciter.reset(); transient.reset(); expander.reset();
    reverb.reset(); delay.reset(); imager.reset(); agc.reset();
    limiter.reset(); clipper.reset();
}

int MasterEngine::latencySamples() const noexcept
{
    return plan.limiter.active ? limiter.latencySamples() : 0;
}

void MasterEngine::process (juce::AudioBuffer<float>& buffer, bool bypassed)
{
    const int n = buffer.getNumSamples();
    const int chans = juce::jlimit (1, maxChannels, buffer.getNumChannels());
    auto* c0 = buffer.getWritePointer (0);
    auto* c1 = chans > 1 ? buffer.getWritePointer (1) : nullptr;

    float inLevel = 0.0f, outLevel = 0.0f;
    for (int s = 0; s < n; ++s)
    {
        inLevel = juce::jmax (inLevel, std::abs (c0[s]));
        if (c1) inLevel = juce::jmax (inLevel, std::abs (c1[s]));
    }

    if (bypassed)
    {
        const float* chPtrs[2] = { c0, c1 ? c1 : c0 };
        loudness.process (chPtrs, chans, n);
        stereoField.process (c0, c1, n, chans > 1);
        activity = EngineActivity{};
        return;
    }

    /* -------- meter the input, then process -------- */
    {
        const float* chPtrs[2] = { c0, c1 ? c1 : c0 };
        loudness.process (chPtrs, chans, n);
    }
    stereoField.process (c0, c1, n, chans > 1);

    /* -------- chain -------- */
    float* ptrs[2] = { c0, c1 ? c1 : c0 };
    eq.process (ptrs, chans, n);
    comp.process (ptrs, chans, n);
    mbcomp.process (ptrs, chans, n);
    sat.process (ptrs, chans, n);
    exciter.process (ptrs, chans, n);
    transient.process (ptrs, chans, n);
    expander.process (ptrs, chans, n);
    reverb.process (ptrs, chans, n);
    delay.process (ptrs, chans, n);
    imager.process (ptrs, chans, n);
    agc.process (ptrs, chans, n);
    limiter.process (ptrs, chans, n);
    if (plan.limiter.softClip)
        clipper.process (ptrs, chans, n);

    /* -------- before/after style safety: hard protect against DC drift ----- */
    for (int s = 0; s < n; ++s)
    {
        for (int c = 0; c < chans; ++c)
        {
            float v = ptrs[c][s];
            if (! std::isfinite (v)) v = 0.0f;
            ptrs[c][s] = v;
        }
    }

    for (int s = 0; s < n; ++s)
    {
        outLevel = juce::jmax (outLevel, std::abs (c0[s]));
        if (c1) outLevel = juce::jmax (outLevel, std::abs (c1[s]));
    }

    /* -------- activity snapshot for the chain view -------- */
    activity.inputLevel    = clamp01 (inLevel);
    activity.outputLevel   = clamp01 (outLevel);
    activity.eqReduction   = eq.dynamicRct();
    activity.deEssReduction= eq.deEssGainRct();
    activity.compGainRct   = comp.currentGainRct();
    activity.mbLowRct      = mbcomp.lowRct();
    activity.mbMidRct      = mbcomp.midRct();
    activity.mbHighRct     = mbcomp.highRct();
    activity.satDrive      = sat.driveAmount();
    activity.exciterLevel  = exciter.level();
    activity.transientAmt  = transient.activity();
    activity.stereoAmt     = imager.activity();
    activity.reverbLevel   = plan.reverb.active ? clamp01 (dbToGain (plan.reverb.wetDb) * 2.0f) : 0.0f;
    activity.delayLevel    = delay.wetLevel() * 2.0f;
    activity.gateRct       = expander.reduction();
    activity.limiterRct    = limiter.gainRct();
}

} // namespace dcm
