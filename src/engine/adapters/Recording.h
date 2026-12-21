// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"

namespace elsewhere::engine::Recording
{
    /** Has the engine record inputs in place of Tracktion's input devices, when the engine is
        switched on: each audio take is kept and written by `engine::Recorder`, each MIDI take
        kept by an `engine::MidiTake`, and what each MIDI input played lately by an
        `engine::MidiHistory`, to be captured; and once recording stops, decides where each take
        goes (`engine::TakeLayout`), cutting loop recordings into takes, puts each audio take's clip
        in the song through its own edits and tells the app. Audio inputs' recordings are the
        engine's from start to finish (Tracktion's input instances hand them over); Tracktion
        still starts MIDI's, and puts MIDI's clips where the engine says. */
    void install (te::Engine&);

    /** How many audio takes the engine has recorded since launch, and how many it's recording now. */
    int getNumTakesStarted();

    /** How many blocks the engine's takes have read from its own reading of the inputs, for tests. */
    int64_t getNumTakeBlocksFed();

    /** A song's audio takes, fed a block at a time by the engine's own timing as each block
        starts (where the song is, as if it hadn't looped): in place of Tracktion's input
        devices handing each block over. Made on the message thread, fed on the audio thread. */
    /** A playback context going: the engine's recordings kept for it let go of. */
    void contextGoing (te::EditPlaybackContext&);

    /** A song the engine held alone (no context) let go of: the recordings kept for it let go of. */
    void heldSongGoing (te::Edit&);

    /** Where the engine holds the song (no context of Tracktion's): its takes started, as
        from where it plays from, punching in where asked (failing, with nothing started, if
        none can be, or no input records); stopped (any error said); and whether any input
        records, as the song has it. And how many times takes have been started and stopped
        so, for tests. Message thread. */
    juce::Result startTakesAlone (te::Edit&, te::TimePosition start, te::TimePosition punchIn);
    juce::String stopTakesAlone (te::Edit&, te::TimePosition unloopedEnd, bool discard, bool letTakesFinish);
    bool recordsAnyInput (te::Edit&);
    std::pair<int64_t, int64_t> getTakesAlone() noexcept;

    /** For tests: how many times the engine has kept its recording of an input the song
        records from, as recording starts. */
    int getNumRecordingsKept();

    /** Whether the engine's recording of a MIDI input for a song is recording, onto a target
        or anywhere; and the targets it's recording onto. Whichever thread. */
    bool isMidiRecording (const te::Edit&, const te::MidiInputDevice&, std::optional<te::EditItemID> target);

    /** Whether the engine's recording of an input (audio or MIDI) for a song is recording now. */
    bool isInputRecording (te::Edit&, const te::InputDevice&);
    std::vector<te::EditItemID> midiTargetsRecording (const te::Edit&, const te::MidiInputDevice&);

    class TakeFeed;
    std::shared_ptr<TakeFeed> takeFeedFor (te::Edit&);

    /** How many of the song's takes are recording now (from getting ready to record until
        they're stopped), as the engine keeps them; the click and the transport ask. Any thread. */
    int numTakesRecording (const TakeFeed&) noexcept;

    /** For tests: how many times what's recording has been read from the engine, and how
        many of those Tracktion's context said otherwise. */
    std::pair<int64_t, int64_t> getRecordingCountReads();
    void countRecordingRead (bool ours, bool tracktions) noexcept;

    /** The engine's timing takes over feeding the song's takes (or lets go). */
    void setFedByEngine (TakeFeed&, bool);

    /** A block that's come in, starting this far into the song (seconds). Audio thread. */
    void feedTakes (TakeFeed&, double songSeconds, int numSamples);

    /** How many blocks the engine's timing has fed songs' takes, for tests. */
    int64_t getNumBlocksFedByEngine();

    /** How many takes the engine's said were complete, to be stopped, for tests. */
    int getNumTakesStoppedByEngine();

    /** How many takes the engine's planned, how many plans differed from Tracktion's (worked
        out alongside, to compare), and the last difference, for tests. */
    /** How many recordings' files the engine's named, and how many names differed from
        Tracktion's (apart from where the engine does better), for tests. */
    int getNumRecordingsNamed();
    int getNumRecordingNamesDiffering();
    std::string getLastRecordingNameDifference();

    /** How many takes the engine's own files have written, for tests. */
    int getNumTakeFilesWritten();

    /** Which speakers a layout's channels are, as a WAV file says it. */
    uint32_t channelMaskOf (const juce::AudioChannelSet&);

    int getNumTakePlansMade();
    int getNumTakePlansDiffering();
    std::string getLastTakePlanDifference();
    int getNumTakesRecording();

    /** How many MIDI takes the engine has recorded since launch. */
    int getNumMidiTakesStarted();

    /** How many audio and MIDI takes the engine has decided the places of since launch. */
    int getNumTakesLaidOut();

    /** How many audio takes the engine has put in the song itself, and how many finished
        recordings it's told the app of (its own, and those Tracktion still puts in), for tests. */
    int getNumTakesPutIn();
    int getNumRecordingsTold();

    /** Told on the message thread when an input of an edit finishes recording into a track or
        clip slot, with the clips it made (none if it made none). The engine tells of the audio
        takes it puts in itself, and passes on Tracktion's telling of the rest. */
    using Finished = std::function<void (te::EditItemID target, const juce::ReferenceCountedArray<te::Clip>& clips)>;
    int watchFinished (te::Edit&, Finished);
    void unwatchFinished (te::Edit&, int key);
    int getNumMidiTakesLaidOut();

    /** Records the track's input into one of its Session slots, its target and arming left
        as they are: the song's put into record (Session launches and automation written into
        the Arrangement as they're played), from the top of the bar if it's stopped, and the
        input records into the slot alone, not its track too. False, with why, if the
        engine's off, a slot's already recording in this song, the track has no input, or the
        take couldn't start. */
    bool recordIntoSlot (te::AudioTrack&, te::ClipSlot&, juce::String* whyNot = nullptr);

    /** Whether a track's clips are silenced as it plays because something's recording over
        them: each take recording onto the track counts here while it silences them (an audio
        take once it's started, if the song asks for that, or between its punch markers while
        replacing; a MIDI take that doesn't merge, while it records). Read on the audio thread;
        held by what plays the track, so a take going doesn't leave it reading what's gone. */
    struct ClipsMuting
    {
        std::atomic<int> takes { 0 };
        bool muted() const noexcept     { return takes.load (std::memory_order_acquire) > 0; }
    };

    /** A track's, shared by everything that asks for the same track of the same edit while
        any of them holds it. Not on the audio thread (it locks). */
    std::shared_ptr<ClipsMuting> clipsMutingOf (te::Edit&, uint64_t track);

    /** For tests: how many times recording's started with the engine getting its audio takes
        ready and starting them itself; and Tracktion's context asking each input instead
        (false), to compare. */
    int getNumStartsByEngine();
    void startTakesByEngine (bool);

    /** For tests: how many times recording's stopped with the engine stopping its audio takes
        itself; and Tracktion's context asking each input instead (false), to compare. */
    int getNumStopsByEngine();
    void stopTakesByEngine (bool);

    /** For tests: how many messages the engine's MIDI recordings heard (and timed in the song
        themselves), how many of them Tracktion's input instances also timed, how many of
        those Tracktion's timed elsewhere, and how many were timed by Tracktion's context (in
        a song Tracktion's graph played). */
    /** For tests: how many times the engine's recordings read the song's transport from the
        engine (whether it plays and loops, its loop, where it is, how late it plays), how
        many of those Tracktion's context said otherwise, and the last difference. */
    std::pair<int64_t, int64_t> getTransportReads();
    std::string getLastTransportDifference();

    struct MidiHeard { int64_t heard = 0, compared = 0, differing = 0, timedByTracktion = 0, alone = 0; };   ///< (alone: heard for a song with no context, so nothing to compare with)
    MidiHeard getMidiHeard();

    /** For tests: how many times the targets an input records onto have been read from the
        song as recording starts, and how many of those Tracktion's input had otherwise. */
    std::pair<int64_t, int64_t> getTargetReads() noexcept;

    /** The device-layer input recording onto a track (its first), or null. */
    te::InputDeviceInstance* inputOnTrack (te::AudioTrack&);

    /** The slot the engine's recording into in a song, if it is. */
    std::optional<te::EditItemID> slotRecordingOf (te::Edit&);

    /** Stops recording into the slot: the take goes in it, looping in whole bars (by the time
        signature where it starts), and is launched. */
    void stopSlotRecording (te::Edit&);

    int getNumSlotTakesStarted();
    int getNumSlotTakesAlone();     ///< (those where the engine holds the song, with no context)

    /** How many times the engine has said whether an input records (anywhere, or onto a
        target) as recording starts, and how many of those Tracktion's say differed, for tests. */
    std::pair<int, int> getInputChoices();

    /** How many messages played on MIDI inputs the engine has kept, to be captured later. */
    int64_t getNumMidiMessagesKept();
}
