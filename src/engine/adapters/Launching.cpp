// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Launching.h"
#include "OwnEngine.h"
#include "SongFromEdit.h"
#include "SongTempo.h"
#include "OpenSong.h"
#include "../../Playback.h"

#include <map>
#include <mutex>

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
        /** A handle of its own (one Tracktion makes for something other than a clip). */
        EngineLaunchHandle() : shared (std::make_shared<Launcher::LaunchHandle>()), handle (*shared) {}

        /** The song's handle for a clip, kept by the engine (shared with it). */
        explicit EngineLaunchHandle (std::shared_ptr<Launcher::LaunchHandle> h) : shared (std::move (h)), handle (*shared) {}

        std::unique_ptr<HostLaunchHandle> copy() const override
        {
            return std::make_unique<EngineLaunchHandle> (std::make_shared<Launcher::LaunchHandle> (handle));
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

        std::shared_ptr<Launcher::LaunchHandle> shared;
        Launcher::LaunchHandle& handle;
    };

    //==============================================================================
    /** A song's launch handles, kept by the engine: one for each clip, by its id. Whether the
        engine plays the song is settled as the first is asked for (as Tracktion's handles
        were, as each was made): with the engine switched off, it keeps none. */
    struct SongHandles
    {
        juce::ValueTree state;
        bool own = false;
        std::map<uint64_t, std::shared_ptr<Launcher::LaunchHandle>> byClip;
    };

    std::mutex& handlesLock()
    {
        static std::mutex m;
        return m;
    }

    std::map<const te::Edit*, std::unique_ptr<SongHandles>>& allHandles()
    {
        static std::map<const te::Edit*, std::unique_ptr<SongHandles>> m;
        return m;
    }

    std::atomic<int> handlesShared { 0 };
}

std::shared_ptr<Launcher::LaunchHandle> handleFor (te::Edit& edit, uint64_t clip)
{
    const std::lock_guard sl (handlesLock());
    auto& all = allHandles();
    auto& song = all[&edit];

    // A new song (or another where a closed one was): start again, and let go of songs closed
    if (song == nullptr || song->state != edit.state)
    {
        song = std::make_unique<SongHandles>();
        song->state = edit.state;
        song->own = isOwn();

        for (auto i = all.begin(); i != all.end();)
            i = i->first != &edit && i->second->state.getReferenceCount() <= 1 ? all.erase (i) : std::next (i);
    }

    if (! song->own)
        return {};

    auto& h = song->byClip[clip];

    if (h == nullptr)
    {
        h = std::make_shared<Launcher::LaunchHandle>();
        ++handlesMade;
    }

    return h;
}

int getNumHandlesShared()       { return handlesShared.load(); }

namespace
{
}

void install()
{
    // A clip's: the song's, kept by the engine
    te::LaunchHandle::hostLaunchesFor = [] (te::Clip& c) -> std::unique_ptr<te::LaunchHandle::HostLaunchHandle>
    {
        if (auto h = handleFor (c.edit, c.itemID.getRawID()))
        {
            ++handlesShared;
            return std::make_unique<EngineLaunchHandle> (std::move (h));
        }

        return {};
    };

    // Any other made while the engine's switched on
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
        return e->shared;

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
        return handleFor (c.edit, c.itemID.getRawID());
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
namespace
{
    /** A launch quantisation as a fraction of a bar, as the song keeps it, snapped to the
        kind it is (a bar, if it's none of them). Within a billionth, as the song's text keeps
        it to 16 places: Tracktion's exact comparison reads a quarter-note triplet back from a
        saved song as a bar. */
    double snappedBarFraction (double f)
    {
        constexpr double dot = 1.5, triplet = 2.0 / 3.0;
        static const double kinds[] = { 0.0, 8.0, 4.0, 2.0, 1.0,
                                        0.5 * triplet, 0.5, 0.5 * dot, 0.25 * triplet, 0.25, 0.25 * dot,
                                        0.125 * triplet, 0.125, 0.125 * dot, 0.0625 * triplet, 0.0625, 0.0625 * dot,
                                        0.03125 * triplet, 0.03125, 0.03125 * dot,
                                        0.015625 * triplet, 0.015625, 0.015625 * dot };

        for (auto k : kinds)
            if (std::abs (f - k) < 1.0e-9)
                return k;

        return 1.0;
    }

    /** Where a clip launches: on its own quantisation, if it has one, or the song's. */
    double quantisationOf (OpenSong& song, const Node& clip)
    {
        if (Values::getBool (clip, "useClipLaunchQuantisation", false))
            return snappedBarFraction (Values::getDouble (clip, "launchQuantisation", 1.0));

        return snappedBarFraction (Values::getDouble (song.root(), "launchQuantisation", 1.0));
    }

    /** The track a Session clip's slot is on (a clip in a slot, in the track's slots), or null. */
    const Node* trackOfSlotClip (const Node& clip)
    {
        auto* slot = clip.parent();
        auto* slots = slot != nullptr ? slot->parent() : nullptr;
        return slots != nullptr && slot->hasType ("CLIPSLOT") ? slots->parent() : nullptr;
    }

    /** The clips in a track's slots, by id, in order. */
    std::vector<uint64_t> slotClipsOf (const Node& track)
    {
        std::vector<uint64_t> ids;

        for (auto* slot : song::slotsOf (track))
            if (auto* c = song::clipInSlot (*slot))
                ids.push_back (song::Clip { *c }.id());

        return ids;
    }

    /** The engine's handle for a clip, by id, or null when Tracktion's is the one. */
    std::shared_ptr<Launcher::LaunchHandle> handleOf (OpenSong& song, uint64_t clip)
    {
        return handleFor (song.tracktionEdit(), clip);
    }

    /** Starts the song from the top of the bar it's in, if it's stopped. */
    void ensurePlaying (OpenSong& song)
    {
        Playback p (song);

        if (! p.isPlaying())
        {
            const auto tempo = song.tempo();
            const auto bb = tempo->toBarsAndBeats (p.getPosition());
            BarsAndBeats top;
            top.bars = bb.bars;
            top.numerator = bb.numerator;
            p.setPosition (tempo->toSeconds (top));
            p.waitForSyncPointChange();
        }
    }

    /** Where a clip launched now would start, by id (see launchBeatOf). */
    std::optional<double> launchBeatOf (OpenSong& song, const Node& clip)
    {
        Playback p (song);
        const auto sync = p.getSyncPoint();

        if (! sync)
            return std::nullopt;

        const auto tempo = song.tempo();
        const auto q = quantisationOf (song, clip);
        std::optional<Launcher::Beats> loop;

        if (p.isLooping())
        {
            const auto r = p.getLoopRange();
            loop = Launcher::Beats { tempo->toBeats (r.start), tempo->toBeats (r.end) };
        }

        const auto wait = Launcher::launchOffset ([&] (double b) { return Launcher::nextLaunchBeat (q, *tempo, b); },
                                                  sync->beat, loop);
        return sync->monotonicBeat + wait;
    }
}

void launch (OpenSong& song, uint64_t clip)
{
    auto* node = song.clip (clip);
    auto handle = handleOf (song, clip);

    // Tracktion's handles, with the engine switched off
    if (node == nullptr || handle == nullptr)
    {
        if (auto* c = song.tracktionClip (clip))
            launch (*c);

        return;
    }

    const bool wasPlaying = Playback (song).isPlaying();
    ensurePlaying (song);

    if (auto* track = trackOfSlotClip (*node))
        for (auto other : slotClipsOf (*track))
            if (other != clip)
                stop (song, other);

    const auto at = launchBeatOf (song, *song.clip (clip));
    ++engineLaunches;
    handle->play (at);

    if (! wasPlaying)
        Playback (song).play();
}

void stop (OpenSong& song, uint64_t clip)
{
    auto* node = song.clip (clip);
    auto handle = handleOf (song, clip);

    if (node == nullptr || handle == nullptr)
    {
        if (auto* c = song.tracktionClip (clip))
            stop (*c);

        return;
    }

    const auto at = Playback (song).isPlaying() ? launchBeatOf (song, *node) : std::nullopt;
    ++engineLaunches;
    handle->stop (at);
}

void stopTrack (OpenSong& song, uint64_t track)
{
    if (auto* t = song.track (track))
        for (auto clip : slotClipsOf (*t))
            stop (song, clip);
}

void stopAll (OpenSong& song)
{
    for (auto* t : song.tracks())
        if (t->hasType ("TRACK"))
            stopTrack (song, OpenSong::idOf (*t));
}

void launchScene (OpenSong& song, int sceneIndex)
{
    for (auto* t : song.tracks())
    {
        if (! t->hasType ("TRACK"))
            continue;

        const auto trackId = OpenSong::idOf (*t);
        const auto slots = song::slotsOf (*t);

        if (sceneIndex >= 0 && (size_t) sceneIndex < slots.size())
        {
            if (auto* c = song::clipInSlot (*slots[(size_t) sceneIndex]))
                launch (song, song::Clip { *c }.id());
            else
                stopTrack (song, trackId);
        }
    }
}

void backToArrangement (OpenSong& song, uint64_t track)
{
    auto* t = song.track (track);

    if (t == nullptr)
        return;

    for (auto clip : slotClipsOf (*t))
    {
        if (auto h = handleOf (song, clip))
        {
            ++engineLaunches;
            h->stop (std::nullopt);
        }
        else if (auto* c = song.tracktionClip (clip))
        {
            if (auto lh = c->getLaunchHandle())
                lh->stop ({});
        }
    }

    // (not a step to undo, as it never has been)
    song.change ({}, [&] (song::Writer& w)
    {
        if (auto* n = song.track (track))
            song::setProperty (w, *n, "playSlotClips", "0", song::Writer::Undo::no);
    });
}

std::optional<double> launchBeatOf (OpenSong& song, uint64_t clip)
{
    auto* node = song.clip (clip);
    return node != nullptr ? launchBeatOf (song, *node) : std::nullopt;
}

Status statusOf (OpenSong& song, uint64_t clip)
{
    if (auto h = handleOf (song, clip))
    {
        Status s;

        if (auto q = h->getQueuedStatus())
            s.queued = *q == Launcher::LaunchHandle::QueueState::playQueued;

        s.running = h->getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing;
        s.playing = ! s.queued && s.running;
        s.played = h->getPlayedRange();
        return s;
    }

    if (auto* c = song.tracktionClip (clip))
        return statusOf (*c);

    return {};
}

} // namespace elsewhere::engine::Launching
