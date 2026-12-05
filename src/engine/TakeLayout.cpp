// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "TakeLayout.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine::TakeLayout
{
namespace
{
    int64_t toSamples (double seconds, double sampleRate) noexcept
    {
        return static_cast<int64_t> (seconds * sampleRate + (seconds >= 0.0 ? 0.5 : -0.5));
    }

    /** v held between lo and hi, lo winning if they cross. */
    double limit (double lo, double hi, double v) noexcept
    {
        return v < lo ? lo : (hi < v ? hi : v);
    }

    /** A clip's place: where it sits, and where in its source it starts. */
    struct Place
    {
        Range time;
        double offset = 0.0;

        void set (Range t, double o)
        {
            time.start = std::max (0.0, t.start);
            time.end = std::max (time.start, t.end);
            offset = std::max (0.0, o);
        }

        /** Moves the start, keeping the end; keeping the audio where it was in the song if
            keepInPlace, else sliding it along with the start. */
        void moveStart (double newStart, bool keepInPlace)
        {
            const auto delta = std::max (0.0, newStart) - time.start;
            set ({ time.start + delta, time.end }, keepInPlace ? offset + delta : offset);
        }

        void moveEnd (double newEnd)
        {
            set ({ time.start, std::max (time.start, newEnd) }, offset);
        }
    };
}

//==============================================================================
AudioLayout layOutAudio (const AudioFacts& f)
{
    AudioLayout l;

    if (f.sampleRate <= 0.0)
        return l;

    const auto fileSeconds = static_cast<double> (f.fileSamples) / f.sampleRate;

    if (fileSeconds <= 0.001)
        return l;

    const auto length = std::min (fileSeconds, f.stoppedAt - f.punchIn);

    if (length <= 0.01)
    {
        if (! f.hitThreshold)
            l.outcome = AudioLayout::Outcome::neverHitThreshold;
        else if (f.punching && f.punchIn >= f.stoppedAt)
            l.outcome = AudioLayout::Outcome::neverReachedPunchIn;
        else
            l.outcome = AudioLayout::Outcome::tooShort;

        return l;
    }

    if (f.looping)
    {
        // The first pass stays in the recorded file, cut down to a loop long; each pass after
        // it gets a file of its own, if there's a tenth of a second of it
        const auto loopLength = f.loop.end - f.loop.start;
        l.passes.push_back ({ 0, std::min (toSamples (loopLength, f.sampleRate), f.fileSamples) });

        for (int pass = 1;; ++pass)
        {
            const auto start = loopLength * pass;
            const auto end = std::min (loopLength * (pass + 1), fileSeconds);

            if (end - start < 0.1)
                break;

            l.passes.push_back ({ toSamples (start, f.sampleRate), toSamples (end, f.sampleRate) });
        }
    }

    auto end = f.punchIn + length;

    if (f.punching || f.looping)
        end = limit (f.punchIn + 0.5, f.loop.end, end);

    Place place;

    if (f.replacing && f.punching)
    {
        // Everything from the punch-in marker goes, even if the take starts before it
        l.clear = Range { f.loop.start, end };
        place.set ({ f.loop.start, end }, 0.0);
        place.moveStart (f.punchIn, false);
    }
    else
    {
        if (f.replacing)
            l.clear = Range { f.punchIn, end };

        place.set ({ f.punchIn, end }, 0.0);
    }

    if (f.punching)
    {
        // Only what's between the markers is heard
        if (place.time.start < f.loop.start)
            place.moveStart (f.loop.start, true);

        if (place.time.end > f.loop.end && place.time.start < f.loop.end - 0.1)
            place.moveEnd (f.loop.end);
    }

    l.outcome = AudioLayout::Outcome::clip;
    l.clip = place.time;
    l.offset = place.offset;
    return l;
}

bool writePasses (AudioReader& reader, const std::vector<Samples>& passes,
                  const std::function<std::unique_ptr<RecordingFile> (size_t)>& makeFile)
{
    const auto numChannels = reader.getNumChannels();
    constexpr int chunk = 1 << 15;
    std::vector<std::vector<float>> buffer (static_cast<size_t> (std::max (0, numChannels)), std::vector<float> (chunk));
    std::vector<float*> pointers;

    for (auto& b : buffer)
        pointers.push_back (b.data());

    for (size_t p = 0; p < passes.size(); ++p)
    {
        if (passes[p].length() <= 0)
            return false;

        auto file = makeFile (p);

        if (file == nullptr)
            continue;

        for (auto pos = passes[p].start; pos < passes[p].end;)
        {
            const auto n = static_cast<int> (std::min<int64_t> (chunk, passes[p].end - pos));

            if (! reader.read (pointers.data(), numChannels, pos, n)
                 || ! file->write (pointers.data(), numChannels, n))
                return false;

            pos += n;
        }
    }

    return true;
}

//==============================================================================
namespace
{
    bool isNoteOn (const MidiMessage& m) noexcept
    {
        return m.bytes.size() >= 3 && (m.bytes[0] & 0xf0) == 0x90 && m.bytes[2] != 0;
    }

    bool isNoteOff (const MidiMessage& m) noexcept
    {
        return ! m.bytes.empty()
                && ((m.bytes[0] & 0xf0) == 0x80
                     || (m.bytes.size() >= 3 && (m.bytes[0] & 0xf0) == 0x90 && m.bytes[2] == 0));
    }

    int channelOf (const MidiMessage& m) noexcept
    {
        return ! m.bytes.empty() && (m.bytes[0] & 0xf0) != 0xf0 ? (m.bytes[0] & 0x0f) + 1 : 0;
    }

    int noteOf (const MidiMessage& m) noexcept
    {
        return m.bytes.size() > 1 ? m.bytes[1] : 0;
    }

    MidiMessage noteOff (int channel, int note, double time)
    {
        const uint8_t bytes[] = { static_cast<uint8_t> (0x80 | ((channel - 1) & 0x0f)), static_cast<uint8_t> (note & 0x7f), 0 };
        return { time, bytes, 3 };
    }

    /** Messages in time order, each note-on knowing the note-off that ends it. */
    class Sequence
    {
    public:
        struct Event
        {
            MidiMessage message;
            Event* off = nullptr;
            bool dropped = false;
        };

        size_t size() const noexcept            { return events.size(); }
        Event& operator[] (size_t i) noexcept   { return *events[i]; }

        /** Adds it after everything at or before its time. */
        void add (MidiMessage m)
        {
            auto e = std::make_unique<Event>();
            e->message = std::move (m);
            const auto t = e->message.time;
            auto i = events.size();

            while (i > 0 && events[i - 1]->message.time > t)
                --i;

            events.insert (events.begin() + static_cast<std::ptrdiff_t> (i), std::move (e));
        }

        void append (MidiMessage m)
        {
            auto e = std::make_unique<Event>();
            e->message = std::move (m);
            events.push_back (std::move (e));
        }

        void sort()
        {
            std::stable_sort (events.begin(), events.end(),
                              [] (const auto& a, const auto& b) { return a->message.time < b->message.time; });
        }

        /** Pairs each note-on with the next note-off for the same note; if the note's played
            again first, a note-off is put in just before that. */
        void pairNotes()
        {
            for (size_t i = 0; i < events.size(); ++i)
            {
                auto& on = *events[i];

                if (! isNoteOn (on.message))
                    continue;

                on.off = nullptr;
                const auto note = noteOf (on.message);
                const auto channel = channelOf (on.message);

                for (size_t j = i + 1; j < events.size(); ++j)
                {
                    auto& m = events[j]->message;

                    if (noteOf (m) != note || channelOf (m) != channel)
                        continue;

                    if (isNoteOff (m))
                    {
                        on.off = events[j].get();
                        break;
                    }

                    if (isNoteOn (m))
                    {
                        auto e = std::make_unique<Event>();
                        e->message = noteOff (channel, note, m.time);
                        on.off = e.get();
                        events.insert (events.begin() + static_cast<std::ptrdiff_t> (j), std::move (e));
                        break;
                    }
                }
            }
        }

        void removeDropped()
        {
            events.erase (std::remove_if (events.begin(), events.end(), [] (const auto& e) { return e->dropped; }), events.end());
        }

        std::vector<MidiMessage> take (double timeOffset = 0.0)
        {
            std::vector<MidiMessage> out;
            out.reserve (events.size());

            for (auto& e : events)
            {
                out.push_back (std::move (e->message));
                out.back().time += timeOffset;
            }

            events.clear();
            return out;
        }

    private:
        std::vector<std::unique_ptr<Event>> events;
    };

    std::vector<MidiClip> layOutLoop (Sequence& recorded, const MidiFacts& f)
    {
        std::vector<MidiClip> clips;
        std::optional<MidiClip> replacement;
        const auto loopLength = f.loop.end - f.loop.start;
        const auto maxPasses = 2 + static_cast<int> ((f.stoppedAt - f.start) / loopLength);

        // Each pass is folded back onto the loop: notes held over its start begin with it,
        // and notes held past its end stop there
        for (int pass = 0; pass < maxPasses; ++pass)
        {
            Sequence sequence;
            const auto passStart = f.loop.start + loopLength * pass;
            const auto passEnd = passStart + loopLength;

            for (size_t i = 0; i < recorded.size(); ++i)
            {
                auto& m = recorded[i].message;

                if (isNoteOn (m))
                {
                    auto s = m.time;
                    auto e = recorded[i].off != nullptr ? recorded[i].off->message.time : s;

                    if (e > passStart && s < passEnd)
                    {
                        s = s < passStart ? 0.0 : std::fmod (s - f.loop.start, loopLength);
                        e = e > passEnd ? loopLength : std::fmod (e - f.loop.start, loopLength);

                        auto copy = m;
                        copy.time = s;
                        sequence.add (std::move (copy));
                        sequence.add (noteOff (channelOf (m), noteOf (m), e));
                    }
                }
                else if (! isNoteOff (m))
                {
                    if (m.time >= passStart && m.time < passEnd)
                    {
                        auto copy = m;
                        copy.time = std::fmod (m.time - f.loop.start, loopLength);
                        sequence.add (std::move (copy));
                    }
                }
            }

            if (sequence.size() == 0)
                continue;

            sequence.pairNotes();
            MidiClip clip { sequence.take(), f.loop, MidiClip::How::newClip };

            switch (f.keep)
            {
                case MidiKeep::takes:
                    // The first pass makes the clip, and the rest are its takes
                    clip.how = clips.empty() ? MidiClip::How::newClip : MidiClip::How::takeOfLast;
                    clips.push_back (std::move (clip));
                    break;

                case MidiKeep::replace:
                    // The last pass played is what's kept
                    replacement = std::move (clip);
                    break;

                case MidiKeep::merge:
                    clip.how = MidiClip::How::merged;
                    clips.push_back (std::move (clip));
                    break;
            }
        }

        if (replacement)
            clips.push_back (std::move (*replacement));

        return clips;
    }

    std::vector<MidiClip> layOutOnce (Sequence& recorded, const MidiFacts& f)
    {
        auto start = f.start;
        auto end = f.stoppedAt;
        auto latest = end + 0.5;

        if (f.punching)
        {
            if (start < f.loop.end)
            {
                if (end <= f.loop.start)
                    return {};      // it never got as far as the punch-in

                start = std::max (start, f.loop.start);
                end = limit (start + 0.1, f.loop.end, end);
                latest = end;
            }
            else if (f.countIn)
            {
                start = std::max (start, f.loop.start);
            }
        }

        // Notes held over the start begin with the clip, and notes still held at the end stop
        // there; anything else outside goes
        std::vector<MidiMessage> offsToAdd;

        for (size_t i = recorded.size(); i-- > 0;)
        {
            auto& e = recorded[i];
            auto& m = e.message;

            if (m.time < start && isNoteOn (m) && (e.off == nullptr || e.off->message.time > start))
                m.time = start;

            if ((m.time < start || m.time > latest) && ! isNoteOff (m))
            {
                e.dropped = true;

                if (e.off != nullptr)
                    e.off->dropped = true;
            }
            else if (m.time < end && isNoteOn (m))
            {
                if (e.off == nullptr)
                    offsToAdd.push_back (noteOff (channelOf (m), noteOf (m), end));
                else if (e.off->message.time > end)
                    e.off->message.time = end;
            }
        }

        recorded.removeDropped();

        for (auto& m : offsToAdd)
            recorded.add (std::move (m));

        recorded.sort();
        recorded.pairNotes();

        if (recorded.size() == 0)
            return {};

        std::vector<MidiClip> clips;
        clips.push_back ({ recorded.take (-start), { start, end }, MidiClip::How::newClip });
        return clips;
    }
}

std::vector<MidiClip> layOutMidi (std::vector<MidiMessage> messages, const MidiFacts& f)
{
    Sequence recorded;

    for (auto& m : messages)
        recorded.append (std::move (m));

    recorded.pairNotes();

    if (f.looping && f.stoppedAt > f.loop.end && f.loop.end > f.loop.start)
        return layOutLoop (recorded, f);

    return layOutOnce (recorded, f);
}

} // namespace elsewhere::engine::TakeLayout
