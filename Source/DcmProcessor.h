/*
    DcmProcessor.h — the plugin (VST3/AU/Standalone).
*/
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "Dsp/DcmEngine.h"
#include "AI/DcmAnalyzer.h"

namespace dcm
{

class DcmEditor;

class DcmProcessor : public juce::AudioProcessor,
                     private juce::AsyncUpdater
{
public:
    DcmProcessor();
    ~DcmProcessor() override;

    /* AudioProcessor */
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "DCM MASTER AI"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 3.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    /* bypass (host automation + UI BEFORE/AFTER) */
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }
    bool isBypassed() const { return bypassParam != nullptr && bypassParam->getValue() > 0.5f; }

    /* ===== public state the editor drives ===== */
    juce::AudioProcessorValueTreeState apvts;
    std::atomic<bool> masteringRequested { false };
    std::atomic<int>  lastAnalysisMs { 0 };

    MasterEngine engine;
    std::unique_ptr<MasterAnalyzer> analyzer;

    UserIntent readIntent() const;
    void pushIntentToAnalyzer();

    /* undo/redo via APVTS undo manager */
    juce::UndoManager& undo() { return undoManager; }

    void resetAnalysis() { engine.loudness.reset(); engine.stereoField.reset(); }

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    void handleAsyncUpdate() override;
    std::atomic<int> reportedLatency { 0 };

    juce::UndoManager undoManager { 5000, 250 };
    std::atomic<float>* inputGainParam  = nullptr;
    std::atomic<float>* outputGainParam = nullptr;
    std::atomic<float>* intensityParam  = nullptr;
    std::atomic<float>* clarityParam    = nullptr;
    std::atomic<float>* warmthParam     = nullptr;
    std::atomic<float>* presenceParam   = nullptr;
    std::atomic<float>* widthParam      = nullptr;
    std::atomic<float>* reverbParam     = nullptr;
    juce::AudioProcessorParameter* bypassParam = nullptr;

    juce::AudioBuffer<float> analyzerTap;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DcmProcessor)
};

} // namespace dcm
