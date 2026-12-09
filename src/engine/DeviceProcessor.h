// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Processor.h"

#include <algorithm>
#include <string>

namespace elsewhere::engine
{
/**
    What one of Elsewhere's devices is, as the song and the app need to know it: fixed for the
    kind of device, whatever it's set to.
*/
struct DeviceKind
{
    enum class Plays
    {
        effect,         ///< works on the sound coming in
        instrument,     ///< plays the notes it's given, taking no sound in
        midiEffect      ///< works on the notes, passing them on; makes no sound of its own
    };

    std::string type;           ///< as projects save it ("elsewhereChorus")
    std::string name;           ///< as it's shown ("Elsewhere Chorus")
    std::string description;    ///< as it's described when selected; empty for its name
    Plays plays = Plays::effect;

    /** Whether it makes sound with nothing coming in (an instrument, or an echo or reverb that
        keeps going). */
    bool soundsWithoutInput = false;

    /** Whether it rings on after its input stops (for tailSeconds()). */
    bool rings = false;

    /** Whether it takes a second stereo input, for a key: another track's sound deciding what
        it does (a compressor's). */
    bool keyed = false;

    bool isInstrument() const noexcept              { return plays == Plays::instrument; }
    bool isMidiEffect() const noexcept              { return plays == Plays::midiEffect; }
    bool takesNotes() const noexcept                { return plays != Plays::effect; }
    const std::string& describedAs() const noexcept { return description.empty() ? name : description; }
};

/**
    One of Elsewhere's own devices as the engine plays it: a Processor that says what it is
    (kind()) and, as it's set now, how long it rings on and how late its sound is.
*/
class DeviceProcessor : public Processor
{
public:
    /** What it is. The same object every time. */
    virtual const DeviceKind& kind() const = 0;

    /** How long it rings on after its input stops, in seconds, as it's set now. */
    virtual double tailSeconds() const                  { return 0.0; }

    /** How late its sound is, in seconds (a part of a sample, for some), once it's prepared. */
    virtual double latencySeconds() const               { return 0.0; }

    /** How many channels it gives out for so many coming in: two for an instrument, otherwise as
        many as come in, up to two. */
    virtual int outputChannels (int numInputs) const    { return kind().isInstrument() ? 2 : std::min (numInputs, 2); }

    /** A name for a note it plays (a drum's pad), or empty for none. */
    virtual std::string noteName (int /*note*/) const   { return {}; }
};

} // namespace elsewhere::engine
