// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Launcher.h"
#include "TempoMap.h"

#include <cmath>

namespace elsewhere::engine::Launcher
{
LaunchHandle::LaunchHandle (const LaunchHandle& other)
{
    const auto c = other.current.load();
    current.store (c);
    runsStarted = c ? c->run : 0;
}

LaunchHandle::PlayState LaunchHandle::getPlayingStatus() const noexcept
{
    return playState.load (std::memory_order_acquire);
}

std::optional<LaunchHandle::QueueState> LaunchHandle::getQueuedStatus() const noexcept
{
    const auto n = peekNext();
    return n ? std::optional (n->state) : std::nullopt;
}

std::optional<double> LaunchHandle::getQueuedPosition() const noexcept
{
    const auto n = peekNext();
    return n ? n->position : std::nullopt;
}

void LaunchHandle::play (std::optional<double> monotonicBeat) noexcept
{
    pushNext (QueueState::playQueued, monotonicBeat);
}

void LaunchHandle::playSynced (const LaunchHandle& other, std::optional<double> monotonicBeat) noexcept
{
    syncFrom.store (other.current.load());
    play (monotonicBeat);
}

void LaunchHandle::setLooping (std::optional<double> beats) noexcept
{
    loopLength.store (beats);
}

void LaunchHandle::nudge (double beats) noexcept
{
    if (playState.load (std::memory_order_acquire) != PlayState::playing)
        return;

    nudgeBeats.fetch_add (beats, std::memory_order_acq_rel);
}

void LaunchHandle::stop (std::optional<double> monotonicBeat) noexcept
{
    if (playState.load (std::memory_order_acquire) == PlayState::stopped)
    {
        // Not playing: all there is to stop is a launch still waiting
        if (getQueuedStatus() == QueueState::playQueued)
            next.store (std::nullopt);

        return;
    }

    pushNext (QueueState::stopQueued, monotonicBeat);
}

std::optional<Beats> LaunchHandle::getPlayedRange() const noexcept
{
    if (auto c = current.load())
        return Beats::from (c->startBeat, c->duration);

    return std::nullopt;
}

std::optional<Beats> LaunchHandle::getPlayedMonotonicRange() const noexcept
{
    if (auto c = current.load())
        return Beats::from (c->startMonotonicBeat, c->duration);

    return std::nullopt;
}

std::optional<Beats> LaunchHandle::getLastPlayedRange() const noexcept
{
    return lastPlayed.load();
}

LaunchHandle::Runs LaunchHandle::getRuns() const noexcept
{
    Runs r;

    // What it's playing first: a run that finishes in between is then among those finished
    if (auto c = current.load(); c && playState.load (std::memory_order_acquire) == PlayState::playing)
        r.playing = Run { c->run, Beats::from (c->startBeat, c->duration) };

    finished.lock();
    const auto total = finished.value.total;
    const auto count = (int) std::min<uint64_t> (total, (uint64_t) maxFinished);

    for (int i = 0; i < count; ++i)
        r.finished[(size_t) i] = finished.value.runs[(size_t) ((total - (uint64_t) count + (uint64_t) i) % maxFinished)];

    finished.unlock();
    r.numFinished = count;
    r.totalFinished = total;

    // The one it was playing may have finished since: it's then among those
    if (r.playing && count > 0 && r.playing->number <= r.finished[(size_t) count - 1].number)
        r.playing.reset();

    return r;
}

LaunchHandle::Current LaunchHandle::startRun (double startBeat, double startMonotonicBeat, double duration) noexcept
{
    return Current { startBeat, startMonotonicBeat, duration, ++runsStarted };
}

void LaunchHandle::finishRun (const std::optional<Current>& c, double duration) noexcept
{
    if (! c || c->run == 0)
        return;

    finished.lock();
    auto& f = finished.value;
    f.runs[(size_t) (f.total % maxFinished)] = Run { c->run, Beats::from (c->startBeat, std::max (0.0, duration)) };
    ++f.total;
    finished.unlock();
}

std::optional<LaunchHandle::Next> LaunchHandle::peekNext() const noexcept
{
    if (! next.tryLock())
        return std::nullopt;

    auto n = next.value;
    next.unlock();
    return n;
}

void LaunchHandle::pushNext (QueueState s, std::optional<double> position) noexcept
{
    next.store (Next { s, position });
}

//==============================================================================
LaunchHandle::Split LaunchHandle::advance (const Block& block) noexcept
{
    const auto songBeats = block.song;
    const auto monoBeats = block.monotonic;
    const auto duration = monoBeats.length();
    const auto state = playState.load (std::memory_order_acquire);

    // What's queued is taken for the whole block, unless the main thread's queueing just now
    std::optional<Next> queued;
    const bool locked = next.tryLock();

    if (locked && next.value.has_value())
        queued = next.value;

    struct Unlock
    {
        Locked<std::optional<Next>>& n;
        bool locked;
        ~Unlock()   { if (locked) n.unlock(); }
    } unlock { next, locked };

    auto clearQueued = [&]
    {
        if (queued.has_value())
            next.value = std::nullopt;
    };

    auto setPlaying = [this] (PlayState s)    { playState.store (s, std::memory_order_release); };
    auto keepLastPlayed = [this] (const std::optional<Current>& c)
    {
        if (c)
            lastPlayed.store (Beats::from (c->startBeat, c->duration));
    };

    auto cs = current.load();
    Split split;

    // Not moving: only a stop is done, straight away
    if (duration == 0.0)
    {
        if (queued && queued->state == QueueState::stopQueued)
        {
            split.playing1 = false;
            keepLastPlayed (cs);

            if (cs)
                finishRun (cs, cs->duration);

            current.store (std::nullopt);
            setPlaying (PlayState::stopped);
            clearQueued();
        }

        return split;
    }

    auto carryOn = [&]
    {
        split.playing1 = state == PlayState::playing;
        split.range1 = songBeats;
        split.playStart1 = cs ? std::optional (cs->startBeat) : std::nullopt;

        if (cs)
        {
            if (const auto n = nudgeBeats.exchange (0.0, std::memory_order_acq_rel); std::abs (n) > 0.01)
            {
                const auto before = cs->duration;
                cs->duration = std::max (cs->duration + n, 0.0);
                const auto moved = cs->duration - before;
                cs->startBeat = cs->startBeat - moved;
                cs->startMonotonicBeat = cs->startMonotonicBeat - moved;
            }

            cs->duration = cs->duration + duration;
            current.store (cs);
        }

        if (state == PlayState::stopped || split.isSplit || ! split.playStart1)
            return;

        // Started again every so many beats
        if (auto every = loopLength.load())
        {
            const auto elapsed = songBeats.end - *split.playStart1;

            if (elapsed <= *every || elapsed > *every + duration)
                return;

            const auto second = std::fmod (elapsed, *every);
            const auto first = duration - second;

            split.playing1 = true;
            split.range1 = songBeats.withLength (first);
            split.playing2 = true;
            split.range2 = Beats::from (split.range1.end, second);
            split.playStart2 = split.range2.start;
            split.isSplit = true;

            finishRun (cs, cs->duration - second);
            current.store (startRun (*split.playStart2, monoBeats.start + first, second));
        }
    };

    if (! queued)
    {
        carryOn();
        return split;
    }

    if (queued->state == QueueState::playQueued)
    {
        if (! queued->position)
        {
            // As soon as it can: this block
            split.playing1 = true;
            split.range1 = songBeats;
            split.playStart1 = songBeats.start;

            if (cs)
                finishRun (cs, cs->duration);

            current.store (startRun (songBeats.start, monoBeats.start, duration));
            setPlaying (PlayState::playing);
            clearQueued();
        }
        else if (*queued->position <= monoBeats.start)
        {
            // It's due by now: playing for the whole block, from as long ago as it was due
            if (auto from = syncFrom.load())
            {
                split.playing1 = true;
                split.range1 = songBeats;
                split.playStart1 = from->startBeat;

                if (cs)
                    finishRun (cs, cs->duration);

                current.store (startRun (from->startBeat, from->startMonotonicBeat, monoBeats.end - from->startMonotonicBeat));
                syncFrom.store (std::nullopt);
            }
            else
            {
                split.playing1 = true;
                split.range1 = songBeats;
                split.playStart1 = split.range1.start;
                keepLastPlayed (cs);

                if (cs)
                    finishRun (cs, cs->duration);

                const auto sinceLaunch = monoBeats.end - *queued->position;
                current.store (startRun (songBeats.end - sinceLaunch, *queued->position, sinceLaunch));
            }

            setPlaying (PlayState::playing);
            clearQueued();
        }
        else if (monoBeats.contains (*queued->position))
        {
            // It starts partway through the block
            const auto first = *queued->position - monoBeats.start;
            const auto second = monoBeats.end - *queued->position;

            split.playing1 = state == PlayState::playing;
            split.range1 = songBeats.withLength (first);
            split.playStart1 = cs ? std::optional (cs->startBeat) : std::nullopt;
            split.playing2 = true;
            split.range2 = Beats::endingAt (songBeats.end, second);
            split.isSplit = true;

            if (cs)
                finishRun (cs, cs->duration + first);

            if (auto from = syncFrom.load())
            {
                split.playStart2 = from->startBeat;
                syncFrom.store (std::nullopt);
                current.store (startRun (from->startBeat, from->startMonotonicBeat, monoBeats.end - from->startMonotonicBeat));
            }
            else
            {
                split.playStart2 = split.range2.start;
                keepLastPlayed (cs);
                current.store (startRun (*split.playStart2, *queued->position, second));
            }

            setPlaying (PlayState::playing);
            clearQueued();
        }
        else
        {
            carryOn();
        }

        return split;
    }

    // A stop
    if (state == PlayState::stopped)
    {
        split.playing1 = false;
        split.range1 = songBeats;
        current.store (std::nullopt);
        clearQueued();
    }
    else if (! queued->position || *queued->position <= monoBeats.start)
    {
        split.playing1 = false;
        split.range1 = songBeats;
        keepLastPlayed (cs);

        if (cs)
            finishRun (cs, cs->duration);

        current.store (std::nullopt);
        setPlaying (PlayState::stopped);
        clearQueued();
    }
    else if (monoBeats.contains (*queued->position))
    {
        const auto first = *queued->position - monoBeats.start;
        const auto second = monoBeats.end - *queued->position;

        split.playing1 = state == PlayState::playing;
        split.range1 = songBeats.withLength (first);
        split.playStart1 = cs ? std::optional (cs->startBeat) : std::nullopt;
        split.playing2 = false;
        split.range2 = Beats::endingAt (songBeats.end, second);
        split.isSplit = true;

        keepLastPlayed (cs);

        if (cs)
            finishRun (cs, cs->duration + first);

        current.store (std::nullopt);
        setPlaying (PlayState::stopped);
        clearQueued();
    }
    else
    {
        carryOn();
    }

    return split;
}

//==============================================================================
double slotLoopBeats (double recordedBeats, double beatsPerBar) noexcept
{
    if (! (beatsPerBar > 0.0))
        return recordedBeats;

    return std::max (1.0, std::round (recordedBeats / beatsPerBar)) * beatsPerBar;
}

double nextLaunchBeat (Quantisation q, const TempoMap& tempo, double beat) noexcept
{
    constexpr auto roundUp = 1.0 - 1.0e-10;

    if (q <= 0.0)
        return beat;

    auto bb = tempo.toBarsAndBeats (tempo.toSeconds (beat));

    if (q >= 1.0)
    {
        // Whole bars
        const auto bars = bb.bars + (bb.beats / bb.numerator);
        bb.bars = static_cast<int> (q * (int) std::floor (bars / q + roundUp));
        bb.beats = 0.0;
    }
    else
    {
        // Parts of a bar
        const auto every = bb.numerator * q;
        bb.beats = every * std::floor ((bb.beats / every) + roundUp);
    }

    return tempo.toBeats (bb);
}

double launchOffset (const std::function<double (double)>& next, double beat, std::optional<Beats> loop)
{
    auto launch = beat;

    // Never before the song starts
    for (;;)
    {
        launch = next (launch);

        if (launch >= 0.0)
            break;

        launch = launch + 0.001;
    }

    if (! loop || launch < loop->end)
        return launch - beat;

    // Past the loop's end: the first launch point round from its start
    launch = next (loop->start);

    if (! loop->contains (launch))
        launch = loop->start;

    if (loop->contains (beat))
        return (loop->end - beat) + (launch - loop->start);

    return launch - beat;
}

} // namespace elsewhere::engine::Launcher
