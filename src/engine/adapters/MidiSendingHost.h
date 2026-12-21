// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine::MidiSendingHost
{
    /** Has the engine send what goes out of MIDI outputs (`engine/MidiSending.h`), in place of
        Tracktion's, when the engine is switched on: what the song plays to an output waits
        until it's due and goes out then, and each output keeps track of what it leaves
        sounding to let go of it as playback stops. */
    void install (te::Engine&);

    /** Leaves an output (by name) to Tracktion's own sending, for tests that play the two
        side by side. Only for outputs that haven't sent anything yet. */
    void leaveToTracktion (const juce::String& outputName, bool);

    /** Leaves the timing of what goes out to Tracktion's own for the songs' playback (and
        tests' dispatchers) made while it's set. */
    void leaveTimingToTracktion (bool);

    //==============================================================================
    /** What a song the engine plays sends to one MIDI output, sent by the engine itself (not
        through Tracktion's playback context): each block's messages, stamped with when in the
        song they go out, wait until the song's clock gets there, and a 1 ms timer sends them. */
    class SongSender
    {
    public:
        virtual ~SongSender() = default;

        /** A block starting at this time in the song (on the audio thread). */
        virtual void blockStarts (double songSeconds) = 0;

        /** A piece's messages (their times from the piece's start, in seconds), the piece at
            this time in the song; `letGo` to let go of what's sounding first (audio thread). */
        virtual void add (const te::MidiMessageArray&, double pieceStart, bool letGo) = 0;
    };

    /** The song's sender for an output (one each, kept while anything holds it). */
    std::shared_ptr<SongSender> senderFor (te::Edit&, te::MidiOutputDevice&);

    /** For tests: how many messages songs' senders have sent. */
    int64_t getNumSentBySongs();
}
