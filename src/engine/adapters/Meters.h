// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../LevelMeter.h"
#include "../Processor.h"
#include "../LiveInputs.h"

namespace elsewhere::engine::Meters
{
/** The engine's meter for a track's level meter device (Tracktion's LevelMeterPlugin keeps
    its place in the track and its settings): one per device, while anything holds it. */
std::shared_ptr<LevelMeter> of (te::Plugin& levelMeter);

/** The engine's meter for a song's output. */
std::shared_ptr<LevelMeter> masterOf (te::Edit&);

/** The engine plays a level meter device itself, feeding its meter. */
std::shared_ptr<Processor> processorFor (te::Plugin& levelMeter);

/** The engine's meter for an audio input, fed from the engine's own reading of the inputs
    (after the input's gain), while anything holds it. Message thread. */
std::shared_ptr<LevelMeter> inputOf (te::WaveInputDevice&);

/** Holds an input's meter still until what comes in is louder than its trigger (dB), as
    recording with a trigger starts: a trigger of -50 dB or below holds nothing. */
void holdInputMeter (te::WaveInputDevice&, float triggerDb);

/** Feeds every input meter the block the engine's just read. Audio thread: if the meters
    are being changed, the block's let go. */
void feedInputs (const LiveInputs&);

/** How many blocks the engine's fed input meters, for tests. */
int64_t getNumInputBlocksMetered();

/**
    What a meter on screen reads: the engine's meter for a level meter device, or, while
    Tracktion plays the song (--tracktion-engine), Tracktion's. Whichever is playing it is the
    one that moves; the loudest of the two is read. Message thread.
*/
class Tap
{
public:
    /** The meter of a level meter device, by its song and id. */
    Tap (te::Edit&, uint64_t levelMeter);
    explicit Tap (te::Plugin& levelMeter);
    ~Tap();

    /** A channel's loudest (dB) since last asked. */
    float takeLevel (int channel);

    /** How many channels the meter's playing. */
    int getNumChannels() const;

private:
    LevelMeter::Reader reader;
    juce::WeakReference<te::LevelMeasurer> measurer;
    te::LevelMeasurer::Client client;

    JUCE_DECLARE_NON_COPYABLE (Tap)
};

/**
    What an input's meter on screen reads: the engine's, or, while Tracktion plays the song
    (--tracktion-engine), Tracktion's; the loudest of the two. Message thread.
*/
class InputTap
{
public:
    explicit InputTap (te::WaveInputDevice&);
    ~InputTap();

    /** A channel's loudest (dB) since last asked. */
    float takeLevel (int channel);

private:
    LevelMeter::Reader reader;
    juce::WeakReference<te::LevelMeasurer> measurer;
    te::LevelMeasurer::Client client;

    JUCE_DECLARE_NON_COPYABLE (InputTap)
};
}
