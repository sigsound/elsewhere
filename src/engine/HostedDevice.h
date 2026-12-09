// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"
#include "../host/HostPlugin.h"

#include <array>
#include <cstdint>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Plays a hosted plug-in (any of Elsewhere's own hosts, through host::Plugin) as one of the
    engine's devices, over a block of the engine's audio and MIDI.

    - Notes: a panic (all notes and the sustain pedal off on every channel) when asked for; at
      a jump (the block's MIDI marked allNotesOff), every note still sounding let go of, with
      the pedals, and all notes off as well when the song isn't playing; a note started again
      while it's still sounding passed on only once. Each message goes at the sample its time
      rounds to (to the nearest, halves to even), within the block, in time order.
    - Channels: played in place when the block has as many channels as the plug-in works on
      (the larger of its inputs, at least one, and its outputs); otherwise through a scratch
      buffer, stereo going into a mono input averaged, mono into a stereo one doubled, and a
      mono output filling both sides of what follows.
    - Levels: what comes out scaled by the wet level (unless it's at least 0.999), with what
      went in added back at the dry level (unless it's below 0.00004).
    - What it plays out: the plug-in's notes, in time order, in place of the block's; the
      block's MIDI is cleared when it makes none.

    Not thread-safe: one thread plays it (see Processor). Whoever owns the plug-in makes sure
    it isn't changed while it's played.
*/
class HostedDevice
{
public:
    HostedDevice();

    /** Ready for blocks of up to maxBlockSize samples (allocates). */
    void prepare (double sampleRate, int maxBlockSize);

    /** Plays the plug-in over the block. panic: a MIDI panic was asked for since the last
        block. midiSource: what the notes it makes are marked as coming from. */
    void play (host::Plugin&, ProcessContext&, const host::Transport&, float dryLevel, float wetLevel,
               bool panic, uint32_t midiSource);

    /** The block silenced, for one played while its plug-in can't be (being changed, say). */
    static void silence (ProcessContext&);

    /** Where the song is for a block, for the plug-in: from the block's tempo map (none, and
        it's told there's no timeline). */
    static host::Transport transportFor (const ProcessContext&, double sampleRate);

    /** Notes still sounding, as notes on (channel 1-16, note 0-127), forgotten. */
    void forgetNotes() noexcept         { active.fill (0); }

    /** What it last handed the plug-in, for tests. */
    const std::vector<host::MidiMessage>& getNotesIn() const noexcept     { return midiIn; }

private:
    void notesIn (const MidiBuffer&, int numSamples, bool playing, bool panic);
    void playThrough (host::Plugin&, float* const* channels, int numChannels, int numSamples,
                      const host::Transport&, float dryLevel, float wetLevel);

    bool isActive (int channel, int note) const noexcept    { return (active[(size_t) note] & (1u << (channel - 1))) != 0; }

    double sampleRate = 48000.0;
    std::array<uint16_t, 128> active {};          // for each note, a bit for each channel it's sounding on
    std::vector<host::MidiMessage> midiIn, midiOut;
    std::vector<float> scratch, dry;
    std::vector<float*> scratchChannels, dryChannels;
    int scratchCapacity = 0, dryCapacity = 0;
};

} // namespace elsewhere::engine
