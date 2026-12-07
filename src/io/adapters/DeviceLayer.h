// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

/**
    Puts the engine on Elsewhere's own device layer (src/io). Audio reaches Tracktion Engine as a
    juce::AudioIODeviceType, so juce::AudioDeviceManager, the Audio / MIDI Settings window and
    everything that adds an audio callback keep working unchanged; MIDI ports reach it through
    the engine's MidiPortProvider (patches/tracktion_engine-device-provider.patch). These
    adapters are the only place framework types meet the device layer.

    Builds made with -DELSEWHERE_OWN_DEVICES=OFF, or launched with --juce-devices, use JUCE's
    device layer instead, while the new one beds in.
*/
namespace elsewhere::DeviceLayer
{
    /** True when the engine runs on Elsewhere's own device layer. */
    bool isOwn();

    /** "Elsewhere" or "JUCE", for logs and the settings window. */
    juce::String describe();

    /** The audio device types for Tracktion's device manager (CoreAudio / Windows Audio). */
    void addAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>&);

    /** MIDI ports from the device layer. Lives for the whole run. */
    te::EngineBehaviour::MidiPortProvider& midiPorts();

    /** For tests: a MIDI output that's no port, listed among the device layer's, whose
        messages go to a function (on the thread that sends them). Taken out with an empty one. */
    void setTestOutput (const juce::String& name, std::function<void (const std::uint8_t*, std::size_t)>);

    /** Converts a device-layer time (HostTime, ns) to a juce::MidiMessage timestamp (seconds on
        juce::Time::getMillisecondCounterHiRes). */
    double toJuceSeconds (std::uint64_t hostTimeNs);
}
