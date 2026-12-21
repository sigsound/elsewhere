// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Recording.h"
#include "Meters.h"
#include "FileWriting.h"
#include "FileInfo.h"
#include "../RecordedMidi.h"

#include "../MidiRecorder.h"
#include "../Recorder.h"
#include "../TakeLayout.h"
#include "../TakePlan.h"
#include "../RecordingNames.h"
#include "../WavFile.h"
#include "EditSongWriter.h"
#include "InputSettings.h"
#include "LivePlayback.h"
#include "LiveMidiInputNode.h"
#include "EditTransport.h"
#include "../LiveInputs.h"
#include "OwnEngine.h"
#include "Launching.h"
#include "../Launcher.h"
#include "../CountIn.h"
#include "../../Playback.h"

namespace elsewhere::engine::Recording
{
namespace
{
    /** Each track's ClipsMuting, while anything holds it. */
    std::map<std::pair<const te::Edit*, uint64_t>, std::weak_ptr<ClipsMuting>>& clipsMutings()
    {
        static std::map<std::pair<const te::Edit*, uint64_t>, std::weak_ptr<ClipsMuting>> m;
        return m;
    }

    /** A take's count on its track's ClipsMuting: counted while it silences the track's clips,
        and let go when the take goes. */
    struct MutingCount
    {
        std::shared_ptr<ClipsMuting> muting;
        bool counted = false;

        void set (bool mutes) noexcept
        {
            if (muting == nullptr || mutes == counted)
                return;

            muting->takes.fetch_add (mutes ? 1 : -1, std::memory_order_acq_rel);
            counted = mutes;
        }

        ~MutingCount()      { set (false); }
    };

    // Whether recording counts in: the app's setting, in the settings file the engine keeps
    bool countsIn (te::Edit& edit)
    {
        const auto value = edit.engine.getPropertyStorage().getPropertiesFile().getIntValue ("countInMode", 0);
        return countInFromSetting (value) != CountIn::none;
    }

    Recorder& recorder()
    {
        static Recorder r;
        return r;
    }

    std::atomic<int> takesStarted { 0 }, slotTakesStarted { 0 }, slotTakesAlone { 0 };

    /** A take the engine's recording into a clip slot, from an input whose target stays its
        track. Message thread. */
    struct SlotTake
    {
        te::EditItemID slot, track;
        te::InputDevice* device = nullptr;
        te::TimePosition from;     ///< where it began recording in the song
    };

    std::map<te::Edit*, SlotTake>& slotTakes()
    {
        static std::map<te::Edit*, SlotTake> takes;
        return takes;
    }

    /** Whether recording the song should leave this input's track to the slot it's
        recording into: an input recording into a slot doesn't record into its track too. */
    bool leftToSlot (te::Edit& edit, const te::InputDevice& device, te::EditItemID target)
    {
        auto i = slotTakes().find (&edit);
        return i != slotTakes().end() && i->second.device == &device && i->second.track == target;
    }

    std::atomic<int> inputChoices { 0 }, inputChoicesDiffering { 0 };

    /** Whether an input records onto a target (or anywhere, given none) as recording starts:
        the engine's say, from the song (armed there) and the input's settings (making
        recordings). Tracktion's (its destinations' flags and the input's own), worked out
        alongside, is compared. Empty, for Tracktion's say, where the song doesn't have the
        input: a track's input, or one of Tracktion's hosted MIDI inputs. */
    /** Whether an input records onto a target (or anywhere, given none) as recording starts,
        as the song and the input's settings have it; empty where the song doesn't have the
        input (a track's input, or one of Tracktion's hosted MIDI inputs). */
    std::optional<bool> songRecordsFrom (te::Edit& edit, te::InputDevice& device, std::optional<te::EditItemID> target)
    {
        auto* midi = dynamic_cast<te::MidiInputDevice*> (&device);

        if (! isOwn() || device.isTrackDevice() || (midi != nullptr && te::HostedAudioDeviceInterface::isHostedMidiInputDevice (*midi)))
            return std::nullopt;

        EditSongWriter songNow (edit);
        const auto* songInputs = songNow.nodeFor (edit.state.getChildWithName (te::IDs::INPUTDEVICES));
        const auto* input = songInputs == nullptr ? nullptr
                                                  : inputs::find (*songInputs, device.getDeviceID().toStdString(), device.getName().toStdString());

        if (input == nullptr)
            return std::nullopt;

        const auto settings = inputSettingsOf (device);
        return target.has_value() ? inputs::recordsOnto (*input, target->toString().toStdString(), settings, midi != nullptr)
                                  : inputs::recordsAnywhere (*input, settings, midi != nullptr);
    }

    std::optional<bool> recordsAsSongHasIt (te::InputDeviceInstance& in, std::optional<te::EditItemID> target)
    {
        const auto said = songRecordsFrom (in.edit, in.owner, target);

        if (! said.has_value())
            return std::nullopt;

        const bool ours = *said;
        const bool theirs = target.has_value() ? in.isRecordingActive (*target) : in.isRecordingActive();

        inputChoices.fetch_add (1, std::memory_order_relaxed);

        if (ours != theirs)
            inputChoicesDiffering.fetch_add (1, std::memory_order_relaxed);

        return ours;
    }

    std::atomic<int64_t> targetReads { 0 }, targetsDiffering { 0 };
    std::atomic<int> startsPrepared { 0 };
    std::atomic<int64_t> takesStartedAlone { 0 }, takesStoppedAlone { 0 };     // (songs the engine holds, no context)
    std::atomic<bool> enginesStartTakes { true }, enginesStopTakes { true };
    std::atomic<int> stopsByEngine { 0 }, recordingsMade { 0 };

    /** The targets an input records onto as recording starts, each once: the engine's say,
        from the song (where it's armed, if it makes recordings), but those its take goes to a
        slot from; compared with Tracktion's (its input instance's destinations). Tracktion's
        where the song doesn't have the input (a track's input, or one of Tracktion's hosted
        MIDI inputs). */
    std::vector<te::EditItemID> targetsRecordedOnto (te::Edit& edit, te::InputDevice& device, te::InputDeviceInstance* instance)
    {
        std::vector<te::EditItemID> theirs;

        if (instance != nullptr)
            for (auto dest : instance->destinations)
                if (recordsAsSongHasIt (*instance, dest->targetID).value_or (dest->recordEnabled)
                     && ! leftToSlot (edit, device, dest->targetID)
                     && std::find (theirs.begin(), theirs.end(), dest->targetID) == theirs.end())
                    theirs.push_back (dest->targetID);

        auto* midi = dynamic_cast<te::MidiInputDevice*> (&device);

        if (! isOwn() || device.isTrackDevice() || (midi != nullptr && te::HostedAudioDeviceInterface::isHostedMidiInputDevice (*midi)))
            return theirs;

        EditSongWriter songNow (edit);
        const auto* songInputs = songNow.nodeFor (edit.state.getChildWithName (te::IDs::INPUTDEVICES));
        const auto* input = songInputs == nullptr ? nullptr
                                                  : inputs::find (*songInputs, device.getDeviceID().toStdString(), device.getName().toStdString());

        if (input == nullptr)
            return theirs;

        std::vector<te::EditItemID> ours;

        for (auto& id : inputs::targetsRecordedOnto (*input, inputSettingsOf (device), midi != nullptr))
            if (const auto target = te::EditItemID::fromString (juce::String (id)); ! leftToSlot (edit, device, target))
                ours.push_back (target);

        if (instance != nullptr)
        {
            targetReads.fetch_add (1, std::memory_order_relaxed);

            if (ours != theirs)
                targetsDiffering.fetch_add (1, std::memory_order_relaxed);
        }

        return ours;
    }

    std::atomic<int> plansMade { 0 }, plansDiffering { 0 };
    std::string lastDifference;

    takePlan::Range rangeOfTime (te::TimeRange r)  { return { r.getStart().inSeconds(), r.getEnd().inSeconds() }; }

    te::TimeRange timeRangeOf (takePlan::Range r)
    {
        return { te::TimePosition::fromSeconds (r.start), te::TimePosition::fromSeconds (r.end) };
    }

    std::atomic<int64_t> nowReads { 0 }, nowDiffering { 0 };
    std::string lastNowDifference;

    /** The song's transport for its recordings, as the engine keeps it (compared with what
        Tracktion's context, playing on the same transport, says); the context's where the
        engine keeps none. Main thread. */
    LivePlayback::TransportNow transportNow (const te::Edit& edit, const te::EditPlaybackContext* contextOrNull)
    {
        const auto ours = LivePlayback::transportNowOf (const_cast<te::Edit&> (edit));

        // (where the engine holds the song, there's no context: the engine's is all there is)
        if (contextOrNull == nullptr)
            return ours.value_or (LivePlayback::TransportNow {});

        const auto& context = *contextOrNull;
        LivePlayback::TransportNow theirs;
        theirs.playing = context.isPlaying();
        theirs.looping = context.isLooping();
        theirs.loopStart = context.getLoopTimes().getStart().inSeconds();
        theirs.loopEnd = context.getLoopTimes().getEnd().inSeconds();
        theirs.unlooped = context.getUnloopedPosition().inSeconds();
        theirs.latency = context.getLatencySamples();

        if (! ours.has_value())
            return theirs;

        nowReads.fetch_add (1, std::memory_order_relaxed);
        auto near = [] (double a, double b) { return std::abs (a - b) <= 1.0e-9; };

        // (where it is, read from each a moment apart, may be a block on from one to the other
        // while it plays)
        auto& dm = edit.engine.getDeviceManager();
        const double rate = dm.getSampleRate(), block = rate > 0.0 ? dm.getBlockSize() / rate : 0.0;
        auto nearWhere = [&] (double a, double b) { return near (a, b) || (ours->playing && std::abs (a - b) <= block + 1.0e-9); };

        if (ours->playing != theirs.playing || ours->looping != theirs.looping || ! near (ours->loopStart, theirs.loopStart)
             || ! near (ours->loopEnd, theirs.loopEnd) || ! nearWhere (ours->unlooped, theirs.unlooped) || ours->latency != theirs.latency)
        {
            nowDiffering.fetch_add (1, std::memory_order_relaxed);
            auto say = [] (const LivePlayback::TransportNow& n)
            {
                return std::string (n.playing ? "playing" : "stopped") + (n.looping ? " looping " : " ")
                         + std::to_string (n.loopStart) + "-" + std::to_string (n.loopEnd) + " at " + std::to_string (n.unlooped)
                         + " latency " + std::to_string (n.latency);
            };

            lastNowDifference = say (*ours) + " against the context's " + say (theirs);
        }

        return *ours;
    }

    /** Where the song is as recording starts, for the engine's plan. */
    takePlan::Song songFor (te::Edit& edit, const te::EditPlaybackContext* context, double playStart, double recordStart)
    {
        takePlan::Song song;
        song.playStart = playStart;
        song.recordStart = recordStart;
        const auto brace = loopBraceOf (edit);
        song.punching = brace.punching;
        song.loop = { brace.start, brace.end };
        const auto now = transportNow (edit, context);
        song.looping = now.looping;
        song.playLoopStart = now.loopStart;
        song.countIn = countsIn (edit);
        song.songEnd = te::Edit::getMaximumEditEnd().inSeconds();
        return song;
    }

    /** What a recording's asked to keep as it starts: as Tracktion's context works it out, or
        where there's none, the engine's own plan (the same, as hostPlansPunch compares). */
    te::InputDeviceInstance::RecordingParameters recordingParametersFor (te::Edit& edit, const te::EditPlaybackContext* context,
                                                                       te::TimePosition start, te::TimePosition punchIn)
    {
        if (context != nullptr)
            return te::getDefaultRecordingParameters (*context, start, punchIn);

        te::InputDeviceInstance::RecordingParameters params;
        params.punchRange = timeRangeOf (takePlan::punchOf (songFor (edit, nullptr, start.inSeconds(), punchIn.inSeconds())));
        return params;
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

    /** A take in a format other than WAV (AIFF, FLAC), written by the engine's writers (see
        FileWriting.h), and drawn as it comes in. */
    class TakeFile final : public RecordingFile
    {
    public:
        TakeFile (te::Engine& e, std::unique_ptr<AudioWriter> w, te::RecordingThumbnailManager::Thumbnail::Ptr t)
            : engine (e), writer (std::move (w)), thumbnail (std::move (t))
        {
        }

        ~TakeFile() override
        {
            writer->close();
        }

        bool write (const float* const* channels, int numChannels, int numSamples) override
        {
            const bool ok = writer->write (channels, numSamples);

            if (! ok && ! warned)
            {
                // As before: a recording that can't be written stops everything
                warned = true;
                DBG ("Audio recording failed to write to disk!");
                juce::MessageManager::callAsync ([&e = engine] { stopEverySong (e, false); });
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
        std::unique_ptr<AudioWriter> writer;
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
            FileInfo::changed (engine, file);
        }

        bool write (const float* const* channels, int numChannels, int numSamples) override
        {
            const bool ok = wav->write (channels, numChannels, numSamples);

            if (! ok && ! warned)
            {
                // As before: a recording that can't be written stops everything
                warned = true;
                DBG ("Audio recording failed to write to disk!");
                juce::MessageManager::callAsync ([&e = engine] { stopEverySong (e, false); });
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
    /** What a take's file is opened with. */
    struct TakeFileSettings
    {
        double sampleRate = 44100.0;
        int numChannels = 2;
        te::RecordingThumbnailManager::Thumbnail::Ptr thumbnail;
        juce::File file;
        juce::String formatName;
        int bitDepth = 24;
        juce::AudioChannelSet channelSet;
        int64_t timeReference = 0;      ///< the broadcast extension's start, in samples
    };

    std::unique_ptr<RecordingFile> openTakeFile (te::Engine& engine, const TakeFileSettings& s)
    {
        if (s.formatName != juce::WavAudioFormat().getFormatName() || ! (s.bitDepth == 8 || s.bitDepth == 16 || s.bitDepth == 24 || s.bitDepth == 32)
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

        FileInfo::release (engine, s.file);

        if (auto wav = WavFile::create (s.file.getFullPathName().toStdString(), format))
            return std::make_unique<EngineTakeFile> (engine, s.file, std::move (wav), s.thumbnail);

        // Couldn't be opened: as a disk that stops taking what's written does, everything stops
        struct Unwritable final : public RecordingFile
        {
            explicit Unwritable (te::Engine& e) : engine (e) {}

            bool write (const float* const*, int, int) override
            {
                if (! warned)
                {
                    warned = true;
                    juce::MessageManager::callAsync ([&e = engine] { stopEverySong (e, false); });
                }

                return false;
            }

            te::Engine& engine;
            bool warned = false;
        };

        DBG ("Couldn't open the recording's file: " << s.file.getFullPathName());
        return std::make_unique<Unwritable> (engine);
    }

    std::atomic<int64_t> blocksFed { 0 }, blocksFedByEngine { 0 };
    std::atomic<int> stoppedByEngine { 0 };

    /** An audio take the engine records: what it keeps, read from the engine's own reading of
        the input. */
    class EngineTake final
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

        ~EngineTake()
        {
            take->finish();
            --recording;
        }

        /** Whether it's been handed every block up to where it records to. */
        bool isComplete() const
        {
            const bool complete = take->isComplete();

            if (complete)
                stoppedByEngine.fetch_add (1, std::memory_order_relaxed);

            return complete;
        }

        /** A block that came in, starting this far into the song (as if it hadn't looped),
            read from the engine's own reading of the input. Returns whether the target's clips
            should be silent for it. Audio thread. */
        bool addBlock (te::TimePosition blockStart, int numSamples)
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

        te::TimePosition getPunchIn() const                 { return te::TimePosition::fromSeconds (take->getPunchIn()); }
        bool hasHitThreshold() const                        { return take->hasHitThreshold(); }
        void setBlocksEnd (te::TimePosition end)            { take->setBlocksEnd (end.inSeconds()); }
        void stopTaking()                                   { take->stopTaking(); }

        /** Waits until all it kept has been written, and lets go of the file. */
        void finish()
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
    std::atomic<int64_t> midiHeard { 0 }, midiCompared { 0 }, midiDiffering { 0 }, midiTimedByTracktion { 0 }, midiHeardAlone { 0 };   // what the engine's MIDI recordings heard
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

    /** A cut take in another format, written by the engine's writers; closed when it's let go. */
    class FileWriter final : public RecordingFile
    {
    public:
        explicit FileWriter (std::unique_ptr<AudioWriter> w) : writer (std::move (w)) {}
        ~FileWriter() override      { writer->close(); }

        bool write (const float* const* channels, int, int numSamples) override
        {
            return writer->write (channels, numSamples);
        }

        std::unique_ptr<AudioWriter> writer;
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

            FileWriting::Request request;
            request.format = engine.getAudioFileFormatManager().getFormatFromFileName (to);
            request.file = to;
            request.numChannels = (int) r.numChannels;
            request.sampleRate = r.sampleRate;
            request.bitDepth = (int) r.bitsPerSample;
            request.metadata = r.metadataValues;
            juce::String why;
            auto w = FileWriting::open (engine, request, why);
            return w != nullptr ? std::make_unique<FileWriter> (std::move (w)) : nullptr;
        });

        reader.reader.reset();

        if (! ok)
            return false;

        if (cutDown != juce::File())
        {
            FileInfo::release (engine, file);
            const bool moved = cutDown.moveFileTo (file);
            FileInfo::changed (engine, file);

            if (! moved)
                return false;
        }

        return true;
    }

    /** What happened as a take recorded, to say where it goes. */
    struct TakeFacts
    {
        juce::File file;                ///< the recorded file
        te::TimePosition punchIn, stoppedAt;
        int64_t fileSamples = 0;
        double sampleRate = 44100.0;
        bool hitThreshold = true, looping = false, punching = false, replacing = false;
        te::TimeRange loop;
    };

    /** Where a recorded take goes. */
    struct TakePlacing
    {
        enum class Outcome { clip, nothing, neverHitThreshold, neverReachedPunchIn, tooShort, couldntCutTakes };

        Outcome outcome = Outcome::nothing;
        te::ClipPosition clip;
        std::optional<te::TimeRange> clear;     ///< cleared first, if set
        juce::Array<juce::File> takes;          ///< the clip's takes, the recorded file first; just it if there's one
    };

    TakePlacing layOutTake (te::Engine& engine, const TakeFacts& f)
    {
        using Outcome = TakePlacing::Outcome;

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
        TakePlacing out;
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

    std::atomic<int> takesPutIn { 0 }, recordingsTold { 0 };

    /** Those to tell of the recordings an edit's inputs finish, and Tracktion's telling of
        those the engine doesn't put in itself (MIDI's, until the engine records it), passed on. */
    struct FinishedWatchers final : private te::TransportControl::Listener
    {
        explicit FinishedWatchers (te::Edit& e) : edit (e)     { edit.getTransport().addListener (this); }
        ~FinishedWatchers() override                            { edit.getTransport().removeListener (this); }

        void tell (te::EditItemID target, const juce::ReferenceCountedArray<te::Clip>& clips)
        {
            ++recordingsTold;
            const auto copy = watchers;     // (one may stop watching as it's told)

            for (auto& [key, fn] : copy)
                if (watchers.count (key) != 0 && fn)
                    fn (target, clips);
        }

        te::Edit& edit;
        std::map<int, Finished> watchers;

    private:
        void recordingFinished (te::InputDeviceInstance&, te::EditItemID target,
                                const juce::ReferenceCountedArray<te::Clip>& clips) override
        {
            tell (target, clips);
        }
    };

    std::map<te::Edit*, std::unique_ptr<FinishedWatchers>>& finishedWatchers()
    {
        static std::map<te::Edit*, std::unique_ptr<FinishedWatchers>> m;
        return m;
    }

    int nextFinishedKey = 0;

    void tellFinished (te::Edit& edit, te::EditItemID target, const juce::ReferenceCountedArray<te::Clip>& clips)
    {
        auto& m = finishedWatchers();

        if (auto it = m.find (&edit); it != m.end())
            it->second->tell (target, clips);
        else
            ++recordingsTold;
    }

    /** The track a take goes on (a clip slot's track for a slot). */
    te::AudioTrack* trackOf (te::ClipOwner& owner)
    {
        if (auto* slot = dynamic_cast<te::ClipSlot*> (&owner))
            return dynamic_cast<te::AudioTrack*> (&slot->track);

        return dynamic_cast<te::AudioTrack*> (&owner);
    }

    /** Whether any clip on a track, in its arrangement or its clip slots, has the name, case
        aside. */
    bool trackHasClipNamed (te::AudioTrack& track, const juce::String& name)
    {
        for (auto* c : track.getClips())
            if (c->getName().equalsIgnoreCase (name))
                return true;

        for (auto* slot : track.getClipSlotList().getClipSlots())
            if (auto* c = slot->getClip())
                if (c->getName().equalsIgnoreCase (name))
                    return true;

        return false;
    }

    /** Puts a laid-out take in the song, through the engine's own edits, and tells the app. */
    tl::expected<te::Clip::Array, juce::String> putInTake (te::WaveInputDevice& device, te::Edit& edit, te::ClipOwner& owner,
                                                            te::EditItemID target, const juce::File& file,
                                                            const TakePlacing& layout)
    {
        using Outcome = TakePlacing::Outcome;
        const auto inputName = device.getName();

        auto nothingFrom = [&] (const juce::String& why) -> tl::expected<te::Clip::Array, juce::String>
        {
            FileInfo::deleteFile (edit.engine, file);
            tellFinished (edit, target, {});
            return tl::unexpected (why);
        };

        switch (layout.outcome)
        {
            case Outcome::nothing:
                tellFinished (edit, target, {});
                return te::Clip::Array();

            case Outcome::neverHitThreshold:
                return nothingFrom (TRANS ("Nothing was recorded from \"XZZX\": it never got as loud as its trigger level (TRX dB).")
                                      .replace ("XZZX", inputName)
                                      .replace ("TRX", juce::String (inputSettingsOf (device).triggerDb, 1)));

            case Outcome::neverReachedPunchIn:
                return nothingFrom (TRANS ("Nothing was recorded from \"XZZX\": playing stopped before the punch-in.")
                                      .replace ("XZZX", inputName));

            case Outcome::tooShort:
                return nothingFrom (TRANS ("Nothing was kept from \"XZZX\": the recording was too short.")
                                      .replace ("XZZX", inputName));

            case Outcome::couldntCutTakes:
                tellFinished (edit, target, {});
                return tl::unexpected (TRANS ("Couldn't write a file for each time round the loop, so the recording from \"XZZX\" wasn't put in.")
                                         .replace ("XZZX", inputName));

            case Outcome::clip:
                break;
        }

        auto* track = trackOf (owner);
        const auto name = track == nullptr ? juce::String()
                                           : juce::String (recordingNames::clipName (track->getName().toStdString(), [track] (const std::string& n)
                                             {
                                                 return trackHasClipNamed (*track, juce::String (n));
                                             }));

        if (layout.clear)
            edits::deleteRegion (owner, *layout.clear);

        auto clip = edits::insertWaveClip (owner, name, file, layout.clip, false);

        if (clip == nullptr)
        {
            edit.engine.getUIBehaviour().showWarningMessage (TRANS ("Couldn't add the new recording to the song!"));
            tellFinished (edit, target, {});
            return te::Clip::Array();
        }

        // Each take's file says where in the song it starts
        const auto rate = FileInfo::of (edit.engine, file)->sampleRate;
        const auto startSample = (int64_t) te::toSamples (clip->getPosition().getStartOfSource(), rate > 0.0 ? rate : 44100.0);

        for (auto& f : layout.takes)
        {
            WavFile::setTimeReference (f.getFullPathName().toStdString(), startSample);
            FileInfo::changed (edit.engine, f);
        }

        if (layout.takes.size() > 1)
            for (auto& f : layout.takes)
                clip->addTake (f);

        ++takesPutIn;
        te::Clip::Array clips;
        clips.add (clip.get());
        tellFinished (edit, target, clips);
        return clips;
    }

    //==============================================================================
    /** What a recording's file is named after. */
    recordingNames::Facts namingFactsFor (te::Edit& ed, te::Track* track, const juce::String& pattern)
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
        return f;
    }

    /** The engine's file for a recording: the first take's name that's free. */
    juce::File recordingFileFor (const recordingNames::Facts& f, const juce::String& extension)
    {
        ++namesMade;
        return juce::File (recordingNames::firstFree (f, extension.toStdString(),
                                                      [] (const std::string& path) { return juce::File (path).exists(); }));
    }

    class EngineInputRecording;
    class EngineMidiRecording;
}

/** A song's audio takes, as the engine's timing feeds them. */
class TakeFeed
{
public:
    std::shared_mutex lock;     // the recordings: changed on the message thread, read on the audio thread
    std::vector<EngineInputRecording*> recordings;
    std::map<const te::WaveInputDevice*, std::weak_ptr<EngineInputRecording>> byDevice;   // (message thread)
    std::vector<EngineMidiRecording*> midiRecordings;                                          // (message thread)
    std::map<const te::MidiInputDevice*, std::weak_ptr<EngineMidiRecording>> byMidiDevice;
    std::atomic<int> engineTimers { 0 };
    std::atomic<int> takesRecording { 0 };      // the song's takes recording now (the click asks)

    /** The engine's recordings of the inputs the song records from, made by the engine and
        kept by the song (for the context they were made for, let go of as it goes). */
    struct Kept { const te::EditPlaybackContext* context = nullptr; std::shared_ptr<void> recording; };
    std::map<const te::InputDevice*, Kept> kept;                                               // (message thread)

    bool isFedByEngine() const noexcept     { return engineTimers.load (std::memory_order_acquire) > 0; }
};

namespace
{
    /** A take counted as recording for its song while it's kept (and for Tracktion's context
        too, while there is one, for what of Tracktion's still asks it). */
    struct CountedTake
    {
        CountedTake (std::shared_ptr<TakeFeed> f, te::EditPlaybackContext* context)
            : feed (std::move (f))
        {
            if (context != nullptr)
                tracktions.emplace (*context);

            feed->takesRecording.fetch_add (1, std::memory_order_acq_rel);
        }

        ~CountedTake()
        {
            feed->takesRecording.fetch_sub (1, std::memory_order_acq_rel);
        }

        std::shared_ptr<TakeFeed> feed;
        std::optional<tracktion::engine::detail::ScopedActiveRecordingDevice> tracktions;    // (where there's a context)
    };
}

namespace
{
    std::map<const te::Edit*, std::weak_ptr<TakeFeed>>& takeFeeds()
    {
        static std::map<const te::Edit*, std::weak_ptr<TakeFeed>> m;
        return m;
    }

    //==============================================================================
    /** An audio input recorded by the engine: in place of Tracktion's instance keeping its own
        recordings, the engine prepares, starts, keeps, stops and puts in each take itself,
        and answers what's asked of the input about recording. Tracktion's input still hands
        over each block that comes in while playing, with where it is in the song (until the
        engine's own callback takes over, 15d-6). With the engine keeping the song's timing,
        the engine feeds the takes itself as each block starts (TakeFeed), and what Tracktion's
        input hands over is let go. */
    class EngineInputRecording final : public te::WaveInputDevice::HostRecording,
                                       private juce::Timer
    {
    public:
        /** For the song, and Tracktion's context while there is one (none where the engine
            holds the song). */
        EngineInputRecording (te::Edit& e, te::EditPlaybackContext* c, te::WaveInputDevice& d)
            : context (c), edit (e), device (d), feed (takeFeedFor (e))
        {
            const std::unique_lock sl (feed->lock);
            feed->recordings.push_back (this);
        }

        ~EngineInputRecording() override
        {
            stopTimer();
            const std::unique_lock sl (feed->lock);
            feed->recordings.erase (std::remove (feed->recordings.begin(), feed->recordings.end(), this), feed->recordings.end());
        }

        //==============================================================================
        te::InputDeviceInstance::PreparedContext prepareToRecord (te::InputDeviceInstance::RecordingParameters params) override
        {
            if (params.targets.empty())
                params.targets = targetsRecordedOnto (edit, device, instanceNow());

            te::InputDeviceInstance::PreparedContext results;

            for (auto target : params.targets)
                results.emplace_back (prepare (target, params.punchRange));

            return results;
        }

        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>>
            startRecording (std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> contexts) override
        {
            std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> others;
            bool started = false;

            for (auto& c : contexts)
            {
                auto* prepared = dynamic_cast<Prepared*> (c.get());

                if (prepared == nullptr || prepared->take == nullptr)
                {
                    others.push_back (std::move (c));
                    continue;
                }

                const auto target = prepared->take->target;

                {
                    const std::unique_lock sl (lock);
                    takes.push_back (std::move (prepared->take));
                }

                started = true;
                if (auto* in = instanceNow())
                    edit.getTransport().callRecordingAboutToStartListeners (*in, target);
            }

            if (started)
            {
                // The meter's gate closed, so it shows it's waiting for the trigger level
                if (const auto trigger = inputSettingsOf (device).triggerDb; trigger > -50.0f)
                {
                    device.setMeterGateClosed (true);
                    Meters::holdInputMeter (device, trigger);
                }

                if (! isPlayingNow (edit))
                    edit.getTransport().play (false);
            }

            return others;
        }

        //==============================================================================
        /** Recording starting, by the engine: whether this input records (the song's say), and
            if it does its takes got ready, to start once playing has. Returns why it can't, if
            it can't; `any` set if it has takes to start. */
        juce::String prepareTakes (te::TimePosition start, te::TimePosition punchIn, bool& any)
        {
            pending.clear();

            if (! recordsNow())
                return {};

            for (auto& r : prepareToRecord (recordingParametersFor (edit, context, start, punchIn)))
            {
                if (! r)
                {
                    pending.clear();
                    return r.error();
                }

                pending.push_back (std::move (*r));
            }

            any = any || ! pending.empty();
            return {};
        }

        void startTakes()
        {
            if (pending.empty())
                return;

            auto ready = std::move (pending);
            pending.clear();
            [[maybe_unused]] auto left = startRecording (std::move (ready));
            jassert (left.empty());
        }

        void dropTakes()        { pending.clear(); }

        void addBlock (te::TimePosition blockStart, int numSamples) override
        {
            // The engine's timing feeds the takes itself
            if (! feed->isFedByEngine())
                feedBlock (blockStart, numSamples);
        }

        /** A block that's come in, starting this far into the song. Audio thread. */
        void feedBlock (te::TimePosition blockStart, int numSamples)
        {
            const std::shared_lock sl (lock);

            const bool muteWhileRecording = edit.engine.getEngineBehaviour().muteTrackContentsWhilstRecording();
            const bool replacing = inputSettingsOf (device).mergeMode == 1;

            for (auto& t : takes)
            {
                const bool muteNow = t->take->addBlock (blockStart, numSamples);
                t->muteNow.store (muteNow, std::memory_order_relaxed);

                // Silent while it records, if that's asked for, once it has started; or, replacing
                // what's there, between the punch markers
                t->muting.set ((muteWhileRecording && t->take->hasHitThreshold()) || (t->punched && muteNow && replacing));
            }
        }

        //==============================================================================
        void prepareToStopRecording (std::vector<te::EditItemID> targets) override
        {
            const std::shared_lock sl (lock);

            for (auto& t : takes)
                if (targets.empty() || contains (targets, t->target))
                    t->take->stopTaking();
        }

        tl::expected<te::Clip::Array, juce::String> stopRecording (te::InputDeviceInstance::StopRecordingParameters params) override
        {
            std::vector<std::unique_ptr<Take>> stopping;

            {
                const std::unique_lock sl (lock);

                for (auto& t : takes)
                {
                    if (! params.targetsToStop.empty() && ! contains (params.targetsToStop, t->target))
                        continue;

                    // Playing on: it records on until it has what was played up to the stop
                    if (params.letHostTakesFinish && transportNow (edit, context).playing && ! params.discardRecordings)
                    {
                        t->take->setBlocksEnd (params.unloopedTimeToEndRecording + t->adjustAtStart);
                        t->stopParams = params;
                        t->stopParams.letHostTakesFinish = false;
                        t->stopParams.targetsToStop = { t->target };
                        t->finishing = true;
                        continue;
                    }

                    stopping.push_back (std::move (t));
                }

                takes.erase (std::remove (takes.begin(), takes.end(), nullptr), takes.end());
            }

            if (params.letHostTakesFinish && ! isTimerRunning())
                for (auto& t : takes)
                    if (t->finishing)
                        { startTimerHz (10); break; }

            te::Clip::Array clips;
            juce::String error;

            for (auto& t : stopping)
            {
                const auto target = t->target;
                if (auto* in = instanceNow())
                    edit.getTransport().callRecordingAboutToStopListeners (*in, target);
                auto res = apply (std::move (t), params);

                res.map ([&] (auto c) { clips.addArray (std::move (c)); })
                   .map_error ([&] (auto e) { error = e; });
            }

            if (error.isNotEmpty())
                return tl::unexpected (error);

            return clips;
        }

        //==============================================================================
        bool isRecording (te::EditItemID target) override       { return find (target) != nullptr; }

        bool isRecording() override
        {
            const std::shared_lock sl (lock);
            return ! takes.empty();
        }

        bool isRecordingQueuedToStop (te::EditItemID target) override
        {
            auto* t = find (target);
            return t != nullptr && t->finishing;
        }

        juce::File getRecordingFile (te::EditItemID target) const override
        {
            auto* t = find (target);
            return t != nullptr ? t->file : juce::File();
        }

        bool shouldTrackContentsBeMuted (const te::Track& track) override
        {
            auto* t = find (track.itemID);

            if (t == nullptr)
                return false;

            // Silent while it records, if that's asked for, once it has started
            if (edit.engine.getEngineBehaviour().muteTrackContentsWhilstRecording() && t->take->hasHitThreshold())
                return true;

            // Replacing what's there, between the punch markers
            return t->punched && t->muteNow.load (std::memory_order_relaxed)
                    && inputSettingsOf (device).mergeMode == 1;
        }

    private:
        /** A take recording into one of the input's targets. */
        struct Take
        {
            te::EditItemID target;
            juce::File file;
            std::unique_ptr<EngineTake> take;
            te::TimeDuration adjustAtStart;
            bool punched = false, finishing = false;
            std::atomic<bool> muteNow { false };
            MutingCount muting;     // its track's clips silenced while it records over them
            te::InputDeviceInstance::StopRecordingParameters stopParams;
            std::unique_ptr<CountedTake> active;    // counted while it records (the click asks)
        };

        /** A take ready to start. */
        struct Prepared final : public te::InputDeviceInstance::RecordingContext
        {
            Prepared (std::unique_ptr<Take> t) : RecordingContext (t->target), take (std::move (t)) {}
            std::unique_ptr<Take> take;
        };

        te::EditPlaybackContext* context;   // (none where the engine holds the song)
        te::Edit& edit;
        te::WaveInputDevice& device;

        std::shared_ptr<TakeFeed> feed;
        mutable std::shared_mutex lock;     // the takes: changed on the message thread, read on the audio thread
        std::vector<std::unique_ptr<Take>> takes;
        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> pending;   // got ready, to start once playing has

        static bool contains (const std::vector<te::EditItemID>& ids, te::EditItemID id)
        {
            return std::find (ids.begin(), ids.end(), id) != ids.end();
        }

        /** Tracktion's instance of the input, which its listeners are told of (and its say
            compared with), while the context has one. */
        te::InputDeviceInstance* instanceNow() const    { return context != nullptr ? context->getInputFor (&device) : nullptr; }

        /** Whether the input records as recording starts: the song's say (compared with
            Tracktion's, where it has an instance of the input); Tracktion's, where the song
            doesn't have the input. */
        bool recordsNow() const
        {
            auto* instance = instanceNow();
            const auto said = instance != nullptr ? recordsAsSongHasIt (*instance, std::nullopt)
                                                  : songRecordsFrom (edit, device, std::nullopt);
            return said.value_or (instance != nullptr && instance->isRecordingActive());
        }

    public:
        /** Whether it's for this context (a context made again for the song has its own). */
        bool isOf (const te::InputDevice& d) const noexcept             { return &device == &d; }
        bool isFor (const te::EditPlaybackContext* c) const noexcept    { return context == c; }

    private:

        Take* find (te::EditItemID target) const
        {
            const std::shared_lock sl (lock);

            for (auto& t : takes)
                if (t->target == target)
                    return t.get();

            return nullptr;
        }

        /** Gets a take ready: its file named and opened, its plan worked out, and what it keeps
            to be read from the engine's own reading of the input. */
        tl::expected<std::unique_ptr<te::InputDeviceInstance::RecordingContext>, juce::String> prepare (te::EditItemID target,
                                                                                                       te::TimeRange punchAskedFor)
        {
            if (find (target) != nullptr)
                return tl::unexpected (TRANS ("Recording already in progress"));

            auto* format = edit.engine.getAudioFileFormatManager().getNamedFormat (device.getOutputFormat());

            if (format == nullptr)
                return tl::unexpected (TRANS ("Unable to start recording"));

            // Its file
            auto* track = te::findTrackForID (edit, target);

            if (track == nullptr)
                if (auto* slot = te::findClipSlotForID (edit, target))
                    track = &slot->track;

            const auto extension = format->getFileExtensions()[0];
            auto file = track != nullptr ? edit.engine.getEngineBehaviour().getFileForNewAudioRecording (*track, extension) : juce::File();

            if (file == juce::File())
                file = recordingFileFor (namingFactsFor (edit, track, device.getFilenameMask()), extension);

            if (! file.getParentDirectory().createDirectory())
                return tl::unexpected (TRANS ("The folder\nXZZX\ncouldn't be made, so nothing can be recorded into it.")
                                         .replace ("XZZX", file.getParentDirectory().getFullPathName()));

            if (! file.getParentDirectory().hasWriteAccess())
                return tl::unexpected (TRANS ("The folder\nXZZX\ncan't be written to, so nothing can be recorded into it.")
                                         .replace ("XZZX", file.getParentDirectory().getFullPathName()));

            // An input of a track's own takes the track's channels
            if (device.isTrackDevice())
                for (auto t : te::getAudioTracks (edit))
                    if (&t->getWaveInputDevice() == &device)
                        { device.setChannelConfiguration (t->getChannelConfiguration()); break; }

            // Its plan
            const auto settings = inputSettingsOf (device);
            const auto sampleRate = edit.engine.getDeviceManager().getSampleRate();
            const auto numChannels = (int) device.getChannels().getNumChannels();

            takePlan::Input in;
            in.sampleRate = sampleRate;
            in.tracksOwn = device.isTrackDevice();
            in.adjustSeconds = takePlan::adjustSecondsOf (settings.adjustSeconds * 1000.0,
                                                          edit.engine.getDeviceManager().getRecordAdjustmentMs(), in.tracksOwn);
            in.latencySamples = transportNow (edit, context).latency;
            in.triggerDb = settings.triggerDb;

            const auto plan = takePlan::takeOf (songFor (edit, context, 0.0, 0.0), rangeOfTime (punchAskedFor), in);
            ++plansMade;

            // Its waveform drawn as it records
            te::RecordingThumbnailManager::Thumbnail::Ptr thumbnail;

            if (edit.engine.getUIBehaviour().shouldGenerateLiveWaveformsWhenRecording())
                if ((thumbnail = edit.engine.getRecordingThumbnailManager().getThumbnailFor (file)))
                {
                    thumbnail->reset (numChannels, sampleRate);
                    thumbnail->punchInTime = te::TimePosition::fromSeconds (plan.punch.start);
                }

            // Its file opened: the engine's own for WAV, Tracktion's writer for anything else
            TakeFileSettings s;
            s.sampleRate = sampleRate;
            s.numChannels = numChannels;
            s.thumbnail = thumbnail;
            s.file = file;
            s.formatName = format->getFormatName();
            s.bitDepth = device.getBitDepth();
            s.channelSet = device.getChannelSet();
            s.timeReference = (int64_t) te::toSamples (punchAskedFor.getStart(), sampleRate);

            std::unique_ptr<RecordingFile> recording = openTakeFile (edit.engine, s);

            if (recording == nullptr)
            {
                FileWriting::Request request;
                request.format = format;
                request.file = file;
                request.numChannels = numChannels;
                request.sampleRate = sampleRate;
                request.bitDepth = device.getBitDepth();
                request.layout = device.getChannelSet();
                te::AudioFileUtils::addBWAVStartToMetadata (request.metadata, s.timeReference);

                juce::String why;
                auto writer = FileWriting::open (edit.engine, request, why);

                if (writer == nullptr && ! request.layout.isDisabled())
                {
                    request.layout = {};
                    writer = FileWriting::open (edit.engine, request, why);
                }

                if (writer == nullptr)
                    return tl::unexpected (TRANS ("Couldn't record!") + "\n\n"
                                             + TRANS ("Couldn't create the file: XZZX").replace ("XZZX", file.getFullPathName()));

                recording = std::make_unique<TakeFile> (edit.engine, std::move (writer), thumbnail);
            }

            Recorder::TakeSettings ts;
            ts.sampleRate = sampleRate;
            ts.numChannels = numChannels;
            ts.punch = plan.punch;
            ts.mute = plan.mute;
            ts.blocks = plan.blocks;
            ts.adjustSamples = plan.adjustSamples;
            ts.triggerDb = settings.triggerDb;

            ++takesStarted;
            auto t = std::make_unique<Take>();
            t->active = std::make_unique<CountedTake> (feed, context);
            t->target = target;
            t->muting.muting = clipsMutingOf (edit, target.getRawID());
            t->file = file;
            t->adjustAtStart = te::TimeDuration::fromSeconds (plan.adjustSecondsAtStart);
            t->punched = plan.punched;
            t->take = std::make_unique<EngineTake> (recorder().startTake (ts, std::move (recording)), thumbnail);
            t->take->readFrom (liveInputsFor (edit.engine), device, numChannels);

            return std::make_unique<Prepared> (std::move (t));
        }

        /** Takes that record on, playing, until they have all they'll keep: each stopped once it
            has, or once playing stops (when nothing more will come). */
        void timerCallback() override
        {
            std::vector<te::InputDeviceInstance::StopRecordingParameters> done;

            {
                const bool playing = transportNow (edit, context).playing;
                const std::shared_lock sl (lock);

                for (auto& t : takes)
                    if (t->finishing && (t->take->isComplete() || ! playing))
                        done.push_back (t->stopParams);
            }

            for (auto& p : done)
                stopRecording (p);

            bool any = false;

            {
                const std::shared_lock sl (lock);

                for (auto& t : takes)
                    any = any || t->finishing;
            }

            if (! any)
                stopTimer();
        }

        /** What a stopped take leaves: its clip put in the song, or nothing, and the app told. */
        tl::expected<te::Clip::Array, juce::String> apply (std::unique_ptr<Take> t, const te::InputDeviceInstance::StopRecordingParameters& params)
        {
            t->take->stopTaking();
            t->take->finish();

            const auto punchIn = t->take->getPunchIn();
            const bool hitThreshold = t->take->hasHitThreshold();
            const auto target = t->target;
            const auto file = t->file;
            t.reset();

            auto nothing = [&] (bool deleteFile) -> tl::expected<te::Clip::Array, juce::String>
            {
                if (deleteFile)
                    FileInfo::deleteFile (edit.engine, file);

                tellFinished (edit, target, {});
                return te::Clip::Array();
            };

            // Stopped before it got as far as anything to keep
            if (punchIn.inSeconds() >= transportNow (edit, context).unlooped)
                return nothing (true);

            if (! file.existsAsFile() || file.getSize() == 0)
                return nothing (false);

            auto* owner = te::findClipOwnerForID (edit, target);

            if (params.discardRecordings || owner == nullptr)
                return nothing (true);

            FileInfo::changed (edit.engine, file);
            const auto recorded = FileInfo::of (edit.engine, file);

            // A clip slot's never recorded round a loop or between punch markers
            const bool slot = dynamic_cast<te::ClipSlot*> (owner) != nullptr;

            TakeFacts f;
            f.file = file;
            f.punchIn = punchIn;
            f.stoppedAt = params.unloopedTimeToEndRecording;
            f.fileSamples = recorded->lengthInSamples;
            f.sampleRate = recorded->sampleRate;
            f.hitThreshold = hitThreshold;
            f.looping = ! slot && params.isLooping;
            f.punching = ! slot && loopBraceOf (edit).punching;
            f.replacing = inputSettingsOf (device).mergeMode == 1;
            f.loop = { te::TimePosition::fromSeconds (loopBraceOf (edit).start), params.markedRange.getEnd() };

            const auto layout = layOutTake (edit.engine, f);
            return putInTake (device, edit, *owner, target, file, layout);
        }
    };

    /** What happened as a MIDI take recorded, to say where it goes. */
    struct MidiTakeFacts
    {
        te::TimeRange recorded;         ///< from where it started to where it stopped, as if the song hadn't looped
        te::TimeRange loop;             ///< the loop, or the punch markers
        bool looping = false, punching = false, countIn = false;
        enum class Keep { merge, replace, takes } keep = Keep::merge;
    };

    /** A clip a MIDI take becomes, with its messages timed from the clip's start. */
    struct MidiTakeClip
    {
        juce::MidiMessageSequence sequence;
        te::TimeRange position;
        te::MidiInputDevice::MergeMode merge = te::MidiInputDevice::MergeMode::optional;
        bool takeOfLast = false;        ///< another take of the clip before it
    };

    std::optional<std::vector<MidiTakeClip>> layOutMidi (const juce::MidiMessageSequence& sequence,
                                                                              const MidiTakeFacts& f)
    {
        using Keep = MidiTakeFacts::Keep;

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

        std::vector<MidiTakeClip> out;

        for (auto& c : TakeLayout::layOutMidi (std::move (messages), facts))
        {
            MidiTakeClip clip;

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

    //==============================================================================
    /** A MIDI input recorded by the engine: in place of Tracktion's instance keeping its own
        recordings, the engine keeps each take of what's played, lays it out and puts it in,
        tells the app, and answers what's asked of the input about recording. Tracktion's
        input still hands over each message as it comes, timed in the song. */
    /** The engine's recording of an audio input in a song: one for each input, made the first
        time it's asked for and kept while anything holds it. Message thread. */
    std::shared_ptr<EngineMidiRecording> midiRecordingFor (te::Edit&, te::EditPlaybackContext*, te::MidiInputDevice&);

    std::shared_ptr<EngineInputRecording> recordingFor (te::Edit& edit, te::EditPlaybackContext* context, te::WaveInputDevice& device)
    {
        const auto feed = takeFeedFor (edit);

        if (auto existing = feed->byDevice[&device].lock(); existing != nullptr && existing->isFor (context))
            return existing;

        auto made = std::make_shared<EngineInputRecording> (edit, context, device);
        feed->byDevice[&device] = made;
        recordingsMade.fetch_add (1, std::memory_order_relaxed);
        return made;
    }

    /** What Tracktion's instance of an audio input holds to record through the engine: what it
        asks handed to the engine's recording of the input. */
    class ForwardedRecording final : public te::WaveInputDevice::HostRecording
    {
    public:
        explicit ForwardedRecording (std::shared_ptr<EngineInputRecording> r) : recording (std::move (r)) {}

        te::InputDeviceInstance::PreparedContext prepareToRecord (te::InputDeviceInstance::RecordingParameters p) override    { return recording->prepareToRecord (std::move (p)); }
        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>>
            startRecording (std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> c) override           { return recording->startRecording (std::move (c)); }
        void prepareToStopRecording (std::vector<te::EditItemID> t) override                                                  { recording->prepareToStopRecording (std::move (t)); }
        tl::expected<te::Clip::Array, juce::String> stopRecording (te::InputDeviceInstance::StopRecordingParameters p) override { return recording->stopRecording (std::move (p)); }
        bool isRecording (te::EditItemID t) override                    { return recording->isRecording (t); }
        bool isRecording() override                                     { return recording->isRecording(); }
        bool isRecordingQueuedToStop (te::EditItemID t) override        { return recording->isRecordingQueuedToStop (t); }
        bool shouldTrackContentsBeMuted (const te::Track& t) override   { return recording->shouldTrackContentsBeMuted (t); }
        juce::File getRecordingFile (te::EditItemID t) const override   { return recording->getRecordingFile (t); }
        void addBlock (te::TimePosition start, int n) override          { recording->addBlock (start, n); }

    private:
        std::shared_ptr<EngineInputRecording> recording;
    };

    class EngineMidiRecording final : public te::MidiInputDevice::HostMidiRecording
    {
    public:
        EngineMidiRecording (te::Edit& e, te::EditPlaybackContext* c, te::MidiInputDevice& d)
            : context (c), edit (e), device (d), feed (takeFeedFor (e))
        {
            feed->midiRecordings.push_back (this);

            const std::unique_lock sl (hearingLock());
            hearing().push_back (this);
        }

        ~EngineMidiRecording() override
        {
            {
                const std::unique_lock sl (hearingLock());
                auto& h = hearing();
                h.erase (std::remove (h.begin(), h.end(), this), h.end());
            }

            auto& r = feed->midiRecordings;
            r.erase (std::remove (r.begin(), r.end(), this), r.end());
        }

        //==============================================================================
        /** What the engine's recordings hear: each message an input brings in (for one
            song, if it's stamped for one), timed where it falls in the song by the engine's
            transport. Whichever thread the input's messages come on. */
        static void hear (te::MidiInputDevice& device, const juce::MidiMessage& message, te::EditPlaybackContext* onlyFor)
        {
            const std::shared_lock sl (hearingLock());

            for (auto* r : hearing())
                if (&r->device == &device && (onlyFor == nullptr || onlyFor == r->context))
                    r->heard (message);
        }

        /** Whether the engine's recording of an input for a song is recording (onto a target,
            or anywhere); the targets it's recording onto. Whichever thread. */
        static bool recordingNow (const te::Edit& e, const te::MidiInputDevice& d, std::optional<te::EditItemID> target)
        {
            const std::shared_lock sl (hearingLock());

            for (auto* r : hearing())
                if (&r->edit == &e && &r->device == &d && (target.has_value() ? r->find (*target) != nullptr : r->isRecording()))
                    return true;

            return false;
        }

        static std::vector<te::EditItemID> targetsNow (const te::Edit& e, const te::MidiInputDevice& d)
        {
            const std::shared_lock sl (hearingLock());
            std::vector<te::EditItemID> ids;

            for (auto* r : hearing())
                if (&r->edit == &e && &r->device == &d)
                    for (auto id : r->targetsRecording())
                        ids.push_back (id);

            return ids;
        }

        static std::shared_mutex& hearingLock()                  { static std::shared_mutex m; return m; }
        static std::vector<EngineMidiRecording*>& hearing()       { static std::vector<EngineMidiRecording*> v; return v; }

        /** How what's playing the input is told to let go of what it was recording (given by
            Tracktion's instance of the input while it has one). */
        void setDiscard (std::function<void (te::EditItemID)> f)    { discardRecordings = std::move (f); }

        //==============================================================================
        /** Recording starting, by the engine: as the audio inputs' (EngineInputRecording). */
        juce::String prepareTakes (te::TimePosition start, te::TimePosition punchIn, bool& any)
        {
            pending.clear();
            if (! recordsNow())
                return {};

            for (auto& r : prepareToRecord (recordingParametersFor (edit, context, start, punchIn)))
            {
                if (! r)
                {
                    pending.clear();
                    return r.error();
                }

                pending.push_back (std::move (*r));
            }

            any = any || ! pending.empty();
            return {};
        }

        void startTakes()
        {
            if (pending.empty())
                return;

            auto ready = std::move (pending);
            pending.clear();
            [[maybe_unused]] auto left = startRecording (std::move (ready));
            jassert (left.empty());
        }

        void dropTakes()        { pending.clear(); }

        te::InputDeviceInstance::PreparedContext prepareToRecord (te::InputDeviceInstance::RecordingParameters params) override
        {
            if (params.targets.empty())
                params.targets = targetsRecordedOnto (edit, device, instanceNow());

            te::InputDeviceInstance::PreparedContext results;

            for (auto target : params.targets)
            {
                auto t = std::make_unique<Take>();
                t->target = target;
                t->punch = params.punchRange;
                t->active = std::make_unique<CountedTake> (feed, context);
                t->liveNotes = std::make_shared<choc::fifo::SingleReaderSingleWriterFIFO<juce::MidiMessage>>();
                t->muting.muting = clipsMutingOf (edit, target.getRawID());
                t->liveNotes->reset (100);
                ++midiTakesStarted;
                results.emplace_back (std::make_unique<Prepared> (std::move (t)));
            }

            return results;
        }

        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>>
            startRecording (std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> contexts) override
        {
            std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> others;
            bool started = false;

            for (auto& c : contexts)
            {
                auto* prepared = dynamic_cast<Prepared*> (c.get());

                if (prepared == nullptr || prepared->take == nullptr)
                {
                    others.push_back (std::move (c));
                    continue;
                }

                const auto target = prepared->take->target;

                {
                    auto times = context != nullptr ? LivePlayback::songTimesOf (*context) : LivePlayback::songTimesOf (edit);
                    const std::unique_lock sl (lock);
                    prepared->take->muting.set (! device.mergeRecordings);
                    takes.push_back (std::move (prepared->take));
                    songTimes = std::move (times);
                }

                started = true;
                if (auto* in = instanceNow())
                    edit.getTransport().callRecordingAboutToStartListeners (*in, target);
            }

            if (started && ! isPlayingNow (edit))
                edit.getTransport().play (false);

            return others;
        }

        /** What Tracktion's instance of the input would have recorded, as it timed it: only
            compared with what the engine heard just before (the same message, as the input
            handed it to the engine first). */
        void add (const juce::MidiMessage& looped, const juce::MidiMessage& unlooped) override
        {
            midiCompared.fetch_add (1, std::memory_order_relaxed);

            if (! (std::abs (lastLooped.load() - looped.getTimeStamp()) <= 1.0e-9
                    && std::abs (lastUnlooped.load() - unlooped.getTimeStamp()) <= 1.0e-9))
                midiDiffering.fetch_add (1, std::memory_order_relaxed);
        }

        /** A message the input brought in: recorded into each take, timed by the engine. */
        void heard (const juce::MidiMessage& message)
        {
            const std::shared_lock sl (lock);

            if (takes.empty())
                return;

            // (a song Tracktion's graph plays, as the tests compare: timed as Tracktion's context has it)
            const auto when = songTimes ? songTimes (message.getTimeStamp())
                                        : context != nullptr ? std::pair { context->globalStreamTimeToEditTime (message.getTimeStamp()).inSeconds(),
                                                                           context->globalStreamTimeToEditTimeUnlooped (message.getTimeStamp()).inSeconds() }
                                                             : std::pair { 0.0, 0.0 };

            if (! songTimes)
                midiTimedByTracktion.fetch_add (1, std::memory_order_relaxed);

            lastLooped.store (when.first);
            lastUnlooped.store (when.second);
            midiHeard.fetch_add (1, std::memory_order_relaxed);

            // (with no context, there's no instance of Tracktion's to time it as well)
            if (context == nullptr)
                midiHeardAlone.fetch_add (1, std::memory_order_relaxed);

            const juce::MidiMessage looped (message, when.first), unlooped (message, when.second);

            for (auto& t : takes)
            {
                t->liveNotes->push (looped);
                t->take.add (toEngine (unlooped));
            }
        }

        tl::expected<te::Clip::Array, juce::String> stopRecording (te::InputDeviceInstance::StopRecordingParameters params) override
        {
            std::vector<std::unique_ptr<Take>> stopping;

            {
                const std::unique_lock sl (lock);

                for (auto& t : takes)
                    if (params.targetsToStop.empty() || std::find (params.targetsToStop.begin(), params.targetsToStop.end(), t->target)
                                                         != params.targetsToStop.end())
                        stopping.push_back (std::move (t));

                takes.erase (std::remove (takes.begin(), takes.end(), nullptr), takes.end());
            }

            te::Clip::Array clips;

            for (auto& t : stopping)
            {
                if (auto* in = instanceNow())
                    edit.getTransport().callRecordingAboutToStopListeners (*in, t->target);
                clips.addArray (apply (std::move (t), params));
            }

            return clips;
        }

        bool isRecording (te::EditItemID target) override       { return find (target) != nullptr; }

        bool isRecording() override
        {
            const std::shared_lock sl (lock);
            return ! takes.empty();
        }

        bool isRecordingQueuedToStop (te::EditItemID) override  { return false; }

        bool shouldTrackContentsBeMuted (const te::Track& track) override
        {
            return find (track.itemID) != nullptr && ! device.mergeRecordings;
        }

        std::shared_ptr<choc::fifo::SingleReaderSingleWriterFIFO<juce::MidiMessage>> getRecordingNotes (te::EditItemID target) const override
        {
            auto* t = find (target);
            return t != nullptr ? t->liveNotes : nullptr;
        }

        te::TimePosition getPunchInTime (te::EditItemID target) override
        {
            auto* t = find (target);
            return t != nullptr ? t->punch.getStart() : edit.getTransport().getTimeWhenStarted();
        }

    private:
        struct Take
        {
            te::EditItemID target;
            te::TimeRange punch;
            MidiTake take;
            std::shared_ptr<choc::fifo::SingleReaderSingleWriterFIFO<juce::MidiMessage>> liveNotes;    // what's played, drawn as it records
            std::unique_ptr<CountedTake> active;
            MutingCount muting;     // its track's clips silenced while it records, unless it merges
        };

        struct Prepared final : public te::InputDeviceInstance::RecordingContext
        {
            Prepared (std::unique_ptr<Take> t) : RecordingContext (t->target), take (std::move (t)) {}
            std::unique_ptr<Take> take;
        };

        te::EditPlaybackContext* context;   // (none where the engine holds the song)
        te::Edit& edit;
        te::MidiInputDevice& device;
        std::shared_ptr<TakeFeed> feed;
        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> pending;   // got ready, to start once playing has
        LivePlayback::SongTimes songTimes;      // where what's heard falls in the song (set as takes start, under the lock)
        std::atomic<double> lastLooped { std::numeric_limits<double>::quiet_NaN() },
                            lastUnlooped { std::numeric_limits<double>::quiet_NaN() };   // what was last heard, to compare

        te::InputDeviceInstance* instanceNow() const    { return context != nullptr ? context->getInputFor (&device) : nullptr; }

        /** Whether the input records as recording starts: the song's say (compared with
            Tracktion's, where it has an instance of the input); Tracktion's, where the song
            doesn't have the input. */
        bool recordsNow() const
        {
            auto* instance = instanceNow();
            const auto said = instance != nullptr ? recordsAsSongHasIt (*instance, std::nullopt)
                                                  : songRecordsFrom (edit, device, std::nullopt);
            return said.value_or (instance != nullptr && instance->isRecordingActive());
        }

    public:
        /** Whether it's for this context (a context made again for the song has its own). */
        bool isFor (const te::EditPlaybackContext* c) const noexcept    { return context == c; }

    private:
        std::function<void (te::EditItemID)> discardRecordings;

        mutable std::shared_mutex lock;     // the takes: changed on the message thread, read as messages come
        std::vector<std::unique_ptr<Take>> takes;

        Take* find (te::EditItemID target) const
        {
            const std::shared_lock sl (lock);

            for (auto& t : takes)
                if (t->target == target)
                    return t.get();

            return nullptr;
        }

        std::vector<te::EditItemID> targetsRecording() const
        {
            const std::shared_lock sl (lock);
            std::vector<te::EditItemID> ids;

            for (auto& t : takes)
                ids.push_back (t->target);

            return ids;
        }

        /** Gives each message the channel the input records on, or else the first channel
            played; returns which. */
        static bool playedWithExpression (const juce::MidiMessageSequence& sequence)
        {
            std::vector<song::RecordedEvent> events;

            for (int i = 0; i < sequence.getNumEvents(); ++i)
            {
                auto& m = sequence.getEventPointer (i)->message;
                song::RecordedEvent e;
                e.time = m.getTimeStamp();
                e.bytes.assign (m.getRawData(), m.getRawData() + m.getRawDataSize());

                if (m.isNoteOn())
                    e.releaseTime = sequence.getTimeOfMatchingKeyUp (i);

                events.push_back (std::move (e));
            }

            return song::playedWithExpression (events);
        }

        static te::MidiChannel applyChannel (juce::MidiMessageSequence& sequence, te::MidiChannel channel)
        {
            if (! channel.isValid())
            {
                for (int i = 0; i < sequence.getNumEvents(); ++i)
                {
                    auto c = te::MidiChannel::fromChannelOrZero (sequence.getEventPointer (i)->message.getChannel());

                    if (c.isValid())
                    {
                        channel = c;
                        break;
                    }
                }
            }

            if (channel.isValid())
                for (int i = sequence.getNumEvents(); --i >= 0;)
                    sequence.getEventPointer (i)->message.setChannel (channel.getChannelNumber());

            return channel;
        }

        /** What a stopped take leaves: its clips put in the song, or none, and the app told. */
        te::Clip::Array apply (std::unique_ptr<Take> t, const te::InputDeviceInstance::StopRecordingParameters& params)
        {
            const auto target = t->target;
            const auto punch = t->punch;
            juce::MidiMessageSequence recorded;

            for (auto& m : fromEngine (t->take.take()))
                recorded.addEvent (m);

            t.reset();

            auto nothing = [&]
            {
                tellFinished (edit, target, {});
                return te::Clip::Array();
            };

            if (params.discardRecordings)
            {
                if (discardRecordings)
                    discardRecordings (target);

                discardLiveMidi (edit, device, target);

                return nothing();
            }

            if (recorded.getNumEvents() == 0)
                return nothing();

            auto* track = te::findAudioTrackForID (edit, target);
            auto* slot = track != nullptr ? nullptr : te::findClipSlotForID (edit, target);

            if (track == nullptr && slot == nullptr)
                return nothing();

            auto* owner = track != nullptr ? static_cast<te::ClipOwner*> (track) : static_cast<te::ClipOwner*> (slot);

            // A clip slot's never recorded round a loop or between punch markers
            recorded.updateMatchedPairs();
            // Played with expression of each note's own (MPE), on no channel of the input's own:
            // kept on the channels it was played on, for the clip to keep each note's
            const auto channel = ! device.getChannelToUse().isValid() && playedWithExpression (recorded)
                                    ? te::MidiChannel (1)
                                    : applyChannel (recorded, device.getChannelToUse());

            // Moved by the input's own adjustment, less what the graph delays
            auto adjustMs = inputSettingsOf (device).adjustSeconds * 1000.0;

            if (context == nullptr || context->getNodePlayHead() != nullptr)
                adjustMs -= 1000.0 * tracktion::graph::sampleToTime (transportNow (edit, context).latency, edit.engine.getDeviceManager().getSampleRate());

            if (adjustMs != 0.0)
                recorded.addTimeToMessages (adjustMs * 0.001);

            const bool createTakes = device.recordingEnabled && ! (device.mergeRecordings || device.replaceExistingClips);

            MidiTakeFacts f;
            f.recorded = { punch.getStart(), params.unloopedTimeToEndRecording };
            f.loop = params.markedRange;
            f.looping = slot == nullptr && params.isLooping;
            f.punching = slot == nullptr && loopBraceOf (edit).punching;
            f.countIn = countsIn (edit);
            f.keep = createTakes ? MidiTakeFacts::Keep::takes
                                 : (device.replaceExistingClips ? MidiTakeFacts::Keep::replace
                                                                : MidiTakeFacts::Keep::merge);

            te::Clip::Array clips;
            te::Clip* takeClip = nullptr;

            if (auto laidOut = layOutMidi (recorded, f))
            {
                for (auto& c : *laidOut)
                {
                    if (auto* clip = device.addMidiAsTransaction (edit, owner->getClipOwnerID(), c.takeOfLast ? takeClip : nullptr,
                                                                  std::move (c.sequence), c.position, c.merge, channel))
                    {
                        takeClip = clip;
                        clips.add (clip);
                    }
                }
            }

            if (discardRecordings)
                discardRecordings (target);

            discardLiveMidi (edit, device, target);

            tellFinished (edit, target, clips);
            return clips;
        }
    };

    /** The engine's recording of a MIDI input in a song: one for each input, as the audio
        inputs' (recordingFor). Message thread. */
    std::shared_ptr<EngineMidiRecording> midiRecordingFor (te::Edit& edit, te::EditPlaybackContext* context, te::MidiInputDevice& device)
    {
        const auto feed = takeFeedFor (edit);

        if (auto existing = feed->byMidiDevice[&device].lock(); existing != nullptr && existing->isFor (context))
            return existing;

        auto made = std::make_shared<EngineMidiRecording> (edit, context, device);
        feed->byMidiDevice[&device] = made;
        return made;
    }

    /** What Tracktion's instance of a MIDI input holds to record through the engine: what it
        asks (and the messages it's played) handed to the engine's recording of the input,
        which it tells how to let go of what's playing the input while it's there. */
    class ForwardedMidiRecording final : public te::MidiInputDevice::HostMidiRecording
    {
    public:
        ForwardedMidiRecording (std::shared_ptr<EngineMidiRecording> r, std::function<void (te::EditItemID)> discard)
            : recording (std::move (r))
        {
            recording->setDiscard (std::move (discard));
        }

        ~ForwardedMidiRecording() override      { recording->setDiscard ({}); }

        te::InputDeviceInstance::PreparedContext prepareToRecord (te::InputDeviceInstance::RecordingParameters p) override    { return recording->prepareToRecord (std::move (p)); }
        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>>
            startRecording (std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> c) override           { return recording->startRecording (std::move (c)); }
        tl::expected<te::Clip::Array, juce::String> stopRecording (te::InputDeviceInstance::StopRecordingParameters p) override { return recording->stopRecording (std::move (p)); }
        bool isRecording (te::EditItemID t) override                    { return recording->isRecording (t); }
        bool isRecording() override                                     { return recording->isRecording(); }
        bool isRecordingQueuedToStop (te::EditItemID t) override        { return recording->isRecordingQueuedToStop (t); }
        bool shouldTrackContentsBeMuted (const te::Track& t) override   { return recording->shouldTrackContentsBeMuted (t); }
        std::shared_ptr<choc::fifo::SingleReaderSingleWriterFIFO<juce::MidiMessage>> getRecordingNotes (te::EditItemID t) const override { return recording->getRecordingNotes (t); }
        te::TimePosition getPunchInTime (te::EditItemID t) override     { return recording->getPunchInTime (t); }
        void add (const juce::MidiMessage& looped, const juce::MidiMessage& unlooped) override  { recording->add (looped, unlooped); }

    private:
        std::shared_ptr<EngineMidiRecording> recording;
    };
}

//==============================================================================
std::shared_ptr<ClipsMuting> clipsMutingOf (te::Edit& edit, uint64_t track)
{
    static std::mutex mutex;
    const std::scoped_lock sl (mutex);
    auto& m = clipsMutings();

    for (auto it = m.begin(); it != m.end();)
        it = it->second.expired() ? m.erase (it) : std::next (it);

    if (auto existing = m[{ &edit, track }].lock())
        return existing;

    auto made = std::make_shared<ClipsMuting>();
    m[{ &edit, track }] = made;
    return made;
}

std::pair<int64_t, int64_t> getTargetReads() noexcept     { return { targetReads.load(), targetsDiffering.load() }; }

te::InputDeviceInstance* inputOnTrack (te::AudioTrack& t)
{
    for (auto instance : t.edit.getAllInputDevices())
        if (te::isOnTargetTrack (*instance, t, 0))
            return instance;

    return nullptr;
}

namespace
{
    /** The engine's own recording of an input for a song with no context (an audio input's or
        a MIDI input's), kept while the song's held, with what's asked of either. */
    template <typename Fn>
    auto withRecordingAlone (te::Edit& edit, te::InputDevice& device, Fn&& fn)
    {
        const auto feed = takeFeedFor (edit);

        if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&device))
        {
            auto r = recordingFor (edit, nullptr, *wave);
            feed->kept[wave] = { nullptr, r };
            return fn (*r);
        }

        auto r = midiRecordingFor (edit, nullptr, *dynamic_cast<te::MidiInputDevice*> (&device));
        feed->kept[&device] = { nullptr, r };
        return fn (*r);
    }

    template <typename Fail>
    bool recordIntoSlotAlone (te::AudioTrack& track, te::ClipSlot& slot, Fail&& fail)
    {
        auto& edit = track.edit;
        te::InputDevice* device = nullptr;

        for (auto& in : edits::inputsGoingTo (edit, track.itemID))
            if (device == nullptr)
                device = in.device;

        if (device == nullptr)
            return fail ("the track has no input");

        if (device->isTrackDevice() || (dynamic_cast<te::WaveInputDevice*> (device) == nullptr && dynamic_cast<te::MidiInputDevice*> (device) == nullptr))
            return fail ("the input isn't recorded by the engine");

        slotTakes()[&edit] = { slot.itemID, track.itemID, device };

        // The song recording, started from the top of the bar if it's stopped (as below)
        Playback p (edit);

        if (! p.isPlaying())
        {
            auto& ts = edit.tempoSequence;
            const auto bb = ts.toBarsAndBeats (te::TimePosition::fromSeconds (p.getPosition()));
            p.setPosition (ts.toTime (te::tempo::BarsAndBeats { .bars = bb.bars }).inSeconds());
            p.waitForSyncPointChange();
        }

        if (! p.isRecording())
            p.record();

        te::InputDeviceInstance::RecordingParameters params;
        params.targets = { slot.itemID };
        params.punchRange = { te::TimePosition::fromSeconds (p.isRecording() ? p.getRecordStartTime() : p.getPosition()), te::Edit::getMaximumEditEnd() };
        slotTakes()[&edit].from = params.punchRange.getStart();

        const auto started = withRecordingAlone (edit, *device, [&] (auto& recording)
        {
            std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> ready;
            juce::String why;

            for (auto& r : recording.prepareToRecord (params))
            {
                if (r)
                    ready.push_back (std::move (*r));
                else
                    why = r.error();
            }

            if (ready.empty())
                return why.isNotEmpty() ? why : juce::String ("the take couldn't start");

            [[maybe_unused]] auto left = recording.startRecording (std::move (ready));
            return juce::String();
        });

        if (started.isNotEmpty())
        {
            slotTakes().erase (&edit);
            return fail (started);
        }

        ++slotTakesStarted;
        slotTakesAlone.fetch_add (1, std::memory_order_relaxed);
        return true;
    }
}

int getNumSlotTakesAlone()      { return slotTakesAlone.load(); }

bool recordIntoSlot (te::AudioTrack& track, te::ClipSlot& slot, juce::String* whyNot)
{
    auto& edit = track.edit;
    auto fail = [whyNot] (const juce::String& why)
    {
        if (whyNot != nullptr)
            *whyNot = why;

        return false;
    };

    if (! isOwn())
        return fail ("the engine's switched off");

    if (slotTakes().count (&edit) > 0)
        return fail ("a slot's already recording");

    // Where the engine holds the song (no context, so no instances of Tracktion's): the input
    // going to the track, as the song has it, recorded by the engine's own recording of it
    if (edit.getCurrentPlaybackContext() == nullptr)
        return recordIntoSlotAlone (track, slot, fail);

    auto* input = inputOnTrack (track);

    if (input == nullptr)
        return fail ("the track has no input");

    if (! input->recordsThroughHost())
        return fail ("the input isn't recorded by the engine");

    slotTakes()[&edit] = { slot.itemID, track.itemID, &input->owner };

    // The song recording (Session launches and automation are written into the Arrangement
    // as they're played), started from the top of the bar if it's stopped
    Playback p (edit);

    if (! p.isPlaying())
    {
        auto& ts = edit.tempoSequence;
        const auto bb = ts.toBarsAndBeats (te::TimePosition::fromSeconds (p.getPosition()));
        p.setPosition (ts.toTime (te::tempo::BarsAndBeats { .bars = bb.bars }).inSeconds());
        p.waitForSyncPointChange();
    }

    if (! p.isRecording())
        p.record();

    // The take into the slot, from where recording begins
    te::InputDeviceInstance::RecordingParameters params;
    params.targets = { slot.itemID };
    params.punchRange = { te::TimePosition::fromSeconds (p.isRecording() ? p.getRecordStartTime() : p.getPosition()), te::Edit::getMaximumEditEnd() };
    slotTakes()[&edit].from = params.punchRange.getStart();

    std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> ready;
    juce::String why;

    for (auto& r : input->prepareToRecord (params))
    {
        if (r)
            ready.push_back (std::move (*r));
        else
            why = r.error();
    }

    if (ready.empty())
    {
        slotTakes().erase (&edit);
        return fail (why.isNotEmpty() ? why : juce::String ("the take couldn't start"));
    }

    [[maybe_unused]] auto left = input->startRecording (std::move (ready));
    ++slotTakesStarted;
    return true;
}

std::optional<te::EditItemID> slotRecordingOf (te::Edit& edit)
{
    auto i = slotTakes().find (&edit);
    return i != slotTakes().end() ? std::optional (i->second.slot) : std::nullopt;
}

void stopSlotRecording (te::Edit& edit)
{
    auto i = slotTakes().find (&edit);

    if (i == slotTakes().end())
        return;

    const auto rec = i->second;
    slotTakes().erase (i);

    // The take stopped where the song is, and put in the slot (by the engine's recording of
    // the input, where it holds the song with no context)
    if (edit.getCurrentPlaybackContext() == nullptr && rec.device != nullptr)
    {
        te::InputDeviceInstance::StopRecordingParameters params;
        params.targetsToStop = { rec.slot };
        params.unloopedTimeToEndRecording = te::TimePosition::fromSeconds (transportNow (edit, nullptr).unlooped);
        params.markedRange = { te::TimePosition::fromSeconds (loopBraceOf (edit).start), te::TimePosition::fromSeconds (loopBraceOf (edit).end) };

        withRecordingAlone (edit, *rec.device, [&] (auto& recording)
        {
            // (as the slot's take is stopped through Tracktion's instance: stopped straight away)
            if (recording.isRecording (rec.slot))
                [[maybe_unused]] auto clips = recording.stopRecording (params);

            return 0;
        });
    }
    else if (auto* epc = edit.getCurrentPlaybackContext())
    {
        for (auto* in : edit.getAllInputDevices())
        {
            if (&in->owner != rec.device || ! in->isRecording (rec.slot))
                continue;

            te::InputDeviceInstance::StopRecordingParameters params;
            params.targetsToStop = { rec.slot };
            params.unloopedTimeToEndRecording = epc->getUnloopedPosition();
            params.markedRange = { te::TimePosition::fromSeconds (loopBraceOf (edit).start), te::TimePosition::fromSeconds (loopBraceOf (edit).end) };
            [[maybe_unused]] auto clips = in->stopRecording (params);
        }
    }

    Playback (edit).stopRecording();

    // It loops in whole bars, from where it starts, and plays at once
    auto* slot = te::findClipSlotForID (edit, rec.slot);

    if (auto* clip = slot != nullptr ? slot->getClip() : nullptr)
    {
        auto& ts = edit.tempoSequence;
        const auto& sig = ts.getTimeSigAt (rec.from);
        const auto beatsPerBar = sig.numerator.get() * 4.0 / sig.denominator.get();
        const auto recordedBeats = clip->getLengthInBeats().inBeats();
        const auto loop = Launcher::slotLoopBeats (recordedBeats, beatsPerBar);

        // An audio take's file is so many beats at the tempo it was recorded at, so it loops
        // in beats and follows the tempo
        if (auto* audio = dynamic_cast<te::AudioClipBase*> (clip))
            edits::setRecordedBeats (*audio, recordedBeats, ts.getBpmAt (rec.from));

        edits::setLoopRangeBeats (*clip, { te::BeatPosition(), te::BeatDuration::fromBeats (loop) });
        Launching::launch (*clip);
    }
}

int getNumSlotTakesStarted()        { return slotTakesStarted.load(); }

namespace
{
    std::atomic<int> recordingsKept { 0 };
    std::atomic<bool> instancesLeftOut { false };

    /** The engine's recording of each input the song records from, made by the engine (or
        the one it has) and kept by the song: Tracktion's instances of the inputs aren't
        needed for them. Message thread, as recording starts. */
    void keepRecordingsFor (te::Edit& edit, te::EditPlaybackContext* context)
    {
        auto& dm = edit.engine.getDeviceManager();
        const auto feed = takeFeedFor (edit);
        auto records = [&edit] (te::InputDevice& d) { return d.isEnabled() && songRecordsFrom (edit, d, std::nullopt).value_or (false); };

        // (an edit in a project is left to Tracktion)
        if (te::getProjectForEdit (edit) == nullptr)
            for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
                if (auto* wi = dm.getWaveInDevice (i); wi != nullptr && records (*wi))
                {
                    feed->kept[wi] = { context, recordingFor (edit, context, *wi) };
                    recordingsKept.fetch_add (1, std::memory_order_relaxed);
                }

        for (int i = 0; i < dm.getNumMidiInDevices(); ++i)
            if (auto mi = dm.getMidiInDevice (i); mi != nullptr && records (*mi))
            {
                feed->kept[mi.get()] = { context, midiRecordingFor (edit, context, *mi) };
                recordingsKept.fetch_add (1, std::memory_order_relaxed);
            }
    }

    //==============================================================================
    /** The engine's takes got ready, as recording starts: the recordings of each input the
        song records from kept (made for the edit, and the context where there is one), then
        each's takes got ready (its audio inputs, latest first, then its MIDI inputs, as
        Tracktion's context goes through them). Any error leaves none ready. Message thread. */
    te::EditPlaybackContext::HostTakes prepareTakes (te::Edit& edit, te::EditPlaybackContext* context, te::TimePosition start, te::TimePosition punchIn)
    {
        keepRecordingsFor (edit, context);

        const auto feed = takeFeedFor (edit);
        te::EditPlaybackContext::HostTakes result;
        std::vector<EngineInputRecording*> recordings;

        {
            const std::shared_lock sl (feed->lock);
            recordings.assign (feed->recordings.rbegin(), feed->recordings.rend());
        }

        std::vector<EngineMidiRecording*> midi (feed->midiRecordings.rbegin(), feed->midiRecordings.rend());

        auto dropAll = [&]
        {
            for (auto* r : recordings)  r->dropTakes();
            for (auto* r : midi)        r->dropTakes();
        };

        for (auto* r : recordings)
        {
            result.error = r->prepareTakes (start, punchIn, result.any);

            if (result.error.isNotEmpty())
                break;
        }

        for (auto* r : midi)
        {
            if (result.error.isNotEmpty())
                break;

            result.error = r->prepareTakes (start, punchIn, result.any);
        }

        if (result.error.isNotEmpty())
            dropAll();

        startsPrepared.fetch_add (1, std::memory_order_relaxed);
        return result;
    }

    /** The takes got ready, started (in the same order). Message thread. */
    void startTakes (te::Edit& edit)
    {
        const auto feed = takeFeedFor (edit);
        std::vector<EngineInputRecording*> recordings;

        {
            const std::shared_lock sl (feed->lock);
            recordings.assign (feed->recordings.rbegin(), feed->recordings.rend());
        }

        for (auto* r : recordings)
            r->startTakes();

        for (auto* r : std::vector<EngineMidiRecording*> (feed->midiRecordings.rbegin(), feed->midiRecordings.rend()))
            r->startTakes();
    }

    /** The takes got ready to stop, all before any's stopped (but those that may finish
        themselves). Message thread. */
    void prepareToStopTakes (te::Edit& edit, const te::InputDeviceInstance::StopRecordingParameters& params)
    {
        if (params.letHostTakesFinish)
            return;

        const auto feed = takeFeedFor (edit);
        std::vector<EngineInputRecording*> recordings;

        {
            const std::shared_lock sl (feed->lock);
            recordings = feed->recordings;
        }

        for (auto* r : recordings)
            r->prepareToStopRecording (params.targetsToStop);
    }

    /** The takes stopped (its audio inputs, then its MIDI inputs), handing back what they
        made, or the error. Message thread. */
    tl::expected<te::Clip::Array, juce::String> stopTakes (te::Edit& edit, const te::InputDeviceInstance::StopRecordingParameters& params)
    {
        const auto feed = takeFeedFor (edit);
        std::vector<EngineInputRecording*> recordings;

        {
            const std::shared_lock sl (feed->lock);
            recordings = feed->recordings;
        }

        te::Clip::Array clips;
        juce::String error;

        for (auto* r : recordings)
            r->stopRecording (params)
                .map ([&] (auto c) { clips.addArray (std::move (c)); })
                .map_error ([&] (auto e) { error = e; });

        for (auto* r : std::vector<EngineMidiRecording*> (feed->midiRecordings))
            r->stopRecording (params)
                .map ([&] (auto c) { clips.addArray (std::move (c)); })
                .map_error ([&] (auto e) { error = e; });

        stopsByEngine.fetch_add (1, std::memory_order_relaxed);

        if (error.isNotEmpty())
            return tl::unexpected (error);

        return clips;
    }

    /** What Tracktion's instance of an input holds where it's left out of recording (for
        tests: the engine records with its own recordings alone): nothing. */
    class LeftOutRecording final : public te::WaveInputDevice::HostRecording
    {
    public:
        te::InputDeviceInstance::PreparedContext prepareToRecord (te::InputDeviceInstance::RecordingParameters) override    { return {}; }
        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>>
            startRecording (std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> c) override           { return c; }
        void prepareToStopRecording (std::vector<te::EditItemID>) override                                                    {}
        tl::expected<te::Clip::Array, juce::String> stopRecording (te::InputDeviceInstance::StopRecordingParameters) override { return te::Clip::Array(); }
        bool isRecording (te::EditItemID) override                      { return false; }
        bool isRecording() override                                     { return false; }
        bool isRecordingQueuedToStop (te::EditItemID) override          { return false; }
        bool shouldTrackContentsBeMuted (const te::Track&) override     { return false; }
        juce::File getRecordingFile (te::EditItemID) const override     { return {}; }
        void addBlock (te::TimePosition, int) override                  {}
    };

    class LeftOutMidiRecording final : public te::MidiInputDevice::HostMidiRecording
    {
    public:
        te::InputDeviceInstance::PreparedContext prepareToRecord (te::InputDeviceInstance::RecordingParameters) override    { return {}; }
        std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>>
            startRecording (std::vector<std::unique_ptr<te::InputDeviceInstance::RecordingContext>> c) override           { return c; }
        tl::expected<te::Clip::Array, juce::String> stopRecording (te::InputDeviceInstance::StopRecordingParameters) override { return te::Clip::Array(); }
        bool isRecording (te::EditItemID) override                      { return false; }
        bool isRecording() override                                     { return false; }
        bool isRecordingQueuedToStop (te::EditItemID) override          { return false; }
        bool shouldTrackContentsBeMuted (const te::Track&) override     { return false; }
        std::shared_ptr<choc::fifo::SingleReaderSingleWriterFIFO<juce::MidiMessage>> getRecordingNotes (te::EditItemID) const override { return {}; }
        te::TimePosition getPunchInTime (te::EditItemID) override       { return {}; }
        void add (const juce::MidiMessage&, const juce::MidiMessage&) override {}
    };
}

juce::Result startTakesAlone (te::Edit& edit, te::TimePosition start, te::TimePosition punchIn)
{
    const auto prepared = prepareTakes (edit, nullptr, start, punchIn);

    if (prepared.error.isNotEmpty())
        return juce::Result::fail (prepared.error);

    if (! prepared.any)
        return juce::Result::fail (TRANS("Failed to start recording: No input devices"));

    startTakes (edit);
    takesStartedAlone.fetch_add (1, std::memory_order_relaxed);
    return juce::Result::ok();
}

juce::String stopTakesAlone (te::Edit& edit, te::TimePosition unloopedEnd, bool discard, bool letTakesFinish)
{
    // (stopping recording stops playing too: whichever comes second finds none recording)
    if (takeFeedFor (edit)->takesRecording.load (std::memory_order_acquire) == 0)
        return {};

    auto& transport = edit.getTransport();
    te::InputDeviceInstance::StopRecordingParameters params;
    params.unloopedTimeToEndRecording = unloopedEnd;
    params.isLooping = transport.looping;
    params.markedRange = transport.getLoopRange();
    params.discardRecordings = discard;
    params.letHostTakesFinish = letTakesFinish;

    prepareToStopTakes (edit, params);
    juce::String error;
    stopTakes (edit, params).map_error ([&] (auto e) { error = e; });
    takesStoppedAlone.fetch_add (1, std::memory_order_relaxed);
    return error;
}

bool recordsAnyInput (te::Edit& edit)
{
    auto& dm = edit.engine.getDeviceManager();
    auto records = [&edit] (te::InputDevice& d) { return d.isEnabled() && songRecordsFrom (edit, d, std::nullopt).value_or (false); };

    for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
        if (auto* wi = dm.getWaveInDevice (i); wi != nullptr && records (*wi))
            return true;

    for (int i = 0; i < dm.getNumMidiInDevices(); ++i)
        if (auto mi = dm.getMidiInDevice (i); mi != nullptr && records (*mi))
            return true;

    return false;
}

std::pair<int64_t, int64_t> getTakesAlone() noexcept    { return { takesStartedAlone.load(), takesStoppedAlone.load() }; }

void contextGoing (te::EditPlaybackContext& context)
{
    const auto feed = takeFeedFor (context.edit);
    std::erase_if (feed->kept, [&context] (const auto& k) { return k.second.context == &context; });
}

void heldSongGoing (te::Edit& edit)
{
    const auto feed = takeFeedFor (edit);
    std::erase_if (feed->kept, [] (const auto& k) { return k.second.context == nullptr; });
}

int getNumRecordingsKept()          { return recordingsKept.load(); }

bool isMidiRecording (const te::Edit& edit, const te::MidiInputDevice& device, std::optional<te::EditItemID> target)
{
    return EngineMidiRecording::recordingNow (edit, device, target);
}

bool isInputRecording (te::Edit& edit, const te::InputDevice& device)
{
    if (auto* midi = dynamic_cast<const te::MidiInputDevice*> (&device))
        return EngineMidiRecording::recordingNow (edit, *midi, std::nullopt);

    const auto feed = takeFeedFor (edit);
    const std::shared_lock sl (feed->lock);

    for (auto* r : feed->recordings)
        if (r->isOf (device) && r->isRecording())
            return true;

    return false;
}

std::vector<te::EditItemID> midiTargetsRecording (const te::Edit& edit, const te::MidiInputDevice& device)
{
    return EngineMidiRecording::targetsNow (edit, device);
}

void install (te::Engine&)
{
    // (for tests: Tracktion's instances of the inputs left out of recording altogether)
    instancesLeftOut = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_RECORD_WITHOUT_INSTANCES", {}).isNotEmpty();

    // Which inputs record, and onto what, as recording starts: the engine's say, from the song
    // and the inputs' settings
    te::EditPlaybackContext::hostRecordsFrom = [] (te::InputDeviceInstance& in) { return recordsAsSongHasIt (in, std::nullopt); };

    // The engine's audio takes got ready and started by the engine, as recording starts (each
    // of the inputs it records, latest first, as Tracktion's context goes through them)
    te::EditPlaybackContext::hostPreparesTakes = [] (te::EditPlaybackContext& context, te::TimePosition start, te::TimePosition punchIn)
        -> std::optional<te::EditPlaybackContext::HostTakes>
    {
        if (! isOwn() || ! enginesStartTakes.load())
            return std::nullopt;

        return prepareTakes (context.edit, &context, start, punchIn);
    };

    // ... and stopped by the engine, as recording stops (in the order Tracktion's context
    // has them): all got ready to stop before any's stopped, but those that may finish
    // themselves, then each stopped, handing back what it made
    te::EditPlaybackContext::hostPreparesToStopTakes = [] (te::EditPlaybackContext& context, const te::InputDeviceInstance::StopRecordingParameters& params)
    {
        if (! isOwn() || ! enginesStopTakes.load())
            return false;

        prepareToStopTakes (context.edit, params);
        return true;
    };

    te::EditPlaybackContext::hostStopsTakes = [] (te::EditPlaybackContext& context, const te::InputDeviceInstance::StopRecordingParameters& params)
    {
        return stopTakes (context.edit, params);
    };

    te::EditPlaybackContext::hostStartsTakes = [] (te::EditPlaybackContext& context)
    {
        startTakes (context.edit);
    };

    // What a recording's file is called: the engine's. Tracktion's choice is handed over to
    // compare (any difference noted, apart from what the engine does better), and kept on
    // its fallback.
    te::WaveInputDevice::hostNamesRecording = [] (te::Edit& ed, te::Track* track, const juce::String& extension,
                                                  const juce::String& pattern, const juce::File& theirs) -> juce::File
    {
        const auto f = namingFactsFor (ed, track, pattern);
        const auto ours = recordingFileFor (f, extension);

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
        const auto ours = takePlan::punchOf (songFor (context.edit, &context, playStart.inSeconds(), punchIn.inSeconds()));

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
        in.latencySamples = transportNow (context.edit, &context).latency;
        in.triggerDb = settings.triggerDb;

        auto song = songFor (context.edit, &context, 0.0, 0.0);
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


    // An audio input recorded by the engine itself (an edit in a project is left to Tracktion)
    te::WaveInputDevice::hostRecordsInput = [] (te::InputDeviceInstance& instance, te::EditPlaybackContext& context)
        -> std::unique_ptr<te::WaveInputDevice::HostRecording>
    {
        auto* device = dynamic_cast<te::WaveInputDevice*> (&instance.owner);

        if (! isOwn() || device == nullptr || te::getProjectForEdit (context.edit) != nullptr)
            return {};

        if (instancesLeftOut.load())
            return std::make_unique<LeftOutRecording>();

        return std::make_unique<ForwardedRecording> (recordingFor (context.edit, &context, *device));
    };

    // What a MIDI input brings in, heard by the engine's recordings of it
    te::MidiInputDevice::hostHearsMidi = [] (te::MidiInputDevice& device, const juce::MidiMessage& message, te::MPESourceID source,
                                             te::EditPlaybackContext* onlyFor)
    {
        // (only the engine's recordings hear: whichever engine plays songs made from now on,
        // as the tests switch)
        EngineMidiRecording::hear (device, message, onlyFor);

        // ...and the live inputs it plays (none of Tracktion's hosted inputs)
        if (onlyFor == nullptr)
            hearLiveMidi (device, message, source);
    };

    // A MIDI input recorded by the engine itself
    te::MidiInputDevice::hostRecordsMidiInput = [] (te::InputDeviceInstance& instance, te::EditPlaybackContext& context,
                                                    std::function<void (te::EditItemID)> discard)
        -> std::unique_ptr<te::MidiInputDevice::HostMidiRecording>
    {
        auto* device = dynamic_cast<te::MidiInputDevice*> (&instance.owner);

        if (! isOwn() || device == nullptr)
            return {};

        if (instancesLeftOut.load())
            return std::make_unique<LeftOutMidiRecording>();

        return std::make_unique<ForwardedMidiRecording> (midiRecordingFor (context.edit, &context, *device), std::move (discard));
    };

    te::MidiInputDevice::hostKeepsMidiHistory = [] (te::MidiInputDevice&) -> std::unique_ptr<te::MidiInputDevice::HostMidiHistory>
    {
        return std::make_unique<EngineMidiHistory>();
    };
}

int getNumTakesStarted()    { return takesStarted.load(); }
int getNumStartsByEngine()  { return startsPrepared.load(); }
void startTakesByEngine (bool on)   { enginesStartTakes = on; }
int getNumStopsByEngine()   { return stopsByEngine.load(); }
std::pair<int64_t, int64_t> getTransportReads()    { return { nowReads.load(), nowDiffering.load() }; }
std::string getLastTransportDifference()            { return lastNowDifference; }
MidiHeard getMidiHeard()    { return { midiHeard.load(), midiCompared.load(), midiDiffering.load(), midiTimedByTracktion.load(), midiHeardAlone.load() }; }
void stopTakesByEngine (bool on)    { enginesStopTakes = on; }
int64_t getNumTakeBlocksFed()   { return blocksFed.load(); }
int64_t getNumBlocksFedByEngine()   { return blocksFedByEngine.load(); }

std::shared_ptr<TakeFeed> takeFeedFor (te::Edit& edit)
{
    JUCE_ASSERT_MESSAGE_THREAD
    auto& m = takeFeeds();

    for (auto it = m.begin(); it != m.end();)
        it = it->second.expired() ? m.erase (it) : std::next (it);

    if (auto existing = m[&edit].lock())
        return existing;

    auto made = std::make_shared<TakeFeed>();
    m[&edit] = made;
    return made;
}

int numTakesRecording (const TakeFeed& feed) noexcept     { return feed.takesRecording.load (std::memory_order_acquire); }

namespace
{
    std::atomic<int64_t> countReads { 0 }, countDiffering { 0 };
}

void countRecordingRead (bool ours, bool tracktions) noexcept
{
    countReads.fetch_add (1, std::memory_order_relaxed);

    if (ours != tracktions)
        countDiffering.fetch_add (1, std::memory_order_relaxed);
}

std::pair<int64_t, int64_t> getRecordingCountReads()      { return { countReads.load(), countDiffering.load() }; }

void setFedByEngine (TakeFeed& feed, bool fed)
{
    feed.engineTimers.fetch_add (fed ? 1 : -1, std::memory_order_acq_rel);
}

void feedTakes (TakeFeed& feed, double songSeconds, int numSamples)
{
    const std::shared_lock sl (feed.lock);

    if (feed.recordings.empty())
        return;

    blocksFedByEngine.fetch_add (1, std::memory_order_relaxed);

    for (auto* r : feed.recordings)
        r->feedBlock (te::TimePosition::fromSeconds (songSeconds), numSamples);
}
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
int getNumTakesPutIn()              { return takesPutIn.load(); }
int getNumRecordingsTold()          { return recordingsTold.load(); }

int watchFinished (te::Edit& edit, Finished fn)
{
    auto& w = finishedWatchers()[&edit];

    if (w == nullptr)
        w = std::make_unique<FinishedWatchers> (edit);

    const int key = ++nextFinishedKey;
    w->watchers[key] = std::move (fn);
    return key;
}

void unwatchFinished (te::Edit& edit, int key)
{
    auto& m = finishedWatchers();

    if (auto it = m.find (&edit); it != m.end())
    {
        it->second->watchers.erase (key);

        if (it->second->watchers.empty())
            m.erase (it);
    }
}
int getNumMidiTakesLaidOut()        { return midiTakesLaidOut.load(); }

std::pair<int, int> getInputChoices()
{
    return { inputChoices.load(), inputChoicesDiffering.load() };
}

} // namespace elsewhere::engine::Recording
