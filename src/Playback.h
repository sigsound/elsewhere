// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"

namespace elsewhere
{
//==============================================================================
/**
    Playing, stopping, recording, looping and where the playhead is, for one song.

    Every part of the app that starts or stops the song, moves the playhead or asks where it
    is comes through here: the transport bar, the ruler, the views, presence sync, the phone
    link and the tests. It's still backed by Tracktion's transport; having it all in one place
    is what lets Elsewhere's own engine take it over later.

    It's a cheap value: make one wherever it's needed, as `Playback (edit)`.
*/
class Playback
{
public:
    explicit Playback (te::Edit& e) : edit (e) {}

    //==============================================================================
    bool isPlaying() const                      { return transport().isPlaying(); }
    bool isRecording() const                    { return transport().isRecording(); }

    void play()                                 { transport().play (false); }

    /** Stops playing (and recording, keeping what was recorded). */
    void stop()                                 { transport().stop (false, false); }

    /** Stops, and lets go of the audio devices: for a song that's closing, exporting or
        being taken apart. connect() takes hold of them again. */
    void stopAndDisconnect()                    { transport().stop (false, true); }

    /** Gets the song ready to play through the audio devices, if it isn't already. */
    void connect()                              { transport().ensureContextAllocated(); }
    bool isConnected() const                    { return transport().isPlayContextActive(); }

    /** Starts recording, from the playhead. It records Session launches and automation even
        with nothing armed. */
    void record()                               { transport().record (false, true); }

    /** Stops recording but keeps playing. */
    void stopRecording()                        { transport().stopRecording (false); }

    //==============================================================================
    te::TimePosition getPosition() const        { return transport().getPosition(); }
    void setPosition (te::TimePosition t)       { transport().setPosition (t); }

    /** Where playing (or recording) last started. */
    te::TimePosition getTimeWhenStarted() const { return transport().getTimeWhenStarted(); }

    /** Whether someone is dragging the playhead. */
    bool isUserDragging() const                 { return transport().isUserDragging(); }

    //==============================================================================
    /*  Punch and loop share the brace on the ruler: with punch on it marks where recording
        happens, and the engine can't do both at once, so turning one on turns the other off. */
    bool isLooping() const                      { return transport().looping.get(); }

    void setLooping (bool loop)
    {
        if (loop)
            edit.recordingPunchInOut = false;

        transport().looping = loop;
    }

    bool isPunching() const                     { return edit.recordingPunchInOut.get(); }

    void setPunching (bool punch)
    {
        if (punch)
            transport().looping = false;

        edit.recordingPunchInOut = punch;
    }

    /** The brace on the ruler: the loop, or where recording punches in and out. */
    te::TimeRange getLoopRange() const          { return transport().getLoopRange(); }
    void setLoopRange (te::TimeRange r)         { transport().setLoopRange (r); }

    /** Bars played before the punch-in when recording starts from stopped (0, 1 or 2). */
    int getPreRollBars() const                  { return (int) edit.state.getProperty (preRollProp, 0); }
    void setPreRollBars (int bars)              { engine::edits::setProperty (edit, edit.state, preRollProp, bars, false); }

    //==============================================================================
    /** The space bar: plays, or stops if playing. */
    void togglePlay()
    {
        if (isPlaying())
            stop();
        else
            play();
    }

    /** Stops, or when already stopped goes back to the start. */
    void stopOrReturnToZero()
    {
        if (isPlaying())
            stop();
        else
            setPosition (0s);
    }

    /** The record button: starts recording (running up to a punch-in, or from the top of a
        loop) or stops it. */
    void toggleRecord()
    {
        if (isRecording())
        {
            stop();
            keepInputWhenOverloaded (edit.engine, false);
            return;
        }

        keepInputWhenOverloaded (edit.engine, true);

        auto pos = getPosition();

        if (! isPlaying())
        {
            auto range = getLoopRange();

            if (isLooping())
            {
                // Loop takes line up with the loop, so recording always starts at the top of it
                pos = range.getStart();
            }
            else if (isPunching())
            {
                // Run up to the punch-in: the pre-roll if there is one, otherwise from the playhead
                // when it's before the punch-in (from the punch-in itself when it's past it)
                auto& ts = edit.tempoSequence;
                auto bars = getPreRollBars();
                auto preRoll = ts.toTime (ts.toBeats (range.getStart()) - te::BeatDuration::fromBeats (bars * ts.getTimeSig (0)->numerator.get()));

                if (bars > 0)                       setPosition (juce::jmax (te::TimePosition(), preRoll));
                else if (pos >= range.getStart())   setPosition (range.getStart());
            }

            if (isPunching())
                pos = range.getStart();
        }

        recordStartTime() = pos;
        record();
    }

    /** Where recording actually begins (after the count-in and any pre-roll), for the countdown. */
    static te::TimePosition& recordStartTime()  { static te::TimePosition t; return t; }

    /*  When the audio callback runs late the engine mutes a buffer to catch up, and doesn't
        read the inputs for it either: that buffer is cut out of whatever is recording, and the
        rest of the take sits early. While recording, keeping every sample matters more than
        catching up, so the mute is off (the measured load never goes above 1). */
    static void keepInputWhenOverloaded (te::Engine& engine, bool recording)
    {
        engine.getDeviceManager().setCpuLimitBeforeMuting (recording ? 1000.0 : 0.98);
    }

    //==============================================================================
    /** The beat that's playing now, as the audio thread last saw it (for launching clips in
        time), if the song is connected. */
    std::optional<te::SyncPoint> getSyncPoint() const
    {
        if (auto epc = transport().getCurrentPlaybackContext())
            return epc->getSyncPoint();

        return {};
    }

    /** Waits until the audio thread has played another block, so the next sync point reflects
        a move of the playhead. */
    void waitForSyncPointChange()
    {
        if (auto epc = transport().getCurrentPlaybackContext())
            epc->blockUntilSyncPointChange();
    }

    //==============================================================================
    /**
        Hears about the song starting, stopping, recording, looping or the playhead jumping
        (not its every move while playing), for as long as it exists.
    */
    class Watch : private juce::ChangeListener,
                  private te::TransportControl::Listener
    {
    public:
        Watch (te::Edit& e, std::function<void()> changed) : edit (e), onChange (std::move (changed))
        {
            edit.getTransport().addChangeListener (this);
            edit.getTransport().addListener (this);
        }

        ~Watch() override
        {
            edit.getTransport().removeListener (this);
            edit.getTransport().removeChangeListener (this);
        }

        /** Called on the message thread when an input has finished recording into a track or
            slot, with the clips it made. */
        std::function<void (te::InputDeviceInstance&, te::EditItemID target,
                            const juce::ReferenceCountedArray<te::Clip>& clips)> onRecordingFinished;

    private:
        te::Edit& edit;
        std::function<void()> onChange;

        void changeListenerCallback (juce::ChangeBroadcaster*) override
        {
            if (onChange)
                onChange();
        }

        void recordingFinished (te::InputDeviceInstance& input, te::EditItemID target,
                                const juce::ReferenceCountedArray<te::Clip>& clips) override
        {
            if (onRecordingFinished)
                onRecordingFinished (input, target, clips);
        }

        JUCE_DECLARE_NON_COPYABLE (Watch)
    };

private:
    te::Edit& edit;

    te::TransportControl& transport() const    { return edit.getTransport(); }

    static inline const juce::Identifier preRollProp { "elsewherePreRollBars" };
};

} // namespace elsewhere
