// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <vector>

namespace elsewhere::engine
{
class TempoMap;

/** One point on a control's automation: where (in seconds, or beats), its value, and the
    shape of the curve from it to the next (0 straight, up to ±0.5 bent, beyond that held at
    one end for part of the way; see Bezier.h). */
struct AutomationPoint
{
    double time = 0.0;
    float value = 0.0f;
    float curve = 0.0f;
};

/**
    A control's automation: its points, in order, in seconds or in the song's beats.

    Before its first point the control is at the first point's value, after its last at the
    last's, and a single point holds the control at its value. Two points at the same place
    jump from one value to the other there.
*/
struct Automation
{
    std::vector<AutomationPoint> points;
    bool inBeats = false;

    bool isEmpty() const noexcept       { return points.empty(); }
};

/**
    Reads an automation's value as a song plays through it, remembering where it got to so a
    song playing forward finds the next point straight away. Any position can be asked for,
    in any order.
*/
class AutomationReader
{
public:
    /** The value at a position, in the automation's own seconds or beats. */
    float valueAt (const Automation&, double position) noexcept;

    /** The value where a block starts, in the song's seconds (in beats through the tempo
        map, for one in beats). */
    float valueAtSeconds (const Automation&, double seconds, const TempoMap*) noexcept;

private:
    int index = -1;
};

/**
    A control's automation as it is now, changed on the main thread while the song plays and
    picked up by the audio thread at its next block, without locks or the audio thread ever
    freeing what it read.

    The audio thread calls use() before reading and done() once it's finished; what use()
    returns stays as it is until then. The main thread gives it a new automation with set()
    and lets go of the old ones as they stop being read.
*/
class LiveAutomation
{
public:
    explicit LiveAutomation (std::shared_ptr<const Automation> = {});

    /** From the main thread: the automation from now on (null for none). */
    void set (std::shared_ptr<const Automation>);

    /** The automation as it is now (the latest given, as the main thread sees it). */
    std::shared_ptr<const Automation> get() const       { return current; }

    /** From the audio thread: the automation to read this block (null for none). */
    const Automation* use() noexcept;
    void done() noexcept;

    /** From the main thread: lets go of automations the audio thread is no longer reading. */
    void collectGarbage();

private:
    std::atomic<const Automation*> latest { nullptr }, reading { nullptr };
    std::shared_ptr<const Automation> current;                  // main thread
    std::vector<std::shared_ptr<const Automation>> retired;     // main thread, perhaps still being read
};

} // namespace elsewhere::engine
