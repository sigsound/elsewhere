// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceBase.h"
#include "PitchEngine.h"

namespace elsewhere
{
//==============================================================================
/**
    Elsewhere Pitch: moves a sound up or down by up to two octaves, as it plays, without
    changing its length. Notes can also move any MIDI notes passing through by the same number
    of semitones, so an instrument after it follows. PitchEngine makes the sound; this is its
    parameters and its panel.

    Older projects open with it in place of the engine's old built-in pitch shifter ("pitchShifter")
    (OldEffects.h does it): its `semitonesUp` (-24 to 24, not always whole) is Semitones plus Fine; it always
    moved MIDI notes passing through (Notes on); and its `mode` chose a time-stretching
    library, which comes across as Character (Tight for the percussive ones, Smooth for the
    rest). Its library-specific options (formants, mid/side) have no counterpart here.
*/
class PitchDevice : public ElsewhereDevice
{
public:
    static constexpr const char* xmlTypeName = "elsewherePitch";

    static juce::StringArray characterNames()  { return { "Tight", "Smooth", "Wide" }; }

    PitchDevice (te::PluginCreationInfo info) : ElsewhereDevice (info)
    {
        const auto maxSt = PitchEngine::maxSemitones;
        semitones = addParameter ("semitones", "Semitones", 0.0f, stepped (-maxSt, maxSt),
                                  [] (float v) { const int s = juce::roundToInt (v); return (s > 0 ? "+" : "") + juce::String (s) + " st"; });
        cents     = addParameter ("cents", "Fine", 0.0f, { -100.0f, 100.0f },
                                  [] (float v) { const int c = juce::roundToInt (v); return (c > 0 ? "+" : "") + juce::String (c) + " ct"; });
        character = addParameter ("character", "Character", (float) PitchEngine::smooth, stepped (0, PitchEngine::numCharacters - 1),
                                  [] (float v) { return characterNames()[juce::jlimit (0, 2, juce::roundToInt (v))]; });
        mix       = addParameter ("mix", "Mix", 100.0f, { 0.0f, 100.0f }, percentText);
        notes     = addParameter ("notes", "Notes", 0.0f, stepped (0, 1), onOffText);
    }

    juce::String getName() const override              { return "Elsewhere Pitch"; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return "Elsewhere Pitch"; }
    int getDeviceViewWidth() const override            { return 470; }
    std::unique_ptr<juce::Component> createDeviceView() override;

    bool noTail() override                              { return false; }
    double getTailLength() const override               { return 0.4; }

    /** The controls as the engine takes them. */
    PitchEngine::Params getParams() const
    {
        PitchEngine::Params p;
        p.semitones = (float) juce::roundToInt (semitones.get());
        p.cents = cents;
        p.character = juce::roundToInt (character.get());
        p.mix = mix;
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
        if (! dspGuard.isLocked())
            return;

        const auto p = getParams();

        if (fc.bufferForMidiMessages != nullptr && notes.get() > 0.5f && p.semitones != 0.0f)
            fc.bufferForMidiMessages->addToNoteNumbers (juce::roundToInt (p.semitones));

        if (fc.destBuffer == nullptr)
            return;

        juce::ScopedNoDenormals noDenormals;
        auto& buf = *fc.destBuffer;
        const int numCh = juce::jmin (2, buf.getNumChannels());
        if (numCh == 0) return;

        engine.process (buf.getWritePointer (0, fc.bufferStartSample),
                        numCh > 1 ? buf.getWritePointer (1, fc.bufferStartSample) : nullptr,
                        fc.bufferNumSamples, p);
    }

    Param semitones, cents, character, mix, notes;

private:
    PitchEngine engine;
};

//==============================================================================
/** The interval, large, with its name, and a ladder of semitones from two octaves down to two
    up with the setting marked on it: click or drag along the ladder to set it. */
class PitchScreen : public juce::Component, private juce::Timer
{
public:
    PitchScreen (PitchDevice& d) : dev (d)  { startTimerHz (15); }

    static juce::String intervalName (int semis)
    {
        static const char* names[] = { "Unison", "Minor second", "Major second", "Minor third", "Major third", "Fourth",
                                       "Tritone", "Fifth", "Minor sixth", "Major sixth", "Minor seventh", "Major seventh" };
        const int a = std::abs (semis), octaves = a / 12, within = a % 12;
        if (a == 0) return "Original pitch";
        juce::String s = within == 0 ? juce::String (octaves == 1 ? "Octave" : "Two octaves")
                                     : juce::String (names[within]) + (octaves == 1 ? " + octave" : octaves == 2 ? " + two octaves" : "");
        return s + (semis > 0 ? " up" : " down");
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::display);
        g.fillRoundedRectangle (r, 4.0f);

        const int semis = juce::roundToInt (dev.semitones.get());
        const int cents = juce::roundToInt (dev.cents.get());

        auto text = r.reduced (12.0f, 8.0f);
        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (34.0f, juce::Font::bold));
        g.drawText ((semis > 0 ? "+" : "") + juce::String (semis), text.removeFromTop (40.0f), juce::Justification::centredLeft);
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (intervalName (semis) + (cents != 0 ? juce::String (" ") + (cents > 0 ? "+" : "") + juce::String (cents) + " ct" : juce::String()),
                    text.removeFromTop (16.0f), juce::Justification::centredLeft);

        // The ladder
        const auto ladder = ladderArea();
        for (int s = -24; s <= 24; ++s)
        {
            const float x = toX ((float) s);
            const bool octave = s % 12 == 0;
            g.setColour (octave ? Colours::textDim : Colours::gridLine);
            g.drawLine (x, ladder.getCentreY() - (octave ? 9.0f : 5.0f), x, ladder.getCentreY() + (octave ? 9.0f : 5.0f), octave ? 1.5f : 1.0f);
        }

        g.setFont (juce::FontOptions (9.0f));
        g.setColour (Colours::textDim);
        for (int s : { -24, -12, 0, 12, 24 })
            g.drawText ((s > 0 ? "+" : "") + juce::String (s), juce::Rectangle<float> (toX ((float) s) - 14.0f, ladder.getBottom() - 10.0f, 28.0f, 10.0f),
                        juce::Justification::centred);

        const float x = toX ((float) semis + (float) cents * 0.01f);
        g.setColour (Colours::accent.withAlpha (0.35f));
        g.drawLine (toX (0.0f), ladder.getCentreY(), x, ladder.getCentreY(), 4.0f);
        g.setColour (Colours::accent);
        g.fillEllipse (juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ x, ladder.getCentreY() }));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dev.semitones.param().parameterChangeGestureBegin();
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto ladder = ladderArea();
        const float s = juce::jmap (e.position.x, ladder.getX(), ladder.getRight(), -24.0f, 24.0f);
        dev.semitones.param().setParameter ((float) juce::jlimit (-24, 24, juce::roundToInt (s)), juce::sendNotification);
    }

    void mouseUp (const juce::MouseEvent&) override     { dev.semitones.param().parameterChangeGestureEnd(); }

private:
    PitchDevice& dev;
    int last = 1000;

    juce::Rectangle<float> ladderArea() const   { return getLocalBounds().toFloat().reduced (16.0f, 8.0f).removeFromBottom (40.0f); }
    float toX (float semis) const               { const auto l = ladderArea(); return juce::jmap (semis, -24.0f, 24.0f, l.getX(), l.getRight()); }

    void timerCallback() override
    {
        const int now = juce::roundToInt (dev.semitones.get() * 100.0f + dev.cents.get());
        if (now != last) { last = now; repaint(); }
    }
};

class PitchView : public juce::Component
{
public:
    PitchView (PitchDevice& d)
        : screen (d),
          characterChoice (d.character.param(), PitchDevice::characterNames(), Colours::clips[2]),
          notesToggle (d.notes.param(), "Notes", Colours::solo),
          semitones (d.semitones.param()), cents (d.cents.param()), mix (d.mix.param())
    {
        addAndMakeVisible (screen);
        for (juce::Component* c : { (juce::Component*) &characterChoice, (juce::Component*) &notesToggle,
                                    (juce::Component*) &semitones, (juce::Component*) &cents, (juce::Component*) &mix })
            addAndMakeVisible (c);
        characterChoice.setTitle ("Character");
        notesToggle.setTitle ("Notes");
    }

    void resized() override
    {
        auto r = getLocalBounds();
        screen.setBounds (r.removeFromLeft (230));
        r.removeFromLeft (10);

        auto top = r.removeFromTop (22);
        notesToggle.setBounds (top.removeFromRight (56));
        top.removeFromRight (6);
        characterChoice.setBounds (top);
        r.removeFromTop (10);

        const int w = r.getWidth() / 3;
        for (auto* k : { &semitones, &cents, &mix })
            k->setBounds (r.removeFromLeft (w).withSizeKeepingCentre (w, juce::jmin (r.getHeight(), 110)));
    }

private:
    PitchScreen screen;
    DeviceUI::Choice characterChoice;
    DeviceUI::Toggle notesToggle;
    DeviceUI::Knob semitones, cents, mix;
};

inline std::unique_ptr<juce::Component> PitchDevice::createDeviceView()     { return std::make_unique<PitchView> (*this); }

} // namespace elsewhere
