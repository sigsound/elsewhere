// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Launching.h"
#include "OwnEngine.h"
#include "SongFromEdit.h"
#include "SongTempo.h"
#include "OpenSong.h"
#include "../../Playback.h"

namespace elsewhere::engine::Launching
{
namespace
{
    std::atomic<int> handlesMade { 0 }, engineLaunches { 0 };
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

//==============================================================================
namespace
{
    te::LaunchQuantisation& quantisationOf (te::Clip& c)
    {
        if (! c.usesGlobalLaunchQuatisation())
            if (auto own = c.getLaunchQuantisation())
                return *own;

        return c.edit.getLaunchQuantisation();
    }

    /** The engine's handle for a clip, or null when Tracktion's is the one. */
    std::shared_ptr<Launcher::LaunchHandle> engineHandleOfClip (te::Clip& c)
    {
        return engineHandleOf (c.getLaunchHandle());
    }

    /** Starts the song from the top of the bar it's in, if it's stopped. */
    void ensurePlaying (te::Edit& edit)
    {
        Playback p (edit);

        if (! p.isPlaying())
        {
            auto& ts = edit.tempoSequence;
            const auto bb = ts.toBarsAndBeats (te::TimePosition::fromSeconds (p.getPosition()));
            p.setPosition (ts.toTime (te::tempo::BarsAndBeats { .bars = bb.bars }).inSeconds());
            p.waitForSyncPointChange();
        }
    }
}

std::optional<double> launchBeatOf (te::Clip& c)
{
    Playback p (c.edit);
    const auto sync = p.getSyncPoint();

    if (! sync)
        return std::nullopt;

    const auto tempo = songTempoOf (c.edit);
    const auto q = te::toBarFraction (quantisationOf (c).type.get());
    std::optional<Launcher::Beats> loop;

    if (p.isLooping())
    {
        const auto r = p.getLoopRange();
        const auto& tempo = *engine::tempoOf (c.edit);
        loop = Launcher::Beats { tempo.toBeats (r.start), tempo.toBeats (r.end) };
    }

    const auto wait = Launcher::launchOffset ([&] (double b) { return Launcher::nextLaunchBeat (q, tempo, b); },
                                              sync->beat, loop);
    return sync->monotonicBeat + wait;
}

void stop (te::Clip& c)
{
    const auto at = Playback (c.edit).isPlaying() ? launchBeatOf (c) : std::nullopt;

    if (auto h = engineHandleOfClip (c))
    {
        ++engineLaunches;
        h->stop (at);
    }
    else if (auto lh = c.getLaunchHandle())
    {
        lh->stop (at ? std::optional (te::MonotonicBeat { te::BeatPosition::fromBeats (*at) }) : std::nullopt);
    }
}

void launch (te::Clip& c)
{
    auto& edit = c.edit;
    const bool wasPlaying = Playback (edit).isPlaying();
    ensurePlaying (edit);

    if (auto* t = dynamic_cast<te::AudioTrack*> (c.getTrack()))
        for (auto* slot : t->getClipSlotList().getClipSlots())
            if (auto* other = slot->getClip(); other != nullptr && other != &c)
                stop (*other);

    const auto at = launchBeatOf (c);

    if (auto h = engineHandleOfClip (c))
    {
        ++engineLaunches;
        h->play (at);
    }
    else if (auto lh = c.getLaunchHandle())
    {
        lh->play (at ? std::optional (te::MonotonicBeat { te::BeatPosition::fromBeats (*at) }) : std::nullopt);
    }

    if (! wasPlaying)
        Playback (edit).play();
}

void stopTrack (te::AudioTrack& t)
{
    for (auto* slot : t.getClipSlotList().getClipSlots())
        if (auto* c = slot->getClip())
            stop (*c);
}

void stopAll (te::Edit& e)
{
    for (auto* t : te::getAudioTracks (e))
        stopTrack (*t);
}

void launchScene (te::Edit& edit, int sceneIndex)
{
    for (auto* t : te::getAudioTracks (edit))
    {
        auto slots = t->getClipSlotList().getClipSlots();

        if (auto* slot = slots[sceneIndex])
        {
            if (auto* c = slot->getClip())
                launch (*c);
            else
                stopTrack (*t);
        }
    }
}

void backToArrangement (te::AudioTrack& t)
{
    for (auto* slot : t.getClipSlotList().getClipSlots())
    {
        if (auto* c = slot->getClip())
        {
            if (auto h = engineHandleOfClip (*c))
            {
                ++engineLaunches;
                h->stop (std::nullopt);
            }
            else if (auto lh = c->getLaunchHandle())
            {
                lh->stop ({});
            }
        }
    }

    t.playSlotClips = false;
}

Status statusOf (te::Clip& c)
{
    Status s;

    if (auto h = engineHandleOfClip (c))
    {
        if (auto q = h->getQueuedStatus())
            s.queued = *q == Launcher::LaunchHandle::QueueState::playQueued;

        s.running = h->getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing;
        s.playing = ! s.queued && s.running;
        s.played = h->getPlayedRange();
        return s;
    }

    if (auto lh = c.getLaunchHandle())
    {
        if (auto q = lh->getQueuedStatus())
            s.queued = *q == te::LaunchHandle::QueueState::playQueued;

        s.running = lh->getPlayingStatus() == te::LaunchHandle::PlayState::playing;
        s.playing = ! s.queued && s.running;

        if (auto r = lh->getPlayedRange())
            s.played = Launcher::Beats { r->getStart().inBeats(), r->getEnd().inBeats() };
    }

    return s;
}

int getNumEngineLaunches()          { return engineLaunches.load(); }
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

//==============================================================================
void launch (OpenSong& song, uint64_t clip)
{
    if (auto* c = song.tracktionClip (clip))
        launch (*c);
}

void stop (OpenSong& song, uint64_t clip)
{
    if (auto* c = song.tracktionClip (clip))
        stop (*c);
}

void stopTrack (OpenSong& song, uint64_t track)
{
    if (auto* t = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (track)))
        stopTrack (*t);
}

void stopAll (OpenSong& song)                       { stopAll (song.tracktionEdit()); }
void launchScene (OpenSong& song, int sceneIndex)   { launchScene (song.tracktionEdit(), sceneIndex); }

void backToArrangement (OpenSong& song, uint64_t track)
{
    if (auto* t = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (track)))
        backToArrangement (*t);
}

Status statusOf (OpenSong& song, uint64_t clip)
{
    if (auto* c = song.tracktionClip (clip))
        return statusOf (*c);

    return {};
}

} // namespace elsewhere::engine::Launching
