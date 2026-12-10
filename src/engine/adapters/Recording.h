// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine::Recording
{
    /** Has the engine record inputs in place of Tracktion's input devices, when the engine is
        switched on: each audio take is kept and written by `engine::Recorder`, each MIDI take
        kept by an `engine::MidiTake`, and what each MIDI input played lately by an
        `engine::MidiHistory`, to be captured; and once recording stops, decides where each take
        goes (`engine::TakeLayout`), cutting loop recordings into takes. Tracktion still decides
        when takes start and stop, and puts the clips where the engine says. */
    void install (te::Engine&);

    /** How many audio takes the engine has recorded since launch, and how many it's recording now. */
    int getNumTakesStarted();

    /** How many blocks the engine's takes have read from its own reading of the inputs, for tests. */
    int64_t getNumTakeBlocksFed();

    /** How many takes the engine's said were complete, to be stopped, for tests. */
    int getNumTakesStoppedByEngine();

    /** How many takes the engine's planned, how many plans differed from Tracktion's (worked
        out alongside, to compare), and the last difference, for tests. */
    /** How many recordings' files the engine's named, and how many names differed from
        Tracktion's (apart from where the engine does better), for tests. */
    int getNumRecordingsNamed();
    int getNumRecordingNamesDiffering();
    std::string getLastRecordingNameDifference();

    /** How many takes the engine's own files have written, for tests. */
    int getNumTakeFilesWritten();

    /** Which speakers a layout's channels are, as a WAV file says it. */
    uint32_t channelMaskOf (const juce::AudioChannelSet&);

    int getNumTakePlansMade();
    int getNumTakePlansDiffering();
    std::string getLastTakePlanDifference();
    int getNumTakesRecording();

    /** How many MIDI takes the engine has recorded since launch. */
    int getNumMidiTakesStarted();

    /** How many audio and MIDI takes the engine has decided the places of since launch. */
    int getNumTakesLaidOut();
    int getNumMidiTakesLaidOut();

    /** How many messages played on MIDI inputs the engine has kept, to be captured later. */
    int64_t getNumMidiMessagesKept();
}
