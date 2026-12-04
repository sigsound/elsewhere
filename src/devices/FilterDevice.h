// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceBase.h"
#include "FilterEngine.h"

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere Filter: low pass, high pass or band pass, 12 to 48 dB an octave, with resonance,
    drive and mix, made to be swept. FilterEngine makes the sound; this is its parameters and
    its panel.

    Older projects open with it in place of the engine's old built-in low/high-pass filter ("lowpass") (OldEffects.h
    does it): its `frequency` is Frequency (the same 10 Hz to 22 kHz), its `mode` ("lowpass" or
    "highpass") is Type, and it was 12 dB an octave at a Q of 0.71, which is Slope 12 dB with
    Resonance where it starts.
*/
class FilterDevice : public ElsewhereDevice
{
public:
    static constexpr const char* xmlTypeName = "elsewhereFilter";

    static juce::StringArray typeNames()    { return { "Low Pass", "High Pass", "Band Pass" }; }
    static juce::StringArray slopeNames()   { return { "12 dB", "24 dB", "48 dB" }; }

    FilterDevice (te::PluginCreationInfo info) : ElsewhereDevice (info)
    {
        // (not "type": that property of a device's state holds which device it is)
        type      = addParameter ("filterType", "Type", (float) FilterEngine::lowPass, stepped (0, FilterEngine::numTypes - 1),
                                  [] (float v) { return typeNames()[juce::jlimit (0, 2, juce::roundToInt (v))]; });
        slope     = addParameter ("slope", "Slope", (float) FilterEngine::slope24, stepped (0, FilterEngine::numSlopes - 1),
                                  [] (float v) { return slopeNames()[juce::jlimit (0, 2, juce::roundToInt (v))] + "/oct"; });
        frequency = addParameter ("frequency", "Frequency", 2000.0f, freqRange (10.0f, 22000.0f), hzText);
        resonance = addParameter ("resonance", "Resonance", FilterEngine::defaultQ, skewed (0.5f, 12.0f, 2.0f),
                                  [] (float v) { return "Q " + juce::String (v, v < 10.0f ? 2 : 1); });
        drive     = addParameter ("drive", "Drive", 0.0f, { 0.0f, 100.0f }, percentText);
        mix       = addParameter ("mix", "Mix", 100.0f, { 0.0f, 100.0f }, percentText);
    }

    juce::String getName() const override              { return "Elsewhere Filter"; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return "Elsewhere Filter"; }
    int getDeviceViewWidth() const override            { return 560; }
    std::unique_ptr<juce::Component> createDeviceView() override;

    /** The controls as the engine takes them. */
    FilterEngine::Params getParams() const
    {
        FilterEngine::Params p;
        p.type = juce::roundToInt (type.get());
        p.slope = juce::roundToInt (slope.get());
        p.frequency = frequency; p.resonance = resonance; p.drive = drive; p.mix = mix;
        return p;
    }

    /** The filter's gain at a frequency, in dB, as it is set now. */
    double getResponseDb (double hz) const      { return FilterEngine::magnitudeDb (getParams(), hz, uiRate.load()); }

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
    }

    Param type, slope, frequency, resonance, drive, mix;

private:
    FilterEngine engine;
    std::atomic<double> uiRate { 48000.0 };
};

//==============================================================================
/** The filter's curve, with a handle at the cutoff: drag it sideways for Frequency and up
    and down for Resonance. */
class FilterCurve : public juce::Component, private juce::Timer
{
public:
    FilterCurve (FilterDevice& d) : dev (d)     { startTimerHz (30); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::display);
        g.fillRoundedRectangle (r, 4.0f);
        const auto plot = plotArea();

        g.setColour (Colours::gridLine);
        for (double hz : { 100.0, 1000.0, 10000.0 })
            g.drawVerticalLine ((int) toX (hz), plot.getY(), plot.getBottom());
        for (double db : { -24.0, -12.0, 12.0 })
            g.drawHorizontalLine ((int) toY (db), plot.getX(), plot.getRight());
        g.setColour (Colours::gridBar);
        g.drawHorizontalLine ((int) toY (0.0), plot.getX(), plot.getRight());

        juce::Path curve, fill;
        for (int i = 0; i <= 240; ++i)
        {
            const double hz = 20.0 * std::pow (1000.0, i / 240.0);
            const float x = toX (hz), y = toY (dev.getResponseDb (hz));
            if (i == 0) { curve.startNewSubPath (x, y); fill.startNewSubPath (x, plot.getBottom()); }
            else curve.lineTo (x, y);
            fill.lineTo (x, y);
        }
        fill.lineTo (plot.getRight(), plot.getBottom());
        fill.closeSubPath();
        g.setColour (Colours::accent.withAlpha (0.12f));
        g.fillPath (fill);
        g.setColour (Colours::accent);
        g.strokePath (curve, juce::PathStrokeType (2.0f));

        const auto h = handle();
        g.setColour (Colours::display);
        g.fillEllipse (juce::Rectangle<float> (14.0f, 14.0f).withCentre (h));
        g.setColour (Colours::text);
        g.drawEllipse (juce::Rectangle<float> (11.0f, 11.0f).withCentre (h), 2.0f);

        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (dev.type.param().getCurrentValueAsString() + juce::String::fromUTF8 (" \xc2\xb7 ") + dev.frequency.param().getCurrentValueAsString(),
                    getLocalBounds().reduced (10, 4).removeFromTop (14), juce::Justification::centredLeft);

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (9.0f));
        for (auto [hz, text] : { std::pair<double, const char*> { 100.0, "100" }, { 1000.0, "1k" }, { 10000.0, "10k" } })
            g.drawText (text, juce::Rectangle<float> (toX (hz) + 2.0f, r.getBottom() - 12.0f, 30.0f, 10.0f), juce::Justification::centredLeft);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dev.frequency.param().parameterChangeGestureBegin();
        dev.resonance.param().parameterChangeGestureBegin();
        startQ = dev.resonance.get();
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto plot = plotArea();
        const double hz = 20.0 * std::pow (1000.0, juce::jlimit (0.0, 1.0, (double) (e.position.x - plot.getX()) / plot.getWidth()));
        dev.frequency.param().setParameter ((float) hz, juce::sendNotification);

        if (e.getDistanceFromDragStartY() != 0)
        {
            // Up for more resonance, an octave of Q for every 40 pixels
            const float q = juce::jlimit (0.5f, 12.0f, startQ * std::pow (2.0f, (float) -e.getDistanceFromDragStartY() / 40.0f));
            dev.resonance.param().setParameter (q, juce::sendNotification);
        }
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        dev.frequency.param().parameterChangeGestureEnd();
        dev.resonance.param().parameterChangeGestureEnd();
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        dev.resonance.param().setParameter (FilterEngine::defaultQ, juce::sendNotification);
    }

private:
    FilterDevice& dev;
    float startQ = FilterEngine::defaultQ;

    juce::Rectangle<float> plotArea() const     { return getLocalBounds().toFloat().reduced (6.0f, 20.0f).withTrimmedBottom (-8.0f); }
    float toX (double hz) const                 { const auto p = plotArea(); return p.getX() + p.getWidth() * (float) (std::log (hz / 20.0) / std::log (1000.0)); }
    float toY (double db) const                 { const auto p = plotArea(); return juce::jmap ((float) juce::jlimit (-36.0, 24.0, db), -36.0f, 24.0f, p.getBottom(), p.getY()); }

    juce::Point<float> handle() const
    {
        const double hz = juce::jlimit (20.0, 20000.0, (double) dev.frequency.get());
        const double atCutoff = dev.getResponseDb (hz);
        return { toX (hz), toY (juce::jmax (atCutoff, -24.0)) };
    }

    void timerCallback() override   { repaint(); }
};

class FilterView : public juce::Component
{
public:
    FilterView (FilterDevice& d)
        : curve (d),
          typeChoice (d.type.param(), FilterDevice::typeNames()),
          slopeChoice (d.slope.param(), FilterDevice::slopeNames(), Colours::clips[3]),
          frequency (d.frequency.param()), resonance (d.resonance.param()),
          drive (d.drive.param(), {}, Colours::record), mix (d.mix.param())
    {
        addAndMakeVisible (curve);
        for (juce::Component* c : { (juce::Component*) &typeChoice, (juce::Component*) &slopeChoice,
                                    (juce::Component*) &frequency, (juce::Component*) &resonance,
                                    (juce::Component*) &drive, (juce::Component*) &mix })
            addAndMakeVisible (c);
        typeChoice.setTitle ("Type");
        slopeChoice.setTitle ("Slope");
    }

    void resized() override
    {
        auto r = getLocalBounds();
        curve.setBounds (r.removeFromLeft (270));
        r.removeFromLeft (10);

        typeChoice.setBounds (r.removeFromTop (22));
        r.removeFromTop (4);
        slopeChoice.setBounds (r.removeFromTop (22));
        r.removeFromTop (6);

        const int w = r.getWidth() / 4;
        for (auto* k : { &frequency, &resonance, &drive, &mix })
            k->setBounds (r.removeFromLeft (w));
    }

private:
    FilterCurve curve;
    DeviceUI::Choice typeChoice, slopeChoice;
    DeviceUI::Knob frequency, resonance, drive, mix;
};

inline std::unique_ptr<juce::Component> FilterDevice::createDeviceView()     { return std::make_unique<FilterView> (*this); }

} // namespace elsewhere
