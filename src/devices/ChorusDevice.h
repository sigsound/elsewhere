// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceBase.h"
#include "ChorusEngine.h"

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere Chorus: one to three voices of the sound, each read back from a short delay that
    keeps lengthening and shortening, so they drift in and out of tune with the original and
    each other. ChorusEngine makes the sound; this is its parameters and its panel.

    Older projects open with it in place of the engine's old built-in chorus ("chorus") (OldEffects.h does it): its
    depthMs, speedHz and mixProportion are Depth, Rate and Mix; it always read 20 ms back
    (Delay 20) with one voice per side (Voices 1), the right side `width` of half a cycle behind
    the left (Width, as a percentage), and no feedback.
*/
class ChorusDevice : public ElsewhereDevice
{
public:
    static constexpr const char* xmlTypeName = "elsewhereChorus";

    ChorusDevice (te::PluginCreationInfo info) : ElsewhereDevice (info)
    {
        const ChorusEngine::Params d;
        rate     = addParameter ("rate", "Rate", d.rate, skewed (0.02f, 10.0f, 1.0f),
                                 [] (float v) { return juce::String (v, v < 1.0f ? 2 : 1) + " Hz"; });
        depth    = addParameter ("depth", "Depth", d.depth, skewed (0.0f, 25.0f, 4.0f), msText);
        delay    = addParameter ("delay", "Delay", d.delay, skewed (0.5f, 30.0f, 8.0f), msText);
        voices   = addParameter ("voices", "Voices", (float) d.voices, stepped (1, ChorusEngine::maxVoices),
                                 [] (float v) { return juce::String (juce::roundToInt (v)); });
        width    = addParameter ("width", "Width", d.width, { 0.0f, 100.0f }, percentText);
        feedback = addParameter ("feedback", "Feedback", d.feedback, { -90.0f, 90.0f }, percentText);
        tone     = addParameter ("tone", "Tone", d.tone, freqRange (500.0f, 20000.0f),
                                 [] (float v) { return v >= 19900.0f ? juce::String ("Open") : hzText (v); });
        mix      = addParameter ("mix", "Mix", d.mix, { 0.0f, 100.0f }, percentText);
    }

    juce::String getName() const override              { return "Elsewhere Chorus"; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return "Elsewhere Chorus"; }
    int getDeviceViewWidth() const override            { return 560; }
    std::unique_ptr<juce::Component> createDeviceView() override;

    bool noTail() override                              { return false; }
    double getTailLength() const override               { return feedback.get() == 0.0f ? 0.1 : 1.0; }

    /** The controls as the engine takes them. */
    ChorusEngine::Params getParams() const
    {
        ChorusEngine::Params p;
        p.rate = rate; p.depth = depth; p.delay = delay;
        p.voices = juce::roundToInt (voices.get());
        p.width = width; p.feedback = feedback; p.tone = tone; p.mix = mix;
        return p;
    }

    bool playsOnEngine() const override                     { return false; }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        const juce::SpinLock::ScopedLockType dspGuard (dspLock);
        engine.prepare (info.sampleRate);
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
        uiPhase = engine.getPhase();
    }

    /** Where the voices are in their swing, for the panel. */
    double getUiPhase() const   { return uiPhase.load(); }

    Param rate, depth, delay, voices, width, feedback, tone, mix;

private:
    ChorusEngine engine;
    std::atomic<double> uiPhase { 0.0 };
};

//==============================================================================
/** The voices as they move: each a dot on a line of delay time, left channel above, right
    below, sliding between Delay and Delay + Depth and leaving a short trail. */
class ChorusScreen : public juce::Component, private juce::Timer
{
public:
    ChorusScreen (ChorusDevice& d) : dev (d)    { startTimerHz (30); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::display);
        g.fillRoundedRectangle (r, 4.0f);

        const auto p = dev.getParams();
        const float span = juce::jmax (10.0f, p.delay + p.depth + 2.0f);
        const auto inner = r.reduced (14.0f, 22.0f);
        auto toX = [&] (float ms) { return inner.getX() + inner.getWidth() * juce::jlimit (0.0f, 1.0f, ms / span); };

        // A scale of milliseconds
        g.setFont (juce::FontOptions (9.0f));
        const float tick = span > 40.0f ? 10.0f : span > 16.0f ? 5.0f : 2.0f;
        for (float ms = 0.0f; ms <= span; ms += tick)
        {
            g.setColour (Colours::gridLine);
            g.drawVerticalLine ((int) toX (ms), inner.getY(), inner.getBottom());
            g.setColour (Colours::textDim);
            g.drawText (juce::String (juce::roundToInt (ms)), juce::Rectangle<float> (toX (ms) - 12.0f, inner.getBottom() + 3.0f, 24.0f, 10.0f),
                        juce::Justification::centred);
        }

        // Where the voices swing
        g.setColour (Colours::accent.withAlpha (0.12f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (toX (p.delay), inner.getY(), toX (p.delay + p.depth), inner.getBottom()));

        const double phase = dev.getUiPhase();
        const int n = juce::jlimit (1, ChorusEngine::maxVoices, p.voices);
        const float laneY[2] = { inner.getY() + inner.getHeight() * 0.28f, inner.getY() + inner.getHeight() * 0.72f };

        for (int ch = 0; ch < 2; ++ch)
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (9.0f, juce::Font::bold));
            g.drawText (ch == 0 ? "L" : "R", juce::Rectangle<float> (r.getX() + 2.0f, laneY[ch] - 6.0f, 10.0f, 12.0f), juce::Justification::centred);

            for (int v = 0; v < n; ++v)
            {
                const auto colour = Colours::clips[(size_t) (2 + v)];
                for (int t = 6; t >= 0; --t)
                {
                    // (a trail: where the voice was a moment ago)
                    const double back = phase - (double) t * juce::jmax (0.004, p.rate * 0.012);
                    const float x = toX (ChorusEngine::voiceDelayMs (p, back, v, ch));
                    const float size = t == 0 ? 9.0f : 6.0f - 0.5f * (float) t;
                    g.setColour (colour.withAlpha (t == 0 ? 0.95f : 0.35f - 0.04f * (float) t));
                    g.fillEllipse (juce::Rectangle<float> (size, size).withCentre ({ x, laneY[ch] + ((float) v - (float) (n - 1) * 0.5f) * 8.0f }));
                }
            }
        }

        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (juce::String (n) + (n == 1 ? " voice" : " voices") + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (p.rate, p.rate < 1.0f ? 2 : 1) + " Hz",
                    getLocalBounds().reduced (10, 5).removeFromTop (14), juce::Justification::centredLeft);
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (9.0f));
        g.drawText ("ms", getLocalBounds().reduced (8, 3).removeFromBottom (10), juce::Justification::bottomRight);
    }

private:
    ChorusDevice& dev;
    void timerCallback() override   { repaint(); }
};

class ChorusView : public juce::Component
{
public:
    ChorusView (ChorusDevice& d)
        : screen (d),
          voices (d.voices.param(), { "1", "2", "3" }, Colours::clips[3]),
          rate (d.rate.param()), depth (d.depth.param()), delay (d.delay.param()),
          width (d.width.param(), {}, Colours::clips[3]), feedback (d.feedback.param(), {}, Colours::clips[4]),
          tone (d.tone.param(), {}, Colours::clips[4]), mix (d.mix.param())
    {
        addAndMakeVisible (screen);
        addAndMakeVisible (voices);
        voices.setTitle ("Voices");
        voices.firstValue = 1;
        for (auto* k : knobs()) addAndMakeVisible (k);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
        g.drawText ("VOICES", voiceLabel, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        screen.setBounds (r.removeFromLeft (230));
        r.removeFromLeft (10);

        auto top = r.removeFromTop (22);
        voiceLabel = top.removeFromLeft (52);
        voices.setBounds (top.removeFromLeft (120));
        r.removeFromTop (6);

        auto upper = r.removeFromTop (r.getHeight() / 2);
        const int w = r.getWidth() / 4;
        for (auto* k : { &rate, &depth, &delay, &width }) k->setBounds (upper.removeFromLeft (w));
        for (auto* k : { &feedback, &tone, &mix }) k->setBounds (r.removeFromLeft (w));
    }

private:
    ChorusScreen screen;
    DeviceUI::Choice voices;
    DeviceUI::Knob rate, depth, delay, width, feedback, tone, mix;
    juce::Rectangle<int> voiceLabel;

    std::vector<juce::Component*> knobs()   { return { &rate, &depth, &delay, &width, &feedback, &tone, &mix }; }
};

inline std::unique_ptr<juce::Component> ChorusDevice::createDeviceView()     { return std::make_unique<ChorusView> (*this); }

} // namespace elsewhere
