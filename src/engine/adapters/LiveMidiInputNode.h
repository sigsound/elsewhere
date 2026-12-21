// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine
{
    /**
        A MIDI input (one on the computer, or a virtual one like the phone's) playing live into
        a track, through the engine's LiveMidiInput, where Tracktion's graph would play it.

        It takes the messages Tracktion's input hands its listeners, and plays them as
        Tracktion's own node for the input does: moved to the input's channel, a program sent
        when the song jumps, and what's played recording round a loop played back on the passes
        after, quantised as the input says. A new graph's node for the same input and track
        carries on from the last one.

        Main thread, apart from playing.
    */
    std::unique_ptr<tracktion::graph::Node> makeLiveMidiInputNode (te::InputDeviceInstance&, te::MidiInputDevice&,
                                                                   tracktion::graph::PlayHeadState&, te::EditItemID target);

    class LiveMidiInput;
    class Processor;

    /** What a MIDI input's two halves share: the input itself (carried on from one graph to the
        next) and what the receiver last read of the input's settings. */
    struct LiveMidiInputShare;

    /** The half of a live MIDI input that takes the messages the input brings in (heard from
        the input itself, hearLiveMidi(), not through Tracktion's instances): kept by the
        song's node, not a node of Tracktion's graph. prepare() starts it hearing them, once
        the graph it's for is about to play; it stops as it goes. Main thread. */
    struct LiveMidiInputReceiver
    {
        virtual ~LiveMidiInputReceiver() = default;
        virtual void prepare (double sampleRate, int blockSize) = 0;
    };

    /**
        A MIDI input playing live into a track, in two halves: the receiver, which takes the
        input's messages; and a player in the engine's graph, which keeps up with the input's
        settings and plays them into the track at the engine's own time for each block.
        Main thread.
    */
    struct LiveMidiInputParts
    {
        std::unique_ptr<LiveMidiInputReceiver> receiver;
        std::shared_ptr<LiveMidiInputShare> share;
    };

    class Transport;

    /** Made for a song's track, playing on the song's own transport (the engine's); with
        Tracktion's instance of the input to compare with, where there's one. */
    LiveMidiInputParts makeLiveMidiInput (te::Edit&, te::InputDeviceInstance*, te::MidiInputDevice&,
                                          std::shared_ptr<const Transport>, te::EditItemID target,
                                          std::shared_ptr<LiveMidiInput> carriedOn);

    /** The player, for the engine's graph (a new one for each graph the engine builds). */
    std::shared_ptr<Processor> makeLiveMidiInputPlayer (std::shared_ptr<LiveMidiInputShare>);

    /** How many blocks the engine's MIDI input players have played, for tests. */
    int64_t getNumLiveMidiInputBlocksPlayed() noexcept;

    /** The input a share plays, to carry on with in the next graph. */
    std::shared_ptr<LiveMidiInput> inputOf (const LiveMidiInputShare&);

    /** Whether a node made for one of a track's live inputs is Tracktion's for a MIDI input
        that makeLiveMidiInputNode() plays in its place. */
    bool isTracktionLiveMidiInputNode (tracktion::graph::Node&);

    /** What a MIDI input brings in, heard by the live inputs of it the engine plays, from
        the input itself (not through Tracktion's instances of it). Whichever thread the
        input's messages come on. */
    void hearLiveMidi (te::MidiInputDevice&, const juce::MidiMessage&, te::MPESourceID);

    /** What a recording of an input onto a target made, let go of: the live inputs of it into
        the song stop playing back what they overdubbed round the loop. */
    void discardLiveMidi (const te::Edit&, const te::MidiInputDevice&, te::EditItemID target);

    /** For tests: the messages the live inputs played heard from their inputs, and how many
        Tracktion's instances handed them (while there are instances); whether they were
        recording round a loop as they heard them, by the engine, read and differing from
        Tracktion's instances; and what they let go of, from the engine and from Tracktion. */
    struct LiveMidiHeard { int64_t fromInputs = 0, fromInstances = 0, loopReads = 0, loopsDiffering = 0, discards = 0, discardsFromTracktion = 0; };
    LiveMidiHeard getLiveMidiHeard() noexcept;
}
