// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "LiveMidiInputNode.h"
#include "Recording.h"
#include "SongState.h"
#include "../../LambdaTimer.h"
#include "../LiveMidiInput.h"
#include "../Processor.h"
#include "../Transport.h"

#include <tracktion_engine/playback/graph/tracktion_MidiInputDeviceNode.h>

#include <shared_mutex>

namespace elsewhere::engine
{
namespace
{
    class EngineMidiInputNode final : public tracktion::graph::Node,
                                      public te::InputDeviceInstance::Consumer
    {
    public:
        EngineMidiInputNode (te::InputDeviceInstance& idi, te::MidiInputDevice& owner,
                             tracktion::graph::PlayHeadState& phs, te::EditItemID target)
            : instance (idi), device (owner), sourceID (owner.getMPESourceID()), playHeadState (phs), targetID (target),
              nodeID (tracktion::hash (tracktion::hash ((size_t) 0x4c4d4944, (size_t) sourceID), targetID))
        {
        }

        ~EngineMidiInputNode() override
        {
            instance.removeConsumer (this);
        }

        tracktion::graph::NodeProperties getNodeProperties() override
        {
            tracktion::graph::NodeProperties props;
            props.hasMidi = true;
            props.nodeID = nodeID;
            return props;
        }

        void prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo& info) override
        {
            sampleRate = info.sampleRate;

            // Carries on from the last graph's node for the same input and track
            if (auto old = tracktion::graph::findNodeWithIDIfNonZero<EngineMidiInputNode> (info.nodeGraphToReplace, nodeID))
                input = old->input;

            if (input == nullptr)
                input = std::make_shared<LiveMidiInput> (juce::Time::getApproximateMillisecondCounter());

            updateSettings();
            input->prepare (info.sampleRate, info.blockSize);

            // (Tracktion's own sends a program here too, but before its node can take
            // messages, so it never arrives: neither does this)
            instance.addConsumer (this);
            loopOverdubsChecker.startTimerHz (1);
        }

        bool isReadyToProcess() override    { return true; }

        void process (ProcessContext& pc) override
        {
            const auto split = tracktion::graph::referenceSampleRangeToSplitTimelineRange (playHeadState.playHead, pc.referenceSampleRange);
            jassert (! split.isSplit);  // the player plays a loop's end and start apart
            const auto editTime = tracktion::graph::sampleToTime (split.timelineRange1, sampleRate);

            updateSettings();
            const bool createTakes = device.recordingEnabled && ! (device.mergeRecordings || device.replaceExistingClips);

            LiveMidiInput::Block block;
            block.start = editTime.getStart();
            block.end = editTime.getEnd();
            block.contiguous = playHeadState.isContiguousWithPreviousBlock();
            block.playing = playHeadState.playHead.isPlaying();
            block.playRecorded = ! createTakes && ! device.replaceExistingClips;
            block.nowMs = juce::Time::getApproximateMillisecondCounter();

            midi.clear();
            input->process (this, midi, block);

            auto& dest = pc.buffers.midi;

            for (auto m : midi)
                dest.addMidiMessage (juce::MidiMessage (m.data, (int) m.size), m.time, m.source);
        }

        void handleIncomingMidiMessage (const juce::MidiMessage& message, te::MPESourceID source) override
        {
            if (input == nullptr || input->activeNode() != this)
                return;

            // Recording round a loop: where it goes in the song, quantised as the input says
            LiveMidiInput::Overdub overdub;
            const LiveMidiInput::Overdub* where = nullptr;
            auto& playHead = playHeadState.playHead;

            if (playHead.isPlaying() && instance.isRecording() && input->getCanLoop() && instance.context.transport.looping)
            {
                const auto loop = tracktion::timeRangeFromSamples (playHead.getLoopRange(), sampleRate);
                const auto referencePosition = tracktion::graph::timeToSample (message.getTimeStamp(), sampleRate);
                const auto timelinePosition = playHead.referenceSamplePositionToTimelinePosition (referencePosition);
                auto sourceTime = tracktion::TimePosition::fromSamples (timelinePosition, sampleRate);

                if (message.isNoteOff())
                    sourceTime = device.quantisation.roundUp (sourceTime, instance.edit);
                else if (message.isNoteOn())
                    sourceTime = device.quantisation.roundToNearest (sourceTime, instance.edit);

                overdub.time = sourceTime.inSeconds();
                overdub.looping = playHead.isLooping();
                overdub.loopStart = loop.getStart().inSeconds();
                overdub.loopEnd = loop.getEnd().inSeconds();
                where = &overdub;
            }

            // (on the channel the input says as it comes in)
            input->setChannel (device.getChannelToUse().getChannelNumber());
            input->receive (this, message.getRawData(), (size_t) message.getRawDataSize(), message.getTimeStamp(), source, where);
        }

        void discardRecordings (te::EditItemID target) override
        {
            if (target == targetID && input != nullptr)
                input->discardRecordings();
        }

    private:
        te::InputDeviceInstance& instance;
        te::MidiInputDevice& device;
        const te::MPESourceID sourceID;
        tracktion::graph::PlayHeadState& playHeadState;
        const te::EditItemID targetID;
        const size_t nodeID;

        double sampleRate = 44100.0;
        std::shared_ptr<LiveMidiInput> input;
        MidiBuffer midi;

        elsewhere::LambdaTimer loopOverdubsChecker { [this] { updateLoopOverdubs(); } };

        void updateSettings()
        {
            input->setChannel (device.getChannelToUse().getChannelNumber());
            input->setProgram (device.getProgramToUse());
            input->setSource (sourceID);
        }

        /** Overdubs only while one of the tracks it feeds is recording. */
        void updateLoopOverdubs()
        {
            bool canLoop = false;

            for (auto id : instance.getTargets())
                if (instance.isRecording (id) && instance.edit.trackCache.findItem (id) != nullptr)
                    canLoop = true;

            input->setCanLoop (canLoop);
        }
    };
}

//==============================================================================
struct LiveMidiInputShare
{
    std::shared_ptr<LiveMidiInput> input;
    std::atomic<bool> playRecorded { true };
    te::MidiInputDevice* device = nullptr;

    /** Keeps up with the input's settings, each block, as the engine plays it (audio thread). */
    void keepUp()
    {
        if (device == nullptr)
            return;

        input->setChannel (device->getChannelToUse().getChannelNumber());
        input->setProgram (device->getProgramToUse());
        input->setSource (device->getMPESourceID());
        const bool createTakes = device->recordingEnabled && ! (device->mergeRecordings || device->replaceExistingClips);
        playRecorded.store (! createTakes && ! device->replaceExistingClips, std::memory_order_relaxed);
    }
};

namespace
{
    std::atomic<int64_t> heardFromInputs { 0 }, heardFromInstances { 0 }, loopReads { 0 }, loopsDiffering { 0 },
                         discardsByEngine { 0 }, discardsFromTracktion { 0 };

    class MidiInputReceiver;

    /** The receivers hearing their inputs. */
    std::shared_mutex& receiversLock()                      { static std::shared_mutex m; return m; }
    std::vector<MidiInputReceiver*>& receivers()            { static std::vector<MidiInputReceiver*> v; return v; }

    /** The half that hears the input (kept by the song's node): from the input itself, as
        the engine's recordings do; Tracktion's instance (while there is one) only compared. */
    class MidiInputReceiver final : public LiveMidiInputReceiver,
                                    public te::InputDeviceInstance::Consumer
    {
    public:
        MidiInputReceiver (te::Edit& e, te::InputDeviceInstance* idi, te::MidiInputDevice& owner, std::shared_ptr<const Transport> t,
                           te::EditItemID target, std::shared_ptr<LiveMidiInputShare> s)
            : instance (idi), edit (e), device (owner), sourceID (owner.getMPESourceID()), transport (std::move (t)), targetID (target),
              share (std::move (s)), input (share->input)
        {
        }

        ~MidiInputReceiver() override
        {
            {
                const std::unique_lock sl (receiversLock());
                std::erase (receivers(), this);
            }

            if (instance != nullptr)
                instance->removeConsumer (this);
        }

        void prepare (double rate, int blockSize) override
        {
            sampleRate = rate;
            updateSettings();
            input->prepare (rate, blockSize);

            // (Tracktion's own sends a program here too, but before its node can take
            // messages, so it never arrives: neither does this)
            {
                const std::unique_lock sl (receiversLock());
                receivers().push_back (this);
            }

            if (instance != nullptr)
                instance->addConsumer (this);    // (only to compare)
            loopOverdubsChecker.startTimerHz (1);
        }

        /** A message from the input (whichever thread it comes on). */
        void heard (const juce::MidiMessage& message, te::MPESourceID source)
        {
            // Only while this receiver's player is the one playing the input
            if (input->activeNode() != share.get())
                return;

            if (instance != nullptr)
                heardFromInputs.fetch_add (1, std::memory_order_relaxed);   // (to compare with what it hands on)

            // Recording round a loop: where it goes in the song, quantised as the input says
            // (recording, as the engine's recordings of the input have it, and looping, as
            // the song has it)
            LiveMidiInput::Overdub overdub;
            const LiveMidiInput::Overdub* where = nullptr;
            const auto playing = transport.lock();     // (gone with the song)
            const bool recording = Recording::isMidiRecording (edit, device, std::nullopt);
            const bool looping = loopBraceOf (edit).looping;

            if (instance != nullptr)
            {
                loopReads.fetch_add (1, std::memory_order_relaxed);

                if (recording != instance->isRecording() || (recording && looping != instance->context.transport.looping))
                    loopsDiffering.fetch_add (1, std::memory_order_relaxed);
            }

            if (playing != nullptr && playing->isPlaying() && recording && input->getCanLoop() && looping)
            {
                auto& playHead = *playing;
                const auto range = playHead.getLoopRange();
                const auto loop = tracktion::timeRangeFromSamples ({ range.start, range.end }, sampleRate);
                const auto referencePosition = tracktion::graph::timeToSample (message.getTimeStamp(), sampleRate);
                const auto timelinePosition = playHead.referenceSamplePositionToTimelinePosition (referencePosition);
                auto sourceTime = tracktion::TimePosition::fromSamples (timelinePosition, sampleRate);

                if (message.isNoteOff())
                    sourceTime = device.quantisation.roundUp (sourceTime, edit);
                else if (message.isNoteOn())
                    sourceTime = device.quantisation.roundToNearest (sourceTime, edit);

                overdub.time = sourceTime.inSeconds();
                overdub.looping = playHead.isLooping();
                overdub.loopStart = loop.getStart().inSeconds();
                overdub.loopEnd = loop.getEnd().inSeconds();
                where = &overdub;
            }

            // (on the channel the input says as it comes in)
            input->setChannel (device.getChannelToUse().getChannelNumber());
            input->receive (share.get(), message.getRawData(), (size_t) message.getRawDataSize(), message.getTimeStamp(), source, where);
        }

        /** What a recording of the input onto a target made, let go of (by the engine). */
        void discarded (te::EditItemID target)
        {
            if (target == targetID)
            {
                if (instance != nullptr)
                    discardsByEngine.fetch_add (1, std::memory_order_relaxed);  // (to compare with Tracktion's telling)

                input->discardRecordings();
            }
        }

        bool isFor (const te::Edit& e, const te::MidiInputDevice& d) const noexcept     { return &e == &edit && &d == &device; }
        bool hears (const te::MidiInputDevice& d) const noexcept                        { return &d == &device; }

        // Tracktion's instance: only counted
        void handleIncomingMidiMessage (const juce::MidiMessage&, te::MPESourceID) override
        {
            if (input->activeNode() == share.get())
                heardFromInstances.fetch_add (1, std::memory_order_relaxed);
        }

        void discardRecordings (te::EditItemID target) override
        {
            if (target == targetID)
                discardsFromTracktion.fetch_add (1, std::memory_order_relaxed);
        }

    private:
        te::InputDeviceInstance* instance;      // Tracktion's, to compare with (null for none)
        te::Edit& edit;
        te::MidiInputDevice& device;
        const te::MPESourceID sourceID;
        std::weak_ptr<const Transport> transport;       // the song's own (not kept by it: the song keeps this)
        const te::EditItemID targetID;
        std::shared_ptr<LiveMidiInputShare> share;
        std::shared_ptr<LiveMidiInput> input;
        double sampleRate = 44100.0;

        elsewhere::LambdaTimer loopOverdubsChecker { [this] { updateLoopOverdubs(); } };

        void updateSettings()
        {
            input->setChannel (device.getChannelToUse().getChannelNumber());
            input->setProgram (device.getProgramToUse());
            input->setSource (sourceID);
        }

        /** Overdubs only while one of the tracks it feeds is recording (the engine's
            recordings of the input say which). */
        void updateLoopOverdubs()
        {
            bool canLoop = false;

            for (auto id : Recording::midiTargetsRecording (edit, device))
                if (edit.trackCache.findItem (id) != nullptr)
                    canLoop = true;

            input->setCanLoop (canLoop);
        }
    };

    std::atomic<int64_t>& playerBlocks()
    {
        static std::atomic<int64_t> n { 0 };
        return n;
    }

    /** The half in the engine's graph: plays what's come in into the track, at the engine's time. */
    class MidiInputPlayer final : public Processor
    {
    public:
        explicit MidiInputPlayer (std::shared_ptr<LiveMidiInputShare> s) : share (std::move (s)) {}

        void process (ProcessContext& ctx) override
        {
            LiveMidiInput::Block block;
            block.start = ctx.startSeconds;
            block.end = ctx.endSeconds;
            block.contiguous = ! (ctx.jumped || ctx.firstOfLoop);
            block.playing = ctx.playing;
            share->keepUp();
            block.playRecorded = share->playRecorded.load (std::memory_order_relaxed);
            block.nowMs = juce::Time::getApproximateMillisecondCounter();

            midi.clear();
            share->input->process (share.get(), midi, block);
            playerBlocks().fetch_add (1, std::memory_order_relaxed);

            if (ctx.midi != nullptr)
                ctx.midi->append (midi);
        }

    private:
        std::shared_ptr<LiveMidiInputShare> share;
        MidiBuffer midi;
    };
}

LiveMidiInputParts makeLiveMidiInput (te::Edit& edit, te::InputDeviceInstance* instance, te::MidiInputDevice& device,
                                      std::shared_ptr<const Transport> transport, te::EditItemID target,
                                      std::shared_ptr<LiveMidiInput> carriedOn)
{
    auto share = std::make_shared<LiveMidiInputShare>();
    share->input = carriedOn != nullptr ? std::move (carriedOn)
                                        : std::make_shared<LiveMidiInput> (juce::Time::getApproximateMillisecondCounter());

    share->device = &device;
    share->keepUp();

    LiveMidiInputParts parts;
    parts.share = share;
    parts.receiver = std::make_unique<MidiInputReceiver> (edit, instance, device, std::move (transport), target, share);
    return parts;
}

std::shared_ptr<Processor> makeLiveMidiInputPlayer (std::shared_ptr<LiveMidiInputShare> share)
{
    return std::make_shared<MidiInputPlayer> (std::move (share));
}

int64_t getNumLiveMidiInputBlocksPlayed() noexcept
{
    return playerBlocks().load (std::memory_order_relaxed);
}

std::shared_ptr<LiveMidiInput> inputOf (const LiveMidiInputShare& share)
{
    return share.input;
}

std::unique_ptr<tracktion::graph::Node> makeLiveMidiInputNode (te::InputDeviceInstance& instance, te::MidiInputDevice& device,
                                                               tracktion::graph::PlayHeadState& playHeadState, te::EditItemID target)
{
    return std::make_unique<EngineMidiInputNode> (instance, device, playHeadState, target);
}

bool isTracktionLiveMidiInputNode (tracktion::graph::Node& node)
{
    return dynamic_cast<te::MidiInputDeviceNode*> (&node) != nullptr;
}

void hearLiveMidi (te::MidiInputDevice& device, const juce::MidiMessage& message, te::MPESourceID source)
{
    const std::shared_lock sl (receiversLock());

    for (auto* r : receivers())
        if (r->hears (device))
            r->heard (message, source);
}

void discardLiveMidi (const te::Edit& edit, const te::MidiInputDevice& device, te::EditItemID target)
{
    const std::shared_lock sl (receiversLock());

    for (auto* r : receivers())
        if (r->isFor (edit, device))
            r->discarded (target);
}

LiveMidiHeard getLiveMidiHeard() noexcept
{
    return { heardFromInputs.load(), heardFromInstances.load(), loopReads.load(), loopsDiffering.load(),
             discardsByEngine.load(), discardsFromTracktion.load() };
}

} // namespace elsewhere::engine
