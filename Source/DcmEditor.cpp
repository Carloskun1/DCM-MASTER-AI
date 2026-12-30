#include "DcmEditor.h"

namespace dcm
{

namespace
{
bool isSupportedAudioFile (const juce::File& f)
{
    return f.existsAsFile() && f.hasFileExtension ("wav;aif;aiff;flac;ogg;mp3");
}
}

DcmEditor::DcmEditor (DcmProcessor& p)
    : juce::AudioProcessorEditor (p), proc (p),
      spectrum (p), meters (p), waveIn (p, false), waveOut (p, true), chain (p)
{
    setOpaque (true);

    masterButton.setColour (juce::TextButton::buttonColourId, theme::deepPurple());
    masterButton.setColour (juce::TextButton::buttonOnColourId, theme::neonPurple());
    masterButton.setColour (juce::TextButton::textColourOffId, theme::textPrimary());
    const bool standalone = proc.isStandaloneApp() && proc.getSession() != nullptr;
    masterButton.onClick = [this, standalone]
    {
        if (standalone)
        {
            auto* s = proc.getSession();
            if (s == nullptr || s->isBusy())
                return;
            if (! s->getInfo().hasAudio)
            {
                showMessage ("Import an audio file first (IMPORT AUDIO / OPEN FILE).");
                return;
            }
            proc.triggerMasterMyTrack();
            return;
        }
        proc.pushIntentToAnalyzer();
        statusLabel.setText ("Analyzing audio...", juce::dontSendNotification);
    };
    addAndMakeVisible (masterButton);

    beforeAfter.setColour (juce::TextButton::buttonColourId, theme::panel());
    beforeAfter.setColour (juce::TextButton::textColourOffId, theme::blueHighlight());
    if (standalone)
    {
        beforeAfter.setClickingTogglesState (false);
        beforeAfter.setButtonText ("BEFORE");
        beforeAfter.onClick = [this]
        {
            auto* s = proc.getSession();
            if (s == nullptr || ! s->hasAudio())
                return;
            if (! s->hasMastered())
            {
                showMessage ("Press MASTER MY TRACK first to compare BEFORE and AFTER.");
                return;
            }
            s->setMonitorMastered (! s->isMonitorMastered());
            updateMonitorButtons();
        };
    }
    else
    {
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
    }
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

    if (standalone)
    {
        auto* s = proc.getSession();
        wsWave = std::make_unique<StandaloneWaveView> (proc, *s);
        addAndMakeVisible (*wsWave);

        auto styleBtn = [this] (juce::TextButton& b, juce::Colour base, juce::Colour text,
                                juce::Colour on = theme::neonPurple(), juce::Colour onText = theme::background())
        {
            b.setColour (juce::TextButton::buttonColourId, base);
            b.setColour (juce::TextButton::buttonOnColourId, on);
            b.setColour (juce::TextButton::textColourOffId, text);
            b.setColour (juce::TextButton::textColourOnId, onText);
            addAndMakeVisible (b);
        };

        styleBtn (importButton, theme::deepPurple(), theme::textPrimary());
        importButton.onClick = [this] { chooseImportFile(); };
        styleBtn (openButton, theme::panel(), theme::blueHighlight(), theme::blueHighlight(), theme::background());
        openButton.onClick = [this] { chooseImportFile(); };

        styleBtn (playBtn, theme::panel(), theme::textPrimary());
        playBtn.onClick = [this]
        {
            auto* ss = proc.getSession();
            if (ss == nullptr || ! ss->hasAudio()) { showMessage ("Import an audio file first."); return; }
            if (ss->isPlaying()) ss->pause(); else ss->play();
        };

        styleBtn (stopBtn, theme::panel(), theme::textPrimary());
        stopBtn.onClick = [this] { if (auto* ss = proc.getSession()) ss->stop(); };

        styleBtn (restartBtn, theme::panel(), theme::textPrimary());
        restartBtn.onClick = [this]
        {
            auto* ss = proc.getSession();
            if (ss == nullptr || ! ss->hasAudio()) { showMessage ("Import an audio file first."); return; }
            ss->restart();
        };

        styleBtn (originalBtn, theme::panel(), theme::blueHighlight(), theme::blueHighlight(), theme::background());
        originalBtn.onClick = [this]
        {
            auto* ss = proc.getSession();
            if (ss == nullptr || ! ss->hasAudio()) { showMessage ("Import an audio file first."); return; }
            ss->setMonitorMastered (false);
            updateMonitorButtons();
        };

        styleBtn (masteredBtn, theme::panel(), theme::neonPurple(), theme::neonPurple(), theme::background());
        masteredBtn.onClick = [this]
        {
            auto* ss = proc.getSession();
            if (ss == nullptr || ! ss->hasMastered()) { showMessage ("Press MASTER MY TRACK first to hear the mastered version."); return; }
            ss->setMonitorMastered (true);
            updateMonitorButtons();
        };

        styleBtn (loudnessBtn, theme::panel(), theme::textPrimary(), theme::deepPurple(), theme::textPrimary());
        loudnessBtn.setClickingTogglesState (true);
        loudnessBtn.setToggleState (s->isLoudnessMatchEnabled(), juce::dontSendNotification);
        loudnessBtn.onClick = [this]
        {
            if (auto* ss = proc.getSession())
                ss->setLoudnessMatch (loudnessBtn.getToggleState());
        };

        styleBtn (exportBtn, theme::deepPurple(), theme::textPrimary());
        exportBtn.onClick = [this] { chooseExportFile(); };

        styleBtn (cancelBtn, theme::panel(), theme::meterRed());
        cancelBtn.onClick = [this] { if (auto* ss = proc.getSession()) ss->cancelCurrentJob(); };

        wsModeBox.addItemList ({ "LITE MODE", "PRO MODE" }, 1);
        wsModeBox.setSelectedId (proc.getWorkstationMode() == QualityMode::Pro ? 2 : 1, juce::dontSendNotification);
        wsModeBox.setTooltip ("LITE: low CPU/RAM, single pass. PRO: multithreaded offline render with loudness calibration.");
        wsModeBox.onChange = [this]
        {
            const bool pro = wsModeBox.getSelectedId() == 2;
            proc.setWorkstationMode (pro ? QualityMode::Pro : QualityMode::Lite);
            showMessage (pro ? "PRO MODE selected: multithreaded offline render + loudness calibration."
                             : "LITE MODE selected: low CPU, single pass.");
        };
        addAndMakeVisible (wsModeBox);

        for (int i = 0; i < numExportFormats; ++i)
            formatBox.addItem (getExportFormatName (exportFormatFromIndex (i)), i + 1);
        formatBox.setSelectedId (1, juce::dontSendNotification);   // WAV 16-bit
        formatBox.onChange = [this]
        {
            rateBox.clear (juce::dontSendNotification);
            const auto fmt = exportFormatFromIndex (formatBox.getSelectedId() - 1);
            const auto rates = getSupportedExportRates (fmt);
            for (double r : rates)
                rateBox.addItem (juce::String (r / 1000.0, 1) + " kHz", (int) std::round (r));
            rateBox.setSelectedId (48000, juce::dontSendNotification);
            if (rateBox.getSelectedId() == 0 && rateBox.getNumItems() > 0)
                rateBox.setSelectedItemIndex (0, juce::dontSendNotification);
            showMessage ("Export format: " + getExportFormatName (fmt));
        };
        addAndMakeVisible (formatBox);
        addAndMakeVisible (rateBox);
        formatBox.onChange();

        positionSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        positionSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        positionSlider.setRange (0.0, 1.0, 0.0);
        positionSlider.setColour (juce::Slider::trackColourId, theme::deepPurple());
        positionSlider.setColour (juce::Slider::thumbColourId, theme::neonPurple());
        positionSlider.setColour (juce::Slider::backgroundColourId, theme::panelEdge());
        positionSlider.onValueChange = [this]
        {
            auto* ss = proc.getSession();
            if (ss != nullptr && ss->hasAudio())
                ss->seekToFraction (positionSlider.getValue());
        };
        addAndMakeVisible (positionSlider);

        volumeSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        volumeSlider.setRange (0.0, 1.0, 0.01);
        volumeSlider.setValue (1.0, juce::dontSendNotification);
        volumeSlider.setColour (juce::Slider::trackColourId, theme::deepPurple());
        volumeSlider.setColour (juce::Slider::thumbColourId, theme::neonPurple());
        volumeSlider.setColour (juce::Slider::backgroundColourId, theme::panelEdge());
        volumeSlider.onValueChange = [this]
        {
            if (auto* ss = proc.getSession())
                ss->setVolume ((float) volumeSlider.getValue());
        };
        addAndMakeVisible (volumeSlider);

        auto styleLabel = [this] (juce::Label& l, float size, bool bold, juce::Colour c)
        {
            l.setFont (theme::font (size, bold));
            l.setColour (juce::Label::textColourId, c);
            l.setMinimumHorizontalScale (0.65f);
            addAndMakeVisible (l);
        };
        styleLabel (infoLabel, 11.0f, false, theme::textPrimary());
        styleLabel (timeLabel, 11.0f, true, theme::textPrimary());
        timeLabel.setJustificationType (juce::Justification::centredRight);
        styleLabel (abLabel, 10.5f, false, theme::textDim());
        styleLabel (volLabel, 9.5f, true, theme::textDim());
        volLabel.setText ("VOLUME", juce::dontSendNotification);
        volLabel.setJustificationType (juce::Justification::centredRight);

        progressBar.setColour (juce::ProgressBar::backgroundColourId, theme::panel());
        progressBar.setColour (juce::ProgressBar::foregroundColourId, theme::neonPurple());
        addAndMakeVisible (progressBar);

        updateMonitorButtons();
        updateStandalone();
        setSize (1080, 700);
        startTimerHz (20);
        return;
    }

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
    if (proc.isStandaloneApp())
    {
        g.setColour (theme::blueHighlight());
        g.setFont (theme::font (10.5f, true));
        g.drawText ("STANDALONE WORKSTATION  v1.2", header.removeFromLeft (300.0f),
                    juce::Justification::centredLeft);
    }
}

void DcmEditor::paintOverChildren (juce::Graphics& g)
{
    if (! dropHighlight)
        return;

    const auto bounds = getLocalBounds().toFloat().reduced (6.0f);
    g.setColour (theme::background().withAlpha (0.84f));
    g.fillRoundedRectangle (bounds, 12.0f);

    juce::Path outline;
    outline.addRoundedRectangle (bounds, 12.0f);
    juce::Path dashed;
    const float dashes[] = { 12.0f, 7.0f };
    juce::PathStrokeType (2.5f).createDashedStroke (dashed, outline, dashes, 2);
    g.setColour (theme::neonPurple());
    g.fillPath (dashed);

    g.setFont (theme::font (24.0f, true));
    g.drawText ("DROP AUDIO FILE TO IMPORT", bounds.withTrimmedBottom (40.0f),
                juce::Justification::centred);
    g.setColour (theme::blueHighlight());
    g.setFont (theme::font (12.5f));
    g.drawText ("WAV  -  MP3  -  FLAC  -  AIFF  -  OGG", bounds.withTrimmedTop (48.0f),
                juce::Justification::centred);
}

void DcmEditor::resized()
{
    auto area = getLocalBounds();
    area.removeFromTop (44);   // header painted in paint()

    if (proc.isStandaloneApp() && wsWave != nullptr)
    {
        auto topRow = area.removeFromTop (88);
        masterButton.setBounds (topRow.removeFromLeft (300).reduced (10, 14));
        beforeAfter.setBounds (topRow.removeFromLeft (110).reduced (8, 22));
        auto boxes = topRow.removeFromRight (420).reduced (6, 20);
        modeBox.setBounds (boxes.removeFromLeft (200));
        targetBox.setBounds (boxes.removeFromLeft (200));

        auto ws = area.removeFromTop (272).reduced (10, 4);
        auto r1 = ws.removeFromTop (32);
        importButton.setBounds (r1.removeFromLeft (140).reduced (0, 2));
        openButton.setBounds (r1.removeFromLeft (112).reduced (4, 2));
        wsModeBox.setBounds (r1.removeFromRight (120).reduced (4, 2));
        infoLabel.setBounds (r1.reduced (10, 0));

        ws.removeFromTop (6);
        wsWave->setBounds (ws.removeFromTop (96));

        ws.removeFromTop (6);
        auto r3 = ws.removeFromTop (30);
        playBtn.setBounds (r3.removeFromLeft (84).reduced (0, 2));
        stopBtn.setBounds (r3.removeFromLeft (68).reduced (3, 2));
        restartBtn.setBounds (r3.removeFromLeft (84).reduced (3, 2));
        timeLabel.setBounds (r3.removeFromRight (118).reduced (4, 0));
        volLabel.setBounds (r3.removeFromRight (58).reduced (4, 0));
        volumeSlider.setBounds (r3.removeFromRight (96).reduced (2, 0));
        positionSlider.setBounds (r3.reduced (8, 0));

        ws.removeFromTop (4);
        auto r4 = ws.removeFromTop (28);
        originalBtn.setBounds (r4.removeFromLeft (96).reduced (0, 1));
        masteredBtn.setBounds (r4.removeFromLeft (100).reduced (4, 1));
        loudnessBtn.setBounds (r4.removeFromLeft (160).reduced (4, 1));
        abLabel.setBounds (r4.reduced (10, 0));

        ws.removeFromTop (4);
        auto r5 = ws.removeFromTop (28);
        exportBtn.setBounds (r5.removeFromRight (150).reduced (0, 1));
        rateBox.setBounds (r5.removeFromRight (110).reduced (4, 1));
        formatBox.setBounds (r5.removeFromRight (170).reduced (4, 1));
        if (cancelBtn.isVisible())
            cancelBtn.setBounds (r5.removeFromRight (76).reduced (4, 1));
        progressBar.setBounds (r5.reduced (4, 6));

        auto mid = area.removeFromTop (122).reduced (10, 4);
        meters.setBounds (mid.removeFromRight (330));
        spectrum.setBounds (mid);

        auto knobRow = area.removeFromTop (112).reduced (10, 4);
        const float kw = (float) knobRow.getWidth() / (float) knobs.size();
        for (int i = 0; i < (int) knobs.size(); ++i)
            knobs[(size_t) i]->setBounds (knobRow.toFloat()
                                            .withX (knobRow.getX() + kw * (float) i)
                                            .withWidth (kw).toNearestInt());

        auto footer = area.removeFromBottom (30).reduced (10, 2);
        undoBtn.setBounds (footer.removeFromLeft (90));
        resetBtn.setBounds (footer.removeFromLeft (90));
        statusLabel.setBounds (footer);
        return;
    }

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
    if (proc.isStandaloneApp())
    {
        updateStandalone();
        return;
    }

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

/* ======================= standalone workstation ======================= */

void DcmEditor::showMessage (const juce::String& msg)
{
    localMessage = msg;
    localMessageUntil = juce::Time::getMillisecondCounterHiRes() / 1000.0 + 6.0;
    statusLabel.setText (msg, juce::dontSendNotification);
}

void DcmEditor::updateMonitorButtons()
{
    auto* s = proc.getSession();
    if (s == nullptr) return;

    const bool hasMastered = s->hasMastered();
    const bool monMaster = s->isMonitorMastered() && hasMastered;
    originalBtn.setToggleState (s->hasAudio() && ! monMaster, juce::dontSendNotification);
    masteredBtn.setToggleState (monMaster, juce::dontSendNotification);
    masteredBtn.setEnabled (hasMastered);
    beforeAfter.setButtonText (monMaster ? "AFTER" : "BEFORE");
    beforeAfter.setToggleState (monMaster, juce::dontSendNotification);
}

void DcmEditor::chooseImportFile()
{
    auto* s = proc.getSession();
    if (s == nullptr || s->isBusy()) return;

    importChooser = std::make_unique<juce::FileChooser> (
        "Import audio (WAV, MP3, FLAC, AIFF, OGG)", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    importChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file == juce::File()) return;
            importFromFile (file);
        });
}

void DcmEditor::importFromFile (const juce::File& file)
{
    auto* ss = proc.getSession();
    if (ss == nullptr) return;
    if (ss->isBusy())
    {
        showMessage ("Wait for the current job to finish or cancel it first.");
        return;
    }

    juce::String err;
    if (ss->importAudio (file, err))
    {
        showMessage ("Imported " + file.getFileName() + ": press PLAY to listen, MASTER MY TRACK to master.");
        updateMonitorButtons();
    }
    else
    {
        showMessage ("Import failed: " + err);
    }
}

bool DcmEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    auto* s = proc.getSession();
    if (s == nullptr || s->isBusy()) return false;

    for (const auto& path : files)
        if (isSupportedAudioFile (juce::File (path)))
            return true;
    return false;
}

void DcmEditor::fileDragEnter (const juce::StringArray& files, int, int)
{
    if (isInterestedInFileDrag (files) && ! dropHighlight)
    {
        dropHighlight = true;
        repaint();
    }
}

void DcmEditor::fileDragExit (const juce::StringArray&)
{
    if (dropHighlight)
    {
        dropHighlight = false;
        repaint();
    }
}

void DcmEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dropHighlight = false;
    repaint();

    for (const auto& path : files)
    {
        const juce::File file (path);
        if (isSupportedAudioFile (file))
        {
            importFromFile (file);
            return;
        }
    }
}

void DcmEditor::chooseExportFile()
{
    auto* s = proc.getSession();
    if (s == nullptr || s->isBusy()) return;
    const auto info = s->getInfo();
    if (! info.hasMastered)
    {
        showMessage ("Press MASTER MY TRACK first: there is no mastered audio to export.");
        return;
    }

    const auto fmt = exportFormatFromIndex (formatBox.getSelectedId() - 1);
    const auto ext = getExportExtension (fmt);
    const juce::File original (info.filePath);
    const juce::File suggested = original.existsAsFile()
        ? makeSafeMasteredFile (original, fmt)
        : juce::File::getSpecialLocation (juce::File::userMusicDirectory)
              .getChildFile (original.getFileNameWithoutExtension() + "_MASTERED." + ext);

    exportChooser = std::make_unique<juce::FileChooser> (
        "Export mastered audio as " + getExportFormatName (fmt), suggested, "*." + ext);
    exportChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                    | juce::FileBrowserComponent::canSelectFiles
                                    | juce::FileBrowserComponent::warnAboutOverwriting,
        [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file == juce::File()) return;
            startExportTo (file);
        });
}

void DcmEditor::startExportTo (const juce::File& target)
{
    auto* s = proc.getSession();
    if (s == nullptr) return;

    const auto fmt = exportFormatFromIndex (formatBox.getSelectedId() - 1);
    const double rate = rateBox.getSelectedId() > 0 ? (double) rateBox.getSelectedId() : 48000.0;

    juce::String err;
    if (s->startExport (target, fmt, rate, err))
        showMessage ("Exporting...");
    else
        showMessage ("Export failed: " + err);
}

void DcmEditor::updateStandalone()
{
    auto* s = proc.getSession();
    if (s == nullptr || wsWave == nullptr) return;

    const auto info = s->getInfo();
    const bool busy = s->isBusy();

    if (busy != cancelBtn.isVisible())
    {
        cancelBtn.setVisible (busy);
        resized();
    }

    importButton.setEnabled (! busy);
    openButton.setEnabled (! busy);
    exportBtn.setEnabled (! busy && info.hasMastered);
    masterButton.setEnabled (! busy);
    masterButton.setButtonText (s->isMastering() ? "MASTERING..."
                              : (info.hasMastered ? "RE-MASTER MY TRACK" : "MASTER MY TRACK"));
    playBtn.setButtonText (s->isPlaying() ? "PAUSE" : "PLAY");
    wsModeBox.setEnabled (! busy);
    formatBox.setEnabled (! busy);
    rateBox.setEnabled (! busy);
    originalBtn.setEnabled (info.hasAudio);
    loudnessBtn.setEnabled (info.hasMastered);

    const double pos = s->getPositionSeconds();
    const double dur = info.durationSec;
    if (! positionSlider.isMouseButtonDown() && dur > 0.0)
        positionSlider.setValue (juce::jlimit (0.0, 1.0, pos / dur), juce::dontSendNotification);

    auto fmtTime = [] (double sec)
    {
        const int t = juce::jmax (0, (int) std::floor (sec));
        return juce::String (t / 60) + ":" + juce::String (t % 60).paddedLeft ('0', 2);
    };
    timeLabel.setText (fmtTime (pos) + " / " + fmtTime (dur), juce::dontSendNotification);

    if (info.hasAudio)
    {
        auto formatName = info.formatName.upToFirstOccurrenceOf (" ", false, false).toUpperCase();
        if (formatName.containsIgnoreCase ("OGG"))
            formatName = "OGG";
        if (formatName.isEmpty())
            formatName = juce::File (info.filePath).getFileExtension().trimCharactersAtStart (".").toUpperCase();

        const juce::String channels = info.numChannels == 1 ? "mono"
                                   : info.numChannels == 2 ? "stereo"
                                   : juce::String (info.numChannels) + " ch";

        juce::String t;
        t << info.fileName << "  |  " << fmtTime (info.durationSec) << "  |  " << formatName
          << "  |  " << juce::String (info.sampleRate / 1000.0, 1) << " kHz  |  "
          << (info.bitDepth > 0 ? juce::String (info.bitDepth) + "-bit" : juce::String ("bit depth n/a"))
          << "  |  " << channels
          << "  |  Peak " << juce::String (info.original.peakDb, 1) << " dB"
          << "  |  " << juce::String (info.original.lufs, 1) << " LUFS";
        infoLabel.setText (t, juce::dontSendNotification);
    }
    else
    {
        infoLabel.setText ("No audio loaded  |  press IMPORT AUDIO / OPEN FILE or drop a WAV, MP3, FLAC, AIFF, OGG file here",
                           juce::dontSendNotification);
    }

    if (info.hasMastered)
    {
        juce::String ab;
        ab << "BEFORE " << juce::String (info.original.lufs, 1) << " LUFS (TP "
           << juce::String (info.original.truePeakDb, 1) << " dBTP)   |   AFTER "
           << juce::String (info.mastered.lufs, 1) << " LUFS (TP "
           << juce::String (info.mastered.truePeakDb, 1) << " dBTP)";
        if (s->isLoudnessMatchEnabled())
            ab << "   |   MATCH: BEFORE " << juce::String (info.origMatchGainDb, 1)
               << " dB, AFTER " << juce::String (info.masterMatchGainDb, 1) << " dB";
        abLabel.setText (ab, juce::dontSendNotification);
        genreLabel.setText (info.detectedGenre + "  "
                                + juce::String ((int) std::round (info.genreConfidence * 100.0f)) + "%",
                            juce::dontSendNotification);
    }
    else
    {
        abLabel.setText (info.hasAudio && info.detectedGenre.isNotEmpty()
                             ? juce::String ("Detected: ") + info.detectedGenre
                             : juce::String ("Loudness-matched A/B comparison is enabled once the track is mastered"),
                         juce::dontSendNotification);
        genreLabel.setText (juce::String ("DCM WORKSTATION  |  ")
                                + (proc.getWorkstationMode() == QualityMode::Pro ? "PRO" : "LITE"),
                            juce::dontSendNotification);
    }

    if (loudnessBtn.getToggleState() != s->isLoudnessMatchEnabled())
        loudnessBtn.setToggleState (s->isLoudnessMatchEnabled(), juce::dontSendNotification);
    updateMonitorButtons();

    jobProgress = (double) s->getProgress();
    progressBar.repaint();
    wsWave->refresh();

    const double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    if (now < localMessageUntil)
        statusLabel.setText (localMessage, juce::dontSendNotification);
    else
        statusLabel.setText (s->getStatus(), juce::dontSendNotification);
}

} // namespace dcm
