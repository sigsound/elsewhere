// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/SessionRecording.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/Launching.h"
#include "engine/adapters/SongTempo.h"

namespace elsewhere
{
//==============================================================================
/**
    Records a Session performance into the Arrangement.

    While the transport is recording, every clip you launch in the Session view is
    written onto the same track's timeline, at exactly the beats it played (from the
    clips' launch handles, so launch quantisation is honoured). A clip that was already
    playing when you pressed record is captured from the record point on. Whatever was
    on the timeline underneath is replaced.

    What's played becomes takes in `engine::SessionRecording`. The engine's handles keep
    every time a clip played as it plays, so none is missed however short; a handle
    Tracktion keeps (made while the engine was off) is looked at 30 times a second.

    The tracks keep playing their Session clips afterwards; press "Back to Arrangement"
    to hear the recorded version.
*/
class SessionRecorder : private juce::Timer
{
public:
    explicit SessionRecorder (te::Edit& e) : edit (e)   { startTimerHz (30); }
    ~SessionRecorder() override                         { stopTimer(); }

    /** Number of clips captured in the current/last recording (for the UI). */
    int getNumCaptured() const      { return numCaptured; }

    /** Writes one played clip onto its track's timeline.
        @param played        the Edit beat range the Session clip played for
        @param recordStart   anything before this isn't recorded (the record point) */
    static te::Clip* writeTake (te::AudioTrack& track, te::Clip& slotClip, te::BeatRange played, te::BeatPosition recordStart)
    {
        auto start = juce::jmax (played.getStart(), recordStart);
        auto end = played.getEnd();

        if (end - start < te::BeatDuration::fromBeats (1.0 / 64.0))
            return nullptr;

        auto toTime = [&track] (te::BeatPosition b) { return engine::toTime (track.edit, b.inBeats()); };
        const te::TimeRange time (toTime (start), toTime (end));

        // If the clip started before the record point, begin that far into it (wrapping
        // around its loop, since Session clips loop)
        double offsetBeats = (start - played.getStart()).inBeats();
        if (slotClip.isLooping() && slotClip.getLoopLengthBeats() > te::BeatDuration())
            offsetBeats = std::fmod (offsetBeats, slotClip.getLoopLengthBeats().inBeats());

        const auto offset = toTime (played.getStart() + te::BeatDuration::fromBeats (offsetBeats)) - toTime (played.getStart());

        // A deep copy: the engine re-IDs and repositions the state it's given
        return engine::edits::insertClipWithState (track, slotClip.state.createCopy(), slotClip.getName(),
                                                   { time, offset }, true);
    }

private:
    te::Edit& edit;
    engine::SessionRecording recording;
    bool wasRecording = false;
    te::BeatPosition recordStart;
    int numCaptured = 0;

    /** Each clip looked at, to write its takes from (even once it's gone from its slot). */
    struct Looked
    {
        te::AudioTrack::Ptr track;
        te::Clip::Ptr clip;
    };

    std::map<uint64_t, Looked> looked;

    /** A handle Tracktion keeps (made while the engine was off): what it's played, worked out
        from what it's playing each time it's looked at, so a run shorter than that is missed. */
    struct Polled
    {
        uint64_t numStarted = 0;
        std::optional<engine::Launcher::LaunchHandle::Run> playing;
        std::vector<engine::Launcher::LaunchHandle::Run> finished;
    };

    std::map<uint64_t, Polled> polled;

    void timerCallback() override   { update(); }

    static engine::Launcher::Beats toEngine (te::BeatRange r)
    {
        return { r.getStart().inBeats(), r.getEnd().inBeats() };
    }

    engine::Launcher::LaunchHandle::Runs runsOf (uint64_t id, te::LaunchHandle& lh)
    {
        using Run = engine::Launcher::LaunchHandle::Run;
        auto& p = polled[id];

        auto finish = [&p] (engine::Launcher::Beats played)
        {
            p.finished.push_back (Run { p.playing->number, played });

            if (p.finished.size() > (size_t) engine::Launcher::LaunchHandle::maxFinished)
                p.finished.erase (p.finished.begin());

            p.playing.reset();
        };

        if (lh.getPlayingStatus() == te::LaunchHandle::PlayState::playing)
        {
            if (auto range = lh.getPlayedRange())
            {
                // Launched again (a new start): the run before ends here
                if (p.playing && std::abs (p.playing->played.start - range->getStart().inBeats()) > 1.0e-3)
                    finish ({ p.playing->played.start, range->getStart().inBeats() });

                if (! p.playing)
                    p.playing = Run { ++p.numStarted, toEngine (*range) };
                else
                    p.playing->played = toEngine (*range);
            }
        }
        else if (p.playing)
        {
            auto played = p.playing->played;

            if (auto last = lh.getLastPlayedRange(); last && std::abs (last->getStart().inBeats() - played.start) < 1.0e-3)
                played.end = last->getEnd().inBeats();

            finish (played);
        }

        engine::Launcher::LaunchHandle::Runs runs;
        runs.numFinished = (int) p.finished.size();
        runs.totalFinished = p.finished.empty() ? 0 : p.finished.back().number;

        for (size_t i = 0; i < p.finished.size(); ++i)
            runs.finished[i] = p.finished[i];

        runs.playing = p.playing;
        return runs;
    }

public:
    /** Looks at what the clips have played (the timer calls this; tests can call it directly). */
    void update()
    {
        Playback transport (edit);
        const bool isRecording = transport.isRecording();

        if (isRecording && ! wasRecording)
        {
            numCaptured = 0;
            recordStart = te::BeatPosition::fromBeats (engine::toBeats (edit, transport.getTimeWhenStarted()));
            recording.start (recordStart.inBeats());
        }

        std::set<uint64_t> present;

        for (auto track : te::getAudioTracks (edit))
        {
            for (auto slot : track->getClipSlotList().getClipSlots())
            {
                auto clip = slot->getClip();

                if (clip == nullptr)
                    continue;

                auto lh = clip->getLaunchHandle();

                if (lh == nullptr)
                    continue;

                const auto id = clip->itemID.getRawID();
                looked[id] = { track, clip };
                present.insert (id);

                // The engine's handle keeps every run as it plays; Tracktion's is looked at
                if (auto handle = engine::Launching::engineHandleOf (lh))
                    recording.look (id, handle->getRuns());
                else
                    recording.look (id, runsOf (id, *lh));
            }
        }

        recording.doneLooking();

        if (! isRecording && wasRecording)
            recording.stop();

        for (auto& take : recording.takeFinished())
            if (auto it = looked.find (take.clip); it != looked.end())
                if (it->second.track != nullptr && it->second.clip != nullptr
                     && writeTake (*it->second.track, *it->second.clip,
                                   { te::BeatPosition::fromBeats (take.played.start), te::BeatPosition::fromBeats (take.played.end) },
                                   recordStart) != nullptr)
                    ++numCaptured;

        // Clips no longer in a slot are let go of, once their takes are written
        for (auto it = looked.begin(); it != looked.end();)
        {
            if (present.count (it->first) != 0)
            {
                ++it;
            }
            else
            {
                polled.erase (it->first);
                it = looked.erase (it);
            }
        }

        wasRecording = isRecording;
    }
};

} // namespace elsewhere
