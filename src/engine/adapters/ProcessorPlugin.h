// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../Processor.h"

namespace elsewhere
{
namespace detail
{
    struct CurrentValue : te::AutomatableParameter
    {
        static const std::atomic<float>& of (const te::AutomatableParameter& p)    { return p.*(&CurrentValue::currentValue); }
    };
}

/** Where a Tracktion parameter keeps the value it has now (what getCurrentValue() reads), for an
    engine::Parameter to follow. */
inline const std::atomic<float>& currentValueOf (const te::AutomatableParameter& p)    { return detail::CurrentValue::of (p); }

//==============================================================================
/**
    Shows an engine::Processor to Tracktion as a te::Plugin, while Tracktion still plays the
    song: Tracktion's set-up, blocks, MIDI and transport go in as the engine's, and any MIDI the
    processor rewrites comes back out.

    The processor is set up again (prepare) while audio may still be running, so a block that
    arrives meanwhile is let through untouched rather than waited for.

    The plug-in's description (its name, type, channels, whether it's an instrument, its latency
    and tail) is still given to Tracktion by the plug-in itself.
*/
class ProcessorPlugin : public te::Plugin
{
public:
    ProcessorPlugin (te::PluginCreationInfo info, engine::Processor& p)
        : ProcessorPlugin (info)
    {
        setProcessor (p);
    }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        const juce::SpinLock::ScopedLockType guard (processLock);
        position = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
        processor->prepare ({ info.sampleRate, info.blockSizeSamples });
    }

    void deinitialise() override
    {
        const juce::SpinLock::ScopedLockType guard (processLock);
        position.reset();
        processor->release();
    }

    void reset() override
    {
        const juce::SpinLock::ScopedLockType guard (processLock);
        processor->reset();
    }

    void midiPanic() override   { processor->allNotesOff(); }

    /** As Tracktion is about to play it, a block at a time (not when the engine plays it),
        and once it has. */
    virtual void beforeTracktionPlays() {}
    virtual void afterTracktionPlays() {}

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        const juce::SpinLock::ScopedTryLockType guard (processLock);

        if (! guard.isLocked())
            return;     // being set up again for a new rate or buffer size

        beforeTracktionPlays();

        engine::ProcessContext context;
        context.numSamples = fc.bufferNumSamples;
        context.startSeconds = fc.editTime.getStart().inSeconds();
        context.endSeconds = fc.editTime.getEnd().inSeconds();
        context.playing = fc.isPlaying;
        context.rendering = fc.isRendering;

        if (position != nullptr)
        {
            position->set (fc.editTime.getStart());
            context.musical = { true, position->getTempo(), position->getBeats().inBeats() };
        }

        if (auto* buffer = fc.destBuffer)
        {
            channels.clear();

            for (int c = 0; c < buffer->getNumChannels(); ++c)
                channels.push_back (buffer->getWritePointer (c, fc.bufferStartSample));

            context.audio = { channels.data(), (int) channels.size(), fc.bufferNumSamples };

            if (context.audio.channels == nullptr)
                context.audio.channels = &noChannels;
        }

        uint64_t midiBefore = 0;

        if (auto* midiIn = fc.bufferForMidiMessages)
        {
            midi.clear();

            for (auto& m : *midiIn)
                midi.add (m.getRawData(), (size_t) m.getRawDataSize(), m.getTimeStamp(), m.mpeSourceID);

            midi.allNotesOff = midiIn->isAllNotesOff;
            midiBefore = midi.changes();
            context.midi = &midi;
        }

        processor->process (context);
        afterTracktionPlays();

        // The MIDI the processor rewrote goes on in its place
        if (auto* midiOut = fc.bufferForMidiMessages; midiOut != nullptr && midi.changes() != midiBefore)
        {
            midiOut->clear();

            for (auto m : midi)
                midiOut->addMidiMessage (juce::MidiMessage (m.data, (int) m.size, m.time), m.source);

            midiOut->isAllNotesOff = midi.allNotesOff;
        }
    }

protected:
    /** For a plug-in that makes its processor once it's made itself (setProcessor), before
        Tracktion sets it up. */
    explicit ProcessorPlugin (te::PluginCreationInfo info)
        : te::Plugin (info)
    {
        channels.reserve (32);
    }

    void setProcessor (engine::Processor& p) noexcept       { processor = &p; }

    engine::Processor* processor = nullptr;

private:
    juce::SpinLock processLock;
    std::unique_ptr<te::tempo::Sequence::Position> position;
    std::vector<float*> channels;
    float* noChannels = nullptr;
    engine::MidiBuffer midi;
};

} // namespace elsewhere
