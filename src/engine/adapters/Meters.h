// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../LevelMeter.h"
#include "../Processor.h"

namespace elsewhere::engine::Meters
{
/** The engine's meter for a track's level meter device (Tracktion's LevelMeterPlugin keeps
    its place in the track and its settings): one per device, while anything holds it. */
std::shared_ptr<LevelMeter> of (te::Plugin& levelMeter);

/** The engine's meter for a song's output. */
std::shared_ptr<LevelMeter> masterOf (te::Edit&);

/** The engine plays a level meter device itself, feeding its meter. */
std::shared_ptr<Processor> processorFor (te::Plugin& levelMeter);

/**
    What a meter on screen reads: the engine's meter for a level meter device, or, while
    Tracktion plays the song (--tracktion-engine), Tracktion's. Whichever is playing it is the
    one that moves; the loudest of the two is read. Message thread.
*/
class Tap
{
public:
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
}
