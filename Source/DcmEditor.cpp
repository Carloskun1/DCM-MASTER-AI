#include "DcmEditor.h"

namespace dcm
{

DcmEditor::DcmEditor (DcmProcessor& p)
    : juce::AudioProcessorEditor (p), proc (p),
      spectrum (p), meters (p), waveIn (p, false), waveOut (p, true), chain (p)
{
    setOpaque (true);

    masterButton.setColour (juce::TextButton::buttonColourId, theme::deepPurple());
    masterButton.setColour (juce::TextButton::buttonOnColourId, theme::neonPurple());
    masterButton.setColour (juce::TextButton::textColourOffId, theme::textPrimary());
    masterButton.onClick = [this]
    {
        proc.pushIntentToAnalyzer();
        statusLabel.setText ("Analyzing audio...", juce::dontSendNotification);
    };
    addAndMakeVisible (masterButton);

    beforeAfter.setColour (juce::TextButton::buttonColourId, theme::panel());
    beforeAfter.setColour (juce::TextButton::textColourOffId, theme::blueHighlight());
    beforeAfter.setClickingTogglesState (true);
    beforeAfter.setToggleState (proc.isBypassed(), juce::dontSendNotification);
    beforeAfter.setButtonText (beforeAfter.getToggleState() ? "BEFORE" : "AFTER");
    beforeAfter.onStateChange = [this]
    {
        const bool bypassed = beforeAfter.getToggleState();
        beforeAfter.setButtonText (bypassed ? "BEFORE" : "AFTER");
        /* BEFORE = bypass the processing chain (host bypass parameter) */
        if (auto* bp = proc.getBypassParameter())
            bp->setValue (bypassed ? 1.0f : 0.0f);
    };
    addAndMakeVisible (beforeAfter);

    modeBox.addItemList ({ "AUTO MASTER", "VOCAL MASTER", "MIX ASSISTANT",
                           "MASTERING PRO", "CLEAN AUDIO", "ANALYZE" }, 1);
    modeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "mode", modeBox);
    addAndMakeVisible (modeBox);

    targetBox.addItemList ({ "Streaming", "Spotify", "YouTube", "Apple Music", "Distribution" }, 1);
    targetAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "target", targetBox);
    addAndMakeVisible (targetBox);

    statusLabel.setFont (theme::font (10.5f));
    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    addAndMakeVisible (statusLabel);

    genreLabel.setFont (theme::font (12.0f, true));
    genreLabel.setColour (juce::Label::textColourId, theme::blueHighlight());
    addAndMakeVisible (genreLabel);

    undoBtn.onClick = [this] { proc.undo().undo(); };
    resetBtn.onClick = [this]
    {
        proc.undo().clearUndoHistory();
        proc.apvts.replaceState (juce::ValueTree ("DCM_STATE"));
    };
    addAndMakeVisible (undoBtn);
    addAndMakeVisible (resetBtn);

    const struct { const char* id; const char* name; const char* unit; } defs[] =
    {
        { "inputgain", "INPUT", " dB" },
        { "outputgain", "OUTPUT", " dB" },
        { "intensity", "INTENSITY", "" },
        { "clarity", "CLARITY", "" },
        { "warmth", "WARMTH", "" },
        { "presence", "PRESENCE", "" },
        { "width", "WIDTH", "" },
        { "reverb", "REVERB", "" }
    };
    for (auto& d : defs)
        knobs.push_back (std::make_unique<MacroKnob> (proc, d.id, d.name, d.unit));
    for (auto& k : knobs) addAndMakeVisible (*k);

    addAndMakeVisible (spectrum);
    addAndMakeVisible (meters);
    addAndMakeVisible (waveIn);
    addAndMakeVisible (waveOut);
    addAndMakeVisible (chain);

    setSize (980, 640);
    startTimerHz (8);
}

DcmEditor::~DcmEditor() = default;

void DcmEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::background());

    /* header band */
    auto header = getLocalBounds().toFloat().removeFromTop (44.0f);
    juce::ColourGradient hg (theme::deepPurple().withAlpha (0.35f), header.getX(), header.getY(),
                             theme::background(), header.getX(), header.getBottom(), false);
    g.setGradientFill (hg);
    g.fillRect (header);

    g.setColour (theme::neonPurple());
    g.setFont (theme::font (19.0f, true));
    g.drawText ("DCM MASTER AI", header.removeFromLeft (220.0f).reduced (12.0f, 0.0f),
                juce::Justification::centredLeft);
    g.setColour (theme::textDim());
    g.setFont (theme::font (10.0f));
    g.drawText ("DCM Records", header.removeFromLeft (120.0f), juce::Justification::centredLeft);
}

void DcmEditor::resized()
{
    auto area = getLocalBounds();
    area.removeFromTop (44);   // header painted in paint()

    auto topRow = area.removeFromTop (88);
    masterButton.setBounds (topRow.removeFromLeft (300).reduced (10, 14));
    beforeAfter.setBounds (topRow.removeFromLeft (110).reduced (8, 22));

    auto boxes = topRow.removeFromRight (420).reduced (6, 20);
    modeBox.setBounds (boxes.removeFromLeft (200));
    targetBox.setBounds (boxes.removeFromLeft (200));

    spectrum.setBounds (area.removeFromTop (170).reduced (10, 4));
    meters.setBounds (area.removeFromTop (128).removeFromRight (330).reduced (10, 4));

    auto waveRow = area.removeFromTop (110).reduced (10, 4);
    waveIn.setBounds (waveRow.removeFromLeft (waveRow.getWidth() / 2 - 4));
    waveOut.setBounds (waveRow);

    chain.setBounds (area.removeFromTop (64).reduced (10, 4));

    auto knobRow = area.removeFromTop (128).reduced (10, 4);
    const float kw = (float) knobRow.getWidth() / (float) knobs.size();
    for (int i = 0; i < (int) knobs.size(); ++i)
        knobs[(size_t) i]->setBounds (knobRow.toFloat()
                                        .withX (knobRow.getX() + kw * (float) i)
                                        .withWidth (kw).toNearestInt());

    auto footer = area.removeFromBottom (30).reduced (10, 2);
    undoBtn.setBounds (footer.removeFromLeft (90));
    resetBtn.setBounds (footer.removeFromLeft (90));
    statusLabel.setBounds (footer);
}

void DcmEditor::timerCallback()
{
    const bool bypassed = proc.isBypassed();
    if (beforeAfter.getToggleState() != bypassed)
        beforeAfter.setToggleState (bypassed, juce::dontSendNotification);
    beforeAfter.setButtonText (bypassed ? "BEFORE" : "AFTER");
    refreshStatusLabels();
}

void DcmEditor::refreshStatusLabels()
{
    if (proc.analyzer)
    {
        if (proc.analyzer->isBusy())
        {
            statusLabel.setText ("Analyzing audio...", juce::dontSendNotification);
        }
        else if (proc.analyzer->hasReport())
        {
            const auto rep = proc.analyzer->lastReport();
            juce::String status;
            for (auto& n : rep.notes)
                status << n << "   ";
            statusLabel.setText (status, juce::dontSendNotification);
            genreLabel.setText (juce::String (genreName (rep.detectedGenre))
                                + "  " + juce::String ((int) std::round (rep.genreConfidence * 100.0f)) + "%",
                                juce::dontSendNotification);
        }
    }
    const auto& eng = proc.engine;
    if (! eng.planActive.load() && ! proc.analyzer->isBusy() && ! proc.analyzer->hasReport())
        statusLabel.setText ("Press MASTER MY TRACK to analyze and build a processing plan",
                             juce::dontSendNotification);
}

} // namespace dcm
