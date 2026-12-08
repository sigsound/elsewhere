// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Clips.h"
#include "MpeScene.h"
#include "BeatAudio.h"
#include "Lagrange.h"
#include "Session.h"

#include <algorithm>
#include <array>
#include <cmath>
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
    void sceneFor (const Clips::Midi& clip, int channel, double time, std::vector<Short>& out)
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

    //==============================================================================
    float curveAt (Clips::Curve curve, float alpha) noexcept
    {
        constexpr auto halfPi = 3.14159265358979323846f * 0.5f;

        switch (curve)
        {
            case Clips::Curve::convex:  return std::sin (alpha);
            case Clips::Curve::concave: return 1.0f - std::cos (alpha);
            case Clips::Curve::sCurve:  return (1.0f - alpha) * (1.0f - std::cos (alpha * halfPi)) + alpha * std::sin (alpha * halfPi);
            case Clips::Curve::linear:  return alpha;
        }

        return alpha;
    }

    /** Where along a curve's own scale a point along a fade is. */
    double stretchFor (Clips::Curve curve, double alpha) noexcept
    {
        return curve == Clips::Curve::convex || curve == Clips::Curve::concave ? alpha * (0.5 * 3.14159265358979323846) : alpha;
    }

    /** Multiplies a stretch of every channel by a fade's curve between two points along it. */
    void applyCurve (float* const* channels, int numChannels, int from, int num, Clips::Curve curve, float startAlpha, float endAlpha)
    {
        const auto a1 = stretchFor (curve, startAlpha), a2 = stretchFor (curve, endAlpha);
        const auto delta = (a2 - a1) / num;

        for (int c = 0; c < numChannels; ++c)
        {
            auto alpha = a1;
            auto* d = channels[c] + from;

            for (int i = 0; i < num; ++i)
            {
                d[i] *= curveAt (curve, (float) alpha);
                alpha += delta;
            }
        }
    }

    int sampleAt (int numSamples, double t0, double t1, double t)
    {
        return (int) (((t - t0) / (t1 - t0) * numSamples) + 0.5);
    }

    bool overlaps (double a0, double a1, double b0, double b1) noexcept    { return b0 < a1 && a0 < b1; }

    /** A clip's fades on a block of its sound, which is silent outside them. */
    void fade (float* const* channels, int numChannels, int numSamples, double t0, double t1, const Clips::Audio& clip)
    {
        const auto in0 = clip.fadeInStart, in1 = clip.fadeInEnd, out0 = clip.fadeOutStart, out1 = clip.fadeOutEnd;

        if (! (overlaps (in0, in1, t0, t1) || overlaps (out0, out1, t0, t1) || t0 <= in0 || t1 >= out1))
            return;

        auto clear = [&] (int from, int to)
        {
            for (int c = 0; c < numChannels; ++c)
                std::fill (channels[c] + from, channels[c] + to, 0.0f);
        };

        if (overlaps (t0, t1, in0, in1) && in1 - in0 > 0.0)
        {
            double alpha1 = 0.0;
            auto startSample = sampleAt (numSamples, t0, t1, in0);

            if (startSample > 0)
            {
                clear (0, startSample);
            }
            else
            {
                alpha1 = (t0 - in0) / (in1 - in0);
                startSample = 0;
            }

            int endSample;
            double alpha2;

            if (t1 >= in1)
            {
                endSample = sampleAt (numSamples, t0, t1, in1);
                alpha2 = 1.0;
            }
            else
            {
                endSample = numSamples;
                alpha2 = std::max (0.0, (t1 - in0) / (in1 - in0));
            }

            if (endSample > startSample)
                applyCurve (channels, numChannels, startSample, endSample - startSample, clip.fadeInCurve, (float) alpha1, (float) alpha2);
        }
        else if (t0 <= in0)
        {
            const auto startSample = std::min (numSamples, sampleAt (numSamples, t0, t1, in0));

            if (startSample > 0)
                clear (0, startSample);
        }

        if (overlaps (t0, t1, out0, out1) && out1 - out0 > 0.0)
        {
            double alpha1 = 0.0;
            auto startSample = sampleAt (numSamples, t0, t1, out0);

            if (startSample <= 0)
            {
                startSample = 0;
                alpha1 = (t0 - out0) / (out1 - out0);
            }

            int endSample;
            double alpha2;

            if (t1 >= out1)
            {
                endSample = sampleAt (numSamples, t0, t1, out1);
                alpha2 = 1.0;

                if (endSample < numSamples)
                    clear (endSample, numSamples);
            }
            else
            {
                endSample = numSamples;
                alpha2 = (t1 - out0) / (out1 - out0);
            }

            if (endSample > startSample)
                applyCurve (channels, numChannels, startSample, endSample - startSample, clip.fadeOutCurve,
                            std::clamp ((float) (1.0 - alpha1), 0.0f, 1.0f), std::clamp ((float) (1.0 - alpha2), 0.0f, 1.0f));
        }
        else if (t1 >= out1)
        {
            const auto endSample = std::max (0, sampleAt (numSamples, t0, t1, out1));

            if (endSample < numSamples)
                clear (endSample, numSamples);
        }
    }
}

//==============================================================================
void Clips::applyFade (float* const* channels, int numChannels, int from, int num, Curve curve, float startAlpha, float endAlpha)
{
    if (num > 0)
        applyCurve (channels, numChannels, from, num, curve, startAlpha, endAlpha);
}

//==============================================================================
void Clips::Midi::add (const uint8_t* data, size_t size, double seconds)
{
    events.push_back ({ seconds, (uint32_t) bytes.size(), (uint32_t) size, -1 });
    bytes.insert (bytes.end(), data, data + size);
}

void Clips::Midi::matchNotes()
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
/** An audio clip as it plays: where it's reading, and each channel's resampler. */
struct Clips::Sound
{
    Audio clip;
    int64_t startSample = 0, endSample = 0;     // where it sits, in the song's samples
    double fileRate = 0.0;
    int64_t loopStart = 0, loopLength = 0;      // in the file's samples
    int64_t readPosition = 0;

    struct Channel
    {
        Lagrange resampler;
        float lastSample = 0.0f;
        bool needsPriming = true;
    };

    std::vector<Channel> channels;
    std::vector<std::vector<float>> file;       // what's read from the file, each block
    std::vector<float*> fileChannels;

    bool hasFades() const noexcept  { return clip.fadeInEnd > clip.fadeInStart || clip.fadeOutEnd > clip.fadeOutStart; }

    int64_t fileSampleAt (double seconds) const noexcept
    {
        // Floored rather than truncated, so a time before the start rounds like the rest
        return (int64_t) std::floor ((seconds - (clip.startSeconds - clip.offsetSeconds)) * clip.speed * fileRate + 0.5);
    }

    void seek (int64_t position) noexcept
    {
        if (loopLength == 0)
            readPosition = position;
        else if (position >= 0)
            readPosition = loopStart + (position % loopLength);
        else
            readPosition = loopStart + (((position % loopLength) + loopLength) % loopLength);
    }

    /** Reads from where it's got to, round the loop if there is one. */
    bool read (int num)
    {
        const auto numRead = (int) clip.channels.size();
        int offset = 0;
        std::vector<float*>& dest = fileChannels;

        auto clear = [&] (int from, int count)
        {
            for (int c = 0; c < numRead; ++c)
                std::fill (file[(size_t) c].begin() + from, file[(size_t) c].begin() + from + count, 0.0f);
        };

        auto readInto = [&] (int at, int64_t from, int count)
        {
            for (int c = 0; c < numRead; ++c)
                dest[(size_t) c] = file[(size_t) c].data() + at;

            return clip.reader->read (clip.channels.data(), dest.data(), numRead, from, count);
        };

        if (readPosition < 0)
        {
            const auto silence = (int) std::min (-readPosition, (int64_t) num);
            clear (0, silence);
            offset += silence;
            num -= silence;
            readPosition += silence;

            if (num <= 0)
                return true;
        }

        bool ok = true;

        if (loopLength == 0)
        {
            ok = readInto (offset, readPosition, num);
            readPosition += num;
        }
        else if (loopLength > 1)
        {
            while (num > 0)
            {
                const auto count = (int) std::min ((int64_t) num, loopStart + loopLength - readPosition);
                ok = readInto (offset, readPosition, count) && ok;
                readPosition += count;

                if (readPosition >= loopStart + loopLength)
                    readPosition -= loopLength;

                offset += count;
                num -= count;
            }
        }
        else
        {
            clear (offset, num);
        }

        return ok;
    }
};

//==============================================================================
struct Clips::Playing
{
    std::optional<Midi> midi;
    std::unique_ptr<Sound> sound;
    double startBeat = 0.0, endBeat = 0.0;  // the part of the song it's looked at for
    int currentIndex = 0;
    bool setSceneNext = false;
};

Clips::~Clips() = default;

Clips::Clips (TempoMap t)
    : tempo (std::move (t))
{
    scratch.reserve (16 * 140);
    mpeScratch.reserve (16 * 7);
}

void Clips::insert (std::unique_ptr<Playing> p)
{
    // In order of where they start; a clip starting where another does goes before it
    size_t i = 0;

    while (i < clips.size() && clips[i]->startBeat < p->startBeat)
        ++i;

    clips.insert (clips.begin() + (std::ptrdiff_t) i, std::move (p));
}

void Clips::add (Midi clip)
{
    auto p = std::make_unique<Playing>();
    clip.matchNotes();

    if (clip.source == 0)
        clip.source = ++nextSource;

    const auto from = tempo.toBeats (clip.startSeconds - clip.headSeconds);
    const auto to = tempo.toBeats (clip.endSeconds + clip.tailSeconds);

    if (! (to > from))
        return;

    p->startBeat = from;
    p->endBeat = from + ((to - from) + 8.0);
    p->midi = std::move (clip);
    insert (std::move (p));
}

void Clips::add (Audio clip)
{
    if ((clip.reader == nullptr && clip.inBeats == nullptr) || clip.channels.empty())
        return;

    const auto from = tempo.toBeats (clip.startSeconds - clip.headSeconds);
    const auto to = tempo.toBeats (clip.endSeconds + clip.tailSeconds);

    if (! (to > from))
        return;

    auto p = std::make_unique<Playing>();
    p->startBeat = from;
    p->endBeat = from + ((to - from) + 8.0);
    p->sound = std::make_unique<Sound>();
    p->sound->clip = std::move (clip);
    numChannels = std::max (numChannels, (int) p->sound->clip.channels.size());
    insert (std::move (p));
}

void Clips::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    const auto blockSize = std::max (1, spec.maxBlockSize);

    temp.assign ((size_t) numChannels, std::vector<float> ((size_t) blockSize));
    tempChannels.assign ((size_t) numChannels, nullptr);

    for (auto& p : clips)
    {
        if (p->sound == nullptr)
            continue;

        auto& s = *p->sound;

        if (s.clip.inBeats != nullptr)
        {
            s.clip.inBeats->prepare (sampleRate, blockSize);
            continue;
        }

        s.fileRate = s.clip.reader->getSampleRate();
        s.startSample = toSamples (s.clip.startSeconds, sampleRate);
        s.endSample = toSamples (s.clip.endSeconds, sampleRate);
        s.loopStart = s.loopLength = 0;

        const auto loopStart = s.clip.loopStartSeconds * s.clip.speed, loopEnd = s.clip.loopEndSeconds * s.clip.speed;

        if (loopEnd > loopStart && s.fileRate > 0.0)
        {
            s.loopStart = toSamples (loopStart, s.fileRate);
            s.loopLength = toSamples (loopEnd, s.fileRate) - s.loopStart;
        }

        const auto numStates = std::max ((int) s.clip.channels.size(), s.clip.reader->getNumChannels());
        s.channels.assign ((size_t) numStates, {});

        // Enough for a block at the most the file could be read through in one
        const auto most = (size_t) std::ceil ((double) blockSize * std::max (1.0, s.clip.speed) * std::max (1.0, s.fileRate / sampleRate)) + 64;
        s.file.assign (s.clip.channels.size(), std::vector<float> (most));
        s.fileChannels.assign (s.clip.channels.size(), nullptr);
    }
}

void Clips::process (ProcessContext& ctx)
{
    if (ctx.audio && numChannels > 0)
        for (int c = 0; c < ctx.audio.numChannels; ++c)
            std::fill (ctx.audio.channel (c), ctx.audio.channel (c) + ctx.numSamples, 0.0f);

    if (ctx.numSamples <= 0)
        return;

    // Where the song is; stopped, it stays where it is for the whole block
    const auto start = (double) ctx.startSample / sampleRate;
    const auto end = ctx.playing ? (double) (ctx.startSample + ctx.numSamples) / sampleRate : start;
    const auto startBeat = tempo.toBeats (start), endBeat = ctx.playing ? tempo.toBeats (end) : startBeat;
    const auto before = ctx.midi != nullptr ? ctx.midi->size() : 0;

    for (auto& p : clips)
    {
        if (p->endBeat <= startBeat)
            continue;

        if (p->startBeat >= endBeat)
            break;

        if (p->sound != nullptr)
            playAudio (*p, ctx);
        else if (p->midi->inBeats != nullptr && ctx.midi != nullptr)
            playInBeats (*p, ctx, start, end);
        else if (ctx.playing && ctx.midi != nullptr)
            play (*p, ctx, start, end);
    }

    if (ctx.midi != nullptr && ctx.midi->size() > before)
        ctx.midi->sortByTime();
}

void Clips::playAudio (Playing& p, ProcessContext& ctx)
{
    auto& s = *p.sound;
    const auto numFrames = ctx.numSamples;
    const auto clipChannels = (int) s.clip.channels.size();
    const int64_t from = ctx.startSample, to = ctx.playing ? ctx.startSample + numFrames : ctx.startSample;
    const auto t0 = (double) from / sampleRate, t1 = (double) to / sampleRate;

    for (int c = 0; c < numChannels; ++c)
    {
        std::fill (temp[(size_t) c].begin(), temp[(size_t) c].begin() + numFrames, 0.0f);
        tempChannels[(size_t) c] = temp[(size_t) c].data();
    }

    // Played in beats: what plays it does it all, up to its fades
    if (s.clip.inBeats != nullptr)
    {
        BeatAudio::Section section;
        section.channels = tempChannels.data();
        section.numSamples = numFrames;
        section.beats = { tempo.toBeats (t0), tempo.toBeats (t1) };
        section.startSeconds = t0;
        section.endSeconds = t1;
        section.contiguous = ! (ctx.jumped || ctx.firstOfLoop);
        section.firstOfLoop = ctx.firstOfLoop;
        section.rendering = ctx.rendering;
        s.clip.inBeats->process (section);
    }

    // The file, resampled to the song's rate
    else [&]
    {
        if (t1 <= s.clip.startSeconds || t0 >= s.clip.endSeconds || s.fileRate <= 0.0)
            return;

        const auto fileStart = s.fileSampleAt (t0);
        const auto numFileSamples = (int) (s.fileSampleAt (t1) - fileStart);
        s.seek (fileStart);

        const auto numToRead = numFileSamples + Lagrange::latency + 2;
        int fadeLength = 0;

        if (numFileSamples > 0)
        {
            if ((size_t) numToRead > s.file.front().size())
                for (auto& f : s.file)
                    f.resize ((size_t) numToRead);

            if (s.read (numToRead))
            {
                // Going round a loop isn't a jump that needs smoothing over
                if (ctx.jumped && ! ctx.firstOfLoop)
                    fadeLength = std::min (numFrames, 40);
            }
            else
            {
                fadeLength = std::min (numFrames, 40);

                for (auto& f : s.file)
                    std::fill (f.begin(), f.end(), 0.0f);
            }
        }
        else
        {
            // Nothing to play (stopped, say): fade from where it was, and start afresh after
            fadeLength = std::min (numFrames, 40);

            for (int c = 0; c < clipChannels && c < (int) s.channels.size(); ++c)
            {
                const auto last = s.channels[(size_t) c].lastSample;

                if (last == 0.0f)
                    continue;

                for (int i = 0; i < fadeLength; ++i)
                {
                    const auto alpha = (float) i / (float) fadeLength;
                    temp[(size_t) c][(size_t) i] = last * (1.0f - alpha);
                }
            }

            for (auto& state : s.channels)
            {
                state.resampler.reset();
                state.needsPriming = true;
                state.lastSample = 0.0f;
            }

            return;
        }

        const auto ratio = numFileSamples / (double) numFrames;

        if (ratio <= 0.0)
            return;

        const auto level = s.clip.level ? s.clip.level() : Audio::Level {};
        float gains[2];

        if (clipChannels == 2)
        {
            const auto pv = level.pan * level.gain;
            gains[0] = level.gain - pv;
            gains[1] = level.gain + pv;
        }
        else
        {
            gains[0] = gains[1] = level.gain;
        }

        for (int c = 0; c < clipChannels; ++c)
        {
            const auto* src = s.file[(size_t) c].data();
            auto* dest = temp[(size_t) c].data();
            auto& state = s.channels[(size_t) c];

            if (std::exchange (state.needsPriming, false))
            {
                float discarded[Lagrange::latency];
                state.resampler.process (1.0, src, discarded, Lagrange::latency);
            }

            state.resampler.processAdding (ratio, src + Lagrange::latency, dest, numFrames, gains[c & 1]);

            for (int i = 0; i < fadeLength; ++i)
            {
                const auto alpha = (float) i / (float) fadeLength;
                dest[i] = alpha * dest[i] + state.lastSample * (1.0f - alpha);
            }

            state.lastSample = dest[numFrames - 1];
        }

        // Nothing before the clip's start or after its end
        const auto clearAtStart = std::min (s.startSample - from, (int64_t) numFrames);
        const auto clearAtEnd = std::min (to - s.endSample, (int64_t) numFrames);

        for (int c = 0; c < clipChannels; ++c)
        {
            if (clearAtStart > 0)
                std::fill (temp[(size_t) c].begin(), temp[(size_t) c].begin() + clearAtStart, 0.0f);

            if (clearAtEnd > 0)
                std::fill (temp[(size_t) c].begin() + (numFrames - clearAtEnd), temp[(size_t) c].begin() + numFrames, 0.0f);
        }
    }();

    // Its fades
    if (s.hasFades() && ctx.playing && t1 > t0)
        fade (tempChannels.data(), clipChannels, numFrames, t0, t1, s.clip);

    // A mono clip on a track whose other clips are stereo is widened, and comes out at twice its
    // level in both channels. That's how songs have always sounded: the old engine's widening adds
    // the clip's channel to each side in the buffer the clip was played into, so the left side
    // gets the clip on top of itself and the right side gets that. Kept so songs sound the same.
    int channelsOut = clipChannels;

    if (clipChannels == 1 && numChannels == 2 && clips.size() > 1)
    {
        auto& left = temp[0];
        auto& right = temp[1];

        for (int i = 0; i < numFrames; ++i)
        {
            left[(size_t) i] += left[(size_t) i];
            right[(size_t) i] = left[(size_t) i];
        }

        channelsOut = 2;
    }

    if (ctx.audio)
        for (int c = 0; c < std::min (channelsOut, ctx.audio.numChannels); ++c)
        {
            auto* dest = ctx.audio.channel (c);
            const auto* src = temp[(size_t) c].data();

            for (int i = 0; i < numFrames; ++i)
                dest[i] += src[i];
        }
}

void Clips::play (Playing& p, ProcessContext& ctx, double start, double end)
{
    auto& clip = *p.midi;

    if (end <= start || end <= clip.startSeconds || start >= clip.endSeconds)
        return;

    const auto localStart = start - clip.startSeconds;
    const auto localEnd = end - clip.startSeconds;

    if (clip.mute)
        return;

    auto& midi = *ctx.midi;

    if (ctx.jumped || ctx.firstOfLoop || localStart <= 0.00001 || p.setSceneNext)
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

    // At the end of a pass round a loop, only note-offs land on the very last sample (so a
    // note starting on the loop's end waits for the next pass rather than being cut off)
    const auto oneSample = ctx.lastOfLoop ? (end - start) / std::max (1, ctx.numSamples) : 0.0;

    while (p.currentIndex >= 0 && p.currentIndex < numEvents)
    {
        const auto& e = clip.events[(size_t) p.currentIndex++];
        auto time = e.time;

        if (time >= localEnd - (isNoteOff (clip.data (e), e.size) ? 0.0 : oneSample))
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

    // And what's still held at the end of the pass stops just before it, with the pedals let
    // go on every channel it plays on
    if (ctx.lastOfLoop)
    {
        const auto at = (localEnd - localStart) - 0.00001;
        uint32_t channels = 0;

        for (auto& e : clip.events)
        {
            const auto* d = clip.data (e);

            if (! isNoteOn (d, e.size))
                continue;

            channels |= 1u << channelOf (d, e.size);

            if (e.time < localEnd && e.noteOff >= 0 && clip.events[(size_t) e.noteOff].time >= localEnd)
            {
                const auto& off = clip.events[(size_t) e.noteOff];
                midi.add (clip.data (off), off.size, at, clip.source);
            }
        }

        for (int channel = 1; channel <= 16; ++channel)
        {
            if ((channels & (1u << channel)) == 0)
                continue;

            for (uint8_t controller : { (uint8_t) 66, (uint8_t) 64 })
            {
                const uint8_t pedalOff[3] = { (uint8_t) (0xb0 | (channel - 1)), controller, 0 };
                midi.add (pedalOff, 3, at, clip.source);
            }

            if (! ctx.playing)
            {
                const uint8_t allOff[3] = { (uint8_t) (0xb0 | (channel - 1)), 123, 0 };
                midi.add (allOff, 3, at, clip.source);
            }
        }
    }
}

void Clips::playInBeats (Playing& p, ProcessContext& ctx, double start, double end)
{
    Session::LoopingMidi::Section section;
    section.numSamples = ctx.numSamples;
    section.beats = { tempo.toBeats (start), tempo.toBeats (end) };
    section.startSeconds = start;
    section.endSeconds = end;
    section.playing = ctx.playing;
    section.contiguous = ! (ctx.jumped || ctx.firstOfLoop);
    section.lastOfLoop = ctx.lastOfLoop;
    p.midi->inBeats->process (*ctx.midi, section);
}

void Clips::setTheScene (Playing& p, MidiBuffer& midi, double localTime)
{
    auto& clip = *p.midi;
    scratch.clear();

    for (int channel = clip.firstChannel; channel < clip.endChannel; ++channel)
        sceneFor (clip, channel, localTime, scratch);

    for (auto& m : scratch)
        midi.add (m.data(), (m[0] & 0xf0) == 0xc0 ? 2 : 3, 0.0001, clip.source);

    // Then the notes already held there
    if (clip.mute)
        return;

    if (clip.mpe)
    {
        mpeScratch.clear();
        mpe::sceneAt (clip.events.size(),
                      [&clip] (size_t i)
                      {
                          const auto& e = clip.events[i];
                          return std::tuple<const uint8_t*, uint32_t, double> { clip.data (e), e.size, e.time };
                      },
                      localTime, mpeScratch);

        for (auto& m : mpeScratch)
        {
            if (isNoteOn (m.bytes.data(), m.size))
                scaleVelocity (m.bytes.data(), m.size, clip.gain);

            midi.add (m.bytes.data(), m.size, 0.0001, clip.source);
        }

        return;
    }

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
