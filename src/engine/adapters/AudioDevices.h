// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

/**
    What the app asks of the audio and MIDI devices the engine plays through: the device's rate
    and block size, how late it plays and how often it's run late, the load, the inputs, and
    other callbacks to play beside the song. The app asks here rather than reaching into
    Tracktion's device manager, which is behind this until the engine has its own (15h).
    Main thread unless said.
*/
namespace elsewhere::engine::AudioDevices
{
    /** The device's sample rate and block size (0 if there's none). */
    double getSampleRate (te::Engine&);
    int getBlockSize (te::Engine&);

    /** How long after a block's played it's heard, in seconds. */
    double getOutputLatencySeconds (te::Engine&);

    /** How many times the device has run late since it opened. */
    int getNumLateBlocks (te::Engine&);

    /** How much of each block's time the audio work takes (0 to 1, over 1 when it can't keep up). */
    double getLoad (te::Engine&);

    /** The name of the output the song plays to, if there is one. */
    juce::String getMainOutputName (te::Engine&);

    /** The inputs from the audio device, and the MIDI inputs. */
    std::vector<te::WaveInputDevice*> getAudioInputs (te::Engine&);
    std::vector<std::shared_ptr<te::MidiInputDevice>> getMidiInputs (te::Engine&);

    /** Looks for MIDI devices plugged in or taken away. */
    void rescanMidi (te::Engine&);

    /** Makes a MIDI input that something in the app plays into (the phone, say), named so. */
    void addVirtualMidiInput (te::Engine&, const juce::String& name);

    /** The outputs the song can play to: the device's, as they're grouped into pairs or
        single channels, and whether each is on. */
    std::vector<te::WaveOutputDevice*> getAudioOutputs (te::Engine&);

    /** Something else to play through the device beside the song (a preview, a monitor, a talk mic). */
    void addCallback (te::Engine&, juce::AudioIODeviceCallback*);
    void removeCallback (te::Engine&, juce::AudioIODeviceCallback*);

    /** Whether a block that runs late lets the next go silent so the device catches up (true),
        or every block's played whatever it takes, so nothing's lost (while recording). */
    void muteWhenLate (te::Engine&, bool);

    /** JUCE's device manager, for choosing and setting up the device (its settings window, and
        being told as the device changes) until the engine has its own. */
    juce::AudioDeviceManager& getSetup (te::Engine&);
}
