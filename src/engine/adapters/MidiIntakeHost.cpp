// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiIntakeHost.h"
#include "OwnEngine.h"
#include "../MidiIntake.h"

#include <mutex>
#include <set>

namespace elsewhere::engine::MidiIntakeHost
{
namespace
{
    std::mutex& namesLock()
    {
        static std::mutex m;
        return m;
    }

    std::set<juce::String>& leftToTracktion()
    {
        static std::set<juce::String> names;
        return names;
    }

    MidiMessage toEngine (const juce::MidiMessage& m)
    {
        return MidiMessage (m.getTimeStamp(), m.getRawData(), (size_t) m.getRawDataSize());
    }

    juce::MidiMessage toJuce (const MidiMessage& m)
    {
        return juce::MidiMessage (m.bytes.data(), (int) m.bytes.size(), m.time);
    }

    /** One input's intake. */
    class EngineIntake final : public te::MidiInputDevice::HostMidiIntake,
                               private juce::HighResolutionTimer
    {
    public:
        explicit EngineIntake (te::MidiInputDevice& d) : device (d) {}

        ~EngineIntake() override
        {
            stopTimer();
        }

        void arrive (const juce::MidiMessage& m, te::MPESourceID source,
                     const std::function<void (const juce::MidiMessage&, te::MPESourceID)>& handOn) override
        {
            std::vector<MidiMessage> out;
            intake.sort (toEngine (m), juce::Time::getMillisecondCounterHiRes(), settings(), out);

            // Notes let go of too soon are sent when they've been held long enough
            if (intake.anyWaiting() && ! isTimerRunning())
                startTimer (1);

            for (auto& o : out)
                handOn (toJuce (o), source);
        }

        bool accept (juce::MidiMessage& m) override
        {
            auto e = toEngine (m);

            if (! MidiIntake::accept (e, juce::Time::getMillisecondCounterHiRes() * 0.001, device.getAdjustSecs(),
                                      device.engine.getEngineBehaviour().isMidiDriverUsedForIncommingMessageTiming(), settings()))
                return false;

            m = toJuce (e);
            return true;
        }

    private:
        te::MidiInputDevice& device;
        MidiIntake intake;

        MidiIntake::Settings settings() const
        {
            MidiIntake::Settings s;

            for (int c = 1; c <= 16; ++c)
                s.disallowedChannels[(size_t) (c - 1)] = ! device.isChannelAllowed (c);

            const auto notes = device.getNoteFilterRange();
            s.noteStart = notes.startNote;
            s.noteEnd = notes.endNote;
            s.fullVelocity = device.isOverridingNoteVelocities();
            s.minimumLengthMs = device.getMinimumLengthMs();
            return s;
        }

        void hiResTimerCallback() override
        {
            for (auto& m : intake.dueBy (juce::Time::getMillisecondCounterHiRes()))
            {
                auto message = toJuce (m);
                message.setTimeStamp (juce::Time::getMillisecondCounterHiRes() * 0.001);
                device.handleIncomingMidiMessage (message, device.getMPESourceID());
            }
        }
    };
}

void install (te::Engine&)
{
    te::MidiInputDevice::hostTakesMidiIn = [] (te::MidiInputDevice& device) -> std::unique_ptr<te::MidiInputDevice::HostMidiIntake>
    {
        if (! isOwn() || device.isTrackDevice())
            return {};

        {
            const std::lock_guard<std::mutex> sl (namesLock());

            if (leftToTracktion().count (device.getName()) > 0)
                return {};
        }

        return std::make_unique<EngineIntake> (device);
    };
}

void leaveToTracktion (const juce::String& name, bool leave)
{
    const std::lock_guard<std::mutex> sl (namesLock());

    if (leave)
        leftToTracktion().insert (name);
    else
        leftToTracktion().erase (name);
}

} // namespace elsewhere::engine::MidiIntakeHost
