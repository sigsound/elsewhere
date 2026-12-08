// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Session.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>

namespace elsewhere::engine::Session
{
namespace
{
    std::atomic<int64_t> slotBlocks { 0 };
    std::atomic<uint32_t> nextSource { 0x53430000 };

    uint8_t byteOf (const uint8_t* d, uint32_t size, uint32_t i) noexcept     { return i < size ? d[i] : 0; }

    /** As MIDI messages are read for playing: a note-on has a velocity, a note-off is either
        kind, and the channel is 1 to 16 (0 for a system message). */
    bool isNoteOn (const uint8_t* d, uint32_t size) noexcept    { return (byteOf (d, size, 0) & 0xf0) == 0x90 && byteOf (d, size, 2) != 0; }

    bool isNoteOff (const uint8_t* d, uint32_t size) noexcept
    {
        const auto kind = byteOf (d, size, 0) & 0xf0;
        return kind == 0x80 || (kind == 0x90 && byteOf (d, size, 2) == 0);
    }

    int channelOf (const uint8_t* d, uint32_t size) noexcept
    {
        const auto status = byteOf (d, size, 0);
        return (status & 0xf0) != 0xf0 ? (status & 0x0f) + 1 : 0;
    }

    /** The same, for three-byte messages only, as a pass round the loop matches its notes. */
    bool isShortNoteOn (const uint8_t* d, uint32_t size) noexcept     { return size == 3 && isNoteOn (d, size); }
    bool isShortNoteOff (const uint8_t* d, uint32_t size) noexcept    { return size == 3 && isNoteOff (d, size); }

    /** Scales a note's velocity, rounded to the nearest (halves to even) and kept to 0..127. */
    void scaleVelocity (uint8_t* d, uint32_t size, float factor) noexcept
    {
        const auto kind = size > 0 ? (d[0] & 0xf0) : 0;

        if ((kind == 0x90 || kind == 0x80) && size > 2)
        {
            double rounded = (double) (factor * (float) d[2]) + 6755399441055744.0;
            int64_t bits;
            std::memcpy (&bits, &rounded, sizeof (bits));
            d[2] = (uint8_t) std::clamp ((int) (int32_t) bits, 0, 127);
        }
    }

    void addNoteOff (MidiBuffer& out, int channel, int note, double time, uint32_t source)
    {
        const uint8_t off[3] = { (uint8_t) (0x80 | ((channel - 1) & 0x0f)), (uint8_t) (note & 127), 0 };
        out.add (off, 3, time, source);
    }

    void addController (MidiBuffer& out, int channel, int number, int value, double time, uint32_t source)
    {
        const uint8_t cc[3] = { (uint8_t) (0xb0 | ((channel - 1) & 0x0f)), (uint8_t) (number & 127), (uint8_t) (value & 127) };
        out.add (cc, 3, time, source);
    }

    uint64_t hashIn (uint64_t h, const void* data, size_t size) noexcept
    {
        auto* b = static_cast<const uint8_t*> (data);

        for (size_t i = 0; i < size; ++i)
            h = (h ^ b[i]) * 1099511628211ull;

        return h;
    }

    template <typename T>
    uint64_t hashIn (uint64_t h, const T& v) noexcept     { return hashIn (h, &v, sizeof (v)); }

    constexpr uint64_t hashStart = 14695981039346656037ull;

    //==============================================================================
    /** A sequence's messages with each note-on matched to the note-off that ends it, a
        note-off put in where another of the same note starts first. */
    struct Matched
    {
        struct Item
        {
            double time = 0.0;
            uint32_t offset = 0, size = 0;
            int noteOff = -1;
        };

        std::vector<Item> items;
        std::vector<uint8_t> bytes;

        const uint8_t* data (const Item& i) const noexcept    { return bytes.data() + i.offset; }

        /** Inserted after every message at the same time or earlier. */
        void insert (const uint8_t* d, uint32_t size, double time)
        {
            const Item item { time, (uint32_t) bytes.size(), size, -1 };
            bytes.insert (bytes.end(), d, d + size);

            auto i = items.size();

            while (i > 0 && items[i - 1].time > time)
                --i;

            items.insert (items.begin() + (std::ptrdiff_t) i, item);
        }

        void matchPairs()
        {
            for (size_t i = 0; i < items.size(); ++i)
            {
                const auto* d = data (items[i]);
                const auto size = items[i].size;

                if (! isNoteOn (d, size))
                    continue;

                items[i].noteOff = -1;
                const auto note = byteOf (d, size, 1);
                const auto channel = channelOf (d, size);

                for (size_t j = i + 1; j < items.size(); ++j)
                {
                    const auto* d2 = data (items[j]);
                    const auto size2 = items[j].size;

                    if (byteOf (d2, size2, 1) != note || channelOf (d2, size2) != channel)
                        continue;

                    if (isNoteOff (d2, size2))
                    {
                        items[i].noteOff = (int) j;
                        break;
                    }

                    if (isNoteOn (d2, size2))
                    {
                        const uint8_t off[3] = { (uint8_t) (0x80 | ((channel - 1) & 0x0f)), note, 0 };
                        const Item e { items[j].time, (uint32_t) bytes.size(), 3, -1 };
                        bytes.insert (bytes.end(), off, off + 3);
                        items.insert (items.begin() + (std::ptrdiff_t) j, e);

                        for (auto& other : items)
                            if (other.noteOff >= (int) j)
                                ++other.noteOff;

                        items[i].noteOff = (int) j;
                        break;
                    }
                }
            }
        }
    };

    /** Cuts a sequence to a loop: notes running over its ends shortened to fit (and dropped if
        nothing's left of them), everything else outside it left out. */
    Sequence cutToLoop (const Sequence& in, Beats loop)
    {
        Matched source;

        for (auto& e : in.events)
        {
            source.items.push_back ({ e.time, (uint32_t) source.bytes.size(), e.size, -1 });
            source.bytes.insert (source.bytes.end(), in.data (e), in.data (e) + e.size);
        }

        source.matchPairs();

        Matched cut;

        for (auto& item : source.items)
        {
            const auto* d = source.data (item);

            if (item.noteOff >= 0 && isNoteOn (d, item.size))
            {
                const auto& off = source.items[(size_t) item.noteOff];
                auto start = item.time, end = off.time;

                if (end < loop.start)
                    continue;

                if (start >= loop.end)
                    break;

                start = std::max (start, loop.start);
                end = std::min (end, loop.end);

                if (end <= start)
                    continue;

                cut.insert (d, item.size, start);
                cut.insert (source.data (off), off.size, end);
            }
            else if (! isNoteOff (d, item.size))
            {
                if (item.time >= loop.end)
                    break;

                if (item.time < loop.start)
                    continue;

                cut.insert (d, item.size, item.time);
            }
        }

        cut.matchPairs();
        std::stable_sort (cut.items.begin(), cut.items.end(), [] (auto& a, auto& b) { return a.time < b.time; });

        Sequence out;

        for (auto& item : cut.items)
            out.add (cut.data (item), item.size, item.time);

        return out;
    }

    //==============================================================================
    /** What brings a channel up to where a pass round the loop is at a time: its controllers,
        program and pitch bend so far. Some go at the time they were (in beats, as they're
        found), the rest at the block's start. */
    struct ChannelScene
    {
        std::optional<uint32_t> pitchWheel;
        std::optional<uint8_t> controllers[128];
        std::optional<uint8_t> program, bankLsb, bankMsb;

        enum class Kind { rpn, nrpn };
        std::optional<uint8_t> rpnLsb, rpnMsb, nrpnLsb, nrpnMsb, sentLsb, sentMsb;
        Kind sentKind = Kind::rpn, newestKind = Kind::rpn;

        template <typename Add>
        void sendParameterNumber (double time, Add&& add)
        {
            const auto msb = newestKind == Kind::rpn ? rpnMsb : nrpnMsb;
            const auto lsb = newestKind == Kind::rpn ? rpnLsb : nrpnLsb;

            if ((sentKind == newestKind && sentMsb == msb && sentLsb == lsb) || ! msb.has_value() || ! lsb.has_value())
                return;

            add (0xb0, newestKind == Kind::rpn ? 0x65 : 0x63, *msb, 3, time);
            add (0xb0, newestKind == Kind::rpn ? 0x64 : 0x62, *lsb, 3, time);
            sentKind = newestKind;
            sentMsb = msb;
            sentLsb = lsb;
        }
    };
}

//==============================================================================
void ActiveNotes::reset() noexcept                          { std::memset (channels, 0, sizeof (channels)); }

bool ActiveNotes::isActive (int channel, int note) const noexcept
{
    return note >= 0 && note < 128 && channel > 0 && channel <= 16 && (channels[note] & (1u << (channel - 1))) != 0;
}

void ActiveNotes::start (int channel, int note) noexcept
{
    if (note >= 0 && note < 128 && channel > 0 && channel <= 16)
        channels[note] = (uint16_t) (channels[note] | (1u << (channel - 1)));
}

void ActiveNotes::clear (int channel, int note) noexcept
{
    if (note >= 0 && note < 128 && channel > 0 && channel <= 16)
        channels[note] = (uint16_t) (channels[note] & ~(1u << (channel - 1)));
}

bool ActiveNotes::any() const noexcept
{
    uint16_t all = 0;

    for (auto c : channels)
        all = (uint16_t) (all | c);

    return all != 0;
}

void noteOffs (ActiveNotes& notes, MidiBuffer& out, uint32_t source, double time, bool playing)
{
    int channels = 0;

    for (int note = 0; note < 128; ++note)
        for (int c = 0; c < 16; ++c)
            if ((notes.channels[note] & (1u << c)) != 0)
            {
                channels |= 1 << (c + 1);
                addNoteOff (out, c + 1, note, time, source);
            }

    notes.reset();

    for (int c = 1; c <= 16; ++c)
    {
        if ((channels & (1 << c)) == 0)
            continue;

        addController (out, c, 66, 0, time, source);
        addController (out, c, 64, 0, time, source);

        // All notes off only while stopped: some instruments ignore notes after one
        if (! playing)
            addController (out, c, 123, 0, time, source);
    }
}

void Sequence::add (const uint8_t* d, size_t size, double time)
{
    events.push_back ({ time, (uint32_t) bytes.size(), (uint32_t) size });
    bytes.insert (bytes.end(), d, d + size);
}

double Quantise::roundToNearest (double beat) const noexcept
{
    const double beats = fraction * std::floor (beat / fraction + 0.5);
    return proportion == 1.0 ? beats : beat + proportion * (beats - beat);
}

bool Groove::isActive() const noexcept
{
    if (notesPerBeat <= 0)
        return false;

    for (auto l : latenesses)
        if (l != 0.0)
            return true;

    return false;
}

double Groove::apply (double beat) const noexcept
{
    const auto numNotes = (int) latenesses.size();
    const double step = std::floor (beat * notesPerBeat);
    const double into = beat * notesPerBeat - step;
    auto index = (long long) step % numNotes;

    if (index < 0)
        index += numNotes;

    const double lateness = latenesses[(size_t) index];
    const double next = latenesses[(size_t) ((index + 1) % numNotes)];
    const double start = step + 0.5 * lateness;
    return (start + into * (1.0 + 0.5 * (next - lateness))) / notesPerBeat;
}

//==============================================================================
LoopingMidi::LoopingMidi (Clip c, std::shared_ptr<Kept> k)
    : clip (std::move (c))
{
    if (k == nullptr)
        k = std::make_shared<Kept>();

    messages = clip.loop.length() > 0.0 ? cutToLoop (clip.sequence, clip.loop) : clip.sequence;
    clip.sequence = {};

    auto contentHash = hashIn (hashStart, clip.range.start);
    contentHash = hashIn (contentHash, clip.loop.start);
    contentHash = hashIn (contentHash, clip.loop.end);
    contentHash = hashIn (contentHash, clip.offset);
    contentHash = hashIn (contentHash, clip.quantise.enabled);
    contentHash = hashIn (contentHash, clip.quantise.fraction);
    contentHash = hashIn (contentHash, clip.quantise.proportion);
    contentHash = hashIn (contentHash, clip.groove.notesPerBeat);
    contentHash = hashIn (contentHash, clip.mpe);

    for (auto l : clip.groove.latenesses)
        contentHash = hashIn (contentHash, l);

    auto sequenceHash = hashStart;

    for (auto& e : messages.events)
    {
        sequenceHash = hashIn (sequenceHash, e.time);
        sequenceHash = hashIn (sequenceHash, messages.data (e), e.size);
    }

    // Carrying on from the clip as the last graph played it, if it did: the notes it held and
    // where it was launched. If what it plays has changed, the notes it no longer has stop
    if (k->notes != nullptr)
    {
        notes = k->notes;
        dynamicOffset = k->dynamicOffset;
        source = k->source;
        shouldSendStaleNoteOffs = sequenceHash != k->sequenceHash || contentHash != k->contentHash;
    }
    else
    {
        notes = std::make_shared<ActiveNotes>();
        dynamicOffset = std::make_shared<double> (0.0);
        source = ++nextSource;
        shouldSetScene = true;
        shouldSendStaleNoteOffs = true;

        k->notes = notes;
        k->dynamicOffset = dynamicOffset;
        k->source = source;
    }

    k->contentHash = contentHash;
    k->sequenceHash = sequenceHash;

    const auto level = clip.level ? clip.level() : Level {};
    wasMute = level.mute;

    current.reserve (messages.events.size());
    noteOffMap.reserve (messages.events.size());
    scratch.reserve (16 * 140);
    cleaned.reserve (16 * 140 + messages.events.size());
    mpeScratch.reserve (16 * 7);
    unmoved.reserve (messages.events.size());

    cacheSequence (0.0, std::nullopt);
}

void LoopingMidi::setDynamicOffset (double beats) noexcept
{
    // Unless it's the same to within rounding
    const auto difference = std::abs (*dynamicOffset - beats);

    if (difference <= std::numeric_limits<double>::min()
         || difference <= std::numeric_limits<double>::epsilon() * std::max (std::abs (beats), std::abs (*dynamicOffset)))
        return;

    *dynamicOffset = beats;
}

void LoopingMidi::killActiveNotes (MidiBuffer& out, double time, bool playing)
{
    noteOffs (*notes, out, source, time, playing);
}

//==============================================================================
void LoopingMidi::cacheSequence (double offset, std::optional<Beats> clipTo)
{
    const auto& bytes = messages;

    auto noteOn = [&] (const Sequence::Event& e)    { return isShortNoteOn (bytes.data (e), e.size); };
    auto noteOff = [&] (const Sequence::Event& e)   { return isShortNoteOff (bytes.data (e), e.size); };

    auto makeNoteOffMap = [&]
    {
        noteOffMap.clear();

        for (size_t i = 0; i < current.size(); ++i)
        {
            if (! noteOn (current[i]))
                continue;

            const auto* d = bytes.data (current[i]);

            for (size_t j = i + 1; j < current.size(); ++j)
            {
                const auto* d2 = bytes.data (current[j]);

                if (noteOff (current[j]) && d2[1] == d[1] && (d2[0] & 0x0f) == (d[0] & 0x0f))
                {
                    noteOffMap.emplace_back (i, j);
                    break;
                }
            }
        }
    };

    auto noteOffIndex = [&] (size_t i) -> std::optional<size_t>
    {
        for (auto& m : noteOffMap)
            if (m.first == i)
                return m.second;

        return std::nullopt;
    };

    current.clear();

    for (auto& e : messages.events)
        current.push_back ({ e.time + offset, e.offset, e.size });

    makeNoteOffMap();

    // Where everything was before its notes are moved (for each note's expression to move with it)
    const bool movesNotes = clip.quantise.enabled || clip.groove.isActive();

    if (clip.mpe && movesNotes)
    {
        unmoved.clear();

        for (auto& e : current)
            unmoved.push_back (e.time);
    }

    // Quantised: each note starts on the grid, keeping its length
    if (clip.quantise.enabled)
    {
        for (size_t index = current.size(); index-- > 0;)
        {
            auto& e = current[index];

            if (! noteOn (e))
                continue;

            const auto onTime = clip.quantise.roundToNearest (e.time);

            if (auto off = noteOffIndex (index))
                current[*off].time = onTime + (current[*off].time - e.time) - 0.00001;

            e.time = onTime;
        }
    }

    // With a groove: its notes' starts and ends moved to its feel
    if (clip.groove.isActive())
        for (auto& e : current)
            if (noteOn (e) || noteOff (e))
                e.time = clip.groove.apply (e.time);

    // A note with expression of its own takes it along: what's on its channel from its start
    // up to its end moves as its start did (and goes no later than its end)
    if (clip.mpe && movesNotes)
    {
        for (auto& [on, off] : noteOffMap)
        {
            const auto* d = bytes.data (current[on]);
            const auto channel = d[0] & 0x0f;
            const auto from = unmoved[on], to = unmoved[off];
            const auto moved = current[on].time - from;

            for (size_t i = 0; i < current.size(); ++i)
            {
                auto& e = current[i];
                const auto* m = bytes.data (e);

                if (i == on || i == off || e.size == 0 || e.size > 3 || m[0] >= 0xf0 || (m[0] & 0x0f) != channel
                     || noteOn (e) || noteOff (e))
                    continue;

                if (unmoved[i] >= from && unmoved[i] < to)
                    e.time = std::min (unmoved[i] + moved, current[off].time);
            }
        }
    }

    std::stable_sort (current.begin(), current.end(), [] (auto& a, auto& b) { return a.time < b.time; });

    // Cut to the pass round the loop: notes moved outside it pulled back in, and dropped if
    // that leaves nothing of them
    if (clipTo.has_value() && ! clipTo->isEmpty())
    {
        makeNoteOffMap();
        constexpr auto drop = std::numeric_limits<double>::lowest();

        auto expression = [&] (const Sequence::Event& e)
        {
            const auto* m = bytes.data (e);
            const auto channel = (m[0] & 0x0f) + 1;
            return clip.mpe && e.size > 0 && e.size <= 3 && m[0] < 0xf0
                    && channel >= mpe::firstChannel && channel < mpe::endChannel;
        };

        for (auto& e : current)
            if (noteOn (e) || noteOff (e) || expression (e))
                e.time = std::clamp (e.time, clipTo->start, clipTo->end);

        for (size_t index = current.size(); index-- > 0;)
        {
            if (! noteOn (current[index]))
                continue;

            if (auto off = noteOffIndex (index))
            {
                if (*off < index)
                    continue;

                if (current[*off].time - current[index].time > 0.0)
                    continue;

                current[*off].time = drop;
                current[index].time = drop;
            }
        }

        current.erase (std::remove_if (current.begin(), current.end(), [] (auto& e) { return e.time == drop; }), current.end());
    }

    makeNoteOffMap();
    cachedOffset = offset;
}

void LoopingMidi::setSequenceTime (double pos)
{
    const auto n = current.size();

    if (n == 0)
        return;

    currentIndex = std::min (currentIndex, n - 1);

    if (current[currentIndex].time >= pos)
    {
        while (currentIndex > 0 && current[currentIndex - 1].time >= pos)
            --currentIndex;
    }
    else
    {
        while (currentIndex < n && current[currentIndex].time < pos)
            ++currentIndex;
    }
}

void LoopingMidi::setLoopIndex (int index)
{
    if (index == loopIndex)
        return;

    loopIndex = index;
    const auto sequenceOffset = clip.range.start + (index * clip.loop.length());
    cacheSequence (sequenceOffset, Beats { clip.loop.start + sequenceOffset, clip.loop.end + sequenceOffset });
}

double LoopingMidi::offsetNow() const noexcept
{
    return clip.offset - *dynamicOffset;
}

void LoopingMidi::setTime (double editBeat)
{
    const auto clipBeat = (editBeat + offsetNow()) - clip.range.start;

    if (clip.loop.length() <= 0.0)
    {
        setSequenceTime (clipBeat);
        return;
    }

    const auto loopLength = clip.loop.length();
    const auto sequenceBeat = clip.loop.start + std::fmod (clipBeat, loopLength);
    setLoopIndex (static_cast<int> (clipBeat / loopLength));
    setSequenceTime (sequenceBeat);
}

double LoopingMidi::toSequenceBeat (double editBeat) const
{
    const auto clipBeat = (editBeat + offsetNow()) - clip.range.start;

    if (clip.loop.length() <= 0.0)
        return clipBeat;

    return clip.loop.start + std::fmod (clipBeat, clip.loop.length());
}

bool LoopingMidi::exhausted() const noexcept
{
    return currentIndex >= current.size();
}

double LoopingMidi::eventTime() const noexcept
{
    const auto passOffset = (clip.range.start - clip.loop.start) + (loopIndex * clip.loop.length());
    return ((current[currentIndex].time + (-cachedOffset)) + passOffset) + (-offsetNow());
}

void LoopingMidi::advance()
{
    ++currentIndex;

    if (exhausted() && clip.loop.length() > 0.0)
    {
        setLoopIndex (loopIndex + 1);
        setSequenceTime (0.0);
    }
}

ActiveNotes LoopingMidi::notesOnAt (double editBeat) const
{
    ActiveNotes held;
    const auto level = clip.level ? clip.level() : Level {};

    if (level.mute)
        return held;

    const auto time = toSequenceBeat (editBeat);

    for (size_t i = 0; i < current.size(); ++i)
    {
        const auto& e = current[i];
        const auto* d = messages.data (e);

        if (! isShortNoteOn (d, e.size))
            continue;

        const auto channel = (d[0] & 0x0f) + 1;

        const bool member = clip.mpe && channel >= mpe::firstChannel && channel < mpe::endChannel;

        if (! member && (channel < clip.firstChannel || channel >= clip.endChannel))
            continue;

        for (auto& m : noteOffMap)
        {
            if (m.first != i)
                continue;

            if (e.time >= time)
                return held;

            if (current[m.second].time > time + 0.0001)
                held.start (channel, d[1]);

            break;
        }
    }

    return held;
}

void LoopingMidi::setScene (MidiBuffer& out, double editBeat)
{
    setTime (editBeat);
    const auto time = toSequenceBeat (editBeat);
    const auto level = clip.level ? clip.level() : Level {};

    scratch.clear();

    // Each channel's controllers, program, pitch bend and parameter number so far
    for (int channel = clip.firstChannel; channel < clip.endChannel; ++channel)
    {
        ChannelScene scene;

        auto add = [&] (int status, int d1, int d2, uint32_t size, double t)
        {
            scratch.push_back ({ { (uint8_t) (status | ((channel - 1) & 0x0f)), (uint8_t) (d1 & 127), (uint8_t) (d2 & 127) }, size, t });
        };

        for (auto& e : current)
        {
            const auto* d = messages.data (e);

            // Short messages only
            if (e.size == 0 || e.size > 3 || d[0] == 0xf0 || d[0] == 0xff)
                continue;

            if (! ((d[0] & 0x0f) + 1 == channel && e.time <= time))
                continue;

            const auto kind = d[0] & 0xf0;

            if (kind == 0xb0)
            {
                const auto number = byteOf (d, e.size, 1), value = byteOf (d, e.size, 2);

                switch (number)
                {
                    case 0x65: scene.rpnMsb  = value; scene.newestKind = ChannelScene::Kind::rpn;  continue;
                    case 0x64: scene.rpnLsb  = value; scene.newestKind = ChannelScene::Kind::rpn;  continue;
                    case 0x63: scene.nrpnMsb = value; scene.newestKind = ChannelScene::Kind::nrpn; continue;
                    case 0x62: scene.nrpnLsb = value; scene.newestKind = ChannelScene::Kind::nrpn; continue;
                    case 0x00: scene.bankMsb = value; continue;
                    case 0x20: scene.bankLsb = value; continue;
                    default: break;
                }

                // Data entry, increment and decrement go as they are, after the parameter they're for
                if (number == 0x06 || number == 0x26 || number == 0x60 || number == 0x61)
                {
                    scene.sendParameterNumber (e.time, add);
                    Short s {};
                    std::copy (d, d + e.size, s.data);
                    s.size = e.size;
                    s.time = e.time;
                    scratch.push_back (s);
                }
                else
                {
                    scene.controllers[number] = value;
                }
            }
            else if (kind == 0xc0)
            {
                scene.program = byteOf (d, e.size, 1);
            }
            else if (kind == 0xe0)
            {
                scene.pitchWheel = (uint32_t) byteOf (d, e.size, 1) | ((uint32_t) byteOf (d, e.size, 2) << 7);
            }
        }

        if (scene.pitchWheel)
            add (0xe0, (int) (*scene.pitchWheel & 127), (int) ((*scene.pitchWheel >> 7) & 127), 3, 0.0);

        for (int n = 0; n < 128; ++n)
            if (scene.controllers[n])
                add (0xb0, n, *scene.controllers[n], 3, 0.0);

        if (scene.program)
        {
            if (scene.bankLsb && scene.bankMsb)
            {
                add (0xb0, 0x00, *scene.bankMsb, 3, time);
                add (0xb0, 0x20, *scene.bankLsb, 3, time);
            }

            add (0xc0, *scene.program, 0, 2, time);
        }

        scene.sendParameterNumber (time, add);
    }

    // Then the notes already held there, just after the controllers (those with expression
    // of their own started again as they started, then brought to where they are)
    if (! level.mute && clip.mpe)
    {
        mpeScratch.clear();
        mpe::sceneAt (current.size(),
                      [this] (size_t i)
                      {
                          const auto& e = current[i];
                          return std::tuple<const uint8_t*, uint32_t, double> { messages.data (e), e.size, e.time };
                      },
                      time, mpeScratch);

        for (auto& m : mpeScratch)
        {
            Short s { { m.bytes[0], m.bytes[1], m.bytes[2] }, m.size, 0.0001 };

            if (isNoteOn (s.data, s.size))
                scaleVelocity (s.data, 3, level.gain);

            scratch.push_back (s);
        }
    }
    else if (! level.mute)
    {
        for (size_t i = 0; i < current.size(); ++i)
        {
            const auto& e = current[i];
            const auto* d = messages.data (e);

            if (! isShortNoteOn (d, e.size))
                continue;

            std::optional<size_t> off;

            for (auto& m : noteOffMap)
                if (m.first == i)
                {
                    off = m.second;
                    break;
                }

            if (! off)
                continue;

            if (e.time >= time)
                break;

            // Not very short notes, nor ones already over
            if (current[*off].time > time + 0.0001)
            {
                Short s { { d[0], d[1], d[2] }, 3, 0.0001 };
                scaleVelocity (s.data, 3, level.gain);
                scratch.push_back (s);
            }
        }
    }

    // A note already held from before isn't started again
    for (auto& s : scratch)
    {
        if (isNoteOn (s.data, s.size))
        {
            const auto channel = channelOf (s.data, s.size);

            if (notes->isActive (channel, s.data[1]))
                continue;

            notes->start (channel, s.data[1]);
        }
        else if (isNoteOff (s.data, s.size))
        {
            const auto channel = channelOf (s.data, s.size);

            if (! notes->isActive (channel, s.data[1]))
                continue;

            notes->clear (channel, s.data[1]);
        }

        out.add (s.data, s.size, s.time, source);
    }
}

//==============================================================================
void LoopingMidi::process (MidiBuffer& out, const Section& section)
{
    if (clip.skipped)
        return;

    const auto playing = section.playing;
    const auto level = clip.level ? clip.level() : Level {};
    const auto seconds = section.endSeconds - section.startSeconds;

    if (level.mute)
    {
        if (level.mute != wasMute)
        {
            wasMute = level.mute;
            noteOffs (*notes, out, source, seconds - 0.00001, playing);
        }

        return;
    }

    const auto& beats = section.beats;
    const auto offset = *dynamicOffset;
    const auto secondsPerBeat = seconds / beats.length();
    const auto blockStartBeatInClip = beats.start - (clip.range.start + offset);
    const auto clipEnd = clip.range.end + offset;
    const bool isLastBlockOfClip = beats.start <= clipEnd && clipEnd <= beats.end;
    const double beatsPerSample = beats.length() / section.numSamples;
    const auto lastSampleTime = seconds > 0.0 ? (seconds - seconds / section.numSamples) : 0.0;

    // Where the part of the block and the clip overlap
    const auto overlapStart = std::max (beats.start, clip.range.start + offset);
    const Beats overlap { overlapStart, std::max (overlapStart, std::min (beats.end, clipEnd)) };

    if (overlap.isEmpty())
    {
        if (notes->any())
            noteOffs (*notes, out, source, lastSampleTime, playing);

        return;
    }

    // What it plays changed: notes it held that it no longer has stop
    if (shouldSendStaleNoteOffs)
    {
        const auto stillHeld = notesOnAt (overlap.start);

        for (int note = 0; note < 128; ++note)
            for (int c = 0; c < 16; ++c)
                if ((notes->channels[note] & (1u << c)) != 0 && ! stillHeld.isActive (c + 1, note))
                {
                    addNoteOff (out, c + 1, note, 0.0, source);
                    notes->clear (c + 1, note);
                }

        shouldSendStaleNoteOffs = false;
    }

    // Starting afresh: what it held stops, and the scene's set again
    if (! section.contiguous || blockStartBeatInClip <= 0.00001)
    {
        noteOffs (*notes, out, source, 0.0, playing);
        shouldSetScene = true;
    }

    if (shouldSetScene)
    {
        setScene (out, overlap.start);
        shouldSetScene = false;
        setTime (overlap.start);
    }

    while (! exhausted())
    {
        const auto beat = eventTime();

        // Up to where the overlap ends
        if (beat >= overlap.end)
            break;

        auto inBlock = beat - beats.start;

        // Rounding can leave one a fraction before the block
        if (inBlock < -0.000001)
        {
            advance();
            continue;
        }

        inBlock = std::max (inBlock, 0.0);

        const auto& e = current[currentIndex];
        const auto* d = messages.data (e);

        // A note-off right at the end goes a sample earlier, so it isn't lost
        if (isNoteOff (d, e.size) && std::abs (beat - overlap.end) <= beatsPerSample)
            inBlock = inBlock - beatsPerSample;

        if (e.size <= 3)
        {
            uint8_t local[3] = {};
            std::copy (d, d + e.size, local);
            scaleVelocity (local, e.size, level.gain);
            out.add (local, e.size, inBlock * secondsPerBeat, source);

            if (isNoteOn (local, e.size))
                notes->start (channelOf (local, e.size), local[1]);
            else if (isNoteOff (local, e.size))
                notes->clear (channelOf (local, e.size), local[1]);
        }
        else
        {
            out.add (d, e.size, inBlock * secondsPerBeat, source);
        }

        advance();
    }

    if (section.lastOfLoop)
        noteOffs (*notes, out, source, lastSampleTime, playing);

    if (isLastBlockOfClip)
        noteOffs (*notes, out, source, ((clipEnd - beats.start) - beatsPerSample) * secondsPerBeat, playing);
}

//==============================================================================
Slot::Slot (std::shared_ptr<Launcher::LaunchHandle> h, std::optional<double> stopAfterBeats,
            std::function<void (double)> follow, std::unique_ptr<LoopingMidi> m, std::unique_ptr<BeatAudio> a,
            std::shared_ptr<Kept> k)
    : handle (std::move (h)), stopAfter (stopAfterBeats), followAction (std::move (follow)), midi (std::move (m)),
      audio (std::move (a))
{
    if (k == nullptr)
        k = std::make_shared<Kept>();

    const auto channels = (size_t) getNumChannels();

    if (k->lastSamples == nullptr || k->lastSamples->size() != channels)
        k->lastSamples = std::make_shared<std::vector<float>> (channels, 0.0f);

    lastSamples = k->lastSamples;
    sectionMidi.reserve (1024, 8192);
    sectionChannels.resize (channels);
}

int64_t getNumSlotBlocks() noexcept     { return slotBlocks.load (std::memory_order_relaxed); }

void Slot::prepare (double sampleRate, int maxBlockSize)
{
    if (audio != nullptr)
        audio->prepare (sampleRate, maxBlockSize);
}

void Slot::process (const Block& b)
{
    slotBlocks.fetch_add (1, std::memory_order_relaxed);

    // The song's just stopped: what it was playing stops
    if (wasPlaying && ! b.playing)
    {
        wasPlaying = false;
        processStop (b, 0, b.numSamples, 0.0);
        return;
    }

    const auto& song = b.beats.song;
    const auto& monotonic = b.beats.monotonic;

    if (! song.isEmpty())
    {
        // Set to stop after so many beats: stops there, its follow action told when
        if (stopAfter)
        {
            if (auto played = handle->getPlayedMonotonicRange())
            {
                const auto stopPoint = played->start + *stopAfter;

                if (monotonic.contains (stopPoint))
                {
                    const auto stopQueued = handle->getQueuedStatus() == Launcher::LaunchHandle::QueueState::stopQueued;
                    handle->stop (stopPoint);

                    if (! stopQueued && followAction)
                        followAction (stopPoint);
                }
            }
        }

        const auto split = handle->advance (b.beats);

        if (! split.range1.isEmpty())
        {
            // Just started, but should already have stopped: it doesn't play
            if (auto played = handle->getPlayedMonotonicRange();
                played && stopAfter && split.isSplit && ! split.playing1 && split.playing2)
            {
                if (played->start + *stopAfter <= monotonic.end)
                {
                    handle->stop (std::nullopt);
                    return;
                }
            }

            processSplit (b, split);
        }
    }
    else if (handle->getQueuedStatus() == Launcher::LaunchHandle::QueueState::stopQueued)
    {
        handle->advance (b.beats);
    }
}

void Slot::processSplit (const Block& b, const Launcher::LaunchHandle::Split& s)
{
    const auto total = s.range1.isEmpty() ? s.range2
                                          : (s.range2.isEmpty() ? s.range1
                                                                : Beats { std::min (s.range1.start, s.range2.start),
                                                                          std::max (s.range1.end, s.range2.end) });

    auto proportionOf = [&] (double beat)
    {
        return std::clamp ((beat - total.start) / (total.end - total.start), 0.0, 1.0);
    };

    const auto blockStart = (double) b.startSample / b.sampleRate;
    const auto blockEnd = (double) (b.startSample + b.numSamples) / b.sampleRate;
    const auto blockSeconds = blockEnd - blockStart;
    const auto& song = b.beats.song;

    auto section = [&] (Beats range, bool isPlaying, std::optional<double> playStart)
    {
        const auto p0 = proportionOf (range.start), p1 = proportionOf (range.end);
        const auto startFrame = (int) std::llround (p0 * b.numSamples);
        const auto endFrame = (int) std::llround (p1 * b.numSamples);

        if (endFrame - startFrame == 0)
            return;

        const auto startBeat = song.start + song.length() * p0;
        const auto endBeat = song.start + song.length() * p1;
        const auto startSeconds = blockStart + blockSeconds * p0;
        const auto endSeconds = blockStart + blockSeconds * p1;

        // Its MIDI is timed from its own start: moved by that much into the block
        processSection (b, startFrame, endFrame, { startBeat, endBeat }, startSeconds, endSeconds,
                        range, isPlaying, playStart, startSeconds - blockStart);
    };

    section (s.range1, s.playing1, s.playStart1);

    if (s.isSplit)
        section (s.range2, s.playing2, s.playStart2);
}

void Slot::processSection (const Block& b, int startFrame, int endFrame, Beats editBeats, double startSeconds, double,
                           Beats clipBeats, bool isPlaying, std::optional<double> playStart, double midiTimeOffset)
{
    struct AfterwardsReset
    {
        Slot& s;
        bool isPlaying;
        ~AfterwardsReset()     { s.wasPlaying = isPlaying; s.jumped = false; s.firstOfLoop = false; }
    } reset { *this, isPlaying };

    const auto blockStart = (double) b.startSample / b.sampleRate;

    if (! isPlaying)
    {
        if (wasPlaying)
            processStop (b, startFrame, endFrame, startSeconds - blockStart);
        else
            for (int c = 0; c < b.audio.numChannels; ++c)
                std::fill (b.audio.channel (c) + startFrame, b.audio.channel (c) + endFrame, 0.0f);

        return;
    }

    if (! wasPlaying)
    {
        // Starting: its MIDI starts afresh, without fading in
        jumped = true;
        firstOfLoop = true;
    }

    // From where it was launched; started again where that moves while it plays
    bool retriggered = false;

    if (playStart)
    {
        const auto clipEditOffset = editBeats.start - clipBeats.start;
        const auto offset = clipEditOffset + *playStart;

        if (std::abs (lastOffset - offset) >= 0.0000001)
        {
            lastOffset = offset;
            retriggered = wasPlaying;
            jumped = true;

            if (midi != nullptr)
                midi->setDynamicOffset (offset);

            if (audio != nullptr)
                audio->setDynamicOffset (offset);
        }
    }

    // The section's own place in the song, from its samples
    const auto sectionStart = (double) (b.startSample + startFrame) / b.sampleRate;
    const auto sectionEnd = (double) (b.startSample + endFrame) / b.sampleRate;

    const Beats sectionBeats { b.tempo->toBeats (sectionStart), b.tempo->toBeats (sectionEnd) };

    if (midi != nullptr)
    {
        LoopingMidi::Section section;
        section.numSamples = endFrame - startFrame;
        section.startSeconds = sectionStart;
        section.endSeconds = sectionEnd;
        section.beats = sectionBeats;
        section.playing = b.playing;
        section.contiguous = ! (jumped || firstOfLoop);
        section.lastOfLoop = false;

        sectionMidi.clear();
        midi->process (sectionMidi, section);

        if (b.midi != nullptr)
            b.midi->append (sectionMidi, midiTimeOffset);
    }

    if (audio != nullptr && b.audio.numChannels >= audio->getNumChannels())
    {
        for (size_t c = 0; c < sectionChannels.size(); ++c)
        {
            sectionChannels[c] = b.audio.channel ((int) c) + startFrame;
            std::fill (sectionChannels[c], sectionChannels[c] + (endFrame - startFrame), 0.0f);
        }

        BeatAudio::Section section;
        section.channels = sectionChannels.data();
        section.numSamples = endFrame - startFrame;
        section.beats = sectionBeats;
        section.startSeconds = sectionStart;
        section.endSeconds = sectionEnd;
        section.contiguous = ! (jumped || firstOfLoop);
        section.firstOfLoop = firstOfLoop;
        audio->process (section);
    }

    // Each channel's last sample, faded from where it jumped back to its start while playing
    auto& last = *lastSamples;

    for (int c = 0; c < std::min (b.audio.numChannels, (int) last.size()); ++c)
    {
        auto* dest = b.audio.channel (c) + startFrame;
        const auto numFrames = endFrame - startFrame;
        const auto fadeLength = retriggered ? std::min (numFrames, 40) : 0;

        if (fadeLength > 0)
        {
            const auto jump = last[(size_t) c] - dest[0];

            for (int i = 0; i < fadeLength; ++i)
                dest[i] += jump * (1.0f - (float) i / (float) fadeLength);
        }

        last[(size_t) c] = dest[numFrames - 1];
    }
}

void Slot::processStop (const Block& b, int startFrame, int endFrame, double noteOffTime)
{
    if (b.midi != nullptr && midi != nullptr)
        midi->killActiveNotes (*b.midi, noteOffTime, b.playing);

    // Fades out from its last sample
    auto& last = *lastSamples;
    const auto fadeLength = std::min (endFrame - startFrame, 40);

    if (fadeLength > 0)
    {
        for (int c = 0; c < b.audio.numChannels; ++c)
        {
            auto* dest = b.audio.channel (c) + startFrame;

            if (c < (int) last.size())
            {
                for (int i = 0; i < fadeLength; ++i)
                    dest[i] = last[(size_t) c] * (1.0f - (float) i / (float) fadeLength);

                last[(size_t) c] = 0.0f;
            }
            else
            {
                std::fill (dest, b.audio.channel (c) + endFrame, 0.0f);
            }
        }
    }

    if (handle->getQueuedStatus() == Launcher::LaunchHandle::QueueState::stopQueued)
        handle->stop (std::nullopt);

    handle->advance (b.beats);
}

//==============================================================================
void SampleFader::push (const float* const* channels, int numChannels, int numFrames)
{
    if (numFrames <= 0)
        return;

    for (int c = 0; c < std::min (numChannels, (int) samples.size()); ++c)
        samples[(size_t) c] = channels[c][numFrames - 1];
}

void SampleFader::apply (float* const* channels, int numChannels, int from, int numFrames)
{
    if (countdown == 0 || length == 0 || numFrames <= 0)
        return;

    const auto numThisTime = std::min ((size_t) numFrames, countdown);

    for (int c = 0; c < std::min (numChannels, (int) samples.size()); ++c)
    {
        auto* dest = channels[c] + from;
        const auto last = samples[(size_t) c];
        auto left = countdown;

        for (size_t i = 0; i < numThisTime; ++i)
        {
            const auto alpha = (float) (length - left) / (float) length;
            dest[i] = dest[i] + (last * (1.0f - alpha));
            --left;
        }
    }

    countdown -= numThisTime;
}

//==============================================================================
Switch::Switch (TempoMap t, std::shared_ptr<Clips> a, std::vector<std::unique_ptr<Slot>> s,
                std::function<bool()> plays, std::shared_ptr<Kept> k)
    : tempo (std::move (t)), arranger (std::move (a)), slots (std::move (s)), playsArranger (std::move (plays))
{
    if (k == nullptr)
        k = std::make_shared<Kept>();

    numChannels = arranger != nullptr ? arranger->getNumChannels() : 0;

    for (auto& slot : slots)
    {
        numChannels = std::max (numChannels, slot->getNumChannels());
        order.push_back (slot.get());
    }

    // Carrying on from the last graph: its fades (if they're for as many channels), and the
    // Arrangement's notes still held
    auto fader = [this] (std::shared_ptr<SampleFader>& f)
    {
        if (f == nullptr || f->samples.size() != (size_t) numChannels)
        {
            f = std::make_shared<SampleFader>();
            f->samples.assign ((size_t) numChannels, 0.0f);
        }

        return f;
    };

    launcherFader = fader (k->launcher);
    arrangerFader = fader (k->arranger);

    if (k->arrangerNotes == nullptr)
    {
        k->arrangerNotes = std::make_shared<ActiveNotes>();
        k->source = ++nextSource;
    }

    arrangerNotes = k->arrangerNotes;
    source = k->source;
}

Switch::~Switch() = default;

int Switch::getNumChannels() const noexcept     { return numChannels; }

void Switch::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    const auto blockSize = (size_t) std::max (1, spec.maxBlockSize);

    if (arranger != nullptr)
    {
        arranger->prepare (spec);
        arrangerAudio.assign ((size_t) arranger->getNumChannels(), std::vector<float> (blockSize));
        arrangerChannels.assign (arrangerAudio.size(), nullptr);

        for (size_t c = 0; c < arrangerAudio.size(); ++c)
            arrangerChannels[c] = arrangerAudio[c].data();
    }

    int most = 0;

    for (auto& s : slots)
    {
        s->prepare (spec.sampleRate, (int) blockSize);
        most = std::max (most, s->getNumChannels());
    }

    slotAudio.assign ((size_t) most, std::vector<float> (blockSize));
    slotChannels.assign (slotAudio.size(), nullptr);

    for (size_t c = 0; c < slotAudio.size(); ++c)
        slotChannels[c] = slotAudio[c].data();

    arrangerMidi.reserve (2048, 16384);
    slotMidi.reserve (2048, 16384);
}

void Switch::process (ProcessContext& ctx)
{
    const auto n = ctx.numSamples;

    if (ctx.audio)
        for (int c = 0; c < ctx.audio.numChannels; ++c)
            std::fill (ctx.audio.channel (c), ctx.audio.channel (c) + n, 0.0f);

    if (n <= 0)
        return;

    // The Arrangement, on its own
    const auto arrangerChannelCount = arranger != nullptr ? arranger->getNumChannels() : 0;
    arrangerMidi.clear();

    if (arranger != nullptr)
    {
        ProcessContext sub = ctx;
        sub.audio = { arrangerChannelCount > 0 ? arrangerChannels.data() : nullptr, arrangerChannelCount, n };
        sub.midi = ctx.midi != nullptr ? &arrangerMidi : nullptr;
        arranger->process (sub);
    }

    // Where the block is, in the song's beats and in beats since playing started
    const auto startSeconds = (double) ctx.startSample / sampleRate;
    const auto endSeconds = ctx.playing ? (double) (ctx.startSample + n) / sampleRate : startSeconds;
    const Beats song { tempo.toBeats (startSeconds), ctx.playing ? tempo.toBeats (endSeconds) : tempo.toBeats (startSeconds) };
    const Launcher::Block block { song, { ctx.monotonicBeat, ctx.monotonicBeat + song.length() } };

    // What's playing and queued, and where in the block clips start and stop
    struct Status
    {
        bool anyPlaying = false, anyQueued = false;
        std::optional<double> untilStart, untilStop;
    } status;

    for (auto* slot : order)
    {
        auto& h = slot->getLaunchHandle();

        if (h.getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing)
            status.anyPlaying = true;

        const auto queued = h.getQueuedStatus();

        if (queued == Launcher::LaunchHandle::QueueState::playQueued)
        {
            status.anyQueued = true;
            const auto at = h.getQueuedPosition();

            if (! at)
                status.untilStart = 0.0;
            else if (block.monotonic.contains (*at))
                status.untilStart = *at - block.monotonic.start;
        }
        else if (queued == Launcher::LaunchHandle::QueueState::stopQueued)
        {
            status.anyQueued = true;
            const auto at = h.getQueuedPosition();

            if (! at)
                status.untilStop = 0.0;
            else if (block.monotonic.contains (*at))
                status.untilStop = *at - block.monotonic.start;
        }
    }

    auto sampleAt = [&] (std::optional<double> beat) -> int
    {
        if (! beat || song.length() == 0.0)
            return 0;

        const auto framesPerBeat = (double) n / song.length();
        return (int) std::round (*beat * framesPerBeat);
    };

    float* const* dest = ctx.audio ? ctx.audio.channels : nullptr;
    const auto destChannels = ctx.audio ? ctx.audio.numChannels : 0;

    launcherFader->apply (dest, destChannels, 0, n);
    arrangerFader->apply (dest, destChannels, 0, n);

    // The Session clips playing or about to: playing first, then about to, then stopping
    if (! slots.empty())
    {
        auto rank = [] (const Slot* s)
        {
            auto& h = s->getLaunchHandle();

            if (h.getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing)
                return 1;

            if (auto q = h.getQueuedStatus())
                return *q == Launcher::LaunchHandle::QueueState::playQueued ? 2 : 3;

            return 4;
        };

        std::array<std::pair<int, Slot*>, 64> fixedRanks {};
        std::vector<std::pair<int, Slot*>> moreRanks;
        auto* ranks = fixedRanks.data();

        if (order.size() > fixedRanks.size())
        {
            moreRanks.resize (order.size());
            ranks = moreRanks.data();
        }

        for (size_t i = 0; i < order.size(); ++i)
            ranks[i] = { rank (order[i]), order[i] };

        std::stable_sort (ranks, ranks + order.size(), [] (auto& a, auto& b) { return a.first < b.first; });

        for (size_t i = 0; i < order.size(); ++i)
            order[i] = ranks[i].second;

        if (status.anyPlaying || status.anyQueued)
        {
            for (auto* slot : order)
            {
                auto& h = slot->getLaunchHandle();
                const bool wasPlaying = h.getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing;
                const bool wasQueued = h.getQueuedStatus() == Launcher::LaunchHandle::QueueState::playQueued;

                if (! (wasPlaying || wasQueued))
                    continue;

                const auto slotChannelCount = slot->getNumChannels();

                for (int c = 0; c < slotChannelCount; ++c)
                    std::fill (slotAudio[(size_t) c].begin(), slotAudio[(size_t) c].begin() + n, 0.0f);

                slotMidi.clear();

                Slot::Block b;
                b.audio = { slotChannelCount > 0 ? slotChannels.data() : nullptr, slotChannelCount, n };
                b.midi = &slotMidi;
                b.numSamples = n;
                b.startSample = ctx.startSample;
                b.sampleRate = sampleRate;
                b.playing = ctx.playing;
                b.beats = block;
                b.tempo = &tempo;
                slot->process (b);

                const bool isPlaying = h.getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing;

                for (int c = 0; c < std::min (slotChannelCount, destChannels); ++c)
                    for (int i = 0; i < n; ++i)
                        dest[c][i] += slotAudio[(size_t) c][(size_t) i];

                if (ctx.midi != nullptr)
                    ctx.midi->append (slotMidi);

                // Stopped: fades out from where it stopped
                if (wasPlaying && ! isPlaying)
                {
                    const auto endFrame = std::min (sampleAt (status.untilStop), n);
                    launcherFader->trigger (10);
                    launcherFader->apply (dest, destChannels, endFrame, n - endFrame);
                }
            }
        }
    }

    launcherFader->push (dest, destChannels, n);

    if (playsArranger && ! playsArranger())
        return;

    if (arranger == nullptr)
        return;

    auto addArrangerMidi = [&] (std::optional<double> until)
    {
        if (ctx.midi == nullptr)
            return;

        for (auto m : arrangerMidi)
        {
            if (until && m.time > *until)
                continue;

            ctx.midi->add (m);

            if (m.isNoteOn())
                arrangerNotes->start (channelOf (m.data, m.size), m.byte (1));
            else if (m.isNoteOff())
                arrangerNotes->clear (channelOf (m.data, m.size), m.byte (1));
        }
    };

    if (status.untilStart)
    {
        // A Session clip starts in this block: the Arrangement plays up to there, then fades
        // out and stops its notes
        if (arrangerChannelCount > 0)
        {
            const auto endFrame = std::min (sampleAt (status.untilStart), n);
            arrangerFader->trigger (10);

            if (endFrame > 0)
            {
                arrangerFader->push (arrangerChannels.data(), arrangerChannelCount, endFrame);

                for (int c = 0; c < std::min (arrangerChannelCount, destChannels); ++c)
                    for (int i = 0; i < endFrame; ++i)
                        dest[c][i] += arrangerAudio[(size_t) c][(size_t) i];

                launcherFader->apply (dest, destChannels, endFrame, n - endFrame);
            }

            const auto endTime = (double) endFrame / sampleRate;
            addArrangerMidi (endTime);

            if (ctx.midi != nullptr)
                noteOffs (*arrangerNotes, *ctx.midi, source, endTime, ctx.playing);
        }
    }
    else
    {
        if (arrangerChannelCount > 0)
        {
            arrangerFader->push (arrangerChannels.data(), arrangerChannelCount, n);

            for (int c = 0; c < std::min (arrangerChannelCount, destChannels); ++c)
                for (int i = 0; i < n; ++i)
                    dest[c][i] += arrangerAudio[(size_t) c][(size_t) i];
        }

        addArrangerMidi (std::nullopt);
    }
}

} // namespace elsewhere::engine::Session
