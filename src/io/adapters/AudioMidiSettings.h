// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "DeviceLayer.h"
#include "../../Theme.h"

namespace elsewhere
{
//==============================================================================
/**
    Options > Audio / MIDI Settings: the audio interface (the device manager's own selector),
    and below it the MIDI ports the engine uses, each switched on or off. Ports are the engine's
    own MIDI devices, so what's ticked here is what tracks can take input from.
*/
class AudioMidiSettings : public juce::Component, private juce::Timer
{
public:
    explicit AudioMidiSettings (te::Engine& e) : engine (e)
    {
        // min == max hides the per-channel checkboxes: all channels are always open, and each
        // track picks its own input. MIDI ports are listed below, from the engine.
        selector = std::make_unique<juce::AudioDeviceSelectorComponent> (engine.getDeviceManager().deviceManager,
                                                                         256, 256, 256, 256, false, false, false, false);
        addAndMakeVisible (*selector);

        for (auto* lab : { &inTitle, &outTitle, &layer })
        {
            lab->setColour (juce::Label::textColourId, Colours::text);
            addAndMakeVisible (lab);
        }

        inTitle.setText ("MIDI inputs", juce::dontSendNotification);
        outTitle.setText ("MIDI outputs", juce::dontSendNotification);
        layer.setText ("Devices: " + DeviceLayer::describe(), juce::dontSendNotification);
        layer.setColour (juce::Label::textColourId, Colours::textDim);
        layer.setFont (juce::FontOptions (11.0f));
        layer.setJustificationType (juce::Justification::centredRight);

        refresh();
        startTimerHz (2);   // ports get plugged in and out
    }

    void paint (juce::Graphics& g) override     { g.fillAll (Colours::panel); }

    /** Fits the audio controls and every MIDI port currently listed. */
    int idealHeight() const
    {
        return selectorH + midiHeight() + 8;
    }

    void resized() override
    {
        auto r = getLocalBounds();
        selector->setBounds (r.removeFromTop (selectorH));

        auto midi = r.reduced (16, 4);
        layer.setBounds (midi.removeFromBottom (18));
        inTitle.setBounds (midi.removeFromTop (rowH));
        for (auto* b : inputs)  b->setBounds (midi.removeFromTop (rowH).withTrimmedLeft (12));
        if (inputs.isEmpty()) midi.removeFromTop (rowH);
        outTitle.setBounds (midi.removeFromTop (rowH));
        for (auto* b : outputs) b->setBounds (midi.removeFromTop (rowH).withTrimmedLeft (12));
    }

private:
    te::Engine& engine;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> selector;
    juce::Label inTitle, outTitle, layer;
    juce::OwnedArray<juce::ToggleButton> inputs, outputs;
    juce::StringArray shown;

    // The selector shows at most: device type, output, input, sample rate, buffer size, and a
    // row of buttons. Its channel lists are hidden (see the constructor).
    static constexpr int selectorH = 260, rowH = 24;

    int midiHeight() const
    {
        return 8 + rowH * (2 + juce::jmax (1, inputs.size()) + juce::jmax (1, outputs.size())) + 18;
    }

    juce::StringArray describePorts() const
    {
        auto& dm = engine.getDeviceManager();
        juce::StringArray s;

        for (auto& d : dm.getMidiInDevices())
            if (d->getDeviceType() == te::InputDevice::physicalMidiDevice)
                s.add ("in:" + d->getDeviceID() + (d->isEnabled() ? "+" : "-"));

        for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
            if (auto d = dm.getMidiOutDevice (i))
                s.add ("out:" + d->getDeviceID() + (d->isEnabled() ? "+" : "-"));

        return s;
    }

    void refresh()
    {
        auto now = describePorts();
        if (now == shown)
            return;

        shown = now;
        inputs.clear();
        outputs.clear();
        auto& dm = engine.getDeviceManager();

        auto add = [this] (juce::OwnedArray<juce::ToggleButton>& list, const juce::String& name, bool on, std::function<void (bool)> set)
        {
            auto* b = list.add (new juce::ToggleButton (name));
            b->setToggleState (on, juce::dontSendNotification);
            b->setColour (juce::ToggleButton::textColourId, Colours::text);
            b->onClick = [b, set] { set (b->getToggleState()); };
            addAndMakeVisible (b);
        };

        for (auto& d : dm.getMidiInDevices())
            if (d->getDeviceType() == te::InputDevice::physicalMidiDevice)
                add (inputs, d->getName(), d->isEnabled(), [weak = std::weak_ptr<te::MidiInputDevice> (d)] (bool on)
                {
                    if (auto dev = weak.lock())
                        dev->setEnabled (on);
                });

        for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
            if (auto d = dm.getMidiOutDevice (i))
                add (outputs, d->getName(), d->isEnabled(), [this, id = d->getDeviceID()] (bool on)
                {
                    auto& m = engine.getDeviceManager();
                    for (int j = 0; j < m.getNumMidiOutDevices(); ++j)
                        if (auto o = m.getMidiOutDevice (j); o != nullptr && o->getDeviceID() == id)
                            o->setEnabled (on);
                });

        resized();
        repaint();
    }

    void timerCallback() override   { refresh(); }
};

} // namespace elsewhere
