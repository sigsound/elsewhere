// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Recording.h"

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
}

int getNumTakesStarted()    { return takesStarted.load(); }
int getNumTakesRecording()  { return EngineTake::recording.load(); }

} // namespace elsewhere::engine::Recording
