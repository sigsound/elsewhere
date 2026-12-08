// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioReader.h"
#include "MpeScene.h"
#include "Processor.h"
#include "TempoMap.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace elsewhere::engine
{
class BeatAudio;
namespace Session { class LoopingMidi; }

//==============================================================================
/**
    A track's clips, played as the song plays: what starts a track's chain.

    A MIDI clip is a list of messages in seconds from the clip's start. In each block the
    clips the song is in (give or take a little, see Midi) put out their messages that fall
    in it, with their velocities scaled by the clip's level. Wherever playing starts afresh (a
    jump, or a block that begins where a clip does) a clip first sends what sets the scene:
    each channel's latest controllers, program and pitch bend up to that point, and the notes
    already held there, all just after the block's start.

    A clip can instead be played in beats (`Midi::inBeats`, `Audio::inBeats`): its MIDI or its
    file's sound timed to the song's beats as it plays, from its offset and round its loop,
    audio stretched to the song's tempo (see Session::LoopingMidi and BeatAudio).

    An audio clip plays part of a file: from its offset, looping if it has a loop, at its
    speed (resampled, pitch and all), at its level and pan, with its fades. Where the song
    jumps or a read fails, it fades from where it was over 40 samples, so nothing clicks.
    Clips with fewer channels than the most any clip on the track has are copied across
    them (a mono clip beside stereo ones plays in both).

    Threads: made on the main thread; process() on the audio thread.
*/
class Clips : public Processor
{
public:
    struct Midi
    {
        /** Where the clip sits in the song, in seconds. */
        double startSeconds = 0.0, endSeconds = 0.0;

        /** How much of the song it's looked at for: from a little before it starts (its
            head) to a little after it ends (its tail). It's looked at for 8 beats longer
            still, for whatever it started to ring on. */
        double headSeconds = 0.0, tailSeconds = 0.0;

        /** Its MIDI channels (1 to 16), from the first up to but not including the last. */
        int firstChannel = 1, endChannel = 2;

        /** Whether its notes have expression of their own (MPE), each on a member channel
            (2 to 16) besides its own: a note already held where it starts playing afresh is
            started again with the expression it started with, then the expression it has
            reached. */
        bool mpe = false;

        /** Its level, as a gain for velocities, and whether it's silenced. */
        float gain = 1.0f;
        bool mute = false;

        /** Where its MIDI says it came from (see MidiBuffer); 0 to have one given. */
        uint32_t source = 0;

        /** Played in beats instead: what plays it, given where it sits in the song's beats.
            Its messages, channels and level are then the player's, not these. */
        std::shared_ptr<Session::LoopingMidi> inBeats;

        /** Adds a message, in seconds from the clip's start. Add them in time order. */
        void add (const uint8_t* data, size_t size, double seconds);
        void add (std::initializer_list<uint8_t> message, double seconds)   { add (message.begin(), message.size(), seconds); }

        /** Pairs each note-on with the note-off that ends it, adding a note-off where another
            note-on of the same note comes first. Done when the clip is played; call it to
            look at the result. */
        void matchNotes();

        struct Event
        {
            double time = 0.0;
            uint32_t offset = 0, size = 0;
            int noteOff = -1;       ///< for a note-on, the index of the note-off that ends it
        };

        std::vector<Event> events;
        std::vector<uint8_t> bytes;

        const uint8_t* data (const Event& e) const noexcept     { return bytes.data() + e.offset; }
    };

    /** How a fade's level moves over it. */
    enum class Curve { linear = 1, convex, concave, sCurve };

    /** Multiplies part of each channel by a fade's curve, from one point along it (0 to 1) to
        another, as clips' fades always have been. */
    static void applyFade (float* const* channels, int numChannels, int from, int num, Curve, float startAlpha, float endAlpha);

    struct Audio
    {
        /** Where the clip sits in the song, and how much more of the song it's looked at for
            either side (as Midi). */
        double startSeconds = 0.0, endSeconds = 0.0;
        double headSeconds = 0.0, tailSeconds = 0.0;

        /** Where in the file (in seconds of it, played at its own rate) the clip's start is. */
        double offsetSeconds = 0.0;

        /** The part of the file that loops, in seconds of it at the clip's speed; none if
            it's empty. */
        double loopStartSeconds = 0.0, loopEndSeconds = 0.0;

        /** How fast it plays the file: 2 is twice as fast (and an octave up). */
        double speed = 1.0;

        /** The file, and which of its channels the clip plays, in order (one or two). */
        std::shared_ptr<AudioReader> reader;
        std::vector<int> channels;

        /** Played in beats instead: what plays it (its file, channels, level and all), given
            where it sits in the song's beats. Its offset, loop, speed, reader and level are
            then the player's, not these; its channels must be the player's. */
        std::shared_ptr<BeatAudio> inBeats;

        /** Its level, read each block: a gain (0 while it's muted) and a pan (-1 to 1, used
            by a stereo clip only). */
        struct Level { float gain = 1.0f, pan = 0.0f; };
        std::function<Level()> level;

        /** Its fades, in the song's seconds. A clip with neither fades nothing, nor cuts what's
            outside it. */
        double fadeInStart = 0.0, fadeInEnd = 0.0, fadeOutStart = 0.0, fadeOutEnd = 0.0;
        Curve fadeInCurve = Curve::linear, fadeOutCurve = Curve::linear;
    };

    explicit Clips (TempoMap);
    ~Clips() override;

    /** Adds clips, in the order the track keeps them. Before it's prepared. */
    void add (Midi);
    void add (Audio);

    /** How many channels of sound it makes: the most any audio clip has (0 for none). */
    int getNumChannels() const noexcept     { return numChannels; }
    int getNumClips() const noexcept        { return (int) clips.size(); }

    void prepare (const ProcessSpec&) override;
    void process (ProcessContext&) override;

private:
    struct Playing;
    struct Sound;
    std::vector<std::unique_ptr<Playing>> clips;    // in the order they're looked at
    TempoMap tempo;
    double sampleRate = 48000.0;
    int numChannels = 0;
    uint32_t nextSource = 0x4d430000;
    std::vector<std::array<uint8_t, 3>> scratch;
    std::vector<mpe::Message> mpeScratch;
    std::vector<std::vector<float>> temp;           // one clip's sound, before it's added
    std::vector<float*> tempChannels;

    void insert (std::unique_ptr<Playing>);
    void play (Playing&, ProcessContext&, double start, double end);
    void playInBeats (Playing&, ProcessContext&, double start, double end);
    void setTheScene (Playing&, MidiBuffer&, double localTime);
    void playAudio (Playing&, ProcessContext&);
};

} // namespace elsewhere::engine
