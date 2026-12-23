// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <map>

#include "../../Common.h"

#include <chrono>
#include <functional>
#include <optional>

namespace elsewhere::engine
{
    class LiveInputs;
    struct SyncPoint;

    /** The engine's own reading of an engine's audio inputs, each block (made the first time
        it's asked for, on the main thread). */
    LiveInputs& liveInputsFor (te::Engine&);

    /**
        Songs playing live, through the audio devices, on the engine.

        The engine keeps every song's time as it plays (the play head, looping, jumps), with
        Tracktion's transport telling it what to do, even when Tracktion plays the song.
        Tracktion still runs the devices, plays the master level meter and fade, and plays the tracks' inputs as it always has (what they
        monitor, an instrument played on them). The engine plays every track, with what its
        inputs bring in, and the song's own output chain and fader in real time, in their place,
        from a graph built when Tracktion builds its own and handed to the audio thread without
        it waiting; and the click, where Tracktion plays its own. Muting and soloing build a new
        graph while the song plays.

        Tracktion plays a song itself whenever the engine can't: anything songFromEdit()
        refuses, a track playing another track, a track sent to an output other than the main
        one, or with the engine switched off.
    */
    namespace LivePlayback
    {
        /** Lets the engine play songs live from now on. Once, at launch. */
        void install (te::Engine&);

        /** Whether the engine plays this song live as it is now (rather than Tracktion), and
            if it doesn't, why not. Main thread. */
        bool playsOnEngine (te::Edit&, juce::String* whyNot = nullptr);
        juce::String whyNotHeld();      ///< (each reason a song asked to be held wasn't, with how often: test runs)
        int64_t getHeldSongsRestarted() noexcept;      ///< (held songs restarted as the device started again or its devices were reloaded)

        /** Where a control of a plug-in Tracktion hosts is now as the engine plays it live (moved
            by its automation or modulators), for the views; nothing when the engine isn't
            moving it, or for a device the engine keeps, whose own control says (SongControl).
            Main thread. */
        std::optional<float> shownValue (const te::AutomatableParameter&);

        /** A control has been taken hold of, or let go, while automation's written: held, it
            plays where it's set rather than its automation (AutomationWriting). Main thread. */
        void controlHeldChanged (te::Edit&, uint64_t device, const std::string& control);

        /** Where a modulator the engine plays live is now (its place in its cycle, and its
            output), for the views; nothing when the engine isn't playing it. Main thread. */
        std::optional<std::pair<float, float>> shownModulator (const te::Modifier&);

        /** How many blocks the engine has played live so far, for tests. */
        int64_t getNumBlocksPlayed() noexcept;

        /** How many threads help the audio thread play a song live, and how many of them the
            system agreed to run as real-time audio work, for tests. */
        std::pair<int, int> getWorkers (te::Edit&);

        /** Where a song's play head is now, as the engine has it: whether its transport's
            playing, how long since the play head was moved or let go, whether it's being
            dragged, and the time being heard (while the engine plays the song's block). */
        struct PlayHeadNow
        {
            bool playing = false, dragging = false;
            double sinceTouched = 0.0;
            std::optional<double> audible;
            std::optional<double> at;       ///< where the play head stands on the engine's transport, in seconds
        };

        /** The song's play head, if it's connected and the engine keeps its transport; given
            whether Tracktion's transport says it's playing, counts whether the two differ.
            Main thread. */
        std::optional<PlayHeadNow> playHeadOf (te::Edit&, std::optional<bool> tracktionPlaying = std::nullopt);

        /** The song's transport as the engine keeps it, for its recordings: whether it's
            playing and looping, its loop, where it is as if it hadn't looped (in seconds), and
            how late the engine plays it (in samples, the latest of the outputs it plays into);
            nothing while the engine keeps no transport for it. Main thread. */
        /** For tests: how many sets of parts (transport, clock, timing) the engine has made
            for songs to play, how many the guest keeps now for songs with a playback context,
            how many of those are the ones the context plays, and how many times the rate the
            engine's timing plays at was compared with Tracktion's context's, and differed. */
        struct SongPartsMade
        {
            int64_t made = 0, rateReads = 0, rateDifferences = 0;
            int kept = 0, playedByContext = 0;
            int64_t ranges = 0, rangesDiffering = 0;     // blocks played whose range wasn't on the song's transport already
            int64_t clockStarts = 0, clockStartsDiffering = 0;     // songs' clocks started by the engine, where Tracktion's count was elsewhere
            std::string lastDifference;
        };

        SongPartsMade getSongPartsMade();

        /** For tests: blocks the guest played to songs itself (Tracktion's context left alone),
            those it left to Tracktion's graph, pieces where its list was being changed (the
            contexts played them), and blocks played with no piece start for the MIDI outputs. */
        struct GuestPlayed { int64_t played = 0, declined = 0, busy = 0, startsMissing = 0; };
        GuestPlayed getGuestPlayed() noexcept;

        /** For tests: the inputs a song may hear, listed by the engine from the device
            manager's own, compared with Tracktion's context's list: {read, differing}. */
        std::pair<int64_t, int64_t> getInputListsRead() noexcept;

        /** For tests: the MIDI inputs the engine has made itself, building a song anew alone
            as what's heard changed (not through Tracktion's graph build). */
        int64_t getNumMidiInputsMadeAlone() noexcept;

        /** For tests: the songs the engine has built itself as Tracktion's context would build
            its graph, none built (a node standing in for it); and whether it does (on unless a
            test turns it off, to compare with Tracktion's graph build). */
        int64_t getNumSongsBuiltFirstAlone() noexcept;
        void buildSongsFirstAlone (bool) noexcept;
        /** For tests: each song the engine builds itself as Tracktion's context would build its
            graph taking this much longer (ms; 0 for none). */
        void slowFirstBuildsForTests (int ms) noexcept;
        /** For tests: stand-ins asked to play a block the engine declined (each has Tracktion
            build the graph in its place). */
        int64_t getNumStandInsHeard() noexcept;

        /** For tests: songs the engine holds itself, played with no context of Tracktion's
            (off until play, stop and record all go without one; a test turns it on). */
        void holdSongsAlone (bool) noexcept;

        /** Whether every song the engine plays is held so (yes, unless ELSEWHERE_HOLD_SONGS=0), and,
            for tests of Tracktion's context and its instances, turned off a while. */
        void holdSongsByDefault (bool) noexcept;

        /** The engine's guest put in for the device its device manager already plays through
            (opened as the engine was made, before install()): the engine plays through it
            while it holds a song itself, and the device goes on through Tracktion's device
            manager otherwise, as it did. Main thread; install() does it. */
        void useSongGuestFor (te::Engine&);
        bool areSongsHeldByDefault() noexcept;
        bool isHeldAlone (te::Edit&);

        struct Held
        {
            int64_t held = 0, refused = 0, blocksPlayed = 0, blocksDeclined = 0;
            int64_t kept = 0;   ///< asked for again (as play starts, say) and kept, not built again
        };

        Held getHeld() noexcept;

        /** For tests: the stand-ins asked to play, by why the engine declined the block ("a
            test", "not live": a song no longer one it plays, handed back to Tracktion's graph as
            it should be; or one a song it built shouldn't meet). */
        std::map<juce::String, int64_t> getStandInsHeardByWhy();

        /** For tests: the messages songs played by the engine have sent to MIDI outputs, by the
            engine itself (not through Tracktion's context). */
        int64_t getNumMidiSentByEngine();
        juce::String getLastInputListDifference();

        /** For tests: where the tracks' own inputs go and whether they're heard, read by the
            engine from the song, compared with Tracktion's instances: {read, differing}. */
        std::pair<int64_t, int64_t> getTrackInputsRead() noexcept;

        struct TransportNow
        {
            bool playing = false, looping = false;
            double loopStart = 0.0, loopEnd = 0.0, unlooped = 0.0;
            int latency = 0;
        };

        std::optional<TransportNow> transportNowOf (te::Edit&);

        /** Where a time on the audio stream (in seconds) falls in the song, as the engine's
            transport, which the context plays with, has it: looped, and as if it hadn't
            looped, in seconds. Nothing (an empty function) if the context doesn't play with
            the engine's transport. Made on the main thread; asked on any, while the context's
            there. */
        using SongTimes = std::function<std::pair<double, double> (double streamSeconds)>;
        SongTimes songTimesOf (te::EditPlaybackContext&);
        SongTimes songTimesOf (te::Edit&);      // (a song the engine holds, with no context)

        /** How many times the engine has set a song's play head up to start, for tests. */
        int getNumPlayHeadsSetUp() noexcept;

        /** How many times whether a song's playing has been read from the engine, and how many
            of those Tracktion's transport said otherwise, for tests. */
        std::pair<int64_t, int64_t> getPlayingReads() noexcept;

        /** Whether the song's recording, as the engine keeps it (from where it punched in to
            where recording stopped), if it's connected and the engine keeps its transport;
            given whether Tracktion's transport says it's recording, counts whether the two
            differ. Main thread. */
        std::optional<bool> recordingOf (te::Edit&, std::optional<bool> tracktionRecording = std::nullopt);

        /** How many times whether a song's recording has been read from the engine, and how
            many of those Tracktion's transport said otherwise, for tests. */
        std::pair<int64_t, int64_t> getRecordingReads() noexcept;

        /** How many times the click's read whether recording's been asked for from the engine
            (its count-in and all), and how many of those Tracktion's transport said otherwise. */
        std::pair<int64_t, int64_t> getClickRecordingReads() noexcept;

        /** How many of those reads differed from Tracktion's for one block only, falling
            between the two being set, one just after the other (not counted as differing). */
        int64_t getClickRecordingSteps() noexcept;

        /** How many times the engine has worked out where recording punches in, how many of
            those Tracktion's (worked out alongside) was elsewhere, and the last difference,
            for tests. */
        std::pair<int, int> getPunchesPlanned() noexcept;
        std::string getLastPunchDifference();

        /** How many punch-ins were worked out from Tracktion's context's clock, the engine's
            not following yet, for tests. */
        int getNumPunchesFromContext() noexcept;

        /** How many times the engine has given the go to record, for tests. */
        int getNumGoesGiven() noexcept;

        /** Where a song is now by the engine's clock (the end of the block last played), if the
            engine's keeping it. Any thread. */
        std::optional<SyncPoint> syncPointOf (te::Edit&);

        /** Why the engine doesn't play a song's whole block itself, in place of Tracktion's
            graph, as the graph last built for it has things; empty if it does. Main thread. */
        juce::String whyNotWhole (te::Edit&);

        /** Whether a block played through a device on the device layer goes silent after one
            that took longer than it lasts, so the device catches up (true), or every block's
            played whatever it takes (while recording, so nothing's lost). Any thread. */
        void muteWhenLate (bool) noexcept;

        /** How many times Tracktion has built a song's graph (asking the engine for its part),
            and how many times the engine has built one anew alone as an input's monitoring
            changed, for tests. */
        int64_t getNumSongGraphsFromTracktion() noexcept;
        int64_t getNumInputRebuilds() noexcept;

        /** How many times the engine has built a song anew alone as it changed, with the plan
            it plays the whole block by, without Tracktion building a graph; and whether it does
            (true, unless a test has Tracktion build them, to compare). */
        int64_t getNumSongRebuildsAlone() noexcept;
        void rebuildSongsAlone (bool) noexcept;

        /** Makes each block the engine's song guest plays take this much longer, for tests of
            what happens when blocks run late (0 for none). */
        void stallBlocksForTests (int microseconds) noexcept;

        /** Has the engine decline every block it's offered, so Tracktion's graphs play the
            songs, for tests. */
        void declineBlocksForTests (bool) noexcept;

        /** How many times the engine worked out how late what it plays in place of a graph is
            as a whole, and how many differed from the graph's own latency, for tests. */
        std::pair<int, int> getPlanLatenciesCompared() noexcept;

        /** The same for the other outputs a song sends to (each by number, device and how late),
            found from the song and from what Tracktion's graph build made for them, for tests. */
        std::pair<int, int> getPlanOutputsCompared() noexcept;

        /** How many blocks the engine's song guest has played through a device, and how many
            it let go silent to catch up, for tests. */
        int64_t getNumSongGuestBlocks() noexcept;
        int64_t getNumSongGuestMutedBlocks() noexcept;

        /** How many pieces of blocks the engine's song guest has played itself, Tracktion's
            device manager only doing what's still its around the songs' blocks, for tests. */
        int64_t getNumHostDrivenBlocks() noexcept;

        /** Whether the song guest leaves Tracktion's audio inputs unhanded each piece no graph
            of Tracktion's played the last (on unless a test asks; the engine reads, meters and
            records them itself), and how many pieces it handed them and didn't, for tests. */
        void skipUnusedInputs (bool) noexcept;
        int64_t getNumInputsHandedBlocks() noexcept;
        int64_t getNumInputsSkippedBlocks() noexcept;

        /** How many blocks the engine has played whole itself, in place of Tracktion's graph,
            for tests. */
        int64_t getNumHostedBlocks() noexcept;

        /** How many blocks the engine has turned down so far, by why (for tests): the song
            wasn't live, it had no graph to play, or the block didn't fit. */
        struct Declined { int64_t notLive = 0, noGraph = 0, other = 0; };
        Declined getNumDeclinedBlocks() noexcept;

        /** Why each graph the engine couldn't play so far was so, oldest first (for tests). */
        juce::StringArray getFailedBuilds();

        /** How many blocks the engine's clocks have kept, and how many of those Tracktion
            worked out differently, for tests. */
        int64_t getNumClockedBlocks() noexcept;
        int64_t getNumClockDifferences() noexcept;

        /** How many pieces of blocks the engine's block player has moved a song's clock on for
            itself (Tracktion's process state only following), for tests. */
        int64_t getNumBlocksClockedByPlayer() noexcept;

        /** The tempo changed as songs played: how many times the engine moved the play head to
            keep it on the beat it had got to, how many blocks it was compared with where
            Tracktion would have moved it, and how many of those differed, for tests. */
        struct TempoMoves { int64_t byEngine = 0, compared = 0, differences = 0; };
        TempoMoves getTempoMoves() noexcept;

        /** How many of the device's blocks the engine has stretched or squeezed a song's block
            to, the speed being compensated, for tests. */
        int64_t getNumBlocksStretched() noexcept;

        /** How many of the device's blocks the engine has played whole, Tracktion's context only
            passing them on (its timing, the block and its stretching the engine's), and how many
            of those it couldn't play once it had taken them (which go silent); and whether it
            takes them (true, unless a test has the context do it, to compare). */
        std::pair<int64_t, int64_t> getWholeBlocks() noexcept;
        void playWholeBlocks (bool) noexcept;

        /** Whether Tracktion's process state is kept in step with the blocks the engine plays
            whole (false: nothing reads it then), so a test can compare the engine's reading of
            each block with Tracktion's. */
        void keepTracktionInStep (bool) noexcept;

        /** How many blocks songs have played with the engine keeping time, for tests. */
        int64_t getNumTimedBlocks() noexcept;

        /** How many blocks the engine has moved a song's timing on for (engine/LiveTiming.h),
            in place of Tracktion's playback context, for tests. */
        int64_t getNumSteppedBlocks() noexcept;

        /** How many times the engine has decided where playing and recording start
            (engine/TransportPlan.h), for tests. */
        int getNumStartsPlanned() noexcept;

        /** How many pieces of blocks the engine has worked out where they play
            (engine/BlockState.h) alongside Tracktion's process state, and how many differed,
            for tests. */
        std::pair<int64_t, int64_t> getBlockStatesCompared() noexcept;

        /** How many times the engine has decided where the play head moves to (when asked
            to, or as recording stops), for tests. */
        int getNumMovesPlanned() noexcept;

        /** How many blocks the engine's click has played so far, for tests. */
        int64_t getNumClickBlocksPlayed() noexcept;
    }
}
