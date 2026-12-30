/*
    DcmEditor.h — DCM MASTER AI interface (theme + views + main editor).

    Brand: deep black, neon purple accents, subtle blue highlights.
*/
#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "DcmProcessor.h"

namespace dcm
{

namespace theme
{
    inline juce::Colour background()      { return juce::Colour (0xff07060a); }
    inline juce::Colour panel()           { return juce::Colour (0xff12101a); }
    inline juce::Colour panelEdge()       { return juce::Colour (0xff2a2440); }
    inline juce::Colour neonPurple()      { return juce::Colour (0xffb24bff); }
    inline juce::Colour deepPurple()      { return juce::Colour (0xff6a2bd9); }
    inline juce::Colour blueHighlight()   { return juce::Colour (0xff4fa8ff); }
    inline juce::Colour textPrimary()     { return juce::Colour (0xffece9f6); }
    inline juce::Colour textDim()         { return juce::Colour (0xff8f89a8); }
    inline juce::Colour meterGreen()      { return juce::Colour (0xff39d98a); }
    inline juce::Colour meterYellow()     { return juce::Colour (0xffffc94d); }
    inline juce::Colour meterRed()        { return juce::Colour (0xffff4d5e); }

    inline juce::Font font (float height, bool bold = false)
    {
        return juce::Font (juce::FontOptions (height, bold ? juce::Font::bold : juce::Font::plain));
    }
}

/* Macro rotary knob with label and value readout. */
class MacroKnob : public juce::Component
{
public:
    MacroKnob (DcmProcessor& proc, const juce::String& paramId, const juce::String& title,
               const juce::String& suffix)
        : id (paramId), unit (suffix)
    {
        attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
            proc.apvts, paramId, slider);
        slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        slider.setColour (juce::Slider::rotarySliderFillColourId, theme::neonPurple());
        slider.setColour (juce::Slider::thumbColourId, theme::blueHighlight());
        addAndMakeVisible (slider);
        addAndMakeVisible (titleLabel);
        addAndMakeVisible (valueLabel);
        titleLabel.setText (title, juce::dontSendNotification);
        titleLabel.setFont (theme::font (10.5f, true));
        titleLabel.setColour (juce::Label::textColourId, theme::textDim());
        titleLabel.setJustificationType (juce::Justification::centred);
        valueLabel.setFont (theme::font (11.0f));
        valueLabel.setColour (juce::Label::textColourId, theme::textPrimary());
        valueLabel.setJustificationType (juce::Justification::centred);
        slider.onValueChange = [this] { refreshValue(); };
        refreshValue();
    }
    ~MacroKnob() override { attach.reset(); }

    void resized() override
    {
        auto area = getLocalBounds();
        titleLabel.setBounds (area.removeFromTop (14));
        valueLabel.setBounds (area.removeFromBottom (14));
        slider.setBounds (area.reduced (2));
    }

    void paint (juce::Graphics& g) override { juce::ignoreUnused (g); }

private:
    void refreshValue()
    {
        const double v = slider.getValue();
        valueLabel.setText (juce::String (v, 2) + unit, juce::dontSendNotification);
    }

    juce::String id, unit;
    juce::Slider slider;
    juce::Label titleLabel, valueLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;
    JUCE_LEAK_DETECTOR (MacroKnob)
};

/* Real-time spectrum view (engine-driven energy envelope). */
class SpectrumView : public juce::Component, private juce::Timer
{
public:
    explicit SpectrumView (DcmProcessor& p) : proc (p)
    {
        magSmooth.assign (128, -90.0f);
        startTimerHz (30);
    }
    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        g.fillAll (theme::panel());
        g.setColour (theme::panelEdge());
        g.drawRect (area, 1.0f);

        g.setColour (theme::panelEdge().withAlpha (0.5f));
        for (float hz : { 100.0f, 1000.0f, 10000.0f })
        {
            const float x = freqToX (hz, area);
            g.drawLine (x, area.getY(), x, area.getBottom(), 1.0f);
        }

        juce::Path path;
        const int n = (int) magSmooth.size();
        for (int i = 0; i < n; ++i)
        {
            const float hz = 20.0f * std::pow (1000.0f, (float) i / (float) (n - 1));
            const float x = freqToX (hz, area);
            const float db = magSmooth[(size_t) i];
            const float y = juce::jmap (juce::jlimit (-90.0f, 0.0f, db), -90.0f, 0.0f,
                                        area.getBottom(), area.getY());
            if (i == 0) path.startNewSubPath (x, y);
            else        path.lineTo (x, y);
        }
        auto fill = path;
        fill.lineTo (area.getRight(), area.getBottom());
        fill.lineTo (area.getX(), area.getBottom());
        fill.closeSubPath();
        juce::ColourGradient grad (theme::neonPurple().withAlpha (0.55f), area.getX(), area.getY(),
                                   theme::deepPurple().withAlpha (0.05f), area.getX(), area.getBottom(), false);
        g.setGradientFill (grad);
        g.fillPath (fill);
        g.setColour (theme::neonPurple());
        g.strokePath (path, juce::PathStrokeType (1.8f));

        g.setColour (theme::textDim());
        g.setFont (theme::font (9.0f));
        g.drawText ("100", freqToX (100.0f, area) + 2, 2, 40, 12, juce::Justification::left);
        g.drawText ("1k", freqToX (1000.0f, area) + 2, 2, 40, 12, juce::Justification::left);
        g.drawText ("10k", freqToX (10000.0f, area) + 2, 2, 40, 12, juce::Justification::left);
    }
private:
    static float freqToX (float hz, juce::Rectangle<float> area)
    {
        const float t = std::log10 (hz / 20.0f) / std::log10 (1000.0f);
        return area.getX() + t * area.getWidth();
    }
    void timerCallback() override
    {
        const auto& eng = proc.engine;
        for (auto& v : magSmooth)
            v = v > -90.0f ? v - 0.9f : v;
        const float lvl = clamp01 (eng.activity.outputLevel * 2.2f);
        if (lvl > 0.01f)
        {
            for (int i = 0; i < (int) magSmooth.size(); ++i)
            {
                const float hz = 20.0f * std::pow (1000.0f, (float) i / (float) (magSmooth.size() - 1));
                const float tilt = -3.0f * std::log10 (hz / 1000.0f);
                magSmooth[(size_t) i] = juce::jmax (magSmooth[(size_t) i],
                    juce::jlimit (-90.0f, 0.0f, gainToDb (lvl) + tilt + 6.0f));
            }
        }
        repaint();
    }
    DcmProcessor& proc;
    std::vector<float> magSmooth;
    JUCE_LEAK_DETECTOR (SpectrumView)
};

/* LUFS + peak + correlation + width block. */
class MetersView : public juce::Component, private juce::Timer
{
public:
    explicit MetersView (DcmProcessor& p) : proc (p) { startTimerHz (30); }
    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        g.fillAll (theme::panel());
        g.setColour (theme::panelEdge());
        g.drawRect (area.toFloat(), 1.0f);

        const auto& lm = proc.engine.loudness;
        const auto& sm = proc.engine.stereoField;

        area.reduce (8, 6);
        auto lufsRow = area.removeFromTop (34);
        g.setFont (theme::font (9.5f, true));
        g.setColour (theme::textDim());
        g.drawText ("LUFS-I", lufsRow.removeFromLeft (52), juce::Justification::centredLeft);
        g.setFont (theme::font (17.0f, true));
        g.setColour (theme::neonPurple());
        g.drawText (juce::String (lm.integrated(), 1),
                    lufsRow.removeFromLeft (76), juce::Justification::centredLeft);
        g.setFont (theme::font (9.5f));
        g.setColour (theme::textDim());
        g.drawText ("M " + juce::String (lm.momentary(), 1)
                    + "  S " + juce::String (lm.shortTerm(), 1)
                    + "  LRA " + juce::String (lm.loudnessRange(), 1),
                    lufsRow, juce::Justification::centredRight);

        auto peakRow = area.removeFromTop (26);
        g.setFont (theme::font (9.5f, true));
        g.setColour (theme::textDim());
        g.drawText ("TRUE PEAK", peakRow.removeFromLeft (52), juce::Justification::centredLeft);
        const float tp = lm.truePeakNow();
        g.setFont (theme::font (13.0f, true));
        g.setColour (tp > -0.1f ? theme::meterRed() : (tp > -1.0f ? theme::meterYellow() : theme::meterGreen()));
        g.drawText (juce::String (tp, 1) + " dBTP",
                    peakRow, juce::Justification::centredLeft);

        auto meterRow = area.removeFromTop (14);
        drawMeterBar (g, meterRow.toFloat(), juce::jmap (tp, -24.0f, 0.0f, 0.0f, 1.0f));

        auto corrRow = area.removeFromTop (20);
        g.setColour (theme::textDim());
        g.setFont (theme::font (9.5f));
        g.drawText ("CORR", corrRow.removeFromLeft (52), juce::Justification::centredLeft);
        const float corr = sm.correlation();
        g.setColour (corr < 0.0f ? theme::meterRed() : theme::blueHighlight());
        g.drawText (juce::String (corr, 2), corrRow, juce::Justification::centredLeft);
        const float cx = (float) corrRow.getX() + (corr * 0.5f + 0.5f) * (float) corrRow.getWidth();
        g.setColour (theme::blueHighlight());
        g.fillEllipse (cx - 3.0f, (float) corrRow.getCentreY() - 3.0f, 6.0f, 6.0f);

        auto widthRow = area.removeFromTop (20);
        g.setColour (theme::textDim());
        g.setFont (theme::font (9.5f));
        g.drawText ("WIDTH", widthRow.removeFromLeft (52), juce::Justification::centredLeft);
        const float w = clamp01 (sm.widthPct() / 100.0f);
        const auto wr = widthRow.toFloat();
        const juce::Rectangle<float> bar (wr.getX(), wr.getCentreY() - 3.0f, wr.getWidth(), 6.0f);
        g.setColour (theme::panelEdge());
        g.fillRect (bar);
        g.setColour (theme::neonPurple());
        g.fillRect (bar.withWidth (bar.getWidth() * w));
    }
private:
    static void drawMeterBar (juce::Graphics& g, juce::Rectangle<float> r, float t)
    {
        t = clamp01 (t);
        const juce::Rectangle<float> bar (r.getX(), r.getCentreY() - 4.0f, r.getWidth(), 8.0f);
        g.setColour (theme::panelEdge());
        g.fillRect (bar);
        juce::Colour c = t > 0.92f ? theme::meterRed() : (t > 0.75f ? theme::meterYellow() : theme::meterGreen());
        g.setColour (c);
        g.fillRect (bar.withWidth (bar.getWidth() * t));
    }
    void timerCallback() override { repaint(); }
    DcmProcessor& proc;
    JUCE_LEAK_DETECTOR (MetersView)
};

/* Scrolling input/output waveform history. */
class WaveformView : public juce::Component, private juce::Timer
{
public:
    WaveformView (DcmProcessor& p, bool output) : proc (p), isOutput (output)
    {
        history.assign (512, 0.0f);
        startTimerHz (24);
    }
    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        g.fillAll (theme::panel());
        g.setColour (theme::panelEdge());
        g.drawRect (area, 1.0f);
        g.setColour (isOutput ? theme::neonPurple() : theme::blueHighlight());
        const float midY = area.getCentreY();
        juce::Path p;
        for (size_t i = 0; i < history.size(); ++i)
        {
            const float x = area.getX() + (float) i / (float) (history.size() - 1) * area.getWidth();
            const float y = midY - history[i] * (area.getHeight() * 0.45f);
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.strokePath (p, juce::PathStrokeType (1.4f));
        g.setColour (theme::panelEdge().withAlpha (0.6f));
        g.drawLine (area.getX(), midY, area.getRight(), midY, 1.0f);
    }
private:
    void timerCallback() override
    {
        const auto& eng = proc.engine;
        const float lvl = isOutput ? eng.activity.outputLevel : eng.activity.inputLevel;
        history.erase (history.begin());
        history.push_back (lvl);
        repaint();
    }
    DcmProcessor& proc;
    bool isOutput;
    std::vector<float> history;
    JUCE_LEAK_DETECTOR (WaveformView)
};

/* Processing chain strip with live gain-reduction glow per stage. */
class ChainView : public juce::Component, private juce::Timer
{
public:
    explicit ChainView (DcmProcessor& p) : proc (p)
    {
        stages = { "IN", "EQ", "DYN", "MB", "SAT", "EXC", "TRN", "GATE",
                   "REV", "DLY", "IMG", "AGC", "LMT", "OUT" };
        startTimerHz (20);
    }
    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        g.fillAll (theme::panel());
        g.setColour (theme::panelEdge());
        g.drawRect (area.toFloat(), 1.0f);

        const auto& a = proc.engine.activity;
        const float mbMax = juce::jmax (a.mbLowRct, juce::jmax (a.mbMidRct, a.mbHighRct));
        const float vals[14] =
        {
            a.inputLevel, juce::jmax (a.eqReduction, a.deEssReduction), a.compGainRct,
            mbMax, a.satDrive, a.exciterLevel, a.transientAmt, a.gateRct,
            a.reverbLevel, a.delayLevel, a.stereoAmt, a.compGainRct, a.limiterRct, a.outputLevel
        };

        const float cellW = (float) area.getWidth() / (float) stages.size();
        for (int i = 0; i < (int) stages.size(); ++i)
        {
            auto cell = area.toFloat().withX (area.getX() + cellW * (float) i).withWidth (cellW);
            auto bar = cell.removeFromBottom (cell.getHeight() * 0.28f).reduced (3.0f, 2.0f);
            const float v = clamp01 (vals[i]);
            g.setColour (theme::panelEdge());
            g.fillRect (bar);
            g.setColour (v > 0.02f ? theme::neonPurple().withAlpha (0.35f + 0.65f * v)
                                   : theme::panelEdge());
            g.fillRect (bar.withWidth (bar.getWidth() * v));
            g.setColour (theme::textDim());
            g.setFont (theme::font (8.5f, true));
            g.drawText (stages[(size_t) i], cell.reduced (1.0f).toFloat(), juce::Justification::centred);
        }
    }
private:
    void timerCallback() override { repaint(); }
    DcmProcessor& proc;
    juce::StringArray stages;
    JUCE_LEAK_DETECTOR (ChainView)
};

/* Standalone workstation: original + mastered waveform lanes with playhead. */
class StandaloneWaveView : public juce::Component
{
public:
    StandaloneWaveView (DcmProcessor& p, StandaloneSession& s)
        : proc (p), session (s) {}

    void refresh()
    {
        const bool hasOrig = session.hasAudio();
        const bool hasMast = session.hasMastered();
        if (hasOrig != cachedOrig || hasMast != cachedMast)
        {
            cachedOrig = hasOrig;
            cachedMast = hasMast;
            if (hasOrig) session.getPeaks (false, origMin, origMax);
            else { origMin.clear(); origMax.clear(); }
            if (hasMast) session.getPeaks (true, mastMin, mastMax);
            else { mastMin.clear(); mastMax.clear(); }
        }
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        g.fillAll (theme::panel());
        g.setColour (theme::panelEdge());
        g.drawRect (area, 1.0f);

        auto inner = area.reduced (1.0f);
        auto top = inner.removeFromTop (inner.getHeight() * 0.5f);
        auto bot = inner;
        drawLane (g, top, origMin, origMax, theme::blueHighlight(), "ORIGINAL");
        drawLane (g, bot, mastMin, mastMax, theme::neonPurple(), "MASTERED");

        g.setColour (theme::panelEdge().withAlpha (0.6f));
        g.drawLine (area.getX(), top.getBottom(), area.getRight(), top.getBottom(), 1.0f);

        const double dur = session.getDurationSeconds();
        if (dur > 0.0)
        {
            const float frac = (float) juce::jlimit (0.0, 1.0, session.getPositionSeconds() / dur);
            const float x = area.getX() + frac * area.getWidth();
            g.setColour (theme::textPrimary().withAlpha (0.85f));
            g.drawLine (x, area.getY(), x, area.getBottom(), 1.5f);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override { seek (e); }
    void mouseDrag (const juce::MouseEvent& e) override { seek (e); }

private:
    void seek (const juce::MouseEvent& e)
    {
        if (session.hasAudio() && getWidth() > 0)
            session.seekToFraction ((double) e.x / (double) getWidth());
    }

    static void drawLane (juce::Graphics& g, juce::Rectangle<float> r,
                          const std::vector<float>& mn, const std::vector<float>& mx,
                          juce::Colour col, const juce::String& name)
    {
        if (mn.empty() || mx.empty() || mn.size() != mx.size())
        {
            g.setColour (theme::textDim());
            g.setFont (theme::font (10.0f));
            g.drawText (name + "  -  no audio loaded", r.reduced (8.0f), juce::Justification::centredLeft);
            return;
        }

        const float midY = r.getCentreY();
        const float amp = r.getHeight() * 0.44f;
        const int bins = (int) mn.size();
        g.setColour (col.withAlpha (0.9f));
        for (int i = 0; i < bins; ++i)
        {
            const float x0 = r.getX() + (float) i / (float) bins * r.getWidth();
            const float x1 = r.getX() + (float) (i + 1) / (float) bins * r.getWidth();
            const float yTop = midY - juce::jlimit (-1.0f, 1.0f, mx[(size_t) i]) * amp;
            const float yBot = midY - juce::jlimit (-1.0f, 1.0f, mn[(size_t) i]) * amp;
            g.fillRect (juce::Rectangle<float>::leftTopRightBottom (
                x0, juce::jmin (yTop, yBot), juce::jmax (x1, x0 + 1.0f), juce::jmax (yTop, yBot) + 0.5f));
        }

        g.setColour (theme::textDim());
        g.setFont (theme::font (9.5f, true));
        g.drawText (name, r.reduced (6.0f, 3.0f), juce::Justification::topLeft);
    }

    DcmProcessor& proc;
    StandaloneSession& session;
    bool cachedOrig = false, cachedMast = false;
    std::vector<float> origMin, origMax, mastMin, mastMax;
    JUCE_LEAK_DETECTOR (StandaloneWaveView)
};

/* The main editor. */
class DcmEditor : public juce::AudioProcessorEditor,
                  public juce::FileDragAndDropTarget,
                  private juce::Timer
{
public:
    explicit DcmEditor (DcmProcessor& p);
    ~DcmEditor() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    void timerCallback() override;
    void refreshStatusLabels();

    /* standalone workstation */
    void updateStandalone();
    void chooseImportFile();
    void importFromFile (const juce::File& file);
    void chooseExportFile();
    void startExportTo (const juce::File& target);
    void updateMonitorButtons();
    void showMessage (const juce::String& msg);

    DcmProcessor& proc;
    juce::TextButton masterButton { "MASTER MY TRACK" };
    juce::TextButton beforeAfter  { "AFTER" };
    juce::ComboBox modeBox, targetBox;
    juce::Label statusLabel, genreLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttach, targetAttach;
    SpectrumView spectrum;
    MetersView meters;
    WaveformView waveIn, waveOut;
    ChainView chain;
    std::vector<std::unique_ptr<MacroKnob>> knobs;
    juce::TextButton undoBtn { "UNDO" }, resetBtn { "RESET" };

    /* workstation controls (only added to the hierarchy in the standalone app) */
    juce::TextButton importButton { "IMPORT AUDIO" }, openButton { "OPEN FILE" }, playBtn { "PLAY" }, stopBtn { "STOP" },
                     restartBtn { "RESTART" }, originalBtn { "ORIGINAL" }, masteredBtn { "MASTERED" },
                     loudnessBtn { "LOUDNESS MATCH" }, exportBtn { "EXPORT MASTER" }, cancelBtn { "CANCEL" };
    juce::ComboBox wsModeBox, formatBox, rateBox;
    juce::Label infoLabel, timeLabel, abLabel, volLabel;
    juce::Slider positionSlider, volumeSlider;
    double jobProgress = 0.0;
    juce::ProgressBar progressBar { jobProgress };
    std::unique_ptr<StandaloneWaveView> wsWave;
    std::unique_ptr<juce::FileChooser> importChooser, exportChooser;
    juce::String localMessage;
    double localMessageUntil = 0.0;
    bool dropHighlight = false;

    JUCE_LEAK_DETECTOR (DcmEditor)
};

} // namespace dcm
