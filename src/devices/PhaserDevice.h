// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceBase.h"
#include "PhaserEngine.h"

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere Phaser: slow, deep sweeps of moving notches, either a comb from a short delay
    (Flange) or a few broad notches from a chain of all-pass filters (Phase), and Hold to stop
    the sweep and play the notches by hand. PhaserEngine makes the sound; this is its
    parameters and its panel.

    Older projects open with it in place of the engine's old built-in phaser ("phaser") (OldEffects.h does it): that
    was four all-pass stages (Phase mode, Stages 4) swept from 100 Hz up `depth` octaves and
    back at `rate` Hz (Range and Rate; Manual centres the sweep, so it goes where 100 Hz sits
    `depth`/2 octaves below the centre), with `feedback` fed round the stages (Colour) and the
    sound and the stages added at full level (Mix 50 and Output +3 dB).
*/
class PhaserDevice : public ElsewhereDevice
{
public:
    static constexpr const char* xmlTypeName = "elsewherePhaser";

    static juce::StringArray modeNames()    { return { "Flange", "Phase" }; }
    static juce::StringArray stageNames()   { return { "4", "6", "8", "12" }; }
    static int stagesFor (int index)        { static const int s[] = { 4, 6, 8, 12 }; return s[juce::jlimit (0, 3, index)]; }

    PhaserDevice (te::PluginCreationInfo info) : ElsewhereDevice (info)
    {
        const PhaserEngine::Params d;
        mode    = addParameter ("mode", "Mode", (float) d.mode, stepped (0, PhaserEngine::numModes - 1),
                                [] (float v) { return modeNames()[juce::jlimit (0, 1, juce::roundToInt (v))]; });
        hold    = addParameter ("hold", "Hold", 0.0f, stepped (0, 1), onOffText);
        rate    = addParameter ("rate", "Rate", d.rate, skewed (0.02f, 10.0f, 0.5f),
                                [] (float v) { return v < 1.0f ? juce::String (1.0f / v, v < 0.1f ? 0 : 1) + " s" : juce::String (v, 1) + " Hz"; });
        range   = addParameter ("range", "Range", d.range, { 0.0f, 8.0f },
                                [] (float v) { return juce::String (v, 1) + " oct"; });
        manual  = addParameter ("manual", "Manual", d.manual, { 0.0f, 100.0f }, percentText);
        colour  = addParameter ("colour", "Colour", d.colour, { -100.0f, 100.0f }, percentText);
        stages  = addParameter ("stages", "Stages", 1.0f, stepped (0, 3),
                                [] (float v) { return stageNames()[juce::jlimit (0, 3, juce::roundToInt (v))]; });
        stereo  = addParameter ("stereo", "Stereo", d.stereo, { 0.0f, 100.0f }, percentText);
        mix     = addParameter ("mix", "Mix", d.mix, { 0.0f, 100.0f }, percentText);
        output  = addParameter ("output", "Output", d.output, { -12.0f, 12.0f },
                                [] (float v) { return (v > 0.05f ? "+" : "") + juce::String (v, 1) + " dB"; });
    }

    juce::String getName() const override              { return "Elsewhere Phaser"; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return "Elsewhere Phaser"; }
    int getDeviceViewWidth() const override            { return 640; }
    std::unique_ptr<juce::Component> createDeviceView() override;

    bool noTail() override                              { return false; }
    double getTailLength() const override               { return 0.5; }

    /** The controls as the engine takes them. */
    PhaserEngine::Params getParams() const
    {
        PhaserEngine::Params p;
        p.mode = juce::roundToInt (mode.get());
        p.hold = hold.get() > 0.5f;
        p.rate = rate; p.range = range; p.manual = manual; p.colour = colour;
        p.stages = stagesFor (juce::roundToInt (stages.get()));
        p.stereo = stereo; p.mix = mix; p.output = output;
        return p;
    }

    bool playsOnEngine() const override                     { return false; }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        const juce::SpinLock::ScopedLockType dspGuard (dspLock);
        engine.prepare (info.sampleRate);
        uiRate = info.sampleRate;
    }

    void reset() override
    {
        const juce::SpinLock::ScopedLockType dspGuard (dspLock);
        engine.reset();
    }

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        const juce::SpinLock::ScopedTryLockType dspGuard (dspLock);
        if (! dspGuard.isLocked() || fc.destBuffer == nullptr)
            return;

        juce::ScopedNoDenormals noDenormals;
        auto& buf = *fc.destBuffer;
        const int numCh = juce::jmin (2, buf.getNumChannels());
        if (numCh == 0) return;

        engine.process (buf.getWritePointer (0, fc.bufferStartSample),
                        numCh > 1 ? buf.getWritePointer (1, fc.bufferStartSample) : nullptr,
                        fc.bufferNumSamples, getParams());
        uiPosition[0] = engine.getPosition (0);
        uiPosition[1] = engine.getPosition (1);
    }

    /** Where each side's notches are now (as a fraction of Manual's travel), for the panel. */
    float getUiPosition (int channel) const     { return uiPosition[(size_t) (channel & 1)].load(); }
    double getUiSampleRate() const              { return uiRate.load(); }

    Param mode, hold, rate, range, manual, colour, stages, stereo, mix, output;

private:
    PhaserEngine engine;
    std::array<std::atomic<float>, 2> uiPosition { 0.45f, 0.45f };
    std::atomic<double> uiRate { 48000.0 };
};

//==============================================================================
/** What the Phaser does to each frequency right now: the notches, moving as they sweep, with
    the span of the sweep shaded behind them. Drag across it to move Manual. */
class PhaserScreen : public juce::Component, private juce::Timer
{
public:
    PhaserScreen (PhaserDevice& d) : dev (d)    { startTimerHz (30); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::display);
        g.fillRoundedRectangle (r, 4.0f);

        const auto p = dev.getParams();
        const double fs = dev.getUiSampleRate();
        const auto plot = r.reduced (6.0f, 18.0f).withTrimmedBottom (-6.0f);
        auto toX = [&] (double hz) { return plot.getX() + plot.getWidth() * (float) (std::log (hz / 20.0) / std::log (1000.0)); };
        auto toY = [&] (double db) { return juce::jmap ((float) juce::jlimit (-30.0, 12.0, db), -30.0f, 12.0f, plot.getBottom(), plot.getY()); };

        g.setColour (Colours::gridLine);
        for (double hz : { 100.0, 1000.0, 10000.0 })
            g.drawVerticalLine ((int) toX (hz), plot.getY(), plot.getBottom());
        g.drawHorizontalLine ((int) toY (0.0), plot.getX(), plot.getRight());

        // The span the sweep covers
        const float octaves = p.mode == PhaserEngine::flange ? (float) PhaserEngine::flangeOctaves : (float) PhaserEngine::phaseOctaves;
        const float centre = p.manual * 0.01f, half = p.hold ? 0.0f : p.range * 0.5f / octaves;
        const auto lo = PhaserEngine::positionToHz (p.mode, centre - half), hi = PhaserEngine::positionToHz (p.mode, centre + half);
        g.setColour (Colours::clips[5].withAlpha (0.12f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (toX (juce::jmax (20.0, lo)), plot.getY(), toX (juce::jmin (20000.0, hi)), plot.getBottom()));
        g.setColour (Colours::clips[5].withAlpha (0.6f));
        g.drawVerticalLine ((int) toX (PhaserEngine::positionToHz (p.mode, centre)), plot.getY(), plot.getBottom());

        // The curve, for each side
        for (int ch = 1; ch >= 0; --ch)
        {
            juce::Path path;
            const double pos = dev.getUiPosition (ch);
            for (int i = 0; i <= 200; ++i)
            {
                const double hz = 20.0 * std::pow (1000.0, i / 200.0);
                const double db = 20.0 * std::log10 (juce::jmax (1.0e-6, PhaserEngine::magnitude (p, pos, hz, fs)));
                const float x = toX (hz), y = toY (db);
                if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
            }
            g.setColour (ch == 0 ? Colours::accent : Colours::clips[5].withAlpha (0.7f));
            g.strokePath (path, juce::PathStrokeType (ch == 0 ? 2.0f : 1.2f));
        }

        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        auto title = PhaserDevice::modeNames()[p.mode] + juce::String::fromUTF8 (" \xc2\xb7 ")
                   + (p.hold ? juce::String ("held at ") + hzLabel (PhaserEngine::positionToHz (p.mode, centre))
                             : juce::String (p.rate < 1.0f ? juce::String (1.0f / p.rate, 1) + " s sweep" : juce::String (p.rate, 1) + " Hz sweep"));
        g.drawText (title, getLocalBounds().reduced (10, 4).removeFromTop (14), juce::Justification::centredLeft);

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (9.0f));
        for (auto [hz, text] : { std::pair<double, const char*> { 100.0, "100" }, { 1000.0, "1k" }, { 10000.0, "10k" } })
            g.drawText (text, juce::Rectangle<float> (toX (hz) + 2.0f, r.getBottom() - 12.0f, 30.0f, 10.0f), juce::Justification::centredLeft);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dev.manual.param().parameterChangeGestureBegin();
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto plot = getLocalBounds().toFloat().reduced (6.0f, 18.0f);
        const double hz = 20.0 * std::pow (1000.0, juce::jlimit (0.0, 1.0, (double) (e.position.x - plot.getX()) / plot.getWidth()));
        const int m = juce::roundToInt (dev.mode.get());
        const double lowHz = m == PhaserEngine::flange ? PhaserEngine::flangeLowHz : PhaserEngine::phaseLowHz;
        const double octaves = m == PhaserEngine::flange ? PhaserEngine::flangeOctaves : PhaserEngine::phaseOctaves;
        const float manual = (float) juce::jlimit (0.0, 100.0, 100.0 * std::log2 (hz / lowHz) / octaves);
        dev.manual.param().setParameter (manual, juce::sendNotification);
    }

    void mouseUp (const juce::MouseEvent&) override     { dev.manual.param().parameterChangeGestureEnd(); }

private:
    PhaserDevice& dev;
    void timerCallback() override   { repaint(); }

    static juce::String hzLabel (double hz)     { return hz >= 1000.0 ? juce::String (hz / 1000.0, 1) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz"; }
};

class PhaserView : public juce::Component
{
public:
    PhaserView (PhaserDevice& d)
        : dev (d), screen (d),
          modeChoice (d.mode.param(), PhaserDevice::modeNames(), Colours::clips[5]),
          stagesChoice (d.stages.param(), PhaserDevice::stageNames(), Colours::clips[5]),
          holdToggle (d.hold.param(), "Hold", Colours::solo),
          rate (d.rate.param()), range (d.range.param()), manual (d.manual.param(), {}, Colours::solo),
          colour (d.colour.param(), {}, Colours::clips[5]), stereo (d.stereo.param(), {}, Colours::clips[3]),
          mix (d.mix.param()), output (d.output.param())
    {
        addAndMakeVisible (screen);
        for (juce::Component* c : { (juce::Component*) &modeChoice, (juce::Component*) &stagesChoice, (juce::Component*) &holdToggle })
            addAndMakeVisible (c);
        for (auto* k : { &rate, &range, &manual, &colour, &stereo, &mix, &output })
            addAndMakeVisible (k);
        modeChoice.setTitle ("Mode");
        stagesChoice.setTitle ("Stages");
        holdToggle.setTitle ("Hold");
        stagesTimer.startTimerHz (5);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
        g.drawText ("STAGES", stagesLabel, juce::Justification::centredRight);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        screen.setBounds (r.removeFromLeft (260));
        r.removeFromLeft (10);

        auto top = r.removeFromTop (22);
        modeChoice.setBounds (top.removeFromLeft (130));
        top.removeFromLeft (8);
        holdToggle.setBounds (top.removeFromLeft (54));
        stagesChoice.setBounds (top.removeFromRight (120));
        stagesLabel = top.removeFromRight (50).withTrimmedRight (6);
        r.removeFromTop (6);

        auto upper = r.removeFromTop (r.getHeight() / 2);
        const int w = r.getWidth() / 4;
        for (auto* k : { &rate, &range, &manual, &colour }) k->setBounds (upper.removeFromLeft (w));
        for (auto* k : { &stereo, &mix, &output }) k->setBounds (r.removeFromLeft (w));
    }

private:
    PhaserDevice& dev;
    PhaserScreen screen;
    DeviceUI::Choice modeChoice, stagesChoice;
    DeviceUI::Toggle holdToggle;
    DeviceUI::Knob rate, range, manual, colour, stereo, mix, output;
    juce::Rectangle<int> stagesLabel;

    // (Stages only matters in Phase mode)
    te::LambdaTimer stagesTimer { [this]
    {
        const bool phase = juce::roundToInt (dev.mode.get()) == PhaserEngine::phase;
        if (stagesChoice.getAlpha() != (phase ? 1.0f : 0.35f)) stagesChoice.setAlpha (phase ? 1.0f : 0.35f);
    } };
};

inline std::unique_ptr<juce::Component> PhaserDevice::createDeviceView()     { return std::make_unique<PhaserView> (*this); }

} // namespace elsewhere
