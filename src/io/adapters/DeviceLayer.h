// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../../engine/LiveCallback.h"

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

    /** For tests: only the pretend audio device (io/PretendAudio.h), as its own type. */
    void addPretendAudioDeviceType (juce::OwnedArray<juce::AudioIODeviceType>&);

    /** Something else to play through the audio device beside the song (a preview, a monitor,
        a talk mic), added to and taken away from the engine's own callback on the device layer
        (engine/LiveCallback.h), or to JUCE's device manager on JUCE's. Main thread. */
    void addAudioCallback (juce::AudioDeviceManager&, juce::AudioIODeviceCallback*);
    void removeAudioCallback (juce::AudioDeviceManager&, juce::AudioIODeviceCallback*);

    /** What plays the song through a device on the device layer, in place of JUCE's device
        manager: given the device and the callback JUCE's device manager would have had it
        play (JUCE's own, with Tracktion's inside it), the guest to play it instead, or null
        to play that callback. Set once, at launch, by the engine. */
    using SongGuestMaker = std::function<engine::LiveCallback::Guest* (juce::AudioIODevice&, juce::AudioIODeviceCallback*)>;
    void setSongGuestMaker (SongGuestMaker);
    SongGuestMaker getSongGuestMaker();

    /** The song guest put in for a device already playing (opened before the engine set its
        maker, as the app's device is, as the engine's made): from its next block, the engine
        plays the song. Main thread. */
    void useSongGuest (juce::AudioDeviceManager&);

    /** How much of each block's time the audio work takes (0 to 1, over 1 when it can't keep
        up), smoothed: everything played through the device, measured by the engine's callback
        on the device layer, or by JUCE's device manager on JUCE's. */
    double getLoad (juce::AudioDeviceManager&);

    /** MIDI ports from the device layer. Lives for the whole run. */
    te::EngineBehaviour::MidiPortProvider& midiPorts();

    /** For tests: a MIDI output that's no port, listed among the device layer's, whose
        messages go to a function (on the thread that sends them). Taken out with an empty one. */
    void setTestOutput (const juce::String& name, std::function<void (const std::uint8_t*, std::size_t)>);

    /** For tests: a MIDI input that's no port, listed among the device layer's, whose
        messages are those sent to it with sendToTestInput (on the thread that sends them). */
    void setTestInput (const juce::String& name, bool exists);
    void sendToTestInput (const juce::String& name, const std::uint8_t* data, std::size_t size);

    //==============================================================================
    /** A MIDI port the app has opened for itself (a control surface's, say). While it's open
        it's kept out of the engine's lists of ports, so what comes in on it plays no tracks,
        and nothing the tracks send goes out on it. It closes when deleted. */
    class OwnMidiInput
    {
    public:
        virtual ~OwnMidiInput() = default;
    };

    class OwnMidiOutput
    {
    public:
        virtual ~OwnMidiOutput() = default;

        /** Sends one or more complete messages now, from any thread. */
        virtual void send (const std::uint8_t* data, std::size_t size) = 0;
    };

    /** The MIDI ports there are, by name, those the app has opened for itself among them. */
    juce::StringArray getMidiInputNames();
    juce::StringArray getMidiOutputNames();

    /** Opens a port by name for the app itself: what comes in goes to the function, on the
        system's MIDI thread, one whole message at a time. Null if there's no such port. */
    std::unique_ptr<OwnMidiInput> openOwnMidiInput (const juce::String& name, std::function<void (const std::uint8_t*, std::size_t)>);
    std::unique_ptr<OwnMidiOutput> openOwnMidiOutput (const juce::String& name);

    /** Calls a function on the message thread whenever ports come or go. */
    int addPortsListener (std::function<void()>);
    void removePortsListener (int);

    /** Converts a device-layer time (HostTime, ns) to a juce::MidiMessage timestamp (seconds on
        juce::Time::getMillisecondCounterHiRes). */
    double toJuceSeconds (std::uint64_t hostTimeNs);
}
