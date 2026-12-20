// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <optional>

#include "Winding.h"

namespace elsewhere::engine
{
//==============================================================================
/**
    A song's transport, as the app works it: playing, stopping, recording, where the play head
    is, and the rules that go with them. Recording runs up to a punch-in (from a pre-roll of
    bars, or from the play head) or starts at the top of the loop; playing in a loop starts at
    its top when the play head is outside it; stop goes back to the start when already
    stopped. It remembers where playing last started, and tells whoever watches it when the song
    starts, stops, records or jumps.

    It decides; what plays the song is told by it through a Driver (Tracktion's transport, until
    the engine plays the song from its own callback), and tells it in turn when something
    starts or stops on its own (the song reaching its end, recording stopped because the disk
    fell behind), with followed().

    Main thread, except isRecording() and isPlaying(), which any thread may read.
*/
class SongTransport
{
public:
    /** What plays the song, told what to do. Positions in seconds. */
    struct Driver
    {
        virtual ~Driver() = default;

        virtual void play() = 0;
        virtual void stop (bool letGoOfDevices) = 0;
        virtual void record() = 0;
        virtual void stopRecording() = 0;
        virtual void setPosition (double) = 0;
        virtual double getPosition() const = 0;
        /** Whether someone is dragging (scrubbing) the play head. */
        virtual bool isUserDragging() const = 0;

        /** Whether it's playing or recording now (for followed()). */
        virtual bool isPlaying() const = 0;
        virtual bool isRecording() const = 0;

        /** Rewind or fast forward held down, or let go: while held, the play head's being
            dragged, and keepWinding() wants calling every twentieth of a second or so. */
        virtual void windingHeld (bool) {}

        /** Connected to the audio devices, ready to play (and record) at once; and let go of
            them. */
        virtual void connect() {}
        virtual bool isConnected() const                { return false; }
        virtual void disconnect() {}
    };

    /** What it needs to know of the song: its loop or punch range and whether it loops or
        punches (kept in the song), the bars of pre-roll, and where a number of bars before a
        time falls (the song's tempo and time signature). */
    struct Song
    {
        virtual ~Song() = default;

        virtual double loopStart() const = 0;
        virtual double loopEnd() const = 0;
        virtual bool isLooping() const = 0;
        virtual bool isPunching() const = 0;
        virtual int preRollBars() const = 0;
        virtual double barsBefore (double seconds, int bars) const = 0;

        /** Whether winding snaps to the grid, and the grid's next line from a time, forwards
            or back (the time itself if it's on one). */
        virtual bool snaps() const                                      { return false; }
        virtual double snapped (double seconds, bool) const             { return seconds; }
    };

    SongTransport (Driver& d, const Song& s) : driver (d), song (s) {}

    //==============================================================================
    bool isPlaying() const noexcept         { return playing.load (std::memory_order_relaxed); }
    bool isRecording() const noexcept       { return recording.load (std::memory_order_relaxed); }

    /** Where the play head is now. */
    double getPosition() const              { return driver.getPosition(); }

    /** Where playing (or recording) last started. */
    double getTimeWhenStarted() const       { return startedAt; }

    /** Where recording actually begins (after a pre-roll or count-in), for a countdown. */
    double getRecordStartTime() const       { return recordStartsAt; }

    bool isUserDragging() const             { return driver.isUserDragging(); }

    //==============================================================================
    void play()
    {
        if (isPlaying())
            return;

        const double from = startOfPlaying();
        driver.play();
        catchUp (from);
    }

    /** Stops playing (and recording, keeping what was recorded); and lets go of the audio
        devices if asked (a song that's closing, exporting or being taken apart). */
    void stop (bool letGoOfDevices = false)
    {
        driver.stop (letGoOfDevices);
        catchUp (startedAt);
    }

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
            setPosition (0.0);
    }

    //==============================================================================
    /** Rewind or fast forward pressed or let go (`now` in seconds, on any clock that only goes
        forwards): see Winder. */
    void wind (bool forwards, bool down, double now)
    {
        const bool was = winder.isHeld();

        if (auto to = winder.press (forwards, down, now, getPosition(), snapping()))
            setPosition (*to);

        if (winder.isHeld() != was)
            driver.windingHeld (winder.isHeld());
    }

    /** While rewind or fast forward's held, every twentieth of a second or so. */
    void keepWinding (double now)
    {
        if (auto to = winder.tick (now, getPosition(), snapping()))
            setPosition (*to);
    }

    bool isWinding() const noexcept         { return winder.isHeld(); }

    //==============================================================================
    /** Connects the song to the audio devices, so it's ready to play (and its inputs heard). */
    void connect()                          { driver.connect(); }
    bool isConnected() const                { return driver.isConnected(); }

    /** Lets go of the audio devices (the song stops, if it's playing). */
    void disconnect()
    {
        driver.disconnect();
        catchUp (startedAt);
    }

    /** A jog wheel turned (forwards positive), each step a tenth of a second. */
    void jog (double turns)
    {
        setPosition (Winder::jog (getPosition(), turns, snapping()));
    }

    /** Starts recording from where it is (records Session launches and automation even with
        nothing armed). */
    void record()
    {
        const double from = isPlaying() ? startedAt : startOfRecording();
        driver.record();
        catchUp (from);
    }

    /** Stops recording, playing on. */
    void stopRecording()
    {
        driver.stopRecording();
        catchUp (startedAt);
    }

    /** The record button: starts recording (running up to a punch-in, or from the top of a
        loop) or stops it. */
    void toggleRecord()
    {
        if (isRecording())
        {
            stop();
            return;
        }

        auto pos = getPosition();

        if (! isPlaying())
        {
            const double start = song.loopStart();

            if (song.isLooping())
            {
                // Loop takes line up with the loop, so recording always starts at the top of it
                pos = start;
            }
            else if (song.isPunching())
            {
                // Run up to the punch-in: the pre-roll if there is one, otherwise from the play
                // head when it's before the punch-in (from the punch-in itself when it's past it)
                const int bars = song.preRollBars();

                if (bars > 0)           setPosition (std::max (0.0, song.barsBefore (start, bars)));
                else if (pos >= start)  setPosition (start);
            }

            if (song.isPunching())
                pos = start;
        }

        recordStartsAt = pos;
        record();
    }

    void setPosition (double seconds)
    {
        driver.setPosition (seconds);
        changed();
    }

    //==============================================================================
    /** What plays the song changed on its own (started or stopped, the song reaching its end,
        the loop moved): catches up with it, and tells the watchers. */
    void followed()
    {
        catchUp (startOfPlaying());
    }

    //==============================================================================
    /** Hears the song starting, stopping, recording or jumping; returns a key to stop hearing. */
    int watch (std::function<void()> f)
    {
        watchers[++lastKey] = std::move (f);
        return lastKey;
    }

    void unwatch (int key)                  { watchers.erase (key); }

private:
    Winder winder;

    Winder::Snap snapping() const
    {
        if (! song.snaps())
            return {};

        return [this] (double s, bool forwards) { return song.snapped (s, forwards); };
    }

    /** Where playing starts: the play head, or in a loop the loop's top. */
    double startOfPlaying() const
    {
        return song.isLooping() ? song.loopStart() : getPosition();
    }

    /** Where recording starts from stopped: the play head (at the very start when it's within
        5 ms of it), the loop's top in a loop, or a second before the punch-in when the play
        head is past the punch-out. */
    double startOfRecording() const
    {
        const double pos = getPosition(), start = song.loopStart();

        if (song.isLooping())
            return start;

        if (song.isPunching())
            return song.loopEnd() + 0.1 <= pos ? start - 1.0 : pos;

        return std::abs (pos) < 0.005 ? 0.0 : pos;
    }

    /** After telling what plays the song: whether it's now playing and recording (it may not
        have done as asked), and where it started if it did start. */
    void catchUp (double from)
    {
        const bool p = driver.isPlaying(), r = driver.isRecording();

        if (p && (! isPlaying() || (r && ! isRecording())))
            startedAt = from;

        set (p, r);
    }

    void set (bool p, bool r)
    {
        playing.store (p, std::memory_order_relaxed);
        recording.store (r, std::memory_order_relaxed);
        changed();
    }

    void changed()
    {
        auto copy = watchers;     // a watcher may stop watching as it hears

        for (auto& [_, f] : copy)
            if (f)
                f();
    }

    Driver& driver;
    const Song& song;
    std::atomic<bool> playing { false }, recording { false };
    double startedAt = 0.0, recordStartsAt = 0.0;
    std::map<int, std::function<void()>> watchers;
    int lastKey = 0;
};

} // namespace elsewhere::engine
