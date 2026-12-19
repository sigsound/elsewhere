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

    /** The half of a live MIDI input that takes the messages Tracktion's input hands its
        listeners (as long as Tracktion's input instances take them, for recording): kept by
        the song's node, not a node of Tracktion's graph. prepare() starts it hearing them,
        once the graph it's for is about to play; it stops as it goes. Main thread. */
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

    LiveMidiInputParts makeLiveMidiInput (te::InputDeviceInstance&, te::MidiInputDevice&,
                                          tracktion::graph::PlayHeadState&, te::EditItemID target,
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
}
