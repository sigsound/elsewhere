// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "SongGraph.h"
#include "TempoMap.h"

#include <functional>
#include <memory>
#include <string>

namespace elsewhere::engine
{
//==============================================================================
/**
    Plays a song's graph offline, as fast as it can, for an export or a bounce.

    The song plays from a little before the start (about half a second, stopped for the first
    half of that and playing for the second), so everything has settled by the time the first
    sample is kept. Whatever the graph's output is late by is played on past the end and cut
    from the start, so the result lines up with the song. With a tail, it carries on past
    the end until it's gone quiet (below -70 dB) or the tail's over.

    One habit is kept from how exports have always come out: in the block where the output's
    lateness is cut, what's kept starts at the block's start, so that block loses its last few
    samples rather than its first. It goes once exports play through the engine.

    Blocks are cut where the tempo changes (where the song's last change in tempo, time
    signature or key falls in one, at least 128 samples in), as playing always has.
*/
namespace Render
{
    struct Options
    {
        double sampleRate = 48000.0;
        int blockSize = 512;
        double startSeconds = 0.0, endSeconds = 0.0;
        double tailSeconds = 0.0;
        int numChannels = 2;

        /** How many threads help the one rendering, on parts of each block that don't depend
            on each other: -1 for one fewer than the machine has, of which as many help as play
            the song fastest (tried as it renders); 0 for none. The result is the same to the
            bit however many there are. */
        int workers = -1;

        /** What the transport's set to do while it renders (its loop, which hosted plug-ins
            are told about). */
        TransportState transport;
    };

    /** Takes each piece of the result, in order; returns false to stop. It may change the
        samples where they are (dithering them, say): whether a tail has gone quiet is judged
        on the block as the writer left it, as exports always have. */
    using Writer = std::function<bool (float* const* channels, int numChannels, int numSamples)>;

    /** Renders a song. Prepares everything in it for the render first. Returns false, with
        the reason in `error`, if the song can't be played or the writer stopped it. */
    bool render (const Song&, const TempoMap&, const Options&, const Writer&, std::string& error);

    /** Takes each MIDI message a track's clips send: the track's id, the message's time in
        seconds in the song, and its bytes. */
    using MidiTaker = std::function<void (int track, double seconds, const uint8_t* data, size_t size)>;

    /** Plays the clips of each track that's heard over the options' time (no tail), and hands
        over the MIDI they send as they play in the song (looped, in beats or not, at their
        levels), before any device: the parts as they're written, for a MIDI file. Blocks are
        the options' size; the first starts afresh, so a note already held there is sent. */
    void playClipsMidi (const Song&, const Options&, const MidiTaker&);

    /** The same in two halves: prepared on whichever thread its devices have to be set up on
        (the main thread, for some), then run on any one thread. Dropped where it was prepared,
        as that's where its devices are let go. */
    class Session
    {
    public:
        Session();
        ~Session();

        /** Builds the song's graph and prepares its devices. */
        bool prepare (const Song&, const TempoMap&, const Options&, std::string& error);

        /** How late the song's output is, which the render plays on past the end and cuts. */
        int getLatencySamples() const noexcept;

        /** Plays it through, once. */
        bool run (const Writer&, std::string& error);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
}

} // namespace elsewhere::engine
