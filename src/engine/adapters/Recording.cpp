// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Recording.h"

#include "../MidiRecorder.h"
#include "../Recorder.h"
#include "OwnEngine.h"

namespace elsewhere::engine::Recording
{
namespace
{
    Recorder& recorder()
    {
        static Recorder r;
        return r;
    }

    std::atomic<int> takesStarted { 0 };

    /** A take's file: Tracktion's writer for it, as Tracktion would have written it, and the
        waveform drawn as it records. */
    class TakeFile final : public RecordingFile
    {
    public:
        TakeFile (te::Engine& e, std::unique_ptr<te::AudioFileWriter> w, te::RecordingThumbnailManager::Thumbnail::Ptr t)
            : engine (e), writer (std::move (w)), thumbnail (std::move (t))
        {
        }

        bool write (const float* const* channels, int numChannels, int numSamples) override
        {
            juce::AudioBuffer<float> buffer (const_cast<float* const*> (channels), numChannels, numSamples);
            const bool ok = writer->appendBuffer (buffer, numSamples);

            if (! ok && ! warned)
            {
                // As before: a recording that can't be written stops everything
                warned = true;
                DBG ("Audio recording failed to write to disk!");
                juce::MessageManager::callAsync ([&e = engine] { te::TransportControl::stopAllTransports (e, false, false); });
            }

            if (thumbnail != nullptr)
                thumbnail->addBlock (buffer, 0, numSamples);

            return ok;
        }

    private:
        te::Engine& engine;
        std::unique_ptr<te::AudioFileWriter> writer;
        te::RecordingThumbnailManager::Thumbnail::Ptr thumbnail;
        bool warned = false;
    };

    class EngineTake final : public te::WaveInputDevice::HostTake
    {
    public:
        EngineTake (std::unique_ptr<Recorder::Take> t, te::RecordingThumbnailManager::Thumbnail::Ptr thumb)
            : take (std::move (t)), thumbnail (std::move (thumb))
        {
            ++recording;
        }

        ~EngineTake() override
        {
            take->finish();
            --recording;
        }

        bool addBlock (te::TimePosition blockStart, const juce::AudioBuffer<float>& buffer, int numSamples) override
        {
            const bool hadHit = take->hasHitThreshold();
            const bool mute = take->addBlock (blockStart.inSeconds(), buffer.getArrayOfReadPointers(), numSamples);

            if (! hadHit && take->hasHitThreshold() && thumbnail != nullptr)
                thumbnail->punchInTime = getPunchIn();

            return mute;
        }

        te::TimePosition getPunchIn() const override        { return te::TimePosition::fromSeconds (take->getPunchIn()); }
        bool hasHitThreshold() const override               { return take->hasHitThreshold(); }
        void setBlocksEnd (te::TimePosition end) override   { take->setBlocksEnd (end.inSeconds()); }
        void stopTaking() override                          { take->stopTaking(); }

        void finish() override
        {
            take->finish();

            if (auto dropped = take->getDroppedSamples(); dropped > 0)
                DBG ("Audio recording couldn't keep up: " << dropped << " samples dropped");
            else if (auto waited = take->getOverflowedSamples(); waited > 0)
                DBG ("Audio recording fell behind the disk: " << waited << " samples waited in memory");
        }

        static inline std::atomic<int> recording { 0 };

    private:
        std::unique_ptr<Recorder::Take> take;
        te::RecordingThumbnailManager::Thumbnail::Ptr thumbnail;
    };

    Recorder::Range rangeOf (te::TimeRange r)
    {
        return { r.getStart().inSeconds(), r.getEnd().inSeconds() };
    }

    //==============================================================================
    std::atomic<int> midiTakesStarted { 0 };
    std::atomic<int64_t> midiHistoryKept { 0 };

    MidiMessage toEngine (const juce::MidiMessage& m)
    {
        return { m.getTimeStamp(), m.getRawData(), (size_t) m.getRawDataSize() };
    }

    juce::Array<juce::MidiMessage> fromEngine (const std::vector<MidiMessage>& messages)
    {
        juce::Array<juce::MidiMessage> out;
        out.ensureStorageAllocated ((int) messages.size());

        for (auto& m : messages)
            out.add (juce::MidiMessage (m.bytes.data(), (int) m.bytes.size(), m.time));

        return out;
    }

    class EngineMidiTake final : public te::MidiInputDevice::HostMidiTake
    {
    public:
        void add (const juce::MidiMessage& m) override      { take_.add (toEngine (m)); }
        juce::Array<juce::MidiMessage> take() override       { return fromEngine (take_.take()); }

    private:
        MidiTake take_;
    };

    /** An input's history: the engine's while the engine is switched on. */
    class EngineMidiHistory final : public te::MidiInputDevice::HostMidiHistory
    {
    public:
        bool add (const juce::MidiMessage& m, double cutoff) override
        {
            if (! isOwn())
                return false;

            history.add (toEngine (m), cutoff);
            ++midiHistoryKept;
            return true;
        }

        std::optional<juce::Array<juce::MidiMessage>> take() override
        {
            if (! isOwn())
                return std::nullopt;

            return fromEngine (history.take());
        }

    private:
        MidiHistory history;
    };
}

void install (te::Engine&)
{
    te::WaveInputDevice::hostRecords = [] (te::WaveInputDevice&, te::Edit& edit, te::WaveInputDevice::HostTakeSettings& s)
        -> std::unique_ptr<te::WaveInputDevice::HostTake>
    {
        if (! isOwn() || s.writer == nullptr)
            return {};

        Recorder::TakeSettings settings;
        settings.sampleRate = s.sampleRate;
        settings.numChannels = s.numChannels;
        settings.punch = rangeOf (s.punch);
        settings.mute = rangeOf (s.mute);
        settings.blocks = rangeOf (s.blocks);
        settings.adjustSamples = s.adjustSamples;
        settings.triggerDb = s.triggerDb;

        auto file = std::make_unique<TakeFile> (edit.engine, std::move (s.writer), s.thumbnail);
        ++takesStarted;
        return std::make_unique<EngineTake> (recorder().startTake (settings, std::move (file)), s.thumbnail);
    };

    te::MidiInputDevice::hostRecordsMidi = [] (te::MidiInputDevice&, te::Edit&) -> std::unique_ptr<te::MidiInputDevice::HostMidiTake>
    {
        if (! isOwn())
            return {};

        ++midiTakesStarted;
        return std::make_unique<EngineMidiTake>();
    };

    te::MidiInputDevice::hostKeepsMidiHistory = [] (te::MidiInputDevice&) -> std::unique_ptr<te::MidiInputDevice::HostMidiHistory>
    {
        return std::make_unique<EngineMidiHistory>();
    };
}

int getNumTakesStarted()    { return takesStarted.load(); }
int getNumMidiTakesStarted()        { return midiTakesStarted.load(); }
int64_t getNumMidiMessagesKept()    { return midiHistoryKept.load(); }
int getNumTakesRecording()  { return EngineTake::recording.load(); }

} // namespace elsewhere::engine::Recording
