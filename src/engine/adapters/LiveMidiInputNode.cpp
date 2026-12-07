// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "LiveMidiInputNode.h"
#include "../LiveMidiInput.h"

#include <tracktion_engine/playback/graph/tracktion_MidiInputDeviceNode.h>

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

        te::LambdaTimer loopOverdubsChecker { [this] { updateLoopOverdubs(); } };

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

std::unique_ptr<tracktion::graph::Node> makeLiveMidiInputNode (te::InputDeviceInstance& instance, te::MidiInputDevice& device,
                                                               tracktion::graph::PlayHeadState& playHeadState, te::EditItemID target)
{
    return std::make_unique<EngineMidiInputNode> (instance, device, playHeadState, target);
}

bool isTracktionLiveMidiInputNode (tracktion::graph::Node& node)
{
    return dynamic_cast<te::MidiInputDeviceNode*> (&node) != nullptr;
}

} // namespace elsewhere::engine
