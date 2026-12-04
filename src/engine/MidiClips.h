// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"
#include "TempoMap.h"

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    A track's MIDI clips, played as the song plays: the MIDI that starts a track's chain.

    Each clip is a list of messages in seconds from the clip's start. In each block the clips
    the song is in (give or take a little, see Clip) put out their messages that fall in it,
    with their velocities scaled by the clip's level. Wherever playing starts afresh (a jump,
    or a block that begins where a clip does) a clip first sends what sets the scene: each
    channel's latest controllers, program and pitch bend up to that point, and the notes
    already held there, all just after the block's start.

    Threads: made on the main thread; process() on the audio thread.
*/
class MidiClips : public Processor
{
public:
    struct Clip
    {
        /** Where the clip sits in the song, in seconds. */
        double startSeconds = 0.0, endSeconds = 0.0;

        /** How much of the song it's looked at for: from a little before it starts (its
            head) to a little after it ends (its tail). It's looked at for 8 beats longer
            still, for whatever it started to ring on. */
        double headSeconds = 0.0, tailSeconds = 0.0;

        /** Its MIDI channels (1 to 16), from the first up to but not including the last. */
        int firstChannel = 1, endChannel = 2;

        /** Its level, as a gain for velocities, and whether it's silenced. */
        float gain = 1.0f;
        bool mute = false;

        /** Where its MIDI says it came from (see MidiBuffer); 0 to have one given. */
        uint32_t source = 0;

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

    /** The clips, in the order the track keeps them (by where they start), and the song's
        tempo map, which says where they are in beats. */
    MidiClips (std::vector<Clip>, TempoMap);
    ~MidiClips() override;

    void prepare (const ProcessSpec&) override;
    void process (ProcessContext&) override;

    int getNumClips() const noexcept        { return (int) clips.size(); }

private:
    struct Playing;
    std::vector<std::unique_ptr<Playing>> clips;    // in the order they're looked at
    TempoMap tempo;
    double sampleRate = 48000.0;
    std::vector<std::array<uint8_t, 3>> scratch;

    void play (Playing&, ProcessContext&, double start, double end);
    void setTheScene (Playing&, MidiBuffer&, double localTime);
};

} // namespace elsewhere::engine
