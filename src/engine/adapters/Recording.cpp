// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Recording.h"

#include "../MidiRecorder.h"
#include "../Recorder.h"
#include "../TakeLayout.h"
#include "../TakePlan.h"
#include "../RecordingNames.h"
#include "../WavFile.h"
#include "InputSettings.h"
#include "LivePlayback.h"
#include "../LiveInputs.h"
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
    std::atomic<int> plansMade { 0 }, plansDiffering { 0 };
    std::string lastDifference;

    takePlan::Range rangeOfTime (te::TimeRange r)  { return { r.getStart().inSeconds(), r.getEnd().inSeconds() }; }

    te::TimeRange timeRangeOf (takePlan::Range r)
    {
        return { te::TimePosition::fromSeconds (r.start), te::TimePosition::fromSeconds (r.end) };
    }

    /** Where the song is as recording starts, for the engine's plan. */
    takePlan::Song songFor (const te::EditPlaybackContext& context, double playStart, double recordStart)
    {
        takePlan::Song song;
        song.playStart = playStart;
        song.recordStart = recordStart;
        song.punching = context.edit.recordingPunchInOut;
        song.loop = rangeOfTime (context.transport.getLoopRange());
        song.looping = context.isLooping();
        song.playLoopStart = context.getLoopTimes().getStart().inSeconds();
        song.countIn = context.edit.getNumCountInBeats() > 0;
        song.songEnd = te::Edit::getMaximumEditEnd().inSeconds();
        return song;
    }

    std::atomic<int> namesMade { 0 }, namesDiffering { 0 };
    std::string lastNameDifference;

    /** The song's folder, where its recordings go. */
    juce::File folderFor (te::Edit& ed)
    {
        auto folder = ed.engine.getEngineBehaviour().getDefaultFolderForAudioRecordings (ed);

        if (auto proj = te::getProjectForEdit (ed))
        {
            folder = proj->getDirectoryForMedia (te::ProjectItem::Category::recorded);
        }
        else if (ed.editFileRetriever)
        {
            auto editFile = ed.editFileRetriever();

            if (editFile != juce::File() && editFile.getParentDirectory().isDirectory())
                folder = editFile.getParentDirectory();

            if (! folder.isDirectory())
                folder = juce::File::getCurrentWorkingDirectory();
        }

        return folder;
    }

    void noteDifference (const juce::String& what)
    {
        ++plansDiffering;
        lastDifference = what.toStdString();
        DBG ("Take plan differs from Tracktion's: " << what);
    }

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

    std::atomic<int> filesWritten { 0 };

    /** Which speakers a layout's channels are, as a WAV file says it (none for mono, stereo,
        or channels that are just numbered). */
    uint32_t maskOfLayout (const juce::AudioChannelSet& layout)
    {
        if (layout.isDiscreteLayout() || layout == juce::AudioChannelSet::mono() || layout == juce::AudioChannelSet::stereo())
            return 0;

        uint32_t mask = 0;

        for (auto channel : layout.getChannelTypes())
            if (const int bit = (int) channel - 1; bit >= 0 && bit <= 31)
                mask |= 1u << bit;

        return mask;
    }

    /** A take written by the engine's own file, and drawn as it comes in. */
    class EngineTakeFile final : public RecordingFile
    {
    public:
        EngineTakeFile (te::Engine& e, juce::File f, std::unique_ptr<WavFile> w, te::RecordingThumbnailManager::Thumbnail::Ptr t)
            : engine (e), file (std::move (f)), wav (std::move (w)), thumbnail (std::move (t))
        {
            ++filesWritten;
        }

        ~EngineTakeFile() override
        {
            wav->close();

            // What's cached of the file is out of date now
            te::AudioFile audioFile (engine, file);
            engine.getAudioFileManager().releaseFile (audioFile);
            engine.getAudioFileManager().checkFileForChanges (audioFile);
        }

        bool write (const float* const* channels, int numChannels, int numSamples) override
        {
            const bool ok = wav->write (channels, numChannels, numSamples);

            if (! ok && ! warned)
            {
                // As before: a recording that can't be written stops everything
                warned = true;
                DBG ("Audio recording failed to write to disk!");
                juce::MessageManager::callAsync ([&e = engine] { te::TransportControl::stopAllTransports (e, false, false); });
            }

            if (thumbnail != nullptr)
            {
                juce::AudioBuffer<float> buffer (const_cast<float* const*> (channels), numChannels, numSamples);
                thumbnail->addBlock (buffer, 0, numSamples);
            }

            return ok;
        }

    private:
        te::Engine& engine;
        juce::File file;
        std::unique_ptr<WavFile> wav;
        te::RecordingThumbnailManager::Thumbnail::Ptr thumbnail;
        bool warned = false;
    };

    /** The engine's own file for a take, in place of Tracktion's writer (closed first); null
        where it doesn't write that kind of file, to leave it to Tracktion's. */
    std::unique_ptr<RecordingFile> openTakeFile (te::Engine& engine, te::WaveInputDevice::HostTakeSettings& s)
    {
        if (s.formatName != juce::WavAudioFormat().getFormatName() || ! (s.bitDepth == 16 || s.bitDepth == 24 || s.bitDepth == 32)
             || s.file == juce::File())
            return {};

        WavFile::Format format;
        format.sampleRate = s.sampleRate;
        format.numChannels = s.numChannels;
        format.bitsPerSample = s.bitDepth;
        format.channelMask = maskOfLayout (s.channelSet);

        const auto now = juce::Time::getCurrentTime();
        format.bext.originator = "Elsewhere";
        format.bext.date = now.formatted ("%Y-%m-%d").toStdString();
        format.bext.time = now.formatted ("%H:%M:%S").toStdString();
        format.bext.timeReference = (int64_t) s.timeReference;

        s.writer.reset();   // (Tracktion's, opened at the same place)

        te::AudioFile audioFile (engine, s.file);
        engine.getAudioFileManager().releaseFile (audioFile);

        if (auto wav = WavFile::create (s.file.getFullPathName().toStdString(), format))
            return std::make_unique<EngineTakeFile> (engine, s.file, std::move (wav), s.thumbnail);

        // Opened a moment ago by Tracktion, and now not: as a disk that stops taking what's
        // written does, everything stops
        struct Unwritable final : public RecordingFile
        {
            explicit Unwritable (te::Engine& e) : engine (e) {}

            bool write (const float* const*, int, int) override
            {
                if (! warned)
                {
                    warned = true;
                    juce::MessageManager::callAsync ([&e = engine] { te::TransportControl::stopAllTransports (e, false, false); });
                }

                return false;
            }

            te::Engine& engine;
            bool warned = false;
        };

        DBG ("Couldn't open the recording's file: " << s.file.getFullPathName());
        return std::make_unique<Unwritable> (engine);
    }

    std::atomic<int64_t> blocksFed { 0 };
    std::atomic<int> stoppedByEngine { 0 };

    class EngineTake final : public te::WaveInputDevice::HostTake
    {
    public:
        EngineTake (std::unique_ptr<Recorder::Take> t, te::RecordingThumbnailManager::Thumbnail::Ptr thumb)
            : take (std::move (t)), thumbnail (std::move (thumb))
        {
            ++recording;
        }

        /** Reads what comes in from the engine's own reading of the inputs, rather than being
            handed Tracktion's copy. */
        void readFrom (const LiveInputs& inputs, te::WaveInputDevice& device, int numChannels)
        {
            live = &inputs;
            settings = inputSettingsEntryOf (device);
            input.deviceChannels = deviceChannelsOf (device);
            channels.assign ((size_t) std::max (1, numChannels), std::vector<float> (8192));
            pointers.resize (channels.size());
            scratch.resize (8192);
        }

        ~EngineTake() override
        {
            take->finish();
            --recording;
        }

        bool takesBlocksItself() const override     { return live != nullptr; }
        bool isComplete() const override
        {
            const bool complete = take->isComplete();

            if (complete)
                stoppedByEngine.fetch_add (1, std::memory_order_relaxed);

            return complete;
        }

        /** The block Tracktion's input would have handed over, read from the engine's own
            reading of it (audio thread). */
        bool addBlockFromHost (te::TimePosition blockStart, int numSamples) override
        {
            if (numSamples <= 0)
                return false;

            if ((int) scratch.size() < numSamples)
            {
                // (a device's block bigger than was made room for: rare)
                for (auto& ch : channels)
                    ch.resize ((size_t) numSamples);

                scratch.resize ((size_t) numSamples);
            }

            for (size_t c = 0; c < channels.size(); ++c)
            {
                std::fill (channels[c].begin(), channels[c].begin() + numSamples, 0.0f);
                pointers[c] = channels[c].data();
            }

            input.gainDb.store (settings->gainDb.load (std::memory_order_relaxed), std::memory_order_relaxed);
            live->addInto (input, pointers.data(), (int) pointers.size(), numSamples, scratch.data());
            blocksFed.fetch_add (1, std::memory_order_relaxed);

            const bool hadHit = take->hasHitThreshold();
            const bool mute = take->addBlock (blockStart.inSeconds(), pointers.data(), numSamples);

            if (! hadHit && take->hasHitThreshold() && thumbnail != nullptr)
                thumbnail->punchInTime = getPunchIn();

            return mute;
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

        const LiveInputs* live = nullptr;
        std::shared_ptr<inputs::Store::Entry> settings;
        LiveInputs::Input input;
        std::vector<std::vector<float>> channels;
        std::vector<float*> pointers;
        std::vector<float> scratch;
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

    //==============================================================================
    std::atomic<int> takesLaidOut { 0 }, midiTakesLaidOut { 0 };

    class FileReader final : public TakeLayout::AudioReader
    {
    public:
        explicit FileReader (std::unique_ptr<juce::AudioFormatReader> r) : reader (std::move (r)) {}

        int getNumChannels() const override     { return (int) reader->numChannels; }
        int64_t getLength() const override      { return reader->lengthInSamples; }

        bool read (float* const* channels, int numChannels, int64_t start, int numSamples) override
        {
            return reader->read (channels, numChannels, start, numSamples);
        }

        std::unique_ptr<juce::AudioFormatReader> reader;
    };

    class FileWriter final : public RecordingFile
    {
    public:
        explicit FileWriter (std::unique_ptr<juce::AudioFormatWriter> w) : writer (std::move (w)) {}

        bool write (const float* const* channels, int numChannels, int numSamples) override
        {
            return writer->writeFromFloatArrays (channels, numChannels, numSamples);
        }

        std::unique_ptr<juce::AudioFormatWriter> writer;
    };

    /** A file written by the engine's own WAV file, closed when it's let go. */
    struct OwnedWavFile final : public RecordingFile
    {
        explicit OwnedWavFile (std::unique_ptr<WavFile> w) : wav (std::move (w)) {}
        ~OwnedWavFile() override     { wav->close(); }

        bool write (const float* const* channels, int numChannels, int numSamples) override
        {
            return wav->write (channels, numChannels, numSamples);
        }

        std::unique_ptr<WavFile> wav;
    };

    /** A pass of a loop recording cut into its own file, by the engine's WAV file, written as
        the recording was (its channels' layout, and its broadcast extension); null where the
        engine doesn't write that kind of file. */
    std::unique_ptr<RecordingFile> openCutTake (const juce::File& to, juce::AudioFormatReader& r)
    {
        const auto bits = (int) r.bitsPerSample;

        if (! isOwn() || r.getFormatName() != juce::WavAudioFormat().getFormatName()
             || ! (bits == 16 || bits == 24 || (bits == 32 && r.usesFloatingPointData)))
            return {};

        WavFile::Format f;
        f.sampleRate = r.sampleRate;
        f.numChannels = (int) r.numChannels;
        f.bitsPerSample = bits;
        f.channelMask = maskOfLayout (r.getChannelLayout());

        auto& m = r.metadataValues;
        f.broadcast = m.containsKey (juce::WavAudioFormat::bwavTimeReference);
        f.bext.description = m[juce::WavAudioFormat::bwavDescription].toStdString();
        f.bext.originator = m[juce::WavAudioFormat::bwavOriginator].toStdString();
        f.bext.originatorRef = m[juce::WavAudioFormat::bwavOriginatorRef].toStdString();
        f.bext.date = m[juce::WavAudioFormat::bwavOriginationDate].toStdString();
        f.bext.time = m[juce::WavAudioFormat::bwavOriginationTime].toStdString();
        f.bext.timeReference = m[juce::WavAudioFormat::bwavTimeReference].getLargeIntValue();
        f.bext.codingHistory = m[juce::WavAudioFormat::bwavCodingHistory].toStdString();

        if (auto wav = WavFile::create (to.getFullPathName().toStdString(), f))
            return std::make_unique<OwnedWavFile> (std::move (wav));

        return {};
    }

    /** Cuts a loop recording into a take for each pass: a file for each pass after the first, and
        the recorded file cut down to the first. Adds the take files after the recorded file. */
    bool cutIntoTakes (te::Engine& engine, const juce::File& file, const std::vector<TakeLayout::Samples>& passes,
                       juce::Array<juce::File>& takes)
    {
        std::unique_ptr<juce::AudioFormatReader> source (te::AudioFileUtils::createReaderFor (engine, file));

        if (source == nullptr)
            return false;

        FileReader reader (std::move (source));
        auto& r = *reader.reader;
        const auto firstIsWhole = ! passes.empty() && passes[0] == TakeLayout::Samples { 0, r.lengthInSamples };
        juce::File cutDown;

        const bool ok = TakeLayout::writePasses (reader, passes, [&] (size_t pass) -> std::unique_ptr<RecordingFile>
        {
            juce::File to;

            if (pass == 0)
            {
                if (firstIsWhole)
                    return {};

                to = cutDown = file.getNonexistentSibling (false);
            }
            else
            {
                to = file.getSiblingFile (file.getFileNameWithoutExtension() + "_take_" + juce::String ((int) pass + 1))
                         .withFileExtension (file.getFileExtension())
                         .getNonexistentSibling (false);
                takes.add (to);
            }

            if (auto wav = openCutTake (to, r))
                return wav;

            std::unique_ptr<juce::AudioFormatWriter> w (te::AudioFileUtils::createWriterFor (engine, to, r.sampleRate, r.numChannels,
                                                                                             (int) r.bitsPerSample, r.metadataValues, 0));
            return w != nullptr ? std::make_unique<FileWriter> (std::move (w)) : nullptr;
        });

        reader.reader.reset();

        if (! ok)
            return false;

        if (cutDown != juce::File())
        {
            engine.getAudioFileManager().releaseFile (te::AudioFile (engine, file));

            if (! cutDown.moveFileTo (file))
                return false;
        }

        return true;
    }

    std::optional<te::WaveInputDevice::HostTakeLayout> layOutTake (te::Engine& engine, const te::WaveInputDevice::HostTakeFacts& f)
    {
        using Outcome = te::WaveInputDevice::HostTakeLayout::Outcome;

        TakeLayout::AudioFacts facts;
        facts.punchIn = f.punchIn.inSeconds();
        facts.stoppedAt = f.stoppedAt.inSeconds();
        facts.fileSamples = f.fileSamples;
        facts.sampleRate = f.sampleRate;
        facts.hitThreshold = f.hitThreshold;
        facts.looping = f.looping;
        facts.punching = f.punching;
        facts.replacing = f.replacing;
        facts.loop = rangeOf (f.loop);

        const auto l = TakeLayout::layOutAudio (facts);
        te::WaveInputDevice::HostTakeLayout out;
        ++takesLaidOut;

        switch (l.outcome)
        {
            case TakeLayout::AudioLayout::Outcome::nothing:              out.outcome = Outcome::nothing; return out;
            case TakeLayout::AudioLayout::Outcome::neverHitThreshold:    out.outcome = Outcome::neverHitThreshold; return out;
            case TakeLayout::AudioLayout::Outcome::neverReachedPunchIn:  out.outcome = Outcome::neverReachedPunchIn; return out;
            case TakeLayout::AudioLayout::Outcome::tooShort:             out.outcome = Outcome::tooShort; return out;
            case TakeLayout::AudioLayout::Outcome::clip:                 break;
        }

        out.outcome = Outcome::clip;
        out.clip = { te::TimeRange (te::TimePosition::fromSeconds (l.clip.start), te::TimePosition::fromSeconds (l.clip.end)),
                     te::TimeDuration::fromSeconds (l.offset) };

        if (l.clear)
            out.clear = te::TimeRange (te::TimePosition::fromSeconds (l.clear->start), te::TimePosition::fromSeconds (l.clear->end));

        out.takes.add (f.file);

        if (! l.passes.empty() && ! cutIntoTakes (engine, f.file, l.passes, out.takes))
            out.outcome = Outcome::couldntCutTakes;

        return out;
    }

    std::optional<std::vector<te::MidiInputDevice::HostMidiClip>> layOutMidi (const juce::MidiMessageSequence& sequence,
                                                                              const te::MidiInputDevice::HostMidiFacts& f)
    {
        using Keep = te::MidiInputDevice::HostMidiFacts::Keep;

        std::vector<MidiMessage> messages;
        messages.reserve ((size_t) sequence.getNumEvents());

        for (auto* e : sequence)
            messages.push_back (toEngine (e->message));

        TakeLayout::MidiFacts facts;
        facts.start = f.recorded.getStart().inSeconds();
        facts.stoppedAt = f.recorded.getEnd().inSeconds();
        facts.looping = f.looping;
        facts.punching = f.punching;
        facts.countIn = f.countIn;
        facts.keep = f.keep == Keep::takes ? TakeLayout::MidiKeep::takes
                                           : (f.keep == Keep::replace ? TakeLayout::MidiKeep::replace : TakeLayout::MidiKeep::merge);
        facts.loop = rangeOf (f.loop);

        std::vector<te::MidiInputDevice::HostMidiClip> out;

        for (auto& c : TakeLayout::layOutMidi (std::move (messages), facts))
        {
            te::MidiInputDevice::HostMidiClip clip;

            for (auto& m : c.messages)
                clip.sequence.addEvent (juce::MidiMessage (m.bytes.data(), (int) m.bytes.size(), m.time));

            // Paired as the engine paired them: merging in goes by the pairs it's given
            clip.sequence.updateMatchedPairs();

            clip.position = { te::TimePosition::fromSeconds (c.position.start), te::TimePosition::fromSeconds (c.position.end) };
            clip.merge = c.how == TakeLayout::MidiClip::How::merged ? te::MidiInputDevice::MergeMode::always
                                                                   : te::MidiInputDevice::MergeMode::optional;
            clip.takeOfLast = c.how == TakeLayout::MidiClip::How::takeOfLast;
            out.push_back (std::move (clip));
        }

        ++midiTakesLaidOut;
        return out;
    }
}

void install (te::Engine&)
{
    // What a recording's file is called: the engine's. Tracktion's choice is handed over to
    // compare (any difference noted, apart from what the engine does better), and kept on
    // its fallback.
    te::WaveInputDevice::hostNamesRecording = [] (te::Edit& ed, te::Track* track, const juce::String& extension,
                                                  const juce::String& pattern, const juce::File& theirs) -> juce::File
    {
        const auto now = juce::Time::getCurrentTime();

        recordingNames::Facts f;
        f.pattern = pattern.toStdString();
        f.folder = folderFor (ed).getFullPathName().toStdString();
        f.songName = ed.getName().toStdString();
        f.trackName = track != nullptr ? track->getName().toStdString() : std::string();
        f.date = (juce::String (now.getDayOfMonth()) + juce::Time::getMonthName (now.getMonth(), true)
                   + juce::String (now.getYear())).toStdString();
        f.time = juce::String::formatted ("%d%02d%02d", now.getHours(), now.getMinutes(), now.getSeconds()).toStdString();

        const juce::File ours (recordingNames::firstFree (f, extension.toStdString(),
                                                          [] (const std::string& path) { return juce::File (path).exists(); }));
        ++namesMade;

        // Where the engine does better (names with characters a file can't have, or a folder
        // that has them), Tracktion's isn't the one to match
        const auto plain = [] (const std::string& v) { return recordingNames::legal (v, true) == v; };

        if (ours != theirs && plain (f.trackName) && plain (f.songName) && recordingNames::legal (f.folder, false) == f.folder)
        {
            ++namesDiffering;
            lastNameDifference = (ours.getFullPathName() + " against " + theirs.getFullPathName()).toStdString();
        }

        return isOwn() ? ours : juce::File();
    };

    // What a recording keeps, and each take's plan: the engine's. Tracktion's own is worked
    // out too and kept to compare (any difference noted), and kept on its fallback.
    te::hostPlansPunch = [] (const te::EditPlaybackContext& context, te::TimePosition playStart, te::TimePosition punchIn, te::TimeRange& range)
    {
        const auto ours = takePlan::punchOf (songFor (context, playStart.inSeconds(), punchIn.inSeconds()));

        if (! (ours.start == range.getStart().inSeconds() && ours.end == range.getEnd().inSeconds()))
            noteDifference ("punch " + juce::String (ours.start) + "-" + juce::String (ours.end) + " against "
                             + juce::String (range.getStart().inSeconds()) + "-" + juce::String (range.getEnd().inSeconds()));

        if (isOwn())
            range = timeRangeOf (ours);
    };

    te::WaveInputDevice::hostPlansTake = [] (te::WaveInputDevice& wi, te::Edit& edit, te::EditPlaybackContext& context,
                                             te::TimeRange punchAskedFor, te::WaveInputDevice::HostTakePlan& plan)
    {
        const auto settings = inputSettingsOf (wi);

        takePlan::Input in;
        in.sampleRate = edit.engine.getDeviceManager().getSampleRate();
        in.tracksOwn = wi.isTrackDevice();
        in.adjustSeconds = takePlan::adjustSecondsOf (settings.adjustSeconds * 1000.0,
                                                      edit.engine.getDeviceManager().getRecordAdjustmentMs(), in.tracksOwn);
        in.latencySamples = context.getLatencySamples();
        in.triggerDb = settings.triggerDb;

        auto song = songFor (context, 0.0, 0.0);
        const auto ours = takePlan::takeOf (song, rangeOfTime (punchAskedFor), in);
        ++plansMade;

        takePlan::Take theirs;
        theirs.punch = rangeOfTime (plan.punch);
        theirs.mute = rangeOfTime (plan.mute);
        theirs.blocks = rangeOfTime (plan.blocks);
        theirs.adjustSamples = plan.adjustSamples;
        theirs.adjustSecondsAtStart = plan.adjustDurationAtStart.inSeconds();
        theirs.punched = plan.punched;
        theirs.startsAtOnce = plan.startsAtOnce;

        if (! (ours == theirs))
            noteDifference ("take: punch " + juce::String (ours.punch.start) + "-" + juce::String (ours.punch.end)
                             + " against " + juce::String (theirs.punch.start) + "-" + juce::String (theirs.punch.end)
                             + ", mute " + juce::String (ours.mute.start) + "-" + juce::String (ours.mute.end)
                             + " against " + juce::String (theirs.mute.start) + "-" + juce::String (theirs.mute.end)
                             + ", blocks end " + juce::String (ours.blocks.end) + " against " + juce::String (theirs.blocks.end)
                             + ", adjust " + juce::String (ours.adjustSamples) + " against " + juce::String (theirs.adjustSamples));

        if (! isOwn())
            return;

        plan.punch = timeRangeOf (ours.punch);
        plan.mute = timeRangeOf (ours.mute);
        plan.blocks = timeRangeOf (ours.blocks);
        plan.adjustSamples = ours.adjustSamples;
        plan.adjustDurationAtStart = te::TimeDuration::fromSeconds (ours.adjustSecondsAtStart);
        plan.punched = ours.punched;
        plan.startsAtOnce = ours.startsAtOnce;
    };

    te::WaveInputDevice::hostRecords = [] (te::WaveInputDevice& device, te::Edit& edit, te::WaveInputDevice::HostTakeSettings& s)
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

        std::unique_ptr<RecordingFile> file = openTakeFile (edit.engine, s);

        if (file == nullptr)
            file = std::make_unique<TakeFile> (edit.engine, std::move (s.writer), s.thumbnail);

        ++takesStarted;
        auto take = std::make_unique<EngineTake> (recorder().startTake (settings, std::move (file)), s.thumbnail);

        // What comes in, read by the engine itself
        take->readFrom (liveInputsFor (edit.engine), device, s.numChannels);

        return take;
    };

    te::MidiInputDevice::hostRecordsMidi = [] (te::MidiInputDevice&, te::Edit&) -> std::unique_ptr<te::MidiInputDevice::HostMidiTake>
    {
        if (! isOwn())
            return {};

        ++midiTakesStarted;
        return std::make_unique<EngineMidiTake>();
    };

    te::WaveInputDevice::hostLaysOutTake = [] (te::WaveInputDevice& device, const te::WaveInputDevice::HostTakeFacts& f)
        -> std::optional<te::WaveInputDevice::HostTakeLayout>
    {
        if (! isOwn())
            return std::nullopt;

        return layOutTake (device.engine, f);
    };

    te::MidiInputDevice::hostLaysOutMidi = [] (te::MidiInputDevice&, const juce::MidiMessageSequence& sequence,
                                               const te::MidiInputDevice::HostMidiFacts& f)
        -> std::optional<std::vector<te::MidiInputDevice::HostMidiClip>>
    {
        if (! isOwn())
            return std::nullopt;

        return layOutMidi (sequence, f);
    };

    te::MidiInputDevice::hostKeepsMidiHistory = [] (te::MidiInputDevice&) -> std::unique_ptr<te::MidiInputDevice::HostMidiHistory>
    {
        return std::make_unique<EngineMidiHistory>();
    };
}

int getNumTakesStarted()    { return takesStarted.load(); }
int64_t getNumTakeBlocksFed()   { return blocksFed.load(); }
int getNumTakesStoppedByEngine()    { return stoppedByEngine.load(); }
int getNumTakePlansMade()   { return plansMade.load(); }
int getNumTakeFilesWritten()    { return filesWritten.load(); }
uint32_t channelMaskOf (const juce::AudioChannelSet& layout)    { return maskOfLayout (layout); }
int getNumRecordingsNamed()     { return namesMade.load(); }
int getNumRecordingNamesDiffering()  { return namesDiffering.load(); }
std::string getLastRecordingNameDifference()  { return lastNameDifference; }
int getNumTakePlansDiffering()  { return plansDiffering.load(); }
std::string getLastTakePlanDifference()  { return lastDifference; }
int getNumMidiTakesStarted()        { return midiTakesStarted.load(); }
int64_t getNumMidiMessagesKept()    { return midiHistoryKept.load(); }
int getNumTakesRecording()  { return EngineTake::recording.load(); }
int getNumTakesLaidOut()            { return takesLaidOut.load(); }
int getNumMidiTakesLaidOut()        { return midiTakesLaidOut.load(); }

} // namespace elsewhere::engine::Recording
