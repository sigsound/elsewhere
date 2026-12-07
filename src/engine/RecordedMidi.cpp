// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RecordedMidi.h"
#include "Song.h"
#include "TempoMap.h"
#include "Values.h"

#include <algorithm>

namespace elsewhere::engine::song
{
namespace
{
    constexpr int programChangeType = 0x1001, aftertouchType = 0x1004, pitchWheelType = 0x1005, channelPressureType = 0x1007;

    uint8_t byte (const RecordedEvent& e, size_t i)     { return i < e.bytes.size() ? e.bytes[i] : 0; }

    /** The current take's SEQUENCE. */
    const Node* sequenceOf (const Node& clip)
    {
        if (auto* takes = clip.firstChild ("TAKES"); takes != nullptr && takes->numChildren() > 0)
        {
            const auto take = Values::getInt (clip, "currentTake", 0);
            return take >= 0 && (size_t) take < takes->numChildren() ? &takes->child ((size_t) take) : nullptr;
        }

        return clip.firstChild ("SEQUENCE");
    }

    /** A sequence's channel. A stored channel outside 1 to 16 (0, written for none) reads back as 1, so a
        sequence on no channel takes in channel 1. */
    int channelOf (const Node& sequence)
    {
        const auto channel = Values::getInt (sequence, "channelNumber", 1);
        return channel >= 1 && channel <= 16 ? channel : 1;
    }

    /** Moves every channel message to a channel (1 to 16), as a message's channel is set. */
    void moveToChannel (std::vector<RecordedEvent>& events, int channel)
    {
        if (channel < 1 || channel > 16)
            return;

        for (auto& e : events)
            if (! e.bytes.empty() && (e.bytes[0] & 0xf0) != 0xf0)
                e.bytes[0] = (uint8_t) ((e.bytes[0] & 0xf0) | (channel - 1));
    }

    std::string hexOf (const std::vector<uint8_t>& bytes)
    {
        static const char digits[] = "0123456789abcdef";
        std::string s;

        for (auto b : bytes)
        {
            s += digits[b >> 4];
            s += digits[b & 15];
        }

        return s;
    }

    void addControl (Writer& w, const Node& sequence, double beat, int type, int value, const int* metadata = nullptr)
    {
        auto n = std::make_shared<Node> ("CONTROL");
        n->set ("b", Values::fromDouble (beat));
        n->set ("type", std::to_string (type));
        n->set ("val", std::to_string (value));

        if (metadata != nullptr)
            n->set ("metadata", std::to_string (*metadata));

        w.apply (Op::insert (sequence.path(), sequence.numChildren(), std::move (n)));
    }

    double earliest (const std::vector<RecordedEvent>& events)    { return events.empty() ? 0.0 : events.front().time; }
    double latest (const std::vector<RecordedEvent>& events)      { return events.empty() ? 0.0 : events.back().time; }
}

void importRecorded (Writer& w, const TempoMap& tempo, const Node& sequence, const std::vector<RecordedEvent>& events,
                     double startOfSource, int noteColour)
{
    const auto path = sequence.path();
    const auto firstBeat = tempo.toBeats (startOfSource);
    const auto channel = channelOf (sequence);

    for (auto& e : events)
    {
        auto* seq = w.root().at (path);

        if (seq == nullptr || e.bytes.empty())
            return;

        const auto beat = tempo.toBeats (e.time) - firstBeat;
        const auto status = e.bytes[0];

        if (status == 0xf0)
        {
            auto n = std::make_shared<Node> ("SYSEX");
            n->set ("time", Values::fromDouble (beat));
            n->set ("data", hexOf (e.bytes));
            w.apply (Op::insert (path, seq->numChildren(), std::move (n)));
            continue;
        }

        if (status >= 0xf0 || (status & 0x0f) + 1 != channel)
            continue;

        switch (status & 0xf0)
        {
            case 0x90:
                if (byte (e, 2) != 0)
                {
                    NewNote note;
                    note.pitch = byte (e, 1);
                    note.beat = beat;
                    note.length = (tempo.toBeats (e.releaseTime) - firstBeat) - beat;
                    note.velocity = byte (e, 2);
                    note.colour = noteColour;
                    addNote (w, *seq, note);
                }
                break;

            case 0xa0: { const int note = byte (e, 1); addControl (w, *seq, beat, aftertouchType, byte (e, 2) << 7, &note); break; }
            case 0xe0: addControl (w, *seq, beat, pitchWheelType, byte (e, 1) | (byte (e, 2) << 7)); break;
            case 0xb0: addControl (w, *seq, beat, byte (e, 1), byte (e, 2) << 7); break;
            case 0xc0: addControl (w, *seq, beat, programChangeType, byte (e, 1) << 7); break;
            case 0xd0: addControl (w, *seq, beat, channelPressureType, byte (e, 1) << 7); break;
            default: break;
        }
    }
}

const Node* midiClipOverlapping (const Node& track, double from, double to)
{
    for (size_t i = 0; i < track.numChildren(); ++i)
    {
        auto& c = track.child (i);

        if (! Clip::isClip (c))
            continue;

        const auto p = placeOf (c);

        if (from < p.end && p.start < to && c.hasType ("MIDICLIP"))
            return &c;
    }

    return nullptr;
}

void mergeRecorded (Writer& w, const TempoMap& tempo, const Node& clip, std::vector<RecordedEvent> events, double start, int noteColour)
{
    for (auto& e : events)
    {
        e.time += start;

        if (e.releaseTime != 0.0)
            e.releaseTime += start;
    }

    const auto path = clip.path();
    const auto from = earliest (events), to = latest (events);
    const auto place = placeOf (clip);

    if (place.start > from)
    {
        // Brought back, what's in it staying where it was in the song
        const auto newStart = std::max (0.0, from - 0.1);
        const auto movedBy = tempo.toBeats (place.start) - tempo.toBeats (newStart);
        setClipStart (w, clip, newStart, false, false);

        if (movedBy > 0)
        {
            if (auto* c = w.root().at (path))
            {
                if (auto* seq = sequenceOf (*c))
                {
                    const auto seqPath = seq->path();

                    for (size_t i = 0; i < seq->numChildren(); ++i)
                    {
                        auto* s = w.root().at (seqPath);
                        auto& ev = s->child (i);
                        const char* key = ev.hasType ("SYSEX") ? "time" : "b";

                        if (ev.hasType ("NOTE") || ev.hasType ("CONTROL") || ev.hasType ("SYSEX"))
                            setProperty (w, ev, key, Values::fromDouble (Values::getDouble (ev, key, 0.0) + movedBy));

                        // (a note moved that has no length is given a tick's, as notes moved always have been)
                        auto& moved = w.root().at (seqPath)->child (i);

                        if (moved.hasType ("NOTE") && Values::getDouble (moved, "l", 0.0) <= 0.0)
                            setProperty (w, moved, "l", Values::fromDouble (1.0 / 960.0));
                    }
                }
            }
        }
    }

    if (auto* c = w.root().at (path); c != nullptr && placeOf (*c).end < to)
        setClipEnd (w, *c, to + 0.1, true);

    auto* c = w.root().at (path);

    if (c == nullptr)
        return;

    auto* seq = sequenceOf (*c);

    if (seq == nullptr)
        return;

    moveToChannel (events, channelOf (*seq));
    const auto p = placeOf (*c);
    importRecorded (w, tempo, *seq, events, p.start - p.offset, noteColour);
}

void addRecordedTake (Writer& w, const TempoMap& tempo, const Node& clip, std::vector<RecordedEvent> events, int noteColour)
{
    const auto path = clip.path();
    const auto* takes = clip.firstChild ("TAKES");

    if (takes == nullptr)
    {
        // The clip's sequence becomes its first take
        w.apply (Op::insert (path, clip.numChildren(), std::make_shared<Node> ("TAKES")));

        auto* c = w.root().at (path);

        if (auto* seq = c->firstChild ("SEQUENCE"))
            w.moveTo (*seq, *c->firstChild ("TAKES"), c->firstChild ("TAKES")->numChildren());
    }

    auto* c = w.root().at (path);
    const auto channel = [&] { auto* s = sequenceOf (*c); return s != nullptr ? channelOf (*s) : 1; }();

    auto list = std::make_shared<Node> ("SEQUENCE");
    list->set ("ver", "1");
    list->set ("channelNumber", "1");
    takes = c->firstChild ("TAKES");
    const auto takesPath = takes->path();
    const auto index = takes->numChildren();
    w.apply (Op::insert (takesPath, index, std::move (list)));

    setProperty (w, *w.root().at (path), "currentTake", std::to_string (index));

    auto* take = &w.root().at (takesPath)->child (index);
    setProperty (w, *take, "channelNumber", std::to_string (channel));

    moveToChannel (events, channel);
    c = w.root().at (path);
    const auto p = placeOf (*c);
    importRecorded (w, tempo, w.root().at (takesPath)->child (index), events, p.start - p.offset, noteColour);
}

void setClipChannel (Writer& w, const Node& clip, int channel)
{
    if (auto* seq = sequenceOf (clip))
        setProperty (w, *seq, "channelNumber", std::to_string (channel));
}

void addClipProgram (Writer& w, const Node& clip, int program)
{
    if (auto* seq = sequenceOf (clip))
        addControl (w, *seq, 0.0, programChangeType, (program - 1) << 7);
}

} // namespace elsewhere::engine::song
