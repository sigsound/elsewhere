// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/adapters/EditTransport.h"
#include "engine/SongEdits.h"
#include "engine/TimeRange.h"
#include "engine/Tree.h"
#include "engine/Values.h"
#include "engine/BeatClock.h"


namespace elsewhere::engine
{
    song::LoopBrace loopBraceOf (te::Edit&);    // (SongState.h, which can't be included here)
}

namespace elsewhere::engine
{
    class OpenSong;
    const Node& songOf (te::Edit&);    // (adapters/SongState.h, which needs Common.h, which includes this)
}

namespace elsewhere::engine::AudioDevices { void muteWhenLate (te::Engine&, bool); }   // (AudioDevices.h)
namespace elsewhere::engine::LivePlayback { std::optional<SyncPoint> syncPointOf (te::Edit&); }   // (LivePlayback.h)

namespace elsewhere::engine::Recording
{
    // (From Recording.h, which needs Common.h, which includes this)
    using Finished = std::function<void (te::EditItemID target, const juce::ReferenceCountedArray<te::Clip>& clips)>;
    int watchFinished (te::Edit&, Finished);
    void unwatchFinished (te::Edit&, int key);
}

namespace elsewhere
{
//==============================================================================
/**
    Playing, stopping, recording, looping and where the playhead is, for one song.

    Every part of the app that starts or stops the song, moves the playhead or asks where it
    is comes through here: the transport bar, the ruler, the views, presence sync, the phone
    link and the tests. What it does, and the rules for it, are the engine's
    (engine/SongTransport.h), which still tells Tracktion's transport to play the song.

    The loop, punching in and out and the pre-roll are read from the song and changed by
    song edits.

    It's a cheap value: make one wherever it's needed, as `Playback (song)`.
*/
class Playback
{
public:
    explicit Playback (engine::OpenSong&);      // (in OpenSong.h)

    /** From Tracktion's edit, for the parts of the app that still hold it (until 15f-9c-5e). */
    explicit Playback (te::Edit& e) : edit (e) {}

    //==============================================================================
    bool isPlaying() const                      { return song().isPlaying(); }
    bool isRecording() const                    { return song().isRecording(); }

    void play()                                 { song().play(); }

    /** Stops playing (and recording, keeping what was recorded). */
    void stop()                                 { song().stop(); }

    /** Stops, and lets go of the audio devices: for a song that's closing, exporting or
        being taken apart. connect() takes hold of them again. */
    void stopAndDisconnect()                    { song().stop (true); }

    /** Gets the song ready to play through the audio devices, if it isn't already. */
    void connect()                              { transport().ensureContextAllocated(); }
    bool isConnected() const                    { return transport().isPlayContextActive(); }

    /** Starts recording, from the playhead. It records Session launches and automation even
        with nothing armed. */
    void record()                               { song().record(); }

    /** Stops recording but keeps playing. */
    void stopRecording()                        { song().stopRecording(); }

    //==============================================================================
    /** Where the playhead is, in seconds. */
    double getPosition() const                  { return song().getPosition(); }
    void setPosition (double seconds)           { song().setPosition (seconds); }

    /** Where playing (or recording) last started, in seconds. */
    double getTimeWhenStarted() const           { return song().getTimeWhenStarted(); }

    /** Whether someone is dragging the playhead. */
    bool isUserDragging() const                 { return song().isUserDragging(); }

    //==============================================================================
    /*  Punch and loop share the brace on the ruler: with punch on it marks where recording
        happens, and the engine can't do both at once, so turning one on turns the other off. */
    bool isLooping() const                      { return engine::loopBraceOf (edit).looping; }

    void setLooping (bool loop)                 { engine::edits::setLooping (edit, loop); }

    bool isPunching() const                     { return engine::loopBraceOf (edit).punching; }

    void setPunching (bool punch)               { engine::edits::setPunching (edit, punch); }

    /** The brace on the ruler: the loop, or where recording punches in and out. */
    engine::TimeRange getLoopRange() const
    {
        const auto brace = engine::loopBraceOf (edit);
        return { brace.start, brace.end };
    }
    void setLoopRange (engine::TimeRange r)
    {
        engine::edits::setLoopRange (edit, { te::TimePosition::fromSeconds (r.start), te::TimePosition::fromSeconds (r.end) });
    }

    /** Bars played before the punch-in when recording starts from stopped (0, 1 or 2). */
    int getPreRollBars() const                  { return engine::Values::getInt (engine::songOf (edit), preRollProp.toString().toStdString(), 0); }
    void setPreRollBars (int bars)              { engine::edits::setProperty (edit, edit.state, preRollProp, bars, false); }

    //==============================================================================
    /** The space bar: plays, or stops if playing. */
    void togglePlay()                           { song().togglePlay(); }

    /** Stops, or when already stopped goes back to the start. */
    void stopOrReturnToZero()                   { song().stopOrReturnToZero(); }

    /** Rewind or fast forward pressed or let go: the play head winds while it's held. */
    void wind (bool forwards, bool down)        { song().wind (forwards, down, juce::Time::getMillisecondCounterHiRes() / 1000.0); }
    bool isWinding() const                      { return song().isWinding(); }
    /** A jog wheel turned (forwards positive), each step a tenth of a second. */
    void jog (double turns)                     { song().jog (turns); }

    /** The record button: starts recording (running up to a punch-in, or from the top of a
        loop) or stops it. */
    void toggleRecord()
    {
        keepInputWhenOverloaded (edit.engine, ! isRecording());
        song().toggleRecord();
    }

    /** Where recording actually begins (after any pre-roll), for the countdown. */
    double getRecordStartTime() const           { return song().getRecordStartTime(); }

    /*  When the audio callback runs late the engine mutes a buffer to catch up, and doesn't
        read the inputs for it either: that buffer is cut out of whatever is recording, and the
        rest of the take sits early. While recording, keeping every sample matters more than
        catching up, so the mute is off (the measured load never goes above 1). */
    static void keepInputWhenOverloaded (te::Engine& engine, bool recording)
    {
        engine::AudioDevices::muteWhenLate (engine, ! recording);
    }

    //==============================================================================
    /** The beat that's playing now, as the audio thread last saw it (for launching clips in
        time), if the song is connected: the engine's clock's, or Tracktion's while the
        engine isn't keeping it (switched off, or the song not played by the engine). */
    std::optional<engine::SyncPoint> getSyncPoint() const
    {
        if (auto own = engine::LivePlayback::syncPointOf (edit))
            return own;

        if (auto epc = transport().getCurrentPlaybackContext())
        {
            if (auto p = epc->getSyncPoint())
            {
                engine::SyncPoint s;
                s.referenceSample = p->referenceSamplePosition;
                s.monotonicBeat = p->monotonicBeat.v.inBeats();
                s.unloopedTime = p->unloopedTime.inSeconds();
                s.time = p->time.inSeconds();
                s.beat = p->beat.inBeats();
                return s;
            }
        }

        return {};
    }

    /** Waits until the audio thread has played another block, so the next sync point reflects
        a move of the playhead (or a tenth of a second, if the device has stopped). */
    void waitForSyncPointChange()
    {
        const auto first = getSyncPoint();

        if (! first)
            return;

        for (const auto began = std::chrono::steady_clock::now();;)
        {
            const auto now = getSyncPoint();

            if (! now || now->referenceSample != first->referenceSample
                 || std::chrono::steady_clock::now() - began > std::chrono::milliseconds (100))
                break;

            std::this_thread::sleep_for (std::chrono::microseconds (1));
        }
    }

    //==============================================================================
    /**
        Hears about the song starting, stopping, recording, looping or the playhead jumping
        (not its every move while playing), for as long as it exists.
    */
    class Watch : private juce::AsyncUpdater
    {
    public:
        Watch (te::Edit& e, std::function<void()> changed) : edit (e), onChange (std::move (changed))
        {
            key = engine::transportOf (edit).watch ([this] { triggerAsyncUpdate(); });
            finishedKey = engine::Recording::watchFinished (edit, [this] (te::EditItemID target, const juce::ReferenceCountedArray<te::Clip>& clips)
            {
                if (onRecordingFinished)
                {
                    std::vector<uint64_t> ids;

                    for (auto c : clips)
                        ids.push_back (c->itemID.getRawID());

                    onRecordingFinished (target.getRawID(), ids);
                }
            });
        }

        ~Watch() override
        {
            engine::Recording::unwatchFinished (edit, finishedKey);

            if (auto* t = engine::existingTransportOf (edit))
                t->unwatch (key);

            cancelPendingUpdate();
        }

        /** Called on the message thread when an input has finished recording into a track or
            slot (by id), with the clips it made (by id). */
        std::function<void (uint64_t target, const std::vector<uint64_t>& clips)> onRecordingFinished;

    private:
        te::Edit& edit;
        std::function<void()> onChange;
        int key = 0, finishedKey = 0;

        void handleAsyncUpdate() override
        {
            if (onChange)
                onChange();
        }

        JUCE_DECLARE_NON_COPYABLE (Watch)
    };

private:
    te::Edit& edit;

    te::TransportControl& transport() const    { return edit.getTransport(); }

    engine::SongTransport& song() const         { return engine::transportOf (edit); }

    static inline const juce::Identifier preRollProp { "elsewherePreRollBars" };
};

} // namespace elsewhere
