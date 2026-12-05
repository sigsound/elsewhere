// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "MidiRecorder.h"
#include "Recorder.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Where a recording goes once recording stops: the clip an audio take becomes, and the take
    files a loop recording is cut into; and the clips, takes or merges MIDI takes become.
    Times are in seconds of the song, as if it hadn't looped.

    These only decide. Whoever holds the song puts the clips in.
*/
namespace TakeLayout
{
    using Range = Recorder::Range;

    //==============================================================================
    /** What happened as an audio take recorded. */
    struct AudioFacts
    {
        double punchIn = 0.0;           ///< where the take starts (where it reached the trigger level, if it waited for one)
        double stoppedAt = 0.0;         ///< where recording stopped, as if the song hadn't looped
        int64_t fileSamples = 0;        ///< how long the recorded file is
        double sampleRate = 44100.0;
        bool hitThreshold = true;       ///< false if it waited for the trigger level and never reached it
        bool looping = false;           ///< it recorded round a loop: a take for each pass
        bool punching = false;          ///< it recorded between punch markers
        bool replacing = false;         ///< the input replaces the clips it records over
        Range loop;                     ///< the loop, or the punch markers
    };

    /** A stretch of the recorded file, in samples, the end excluded. */
    struct Samples
    {
        int64_t start = 0, end = 0;

        int64_t length() const noexcept   { return end - start; }
        bool operator== (const Samples&) const = default;
    };

    struct AudioLayout
    {
        enum class Outcome
        {
            clip,                   ///< it makes a clip
            nothing,                ///< nothing worth keeping (the file is empty)
            neverHitThreshold,      ///< too short to keep: it never reached the trigger level
            neverReachedPunchIn,    ///< too short to keep: it stopped before the punch-in
            tooShort                ///< too short to keep
        };

        Outcome outcome = Outcome::nothing;

        Range clip;                 ///< where the clip goes
        double offset = 0.0;        ///< where in the file the clip starts playing from
        std::optional<Range> clear; ///< the stretch of the track cleared first, if any

        /** Looping: the stretch of the recorded file each pass keeps, one take each, the first
            being what the recorded file is cut down to. Empty if it isn't cut up. */
        std::vector<Samples> passes;
    };

    AudioLayout layOutAudio (const AudioFacts&);

    //==============================================================================
    /** Reads a recorded file, to cut it into takes. */
    class AudioReader
    {
    public:
        virtual ~AudioReader() = default;

        virtual int getNumChannels() const = 0;
        virtual int64_t getLength() const = 0;

        /** Reads samples, one pointer per channel; what's past the end reads as silence. */
        virtual bool read (float* const* channels, int numChannels, int64_t start, int numSamples) = 0;
    };

    /** Writes each pass of a loop recording to a file of its own, from the recorded file. Asks
        for the files in order, by pass; a pass that needs no new file (the first, if it's the
        whole recording) is skipped when makeFile returns null for it. Returns false if any
        couldn't be read or written. */
    bool writePasses (AudioReader&, const std::vector<Samples>& passes,
                      const std::function<std::unique_ptr<RecordingFile> (size_t pass)>& makeFile);

    //==============================================================================
    /** How a MIDI input keeps what it records over. */
    enum class MidiKeep
    {
        merge,      ///< merged into the clips already there
        replace,    ///< replaces what's there
        takes       ///< round a loop, a take for each pass
    };

    struct MidiFacts
    {
        double start = 0.0;         ///< where the take starts
        double stoppedAt = 0.0;     ///< where recording stopped, as if the song hadn't looped
        bool looping = false;
        bool punching = false;
        bool countIn = false;       ///< the song counts in before recording
        MidiKeep keep = MidiKeep::merge;
        Range loop;                 ///< the loop, or the punch markers
    };

    /** A clip to put in, with the messages in it timed from its start. */
    struct MidiClip
    {
        enum class How
        {
            newClip,        ///< a clip of its own, merged into what's there if the input merges
            merged,         ///< merged into what's there
            takeOfLast      ///< another take of the clip before it (the first makes the clip)
        };

        std::vector<MidiMessage> messages;
        Range position;
        How how = How::newClip;
    };

    /** The clips the messages recorded become, in order. */
    std::vector<MidiClip> layOutMidi (std::vector<MidiMessage> recorded, const MidiFacts&);
}

} // namespace elsewhere::engine
