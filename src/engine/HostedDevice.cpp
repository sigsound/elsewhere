// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostedDevice.h"
#include "TempoMap.h"
#include "NoDenormals.h"

#include <algorithm>
#include <cmath>

namespace elsewhere::engine
{
namespace
{
    host::MidiMessage message (uint32_t time, uint8_t a, uint8_t b, uint8_t c)
    {
        host::MidiMessage m;
        m.time = time;
        m.size = 3;
        m.bytes[0] = a;
        m.bytes[1] = b;
        m.bytes[2] = c;
        return m;
    }

    void inTimeOrder (std::vector<host::MidiMessage>& messages, size_t from)
    {
        std::stable_sort (messages.begin() + (std::ptrdiff_t) from, messages.end(),
                          [] (const host::MidiMessage& a, const host::MidiMessage& b) { return a.time < b.time; });
    }
}

HostedDevice::HostedDevice()
{
    midiIn.reserve (4096);
    midiOut.reserve (4096);
}

void HostedDevice::prepare (double rate, int maxBlockSize)
{
    sampleRate = rate;
    scratchCapacity = std::max (1, maxBlockSize);
    scratch.assign ((size_t) (2 * scratchCapacity), 0.0f);
    dryCapacity = scratchCapacity;
    dry.assign ((size_t) (2 * dryCapacity), 0.0f);
    scratchChannels.assign (2, nullptr);
    dryChannels.assign (2, nullptr);
}

void HostedDevice::silence (ProcessContext& ctx)
{
    for (int c = 0; ctx.audio && c < ctx.audio.numChannels; ++c)
        std::fill (ctx.audio.channels[c], ctx.audio.channels[c] + ctx.numSamples, 0.0f);

    if (ctx.midi != nullptr)
        ctx.midi->clear();
}

//==============================================================================
void HostedDevice::play (host::Plugin& plugin, ProcessContext& ctx, const host::Transport& transport,
                         float dryLevel, float wetLevel, bool panic, uint32_t midiSource)
{
    const NoDenormals noDenormals;
    const auto numSamples = ctx.numSamples;

    midiIn.clear();

    if (ctx.midi != nullptr)
        notesIn (*ctx.midi, numSamples, ctx.playing, panic);

    const auto destChannels = ctx.audio ? ctx.audio.numChannels : 0;
    const auto inputs = (int) plugin.getMainInputChannels(), outputs = (int) plugin.getMainOutputChannels();
    const auto channels = std::max (std::max (1, inputs), outputs);

    if (destChannels == channels)
    {
        playThrough (plugin, ctx.audio.channels, channels, numSamples, transport, dryLevel, wetLevel);
    }
    else
    {
        // Grown only for a plug-in with more channels, or a block longer, than it was ready for
        if ((int) scratchChannels.size() < channels || scratchCapacity < numSamples)
        {
            scratchCapacity = std::max (scratchCapacity, numSamples);
            scratch.assign ((size_t) (std::max (channels, (int) scratchChannels.size()) * scratchCapacity), 0.0f);
            scratchChannels.assign ((size_t) std::max (channels, (int) scratchChannels.size()), nullptr);
        }

        for (int c = 0; c < channels; ++c)
        {
            auto* s = scratchChannels[(size_t) c] = scratch.data() + (size_t) c * (size_t) scratchCapacity;

            if (c < destChannels)
                std::copy (ctx.audio.channels[c], ctx.audio.channels[c] + numSamples, s);
            else
                std::fill (s, s + numSamples, 0.0f);
        }

        // Stereo going into a mono input is averaged; mono into a stereo one, doubled
        if (destChannels == 1 && inputs == 2)
        {
            std::copy (scratchChannels[0], scratchChannels[0] + numSamples, scratchChannels[1]);
        }
        else if (destChannels == 2 && inputs == 1)
        {
            auto* s = scratchChannels[0];
            const auto* right = ctx.audio.channels[1];

            for (int i = 0; i < numSamples; ++i)
                s[i] += right[i];

            for (int i = 0; i < numSamples; ++i)
                s[i] *= 0.5f;
        }

        playThrough (plugin, scratchChannels.data(), channels, numSamples, transport, dryLevel, wetLevel);

        // Back, a mono output filling both sides of what follows
        for (int c = 0; c < destChannels; ++c)
        {
            auto* out = ctx.audio.channels[c];

            if (c < channels)
                std::copy (scratchChannels[(size_t) c], scratchChannels[(size_t) c] + numSamples, out);
            else if (c < 2)
                std::copy (scratchChannels[0], scratchChannels[0] + numSamples, out);
            else
                std::fill (out, out + numSamples, 0.0f);
        }
    }

    if (ctx.midi != nullptr)
    {
        ctx.midi->clear();
        inTimeOrder (midiOut, 0);

        for (auto& m : midiOut)
            if (m.size > 0)
                ctx.midi->add (m.bytes, m.size, m.time / sampleRate, midiSource);
    }
}

//==============================================================================
void HostedDevice::notesIn (const MidiBuffer& incoming, int numSamples, bool playing, bool panic)
{
    if (panic)
    {
        for (int chan = 1; chan <= 16; ++chan)
        {
            const auto cc = (uint8_t) (0xb0 | (chan - 1));
            midiIn.push_back (message (0, cc, 123, 0));    // all notes off
            midiIn.push_back (message (0, cc, 64, 0));     // sustain pedal off
        }
    }

    if (incoming.allNotesOff)
    {
        uint32_t pedalsLetGo = 0;

        for (int note = 0; note < 128; ++note)
        {
            for (int chan = 1; chan <= 16; ++chan)
            {
                if (! isActive (chan, note))
                    continue;

                const auto status = (uint8_t) (chan - 1);
                midiIn.push_back (message (0, (uint8_t) (0x80 | status), (uint8_t) note, 0));

                if ((pedalsLetGo & (1u << chan)) == 0)
                {
                    pedalsLetGo |= (1u << chan);
                    midiIn.push_back (message (0, (uint8_t) (0xb0 | status), 66, 0));    // sostenuto off
                    midiIn.push_back (message (0, (uint8_t) (0xb0 | status), 64, 0));    // sustain off

                    // Not while playing: some plug-ins ignore the notes that follow one
                    if (! playing)
                        midiIn.push_back (message (0, (uint8_t) (0xb0 | status), 123, 0));
                }
            }
        }

        forgetNotes();
    }

    const auto first = midiIn.size();

    for (auto m : incoming)
    {
        if (m.size < 1 || m.size > 3)
            continue;

        const auto status = m.data[0] & 0xf0;
        const auto chan = (m.data[0] & 0x0f) + 1;
        const auto note = m.size > 1 ? (m.data[1] & 0x7f) : 0;
        const auto velocity = m.size > 2 ? m.data[2] : 0;

        if (status == 0x90 && velocity != 0)
        {
            if (isActive (chan, note))
                continue;

            active[(size_t) note] |= (uint16_t) (1u << (chan - 1));
        }
        else if (status == 0x80 || status == 0x90)
        {
            active[(size_t) note] &= (uint16_t) ~(1u << (chan - 1));
        }

        host::MidiMessage h;
        h.time = (uint32_t) std::clamp ((int) std::nearbyint (m.time * sampleRate), 0, std::max (0, numSamples - 1));
        h.size = (uint8_t) m.size;
        std::copy (m.data, m.data + m.size, h.bytes);
        midiIn.push_back (h);
    }

    inTimeOrder (midiIn, first);
}

void HostedDevice::playThrough (host::Plugin& plugin, float* const* channels, int numChannels, int numSamples,
                                const host::Transport& transport, float dryLevel, float wetLevel)
{
    const auto keepDry = dryLevel > 0.00004f;

    if (keepDry)
    {
        if ((int) dryChannels.size() < numChannels || dryCapacity < numSamples)
        {
            dryCapacity = std::max (dryCapacity, numSamples);
            const auto n = std::max (numChannels, (int) dryChannels.size());
            dry.assign ((size_t) n * (size_t) dryCapacity, 0.0f);
            dryChannels.assign ((size_t) n, nullptr);
        }

        for (int c = 0; c < numChannels; ++c)
        {
            dryChannels[(size_t) c] = dry.data() + (size_t) c * (size_t) dryCapacity;
            std::copy (channels[c], channels[c] + numSamples, dryChannels[(size_t) c]);
        }
    }

    midiOut.clear();
    const auto numIn = std::min ((int) plugin.getMainInputChannels(), numChannels);
    const auto numOut = std::min ((int) plugin.getMainOutputChannels(), numChannels);

    plugin.process (channels, (uint32_t) numIn, channels, (uint32_t) numOut, (uint32_t) numSamples,
                    midiIn.data(), midiIn.size(), midiOut, transport);

    for (int c = numOut; c < numChannels; ++c)
        std::fill (channels[c], channels[c] + numSamples, 0.0f);

    if (wetLevel < 0.999f)
        for (int c = 0; c < numChannels; ++c)
            for (int i = 0; i < numSamples; ++i)
                channels[c][i] *= wetLevel;

    if (keepDry)
        for (int c = 0; c < numChannels; ++c)
            for (int i = 0; i < numSamples; ++i)
                channels[c][i] += dryChannels[(size_t) c][i] * dryLevel;
}

//==============================================================================
host::Transport HostedDevice::transportFor (const ProcessContext& ctx, double sampleRate)
{
    host::Transport t;

    if (ctx.tempo == nullptr)
        return t;

    const auto& tempo = *ctx.tempo;
    const auto seconds = ctx.startSeconds;
    const auto sig = tempo.timeSignatureAt (seconds);

    t.valid = true;
    t.playing = ctx.playing;
    t.recording = ctx.transport.recording;
    t.looping = ctx.transport.looping;
    t.bpm = tempo.bpmAt (seconds);
    t.barStartBeats = tempo.quarterNotesOfBarStart (seconds);
    t.beats = std::max (t.barStartBeats, tempo.toQuarterNotes (seconds));
    t.seconds = seconds;
    t.samples = toSamples (seconds, sampleRate);
    t.timeSigNumerator = (uint16_t) std::max (1, sig.numerator);
    t.timeSigDenominator = (uint16_t) std::max (1, sig.denominator);

    if (t.looping)
    {
        t.loopStartBeats = tempo.toQuarterNotes (ctx.transport.loopStartSeconds);
        t.loopEndBeats = tempo.toQuarterNotes (ctx.transport.loopEndSeconds);
    }

    return t;
}

} // namespace elsewhere::engine
