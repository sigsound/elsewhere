// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Launching.h"
#include "OwnEngine.h"

namespace elsewhere::engine::Launching
{
namespace
{
    std::atomic<int> handlesMade { 0 };
    std::atomic<int64_t> blocksAdvanced { 0 };

    te::BeatPosition beat (double b)        { return te::BeatPosition::fromBeats (b); }

    te::BeatRange toRange (const Launcher::Beats& b)
    {
        return { beat (b.start), beat (b.end) };
    }

    std::optional<double> toEngine (std::optional<te::MonotonicBeat> b)
    {
        return b ? std::optional (b->v.inBeats()) : std::nullopt;
    }

    class EngineLaunchHandle final : public te::LaunchHandle::HostLaunchHandle
    {
    public:
        EngineLaunchHandle() = default;
        explicit EngineLaunchHandle (const Launcher::LaunchHandle& other) : handle (other) {}

        std::unique_ptr<HostLaunchHandle> copy() const override
        {
            return std::make_unique<EngineLaunchHandle> (handle);
        }

        te::LaunchHandle::PlayState getPlayingStatus() const override
        {
            return handle.getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing ? te::LaunchHandle::PlayState::playing
                                                                                          : te::LaunchHandle::PlayState::stopped;
        }

        std::optional<te::LaunchHandle::QueueState> getQueuedStatus() const override
        {
            if (auto q = handle.getQueuedStatus())
                return *q == Launcher::LaunchHandle::QueueState::playQueued ? te::LaunchHandle::QueueState::playQueued
                                                                           : te::LaunchHandle::QueueState::stopQueued;

            return std::nullopt;
        }

        std::optional<te::MonotonicBeat> getQueuedEventPosition() const override
        {
            if (auto p = handle.getQueuedPosition())
                return te::MonotonicBeat { beat (*p) };

            return std::nullopt;
        }

        void play (std::optional<te::MonotonicBeat> b) override         { handle.play (toEngine (b)); }
        void stop (std::optional<te::MonotonicBeat> b) override         { handle.stop (toEngine (b)); }

        void playSynced (const HostLaunchHandle& other, std::optional<te::MonotonicBeat> b) override
        {
            if (auto* o = dynamic_cast<const EngineLaunchHandle*> (&other))
                handle.playSynced (o->handle, toEngine (b));
            else
                handle.play (toEngine (b));
        }

        void setLooping (std::optional<te::BeatDuration> d) override
        {
            handle.setLooping (d ? std::optional (d->inBeats()) : std::nullopt);
        }

        void nudge (te::BeatDuration d) override                        { handle.nudge (d.inBeats()); }

        te::LaunchHandle::SplitStatus advance (const te::SyncRange& r) override
        {
            ++blocksAdvanced;
            return fromEngine (handle.advance (Launching::toEngine (r)));
        }

        std::optional<te::BeatRange> getPlayedRange() const override
        {
            if (auto r = handle.getPlayedRange())
                return toRange (*r);

            return std::nullopt;
        }

        std::optional<te::MonotonicBeatRange> getPlayedMonotonicRange() const override
        {
            if (auto r = handle.getPlayedMonotonicRange())
                return te::MonotonicBeatRange { toRange (*r) };

            return std::nullopt;
        }

        std::optional<te::BeatRange> getLastPlayedRange() const override
        {
            if (auto r = handle.getLastPlayedRange())
                return toRange (*r);

            return std::nullopt;
        }

        Launcher::LaunchHandle handle;
    };
}

void install()
{
    te::LaunchHandle::hostLaunches = []() -> std::unique_ptr<te::LaunchHandle::HostLaunchHandle>
    {
        if (! isOwn())
            return {};

        ++handlesMade;
        return std::make_unique<EngineLaunchHandle>();
    };
}

std::shared_ptr<Launcher::LaunchHandle> engineHandleOf (const std::shared_ptr<te::LaunchHandle>& h)
{
    if (h == nullptr)
        return {};

    if (auto* e = dynamic_cast<EngineLaunchHandle*> (h->getHost()))
        return std::shared_ptr<Launcher::LaunchHandle> (h, &e->handle);

    return {};
}

int getNumHandlesMade()             { return handlesMade.load(); }
int64_t getNumBlocksAdvanced()      { return blocksAdvanced.load(); }

Launcher::Block toEngine (const te::SyncRange& r)
{
    return { { r.start.beat.inBeats(), r.end.beat.inBeats() },
             { r.start.monotonicBeat.v.inBeats(), r.end.monotonicBeat.v.inBeats() } };
}

te::LaunchHandle::SplitStatus fromEngine (const Launcher::LaunchHandle::Split& s)
{
    te::LaunchHandle::SplitStatus out;
    out.playing1 = s.playing1;
    out.playing2 = s.playing2;
    out.range1 = toRange (s.range1);
    out.range2 = toRange (s.range2);
    out.isSplit = s.isSplit;

    if (s.playStart1)
        out.playStartTime1 = beat (*s.playStart1);

    if (s.playStart2)
        out.playStartTime2 = beat (*s.playStart2);

    return out;
}

} // namespace elsewhere::engine::Launching
