// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiSendingHost.h"
#include "OwnEngine.h"
#include "../MidiSending.h"

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>

namespace elsewhere::engine::MidiSendingHost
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

    std::atomic<bool> timingLeftToTracktion { false };

    //==============================================================================
    /** One output's sending. */
    class EngineSending final : public te::MidiOutputDevice::HostMidiSending
    {
    public:
        explicit EngineSending (std::function<void (const juce::MidiMessage&)> s) : send (std::move (s)) {}

        void fire (const juce::MidiMessage& m) override
        {
            send (m);

            const std::lock_guard<std::mutex> sl (lock);
            notes.sent (m.getRawData(), (size_t) m.getRawDataSize());
        }

        void letGo (bool allControllersOff) override
        {
            const std::lock_guard<std::mutex> sl (lock);

            for (auto& bytes : notes.letGo (allControllersOff))
                send (juce::MidiMessage (bytes.data(), (int) bytes.size()));
        }

    private:
        std::function<void (const juce::MidiMessage&)> send;
        std::mutex lock;
        MidiSentNotes notes;
    };

    //==============================================================================
    /** The timing of what a song's playback sends to its outputs: each block's messages wait
        in the output's queue, and a 1 ms timer sends them as they come due. */
    class EngineDispatch final : public te::MidiNoteDispatcher::HostMidiDispatch,
                                 private juce::HighResolutionTimer
    {
    public:
        ~EngineDispatch() override
        {
            stopTimer();
        }

        void setDevices (const juce::OwnedArray<te::MidiOutputDeviceInstance>& list) override
        {
            std::vector<std::unique_ptr<Output>> newOutputs;

            for (auto* d : list)
                newOutputs.push_back (std::make_unique<Output> (*d));

            if (list.isEmpty())
                stopTimer();

            {
                const std::unique_lock sl (outputsLock);
                std::swap (outputs, newOutputs);
            }

            if (! list.isEmpty())
                startTimer (1);
        }

        void dispatch (te::TimePosition editTime) override
        {
            const std::shared_lock sl (outputsLock);

            for (auto& o : outputs)
            {
                auto& pending = o->device.getPendingMessages();
                o->device.context.masterLevels.processMidi (pending, nullptr);
                const auto delay = o->device.getMidiOutput().getDeviceDelay();

                // (an output that's no port sends its own straight away)
                if (o->device.sendMessages (pending, editTime - delay))
                    continue;

                if (pending.isEmpty() && ! pending.isAllNotesOff)
                    continue;

                o->block.clear();

                for (auto& m : pending)
                    o->block.emplace_back (m.getTimeStamp(), m.getRawData(), (size_t) m.getRawDataSize());

                const std::lock_guard<std::mutex> ql (o->queueLock);
                o->queue.add (o->block, pending.isAllNotesOff);
                pending.clear();
            }
        }

        void masterTimeUpdate (te::TimePosition editTime) override
        {
            clock.update (editTime.inSeconds(), juce::Time::getMillisecondCounterHiRes());
        }

    private:
        struct Output
        {
            explicit Output (te::MidiOutputDeviceInstance& d) : device (d) {}

            te::MidiOutputDeviceInstance& device;
            std::mutex queueLock;
            MidiSendQueue queue;
            std::vector<MidiMessage> block;     // (only on the audio thread)
        };

        std::vector<std::unique_ptr<Output>> outputs;
        std::shared_mutex outputsLock;
        SongClock clock;
        MidiSendQueue::Due due;     // (only on the timer's thread)

        void hiResTimerCallback() override
        {
            struct ToSend
            {
                te::MidiOutputDeviceInstance* device;
                juce::MidiMessage message;
            };

            std::vector<ToSend> toSend;

            {
                const std::shared_lock sl (outputsLock);
                const auto now = clock.at (juce::Time::getMillisecondCounterHiRes());

                for (auto& o : outputs)
                {
                    const std::lock_guard<std::mutex> ql (o->queueLock);
                    o->queue.takeDue (now, due);

                    if (due.letGo)
                        o->device.getMidiOutput().sendNoteOffMessages();

                    for (auto& m : due.messages)
                        toSend.push_back ({ &o->device, juce::MidiMessage (m.bytes.data(), (int) m.bytes.size(), m.time) });
                }
            }

            for (auto& s : toSend)
                s.device->getMidiOutput().fireMessage (s.message);
        }
    };
}

void install (te::Engine&)
{
    te::MidiOutputDevice::hostSendsMidiOut = [] (te::MidiOutputDevice& device, std::function<void (const juce::MidiMessage&)> send)
        -> std::unique_ptr<te::MidiOutputDevice::HostMidiSending>
    {
        if (! isOwn())
            return {};

        {
            const std::lock_guard<std::mutex> sl (namesLock());

            if (leftToTracktion().count (device.getName()) > 0)
                return {};
        }

        return std::make_unique<EngineSending> (std::move (send));
    };

    te::MidiNoteDispatcher::hostDispatchesMidiOut = [] () -> std::unique_ptr<te::MidiNoteDispatcher::HostMidiDispatch>
    {
        if (! isOwn() || timingLeftToTracktion)
            return {};

        return std::make_unique<EngineDispatch>();
    };
}

namespace
{
    std::atomic<int64_t> sentBySongs { 0 };

    class EngineSongSender;

    /** Every song sender, and the one 1 ms timer that sends what comes due on them. */
    class SongSenders final : private juce::HighResolutionTimer
    {
    public:
        static SongSenders& get()
        {
            static SongSenders s;
            return s;
        }

        ~SongSenders() override     { stopTimer(); }

        void added (EngineSongSender* s)
        {
            const std::unique_lock sl (lock);
            senders.push_back (s);

            if (! isTimerRunning())
                startTimer (1);
        }

        void removed (EngineSongSender* s)
        {
            const std::unique_lock sl (lock);
            std::erase (senders, s);
        }

        std::mutex mapLock;
        std::map<std::pair<te::Edit*, te::MidiOutputDevice*>, std::weak_ptr<SongSender>> byOutput;

    private:
        std::shared_mutex lock;
        std::vector<EngineSongSender*> senders;

        void hiResTimerCallback() override;
    };

    class EngineSongSender final : public SongSender
    {
    public:
        explicit EngineSongSender (te::MidiOutputDevice& d) : device (d)
        {
            block.reserve (256);
            SongSenders::get().added (this);
        }

        ~EngineSongSender() override    { SongSenders::get().removed (this); }

        void blockStarts (double songSeconds) override
        {
            clock.update (songSeconds, juce::Time::getMillisecondCounterHiRes());
        }

        void add (const te::MidiMessageArray& messages, double pieceStart, bool letGo) override
        {
            if (messages.isEmpty() && ! letGo)
                return;

            // Stamped as Tracktion's output stamps them: the song's time, and the output's delay
            const double offset = pieceStart + device.getDeviceDelay().inSeconds();
            block.clear();

            for (auto& m : messages)
                block.emplace_back (m.getTimeStamp() + offset, m.getRawData(), (size_t) m.getRawDataSize());

            const std::lock_guard<std::mutex> ql (queueLock);
            queue.add (block, letGo);
        }

        /** Sends what's due (the timer's thread). */
        void sendDue()
        {
            {
                const std::lock_guard<std::mutex> ql (queueLock);
                queue.takeDue (clock.at (juce::Time::getMillisecondCounterHiRes()), due);
            }

            if (due.letGo)
                device.sendNoteOffMessages();

            for (auto& m : due.messages)
            {
                device.fireMessage (juce::MidiMessage (m.bytes.data(), (int) m.bytes.size(), m.time));
                sentBySongs.fetch_add (1, std::memory_order_relaxed);
            }
        }

    private:
        te::MidiOutputDevice& device;
        std::mutex queueLock;
        MidiSendQueue queue;
        SongClock clock;
        std::vector<MidiMessage> block;     // (only on the audio thread)
        MidiSendQueue::Due due;             // (only on the timer's thread)
    };

    void SongSenders::hiResTimerCallback()
    {
        const std::shared_lock sl (lock);

        for (auto* s : senders)
            s->sendDue();
    }
}

std::shared_ptr<SongSender> senderFor (te::Edit& edit, te::MidiOutputDevice& device)
{
    auto& all = SongSenders::get();
    const std::lock_guard<std::mutex> ml (all.mapLock);

    for (auto it = all.byOutput.begin(); it != all.byOutput.end();)
        it = it->second.expired() ? all.byOutput.erase (it) : std::next (it);

    auto& slot = all.byOutput[{ &edit, &device }];

    if (auto existing = slot.lock())
        return existing;

    auto made = std::make_shared<EngineSongSender> (device);
    slot = made;
    return made;
}

int64_t getNumSentBySongs()     { return sentBySongs.load(); }

void leaveToTracktion (const juce::String& name, bool leave)
{
    const std::lock_guard<std::mutex> sl (namesLock());

    if (leave)
        leftToTracktion().insert (name);
    else
        leftToTracktion().erase (name);
}

void leaveTimingToTracktion (bool leave)
{
    timingLeftToTracktion = leave;
}

} // namespace elsewhere::engine::MidiSendingHost
