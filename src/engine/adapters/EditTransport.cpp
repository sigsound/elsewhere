// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "../../Common.h"
#include "EditTransport.h"
#include "LivePlayback.h"

#include <map>

namespace elsewhere::engine
{
namespace
{
    const juce::Identifier preRollProp { "elsewherePreRollBars" };

    /** One song's transport, with what it tells (Tracktion's transport) and what it reads of the
        song; gone when the song is. */
    class EditTransport final : private SongTransport::Driver,
                                private SongTransport::Song,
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

    private:
        te::Edit& edit;
        te::SafeSelectable<te::Edit> alive;
        SongTransport transport;
        bool gone = false;

        te::TransportControl& tc() const                { return edit.getTransport(); }

        // Driver
        void play() override                            { tc().play (false); }
        void stop (bool letGo) override                 { tc().stop (false, letGo); }
        void record() override                          { tc().record (false, true); }
        void stopRecording() override                   { tc().stopRecording (false); }
        void setPosition (double s) override            { tc().setPosition (te::TimePosition::fromSeconds (s)); }
        /** Where the play head is: while the song plays, the time being heard, as the engine
            has it (unless the play head's being dragged, or was moved or let go less than a
            fifth of a second ago, when it's where it was put); otherwise where it was put. */
        double getPosition() const override
        {
            const double put = tc().getPosition().inSeconds();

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
        /** Whether it's playing: the engine's transport, while the song's connected. */
        bool isPlaying() const override
        {
            const bool theirs = tc().isPlaying();

            if (auto own = LivePlayback::playHeadOf (edit, theirs))
                return own->playing;

            return theirs;
        }
        bool isRecording() const override
        {
            const bool theirs = tc().isRecording();

            if (auto ours = LivePlayback::recordingOf (edit, theirs))
                return *ours;

            return theirs;
        }

        // Song
        double loopStart() const override               { return tc().getLoopRange().getStart().inSeconds(); }
        double loopEnd() const override                 { return tc().getLoopRange().getEnd().inSeconds(); }
        bool isLooping() const override                 { return tc().looping.get(); }
        bool isPunching() const override                { return edit.recordingPunchInOut.get(); }
        int preRollBars() const override                { return (int) edit.state.getProperty (preRollProp, 0); }

        double barsBefore (double seconds, int bars) const override
        {
            auto& ts = edit.tempoSequence;
            const auto at = te::TimePosition::fromSeconds (seconds);
            return ts.toTime (ts.toBeats (at) - te::BeatDuration::fromBeats (bars * ts.getTimeSig (0)->numerator.get())).inSeconds();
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
