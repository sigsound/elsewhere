// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiClips.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace elsewhere::engine
{
namespace
{
    uint8_t byteOf (const uint8_t* d, uint32_t size, uint32_t i) noexcept     { return i < size ? d[i] : 0; }

    int channelOf (const uint8_t* d, uint32_t size) noexcept
    {
        const auto status = byteOf (d, size, 0);
        return (status & 0xf0) != 0xf0 ? (status & 0x0f) + 1 : 0;
    }

    bool isNoteOn (const uint8_t* d, uint32_t size) noexcept    { return (byteOf (d, size, 0) & 0xf0) == 0x90 && byteOf (d, size, 2) != 0; }
    bool isNoteOff (const uint8_t* d, uint32_t size) noexcept
    {
        const auto kind = byteOf (d, size, 0) & 0xf0;
        return kind == 0x80 || (kind == 0x90 && byteOf (d, size, 2) == 0);
    }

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

    using Short = std::array<uint8_t, 3>;

    Short controller (int channel, int number, int value) noexcept
    {
        return { (uint8_t) (0xb0 | ((channel - 1) & 0x0f)), (uint8_t) (number & 127), (uint8_t) (value & 127) };
    }

    //==============================================================================
    /** What a channel's controllers, program and pitch bend have been set to by a point in a
        clip, to send again when playing starts there. */
    struct SceneOnChannel
    {
        std::optional<int> pitchWheel;
        std::optional<int> controllers[128];
        std::optional<int> program, bankLsb, bankMsb;

        // Registered and non-registered parameter numbers
        enum class Kind { rpn, nrpn };
        std::optional<int> rpnLsb, rpnMsb, nrpnLsb, nrpnMsb, sentLsb, sentMsb;
        Kind sentKind = Kind::rpn, newestKind = Kind::rpn;

        /** Sends the parameter number if it has changed since it was last sent. */
        void sendParameterNumber (int channel, std::vector<Short>& out)
        {
            const auto msb = newestKind == Kind::rpn ? rpnMsb : nrpnMsb;
            const auto lsb = newestKind == Kind::rpn ? rpnLsb : nrpnLsb;

            if ((sentKind == newestKind && sentMsb == msb && sentLsb == lsb) || ! msb.has_value() || ! lsb.has_value())
                return;

            out.push_back (controller (channel, newestKind == Kind::rpn ? 0x65 : 0x63, *msb));
            out.push_back (controller (channel, newestKind == Kind::rpn ? 0x64 : 0x62, *lsb));
            sentKind = newestKind;
            sentMsb = msb;
            sentLsb = lsb;
        }

        bool setParameterNumber (int number, int value)
        {
            switch (number)
            {
                case 0x65: rpnMsb  = value; newestKind = Kind::rpn;  return true;
                case 0x64: rpnLsb  = value; newestKind = Kind::rpn;  return true;
                case 0x63: nrpnMsb = value; newestKind = Kind::nrpn; return true;
                case 0x62: nrpnLsb = value; newestKind = Kind::nrpn; return true;
                default:   return false;
            }
        }

        bool setBank (int number, int value)
        {
            switch (number)
            {
                case 0x00: bankMsb = value; return true;
                case 0x20: bankLsb = value; return true;
                default:   return false;
            }
        }
    };

    /** Adds the messages that bring a channel up to where a clip is at a time. */
    void sceneFor (const MidiClips::Clip& clip, int channel, double time, std::vector<Short>& out)
    {
        SceneOnChannel scene;

        for (auto& e : clip.events)
        {
            const auto* d = clip.data (e);
            const auto status = byteOf (d, e.size, 0);

            if (! (channelOf (d, e.size) == channel && e.time <= time))
                continue;

            const auto kind = status & 0xf0;

            if (kind == 0xb0)
            {
                const int number = byteOf (d, e.size, 1), value = byteOf (d, e.size, 2);

                if (scene.setParameterNumber (number, value) || scene.setBank (number, value))
                    continue;

                // Data entry, increment and decrement go as they are, after the parameter they're for
                if (number == 0x06 || number == 0x26 || number == 0x60 || number == 0x61)
                {
                    scene.sendParameterNumber (channel, out);
                    out.push_back ({ status, (uint8_t) number, (uint8_t) value });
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
                scene.pitchWheel = byteOf (d, e.size, 1) | (byteOf (d, e.size, 2) << 7);
            }
        }

        if (scene.pitchWheel)
            out.push_back ({ (uint8_t) (0xe0 | ((channel - 1) & 0x0f)), (uint8_t) (*scene.pitchWheel & 127), (uint8_t) ((*scene.pitchWheel >> 7) & 127) });

        for (int n = 0; n < 128; ++n)
            if (scene.controllers[n])
                out.push_back (controller (channel, n, *scene.controllers[n]));

        if (scene.program)
        {
            if (scene.bankLsb && scene.bankMsb)
            {
                out.push_back (controller (channel, 0x00, *scene.bankMsb));
                out.push_back (controller (channel, 0x20, *scene.bankLsb));
            }

            // A program change is two bytes
            out.push_back ({ (uint8_t) (0xc0 | ((channel - 1) & 0x0f)), (uint8_t) (*scene.program & 127), 0xff });
        }

        scene.sendParameterNumber (channel, out);
    }
}

//==============================================================================
void MidiClips::Clip::add (const uint8_t* data, size_t size, double seconds)
{
    events.push_back ({ seconds, (uint32_t) bytes.size(), (uint32_t) size, -1 });
    bytes.insert (bytes.end(), data, data + size);
}

void MidiClips::Clip::matchNotes()
{
    for (size_t i = 0; i < events.size(); ++i)
    {
        const auto* d = data (events[i]);
        const auto size = events[i].size;

        if (! isNoteOn (d, size))
            continue;

        events[i].noteOff = -1;
        const auto note = byteOf (d, size, 1);
        const auto channel = channelOf (d, size);

        for (size_t j = i + 1; j < events.size(); ++j)
        {
            const auto* d2 = data (events[j]);
            const auto size2 = events[j].size;

            if (byteOf (d2, size2, 1) != note || channelOf (d2, size2) != channel)
                continue;

            if (isNoteOff (d2, size2))
            {
                events[i].noteOff = (int) j;
                break;
            }

            if (isNoteOn (d2, size2))
            {
                // Another of the same note before this one ends: a note-off goes in just before it
                const uint8_t off[] = { (uint8_t) (0x80 | ((channel - 1) & 0x0f)), note, 0 };
                const Event e { events[j].time, (uint32_t) bytes.size(), 3, -1 };
                bytes.insert (bytes.end(), off, off + 3);
                events.insert (events.begin() + (std::ptrdiff_t) j, e);

                for (auto& other : events)
                    if (other.noteOff >= (int) j)
                        ++other.noteOff;

                events[i].noteOff = (int) j;
                break;
            }
        }
    }
}

//==============================================================================
struct MidiClips::Playing
{
    Clip clip;
    double startBeat = 0.0, endBeat = 0.0;  // the part of the song it's looked at for
    int currentIndex = 0;
    bool setSceneNext = false;
};

MidiClips::~MidiClips() = default;

MidiClips::MidiClips (std::vector<Clip> list, TempoMap t)
    : tempo (std::move (t))
{
    uint32_t nextSource = 0x4d430000;

    for (auto& c : list)
    {
        auto p = std::make_unique<Playing>();
        p->clip = std::move (c);
        p->clip.matchNotes();

        if (p->clip.source == 0)
            p->clip.source = ++nextSource;

        const auto from = tempo.toBeats (p->clip.startSeconds - p->clip.headSeconds);
        const auto to = tempo.toBeats (p->clip.endSeconds + p->clip.tailSeconds);

        if (! (to > from))
            continue;

        p->startBeat = from;
        p->endBeat = from + ((to - from) + 8.0);

        // In order of where they start; a clip starting where another does goes before it
        size_t i = 0;

        while (i < clips.size() && clips[i]->startBeat < from)
            ++i;

        clips.insert (clips.begin() + (std::ptrdiff_t) i, std::move (p));
    }

    scratch.reserve (16 * 140);
}

void MidiClips::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

void MidiClips::process (ProcessContext& ctx)
{
    if (! ctx.playing || ctx.midi == nullptr || ctx.numSamples <= 0)
        return;

    const auto start = (double) ctx.startSample / sampleRate;
    const auto end = (double) (ctx.startSample + ctx.numSamples) / sampleRate;
    const auto startBeat = tempo.toBeats (start), endBeat = tempo.toBeats (end);
    const auto before = ctx.midi->size();

    for (auto& p : clips)
    {
        if (p->endBeat <= startBeat)
            continue;

        if (p->startBeat >= endBeat)
            break;

        play (*p, ctx, start, end);
    }

    if (ctx.midi->size() > before)
        ctx.midi->sortByTime();
}

void MidiClips::play (Playing& p, ProcessContext& ctx, double start, double end)
{
    auto& clip = p.clip;

    if (start == end || end <= clip.startSeconds || start >= clip.endSeconds)
        return;

    const auto localStart = start - clip.startSeconds;
    const auto localEnd = end - clip.startSeconds;

    if (clip.mute)
        return;

    auto& midi = *ctx.midi;

    if (ctx.jumped || localStart <= 0.00001 || p.setSceneNext)
    {
        setTheScene (p, midi, localStart);
        p.setSceneNext = false;
    }

    const auto numEvents = (int) clip.events.size();

    if (numEvents != 0)
    {
        p.currentIndex = std::clamp (p.currentIndex, 0, numEvents - 1);

        if (clip.events[(size_t) p.currentIndex].time >= localStart)
        {
            while (p.currentIndex > 0 && clip.events[(size_t) p.currentIndex - 1].time >= localStart)
                --p.currentIndex;
        }
        else
        {
            while (p.currentIndex < numEvents && clip.events[(size_t) p.currentIndex].time < localStart)
                ++p.currentIndex;
        }
    }

    while (p.currentIndex >= 0 && p.currentIndex < numEvents)
    {
        const auto& e = clip.events[(size_t) p.currentIndex++];
        auto time = e.time;

        if (time >= localEnd)
            break;

        time -= localStart;

        if (time >= 0.0)
        {
            uint8_t local[3];
            const auto* d = clip.data (e);

            if (e.size <= 3)
            {
                std::copy (d, d + e.size, local);
                scaleVelocity (local, e.size, clip.gain);
                d = local;
            }

            midi.add (d, e.size, time, clip.source);
        }
    }
}

void MidiClips::setTheScene (Playing& p, MidiBuffer& midi, double localTime)
{
    auto& clip = p.clip;
    scratch.clear();

    for (int channel = clip.firstChannel; channel < clip.endChannel; ++channel)
        sceneFor (clip, channel, localTime, scratch);

    for (auto& m : scratch)
        midi.add (m.data(), (m[0] & 0xf0) == 0xc0 ? 2 : 3, 0.0001, clip.source);

    // Then the notes already held there
    if (clip.mute)
        return;

    for (auto& e : clip.events)
    {
        const auto* d = clip.data (e);

        if (e.noteOff < 0 || ! isNoteOn (d, e.size))
            continue;

        if (e.time >= localTime)
            break;

        if (clip.events[(size_t) e.noteOff].time > localTime + 0.0001)
        {
            uint8_t local[3];
            const auto size = std::min (e.size, 3u);
            std::copy (d, d + size, local);
            scaleVelocity (local, size, clip.gain);
            midi.add (local, size, 0.0001, clip.source);
        }
    }
}

} // namespace elsewhere::engine
