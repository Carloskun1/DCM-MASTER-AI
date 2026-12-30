#include "DcmProcessor.h"
#include "DcmEditor.h"
#include <juce_events/juce_events.h>

namespace dcm
{

juce::AudioProcessorValueTreeState::ParameterLayout DcmProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "mode", 1 }, "Mode",
        juce::StringArray { "AUTO MASTER", "VOCAL MASTER", "MIX ASSISTANT",
                            "MASTERING PRO", "CLEAN AUDIO", "ANALYZE" },
        0));

    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "target", 1 }, "Loudness Target",
        juce::StringArray { "Streaming", "Spotify", "YouTube", "Apple Music", "Distribution" },
        0));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "inputgain", 1 }, "Input Gain",
        juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "outputgain", 1 }, "Output Gain",
        juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dB")));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "intensity", 1 }, "Intensity",
        juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.7f));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "clarity", 1 }, "Vocal Clarity",
        juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "warmth", 1 }, "Warmth",
        juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "width", 1 }, "Stereo Width",
        juce::NormalisableRange<float> (0.0f, 2.0f, 0.01f), 1.0f));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "presence", 1 }, "Presence",
        juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "reverb", 1 }, "Reverb",
        juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.3f));

    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "effects", 1 }, "Allow Reverb/Delay", true));

    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "bypass", 1 }, "Bypass", false));

    return layout;
}

DcmProcessor::DcmProcessor()
    : juce::AudioProcessor (BusesProperties()
        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &undoManager, "DCM_STATE", createParameterLayout())
{
    inputGainParam = apvts.getRawParameterValue ("inputgain");
    outputGainParam= apvts.getRawParameterValue ("outputgain");
    intensityParam = apvts.getRawParameterValue ("intensity");
    clarityParam   = apvts.getRawParameterValue ("clarity");
    warmthParam    = apvts.getRawParameterValue ("warmth");
    presenceParam  = apvts.getRawParameterValue ("presence");
    widthParam     = apvts.getRawParameterValue ("width");
    reverbParam    = apvts.getRawParameterValue ("reverb");

    bypassParam = getBypassParameter();

    // The plugin code is compiled once into a shared library that both the
    // VST3 and the Standalone target link, so JucePlugin_Build_* macros are all
    // set together there. JUCEApplicationBase::isStandaloneApp() is true only
    // in the standalone executable (it has the JUCEApplication instance).
    standaloneApp = juce::JUCEApplicationBase::isStandaloneApp();
    if (standaloneApp)
        session = std::make_unique<StandaloneSession>();
}

DcmProcessor::~DcmProcessor()
{
    session.reset();
    if (analyzer) analyzer->release();
}

void DcmProcessor::triggerMasterMyTrack()
{
    if (session != nullptr)
    {
        if (session->isBusy() || ! session->getInfo().hasAudio)
            return;

        juce::String error;
        session->startMastering (getWorkstationMode(), readIntent(), error);
        return;
    }

    pushIntentToAnalyzer();
}

UserIntent DcmProcessor::readIntent() const
{
    auto& state = const_cast<juce::AudioProcessorValueTreeState&> (apvts);

    UserIntent ui;
    if (auto* mp = state.getRawParameterValue ("mode"))
        ui.mode = (Mode) juce::jlimit (0, numModes - 1, (int) mp->load());
    if (auto* tp = state.getRawParameterValue ("target"))
        ui.target = (LoudnessTarget) juce::jlimit (0, 4, (int) tp->load());

    ui.inputGainDb   = inputGainParam  ? inputGainParam->load()  : 0.0f;
    ui.outputGainDb  = outputGainParam ? outputGainParam->load() : 0.0f;
    ui.intensity     = intensityParam  ? intensityParam->load()  : 0.7f;
    ui.vocalClarity  = clarityParam    ? clarityParam->load()    : 0.5f;
    ui.warmth        = warmthParam     ? warmthParam->load()     : 0.5f;
    ui.presence      = presenceParam   ? presenceParam->load()   : 0.5f;
    ui.stereoWidth   = widthParam      ? widthParam->load()      : 1.0f;
    ui.reverbAmount  = reverbParam     ? reverbParam->load()     : 0.3f;
    if (auto* ep = dynamic_cast<juce::AudioParameterBool*> (state.getParameter ("effects")))
        ui.allowEffects = ep->get();
    return ui;
}

void DcmProcessor::pushIntentToAnalyzer()
{
    if (analyzer)
        analyzer->requestAnalysis (readIntent());
}

void DcmProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate, samplesPerBlock);
    analyzerTap.setSize (getTotalNumOutputChannels(), samplesPerBlock, false, false, true);

    analyzer = std::make_unique<MasterAnalyzer> (engine);
    analyzer->prepare (sampleRate, samplesPerBlock);
    reportedLatency.store (engine.latencySamples());
    setLatencySamples (reportedLatency.load());

    if (session != nullptr)
        session->preparePlayback (sampleRate, samplesPerBlock);
}

void DcmProcessor::releaseResources()
{
    if (analyzer) analyzer->release();
}

bool DcmProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in = layouts.getMainInputChannelSet();
    const auto& out = layouts.getMainOutputChannelSet();
    if (in != out) return false;
    return in == juce::AudioChannelSet::mono()
        || in == juce::AudioChannelSet::stereo();
}

void DcmProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int chans = buffer.getNumChannels();
    const int n = buffer.getNumSamples();

    /* standalone workstation: when a file is loaded the transport drives the
       audio output (original or mastered, optional loudness match) */
    if (session != nullptr && session->renderPlayback (buffer))
        return;

    if (analyzer && chans >= 1)
    {
        float* ptrs[2] = { buffer.getWritePointer (0),
                           chans > 1 ? buffer.getWritePointer (1) : buffer.getWritePointer (0) };
        analyzer->pushAudio (ptrs, chans, n);
    }

    const bool bypassed = isBypassed();
    const float inTrim = dbToGain (inputGainParam ? inputGainParam->load() : 0.0f);
    const float outTrim = dbToGain (outputGainParam ? outputGainParam->load() : 0.0f);

    if (! bypassed && inTrim != 1.0f)
        for (int c = 0; c < chans; ++c)
            for (int s = 0; s < n; ++s)
                buffer.setSample (c, s, buffer.getSample (c, s) * inTrim);

    engine.process (buffer, bypassed);

    if (! bypassed && outTrim != 1.0f)
        for (int c = 0; c < chans; ++c)
            for (int s = 0; s < n; ++s)
                buffer.setSample (c, s, buffer.getSample (c, s) * outTrim);

    const int latency = engine.latencySamples();
    if (latency != reportedLatency.load())
    {
        reportedLatency.store (latency);
        triggerAsyncUpdate();
    }
}

void DcmProcessor::handleAsyncUpdate()
{
    setLatencySamples (reportedLatency.load());
}

juce::AudioProcessorEditor* DcmProcessor::createEditor()
{
    return new DcmEditor (*this);
}

void DcmProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void DcmProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

} // namespace dcm

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new dcm::DcmProcessor();
}
