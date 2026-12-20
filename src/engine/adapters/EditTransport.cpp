// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "../../Common.h"
#include "EditTransport.h"
#include "LivePlayback.h"
#include "SongState.h"
#include "EditSongWriter.h"
#include "../TempoMap.h"

#include <map>

namespace elsewhere::engine
{
namespace
{
    const juce::Identifier preRollProp { "elsewherePreRollBars" };

    double secondsNow()     { return juce::Time::getMillisecondCounterHiRes() / 1000.0; }

    /** One song's transport, with what it tells (Tracktion's transport) and what it reads of the
        song; gone when the song is. */
    class EditTransport final : private SongTransport::Driver,
                                private SongTransport::Song,
                                private juce::Timer,
                                private juce::ChangeListener,
                                private te::SelectableListener
    {
    public:
        explicit EditTransport (te::Edit& e) : edit (e), alive (e), transport (*this, *this)
        {
            edit.getTransport().addChangeListener (this);
            edit.addSelectableListener (this);
            transport.followed();
        }

        ~EditTransport() override
        {
            // Only while the song's still here (some go without saying so, or before this does)
            if (! gone && alive.get() != nullptr)
            {
                edit.removeSelectableListener (this);
                edit.getTransport().removeChangeListener (this);
            }
        }

        SongTransport& get()        { return transport; }
        bool isGone() const         { return gone || alive.get() == nullptr; }

        static std::map<te::Edit*, std::unique_ptr<EditTransport>>& all()
        {
            static std::map<te::Edit*, std::unique_ptr<EditTransport>> m;
            return m;
        }

    public:
        /** Where the play head's been heard, written to the song as Tracktion's transport
            would copy it from its play head: what's heard while it plays, where it stands
            while it doesn't; not while it's being dragged or for a fifth of a second after it's
            moved, nor while it's stopped in a loop; and only when it's off the sample the song
            has it on (keeping a position put precisely). */
        bool keepHeard (std::optional<double> tracktionWould)
        {
            auto own = LivePlayback::playHeadOf (edit);

            if (! own.has_value() || ! own->audible.has_value() || ! own->at.has_value())
                return false;   // (not the engine's to keep)

            const double heard = own->playing ? *own->audible : *own->at;

            const auto now = juce::Time::getMillisecondCounter();

            if (own->dragging)
                lastMoved = now;

            std::optional<double> ours;
            const double rate = edit.engine.getDeviceManager().getSampleRate();

            if (! own->dragging && now - lastMoved > 200 && (! loopBraceOf (edit).looping || own->playing) && rate > 0.0)
                if (toSamples (heard, rate) != toSamples (putPositionOf (edit), rate))
                    ours = heard;

            countHeard (ours, tracktionWould, rate > 0.0 ? edit.engine.getDeviceManager().getBlockSize() / rate : 0.0);

            if (ours.has_value())
                tc().hostHeardAt (te::TimePosition::fromSeconds (*ours));

            return true;
        }

    private:
        te::Edit& edit;
        te::SafeSelectable<te::Edit> alive;
        SongTransport transport;
        bool gone = false;
        juce::uint32 lastMoved = 0;     // when the engine last put the play head, or saw it dragged

        static void countHeard (std::optional<double> ours, std::optional<double> theirs, double aBlock);

        te::TransportControl& tc() const                { return edit.getTransport(); }

        // Driver
        void play() override                            { tc().play (false); }
        void stop (bool letGo) override                 { tc().stop (false, letGo); }
        void record() override                          { tc().record (false, true); }
        void stopRecording() override                   { tc().stopRecording (false); }
        /** The play head put by the engine, on the song: Tracktion's transport follows it there
            (and the engine's moves decide where it lands). */
        void setPosition (double s) override
        {
            lastMoved = juce::Time::getMillisecondCounter();
            edits::setPutPosition (edit, s);
        }
        /** Where the play head is: while the song plays, the time being heard, as the engine
            has it (unless the play head's being dragged, or was moved or let go less than a
            fifth of a second ago, when it's where it was put); otherwise where it was put. */
        double getPosition() const override
        {
            const double put = putPositionOf (edit);

            if (auto own = LivePlayback::playHeadOf (edit))
            {
                if (own->playing && own->audible.has_value() && ! own->dragging && own->sinceTouched > 0.2)
                {
                    // Where it was put, exactly, while it's still on the sample it was put on
                    const double rate = edit.engine.getDeviceManager().getSampleRate();

                    if (rate > 0.0 && std::llround (*own->audible * rate) == std::llround (put * rate))
                        return put;

                    return *own->audible;
                }
            }

            return put;
        }
        bool isUserDragging() const override            { return tc().isUserDragging(); }
        /** Winding held: the play head's dragged (Tracktion's transport's dragging it too,
            for the play head it plays from), and wound on every twentieth of a second. */
        void connect() override                         { tc().ensureContextAllocated(); }
        bool isConnected() const override               { return tc().isPlayContextActive(); }
        void disconnect() override                      { tc().freePlaybackContext(); }
        void windingHeld (bool held) override
        {
            tc().setUserDragging (held);

            if (held)
                startTimer (20);
            else
                stopTimer();
        }
        void timerCallback() override
        {
            if (! isGone())
                transport.keepWinding (secondsNow());
        }
        /** Whether it's playing: the engine's transport, while the song's connected. */
        bool isPlaying() const override                 { return isPlayingNow (edit); }
        bool isRecording() const override               { return isRecordingNow (edit); }

        // Song
        double loopStart() const override               { return loopBraceOf (edit).start; }
        double loopEnd() const override                 { return loopBraceOf (edit).end; }
        bool isLooping() const override                 { return loopBraceOf (edit).looping; }
        bool isPunching() const override                { return loopBraceOf (edit).punching; }
        int preRollBars() const override                { return (int) edit.state.getProperty (preRollProp, 0); }

        double barsBefore (double seconds, int bars) const override
        {
            auto& ts = edit.tempoSequence;
            const auto at = te::TimePosition::fromSeconds (seconds);
            return ts.toTime (ts.toBeats (at) - te::BeatDuration::fromBeats (bars * ts.getTimeSig (0)->numerator.get())).inSeconds();
        }

        /** Winding snaps to the grid: a millisecond, there being no other the song asks for. */
        bool snaps() const override                     { return song::snapsOf (songOf (edit)); }
        double snapped (double seconds, bool forwards) const override
        {
            const double ms = seconds * 1000.0;
            return (forwards ? std::ceil (ms - 1.0e-6) : std::floor (ms + 1.0e-6)) / 1000.0;
        }

        void changeListenerCallback (juce::ChangeBroadcaster*) override     { transport.followed(); }

        void selectableObjectChanged (te::Selectable*) override {}

        void selectableObjectAboutToBeDeleted (te::Selectable*) override
        {
            // The song's going: so is its transport (after this call returns)
            gone = true;
            tc().removeChangeListener (this);
            auto* e = &edit;
            juce::MessageManager::callAsync ([e, me = this]
            {
                auto it = all().find (e);
                if (it != all().end() && it->second.get() == me)
                    all().erase (it);
            });
        }
    };
}

namespace
{
    std::atomic<int64_t> heardKept { 0 }, heardWritten { 0 }, heardValuesDiffer { 0 }, heardChoicesDiffer { 0 }, heardABlockApart { 0 };
    std::atomic<bool> enginesKeepsHeard { true };
}

void EditTransport::countHeard (std::optional<double> ours, std::optional<double> theirs, double aBlock)
{
    heardKept.fetch_add (1, std::memory_order_relaxed);

    if (ours.has_value())
        heardWritten.fetch_add (1, std::memory_order_relaxed);

    if (ours.has_value() != theirs.has_value())
        heardChoicesDiffer.fetch_add (1, std::memory_order_relaxed);
    else if (ours.has_value() && *ours != *theirs)
    {
        // (Tracktion's read a moment before the engine's: a block the device played in between
        // puts them a block apart, each right for when it was read)
        if (std::abs (*ours - *theirs) <= aBlock + 1.0e-9)
            heardABlockApart.fetch_add (1, std::memory_order_relaxed);
        else
            heardValuesDiffer.fetch_add (1, std::memory_order_relaxed);
    }
}

bool keepHeardPosition (te::Edit& edit, std::optional<double> tracktionWould)
{
    if (! enginesKeepsHeard.load())
        return false;

    auto& m = EditTransport::all();
    auto it = m.find (&edit);
    return it != m.end() && ! it->second->isGone() && it->second->keepHeard (tracktionWould);
}

void stopEverySong (te::Engine& engine, bool letGoOfDevices)
{
    // Every song with Tracktion's transport about it (each that's open, or rendering)
    for (auto* tc : te::TransportControl::getAllActiveTransports (engine))
        transportOf (tc->edit).stop (letGoOfDevices);
}

bool isPlayingNow (te::Edit& edit)
{
    const bool theirs = edit.getTransport().isPlaying();

    if (auto own = LivePlayback::playHeadOf (edit, theirs))
        return own->playing;

    return theirs;
}

bool isRecordingNow (te::Edit& edit)
{
    const bool theirs = edit.getTransport().isRecording();

    if (auto ours = LivePlayback::recordingOf (edit, theirs))
        return *ours;

    return theirs;
}

namespace
{
    std::atomic<int64_t> startReads { 0 }, startDifferences { 0 };
}

double timeWhenStarted (te::Edit& edit)
{
    const double theirs = edit.getTransport().getTimeWhenStarted().inSeconds();

    if (auto* t = existingTransportOf (edit))
    {
        const double ours = t->getTimeWhenStarted();
        startReads.fetch_add (1, std::memory_order_relaxed);

        if (std::abs (ours - theirs) > 1.0e-9)
            startDifferences.fetch_add (1, std::memory_order_relaxed);

        return ours;
    }

    return theirs;
}

std::pair<int64_t, int64_t> getStartReads() noexcept    { return { startReads.load(), startDifferences.load() }; }

HeardPositions getHeardPositions() noexcept
{
    return { heardKept.load(), heardWritten.load(), heardValuesDiffer.load(), heardChoicesDiffer.load(), heardABlockApart.load() };
}

void keepHeardPositions (bool b) noexcept     { enginesKeepsHeard.store (b); }

SongTransport& transportOf (te::Edit& edit)
{
    auto& m = EditTransport::all();
    auto it = m.find (&edit);

    if (it != m.end() && it->second->isGone())
    {
        m.erase (it);   // an old song's, at the same address
        it = m.end();
    }

    if (it == m.end())
        it = m.emplace (&edit, std::make_unique<EditTransport> (edit)).first;

    return it->second->get();
}

SongTransport* existingTransportOf (te::Edit& edit)
{
    auto& m = EditTransport::all();
    auto it = m.find (&edit);
    return it == m.end() || it->second->isGone() ? nullptr : &it->second->get();
}
}
