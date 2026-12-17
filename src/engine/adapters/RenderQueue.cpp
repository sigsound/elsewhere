// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RenderQueue.h"
#include "FileInfo.h"
#include "OwnEngine.h"
#include "SongFromEdit.h"
#include "../Render.h"
#include "../MidiFile.h"
#include "../Loudness.h"
#include "FileWriting.h"
#include "RenderPlanning.h"
#include "../VolumeAndPan.h"

#include <condition_variable>
#include <mutex>
#include <thread>

namespace elsewhere::engine
{
namespace
{
    /** Measures and writes what's rendered on a thread of its own, a few blocks behind, so the
        render goes on with the next block meanwhile. */
    class Outlet
    {
    public:
        Outlet (int numChannels, int blockSize, Loudness* m, AudioWriter* w) : meter (m), writer (w)
        {
            for (auto& b : buffers)
                b.setSize (numChannels, blockSize);

            thread = std::thread ([this] { run(); });
        }

        ~Outlet()      { finish(); }

        /** Takes a copy (waiting for room): false once a write has failed. */
        bool push (const float* const* data, int num)
        {
            std::unique_lock<std::mutex> l (lock);
            changed.wait (l, [this] { return count < numSlots; });
            auto& b = buffers[(size_t) tail];
            l.unlock();

            if (b.getNumSamples() < num)
                b.setSize (b.getNumChannels(), num, false, false, true);

            for (int c = 0; c < b.getNumChannels(); ++c)
                b.copyFrom (c, 0, data[c], num);

            l.lock();
            sizes[(size_t) tail] = num;
            tail = (tail + 1) % numSlots;
            ++count;
            changed.notify_all();
            return ! failed;
        }

        /** Waits for everything to be measured and written: false if a write failed. */
        bool finish()
        {
            if (thread.joinable())
            {
                {
                    std::lock_guard<std::mutex> l (lock);
                    closing = true;
                }

                changed.notify_all();
                thread.join();
            }

            return ! failed;
        }

    private:
        static constexpr int numSlots = 8;
        std::array<juce::AudioBuffer<float>, numSlots> buffers;
        std::array<int, numSlots> sizes {};
        int head = 0, tail = 0, count = 0;
        bool closing = false;
        std::atomic<bool> failed { false };
        std::mutex lock;
        std::condition_variable changed;
        Loudness* meter;
        AudioWriter* writer;
        std::thread thread;

        void run()
        {
            for (;;)
            {
                std::unique_lock<std::mutex> l (lock);
                changed.wait (l, [this] { return count > 0 || closing; });

                if (count == 0)
                    return;

                auto& b = buffers[(size_t) head];
                const auto num = sizes[(size_t) head];
                l.unlock();

                if (meter != nullptr)
                    meter->process (b.getArrayOfReadPointers(), num);

                if (num > 0 && writer != nullptr && ! failed && ! writer->write (b.getArrayOfReadPointers(), num))
                    failed = true;

                l.lock();
                head = (head + 1) % numSlots;
                --count;
                changed.notify_all();
            }
        }
    };

    /** One ditherer a channel, as renders have always dithered. */
    /** Why the engine can't play a render like this yet, or nothing if it can. */
    juce::String whyNotForRender (const RenderQueue::Settings& p)
    {
        if (! isOwn())                                  return "the engine is switched off";
        if (p.edit == nullptr)                          return "no song";
        if (p.format == nullptr && ! p.midi)            return "no file format";
        if (p.end - p.start <= 0.0)                     return "nothing to render";

        return {};
    }

    /** Seconds to samples, rounded as renders have always been placed. */
    juce::int64 samplesOf (double seconds, double sampleRate) noexcept
    {
        return static_cast<juce::int64> ((seconds * sampleRate) + (seconds >= 0.0 ? 0.5 : -0.5));
    }
}

//==============================================================================
/**
    A render played by the engine: set up and dropped on the message thread, played and
    written on a thread of its own, exactly as Tracktion's renders are written.
*/
struct EngineRender
{
    using Done = std::function<void (bool ok, juce::String error)>;

    /** Starts one, or returns nothing with the reason it can't. */
    static std::unique_ptr<EngineRender> start (const RenderQueue::Settings& p, Done done, juce::String& whyNot)
    {
        whyNot = whyNotForRender (p);

        if (whyNot.isNotEmpty())
            return {};

        SongChoices choices;

        // The tracks asked for, in the song's order
        if (! p.tracks.empty())
            for (auto* t : te::getAllTracks (*p.edit))
                if (std::find (p.tracks.begin(), p.tracks.end(), t->itemID.getRawID()) != p.tracks.end())
                    choices.tracks.add (t);

        for (auto id : p.keepPlaying)
            choices.keepPlaying.add (te::EditItemID::fromRawID (id));

        choices.outputDevices = p.master;
        choices.devices = p.devices;

        for (auto id : p.clips)
            if (auto* c = te::findClipForID (*p.edit, te::EditItemID::fromRawID (id)))
                choices.clips.add (c);

        std::map<int, te::Track*> tracksById;
        choices.tracksById = &tracksById;

        Song song;
        TempoMap tempo;

        if (! songFromEdit (*p.edit, song, tempo, whyNot, choices))
            return {};

        // A MIDI file: the parts the tracks' clips play, written on a thread of its own
        if (p.midi)
        {
            auto r = std::unique_ptr<EngineRender> (new EngineRender (p));
            r->done = std::move (done);
            r->midiSong = std::move (song);
            r->midiTempo = tempo;

            for (auto& [id, track] : tracksById)
                r->trackNames[id] = track->getName().toStdString();

            r->thread = std::thread ([raw = r.get()] { raw->runMidi(); });
            return r;
        }

        // A render with nothing that makes a sound is Tracktion's to turn down
        const bool anything = std::any_of (song.tracks.begin(), song.tracks.end(), [] (const Song::Track& t)
        {
            return t.clips != nullptr && t.clips->getNumClips() > 0;
        });

        if (! anything)
        {
            whyNot = "nothing that plays";
            return {};
        }

        auto r = std::unique_ptr<EngineRender> (new EngineRender (p));
        r->done = std::move (done);

        if (! r->prepare (song, tempo, whyNot))
            return {};

        r->thread = std::thread ([raw = r.get()] { raw->run(); });
        return r;
    }

    ~EngineRender()
    {
        cancelled = true;

        if (thread.joinable())
            thread.join();
    }

    void cancel()                   { cancelled = true; }
    float getProgress() const       { return progress; }

    /** What was played, measured as Tracktion measures it: the loudest sample, the average of
        each channel's RMS level in each block, and how long it lasted. Once it's done. */
    te::Renderer::Statistics getStatistics() const
    {
        te::Renderer::Statistics s;
        s.peak = peak;
        s.average = rmsNum > 0 ? (float) (rmsTotal / (double) rmsNum) : 0.0f;
        s.audioDuration = (float) ((double) written / r.sampleRate);
        return s;
    }

private:
    RenderQueue::Settings target, r;
    std::unique_ptr<te::Edit::ScopedRenderStatus> renderStatus;
    std::unique_ptr<HostedPluginsRendering> hosted;     // (made before the session, so it goes after it)
    Render::Session session;
    std::unique_ptr<juce::TemporaryFile> intermediate;
    std::unique_ptr<AudioWriter> writer;
    std::unique_ptr<Loudness> meter;          // what's written, measured for a WAV's broadcast chunk
    bool finishing = false;     // written to a float file first, then finished into the one asked for
    Done done;
    std::thread thread;
    std::atomic<bool> cancelled { false };
    std::atomic<float> progress { 0.0f };
    float peak = 0.0001f;
    double rmsTotal = 0.0;
    int rmsNum = 0;
    juce::int64 written = 0, rangeSamples = 0;

    /** Where each channel of the file comes from: the song's left (0) or right (1), or
        nothing; or both, averaged, for a file in mono. */
    std::vector<int> channelSources { 0, 1 };
    bool mono = false;
    juce::AudioChannelSet layout = juce::AudioChannelSet::stereo();

    // For a MIDI file
    Song midiSong;
    TempoMap midiTempo;
    std::map<int, std::string> trackNames;

    explicit EngineRender (const RenderQueue::Settings& p) : target (p), r (p) {}

    /** Writes a MIDI file of what the tracks' clips play over the time: a part for each track
        with anything in it, named after the track, in the song's order. */
    void runMidi()
    {
        Render::Options o;
        o.sampleRate = r.sampleRate;
        o.blockSize = r.blockSize;
        o.startSeconds = r.start;
        o.endSeconds = r.end;

        std::vector<MidiFile::Part> parts;
        std::map<int, size_t> partOf;

        for (auto& t : midiSong.tracks)
            if (t.clips != nullptr)
            {
                partOf[t.id] = parts.size();
                parts.push_back ({ trackNames.count (t.id) > 0 ? trackNames[t.id] : std::string() });
            }

        Render::playClipsMidi (midiSong, o, [&] (int track, double seconds, const uint8_t* data, size_t size)
        {
            if (auto i = partOf.find (track); i != partOf.end())
                parts[i->second].events.push_back ({ seconds, std::vector<uint8_t> (data, data + size) });

            progress = juce::jlimit (0.0f, 0.95f, (float) ((seconds - o.startSeconds) / std::max (1.0e-6, o.endSeconds - o.startSeconds)));
        });

        if (cancelled)
            return done (false, "Cancelled");

        if (MidiFile::countNotes (parts, o.startSeconds, o.endSeconds) == 0)
            return done (false, "There are no notes in it, so no file was written");

        const auto bytes = MidiFile::write (parts, midiTempo, o.startSeconds, o.endSeconds, r.destination.getFileNameWithoutExtension().toStdString());

        if (! r.destination.replaceWithData (bytes.data(), bytes.size()))
            return done (false, "Couldn't write to target file");

        progress = 1.0f;
        done (true, {});
    }

    int getNumOutputChannels() const    { return (int) channelSources.size(); }

    bool prepare (const Song& song, const TempoMap& tempo, juce::String& whyNot)
    {
        renderStatus = std::make_unique<te::Edit::ScopedRenderStatus> (*r.edit, false);

        Render::Options o;
        o.sampleRate = r.sampleRate;
        o.blockSize = r.blockSize;
        o.startSeconds = r.start;
        o.endSeconds = r.end;
        o.tailSeconds = r.endAllowance;
        o.numChannels = 2;
        o.transport = transportStateOf (*r.edit);

        // The file's channels. Mono is the song's two sides averaged (Tracktion's took the
        // left alone, losing whatever was on the right); a file wider than stereo has the
        // song's left and right where its layout puts them, and silence in the rest
        if (r.mono)
        {
            mono = true;
            channelSources = { 0 };
            layout = juce::AudioChannelSet::mono();
        }
        else if (! r.channelSources.empty())
        {
            channelSources = r.channelSources;
            layout = r.layout;
        }

        std::string error;
        hosted = std::make_unique<HostedPluginsRendering> (song, r.realTime);

        if (! session.prepare (song, tempo, o, error))
        {
            whyNot = error;
            return false;
        }

        hosted->flush (o.sampleRate, o.blockSize);

        rangeSamples = samplesOf (r.end - r.start, r.sampleRate) + session.getLatencySamples();

        // Only measuring: nothing's written
        if (r.destination == juce::File())
            return true;

        // Normalising, trimming the silence or wrapping the tail round renders to a float file
        // first, then finishes the file asked for from it, rounded and dithered once, there
        if (r.normalise || r.normaliseByLUFS || r.normaliseByRMS || r.trimSilence || r.wrapRemainder)
        {
            finishing = true;
            r.format = r.edit->engine.getAudioFileFormatManager().getWavFormat();
            r.bitDepth = 32;
            r.dither = false;
            intermediate = std::make_unique<juce::TemporaryFile> (r.destination.withFileExtension ("wav"));
            r.destination = intermediate->getFile();
            r.normalise = r.normaliseByLUFS = r.normaliseByRMS = r.trimSilence = r.wrapRemainder = false;
        }

        te::AudioFileUtils::addBWAVStartToMetadata (r.metadata, samplesOf (r.start, r.sampleRate));

        juce::String error2;
        writer = openWriter (r, getNumOutputChannels(), layout, error2);

        if (writer == nullptr)
        {
            whyNot = "the file can't be written (" + error2 + ")";
            return false;
        }

        if (! finishing)
            meter = meterFor (r, getNumOutputChannels(), layout);

        return true;
    }

    /** The writer for a render's file: rounded and dithered (if asked) by the engine as it's
        written. In its layout if the format can, else without one. */
    static std::unique_ptr<AudioWriter> openWriter (const RenderQueue::Settings& p, int numChannels,
                                                    const juce::AudioChannelSet& channelLayout, juce::String& error)
    {
        FileWriting::Request request;
        request.format = p.format;
        request.file = p.destination;
        request.numChannels = numChannels;
        request.sampleRate = p.sampleRate;
        request.bitDepth = p.bitDepth;
        request.quality = p.quality;
        request.layout = channelLayout;
        request.dither = p.dither && p.bitDepth < 32;
        request.metadata = p.metadata;

        auto w = FileWriting::open (p.edit->engine, request, error);

        if (w == nullptr && ! request.layout.isDisabled())
        {
            request.layout = {};
            error = {};
            w = FileWriting::open (p.edit->engine, request, error);
        }

        return w;
    }

    /** A meter for what's written, if it's a WAV (whose broadcast chunk keeps the loudness). */
    static std::unique_ptr<Loudness> meterFor (const RenderQueue::Settings& p, int numChannels, const juce::AudioChannelSet& channelLayout)
    {
        if (dynamic_cast<juce::WavAudioFormat*> (p.format) == nullptr)
            return {};

        auto m = std::make_unique<Loudness>();
        m->prepare (p.sampleRate, Loudness::weightsFor (numChannels, FileWriting::channelMaskOf (channelLayout)));
        return m;
    }

    static AudioWriter::Loudness loudnessOf (const Loudness& m)
    {
        const auto readings = m.getReadings();
        AudioWriter::Loudness l;
        l.integratedLufs = readings.integratedValid ? readings.integratedLufs : Loudness::silence;
        l.rangeLu = readings.rangeLu;
        l.truePeakDb = readings.truePeakDb;
        l.maxMomentaryLufs = readings.maxMomentaryLufs;
        l.maxShortTermLufs = readings.maxShortTermLufs;
        return l;
    }

    void run()
    {
        juce::FloatVectorOperations::disableDenormalisedNumberSupport();

        const auto numOut = getNumOutputChannels();
        bool writeFailed = false;
        std::string error;
        juce::AudioBuffer<float> out (numOut, std::max (r.blockSize, 512) + 256);
        const auto started = juce::Time::getMillisecondCounterHiRes();
        std::unique_ptr<Outlet> outlet;

        if (meter != nullptr || writer != nullptr)
            outlet = std::make_unique<Outlet> (numOut, out.getNumSamples(), meter.get(), writer.get());

        const bool ok = session.run ([&] (float* const* channels, int numChannels, int num)
        {
            if (cancelled)
                return false;

            if (out.getNumSamples() < num)
                out.setSize (numOut, num, false, false, true);

            for (int c = 0; c < numOut; ++c)
            {
                const auto from = channelSources[(size_t) c];

                if (mono)
                {
                    out.copyFrom (c, 0, channels[0], num, 0.5f);
                    out.addFrom (c, 0, channels[std::min (1, numChannels - 1)], num, 0.5f);
                }
                else if (from >= 0 && from < numChannels)
                {
                    out.copyFrom (c, 0, channels[from], num);
                }
                else
                {
                    out.clear (c, 0, num);
                }
            }

            peak = std::max (peak, out.getMagnitude (0, num));

            for (int c = numOut; --c >= 0;)
            {
                rmsTotal += out.getRMSLevel (c, 0, num);
                ++rmsNum;
            }

            if (outlet != nullptr && ! outlet->push (out.getArrayOfReadPointers(), num))
            {
                writeFailed = true;
                return false;
            }

            written += num;
            auto p = (float) written / (float) std::max ((juce::int64) 1, rangeSamples);
            progress = juce::jlimit (0.0f, 1.0f, finishing ? p * 0.9f : p);

            // In real time: no sooner than it would have played
            if (r.realTime)
            {
                const auto due = started + 1000.0 * (double) written / r.sampleRate;

                for (auto now = juce::Time::getMillisecondCounterHiRes(); now < due && ! cancelled; now = juce::Time::getMillisecondCounterHiRes())
                    std::this_thread::sleep_for (std::chrono::microseconds ((long long) std::min (5000.0, (due - now) * 1000.0)));
            }

            return true;
        }, error);

        if (outlet != nullptr && ! outlet->finish())
            writeFailed = true;

        outlet.reset();

        if (writer != nullptr)
        {
            if (meter != nullptr)
                writer->setLoudness (loudnessOf (*meter));

            writeFailed = ! writer->close() || writeFailed;
            writer.reset();
        }

        hosted->finish();       // hosted plug-ins back to playing in real time, as soon as it's over

        if (cancelled)
        {
            if (writer != nullptr)
                r.destination.deleteFile();

            return done (false, "Cancelled");
        }

        if (writeFailed)
            return done (false, "Couldn't write to target file");

        if (! ok)
            return done (false, error);

        if (finishing)
        {
            juce::String problem;

            if (! finish (problem))
                return done (false, problem);
        }

        progress = 1.0f;
        done (true, {});
    }

    /** What the float file holds that goes into the file asked for: from where the sound
        starts to where it ends, if the silence is trimmed; the song's time with what played on
        past its end added in from its start (as many times round as it takes), if the tail's
        wrapped; else all of it. */
    struct Finished
    {
        juce::AudioFormatReader& reader;
        juce::int64 start = 0, length = 0, region = 0;
        bool wrap = false;
        juce::AudioBuffer<float> tail;

        void read (juce::AudioBuffer<float>& buffer, juce::int64 pos, int num)
        {
            const auto numChannels = (int) reader.numChannels;
            reader.read (&buffer, 0, num, start + pos, true, numChannels > 1);

            if (! wrap)
                return;

            if (tail.getNumSamples() < num)
                tail.setSize (numChannels, num);

            for (auto tailPos = region + pos; tailPos < reader.lengthInSamples; tailPos += region)
            {
                auto n = (int) std::min ((juce::int64) num, reader.lengthInSamples - tailPos);
                reader.read (&tail, 0, n, tailPos, true, numChannels > 1);

                for (int c = 0; c < numChannels; ++c)
                    buffer.addFrom (c, 0, tail, c, 0, n);
            }
        }
    };

    /** Where the sound in a float file starts and ends, keeping its last sample above the
        threshold (Tracktion's dropped it), or nothing if it's silent throughout. The
        threshold's Tracktion's: twice -70 dB, as its trimming always took. */
    static std::optional<std::pair<juce::int64, juce::int64>> soundIn (juce::AudioFormatReader& reader)
    {
        const auto threshold = 2.0f * juce::Decibels::decibelsToGain (-70.0f);
        const int blockSize = 32768;
        const auto numChannels = (int) reader.numChannels;
        juce::AudioBuffer<float> buffer (numChannels, blockSize);
        juce::int64 first = -1, last = -1;

        for (juce::int64 pos = 0; pos < reader.lengthInSamples; pos += blockSize)
        {
            auto num = (int) std::min ((juce::int64) blockSize, reader.lengthInSamples - pos);
            reader.read (&buffer, 0, num, pos, true, numChannels > 1);

            for (int c = 0; c < numChannels; ++c)
            {
                auto* d = buffer.getReadPointer (c);

                for (int i = 0; i < num; ++i)
                    if (std::abs (d[i]) > threshold)
                    {
                        if (first < 0 || pos + i < first)
                            first = pos + i;

                        last = std::max (last, pos + i);
                    }
            }
        }

        if (first < 0)
            return {};

        return std::pair { first, last + 1 };
    }

    /** Finishes the file asked for from the float one: its tail wrapped round, or its
        silence trimmed, then brought to its level. */
    bool finish (juce::String& problem)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (target.edit->engine, r.destination));

        if (reader == nullptr)
        {
            problem = "Couldn't read intermediate file";
            return false;
        }

        Finished section { *reader };
        section.length = reader->lengthInSamples;

        if (target.trimSilence)
        {
            progress = 0.94f;
            auto sound = soundIn (*reader);

            if (! sound.has_value())
            {
                problem = "It was silent all the way through, so no file was written";
                return false;
            }

            section.start = sound->first;
            section.length = sound->second - sound->first;
        }
        else if (target.wrapRemainder)
        {
            const auto region = samplesOf (target.end - target.start, target.sampleRate);

            if (region > 0 && reader->lengthInSamples > region)
            {
                section.wrap = true;
                section.region = region;
                section.length = region;
            }
        }

        auto metadata = target;
        te::AudioFileUtils::addBWAVStartToMetadata (metadata.metadata, samplesOf (target.start, target.sampleRate));
        juce::String why;
        auto out = openWriter (metadata, (int) reader->numChannels, layout, why);

        if (out == nullptr)
        {
            problem = "Couldn't write to target file";
            return false;
        }

        auto finalMeter = meterFor (target, (int) reader->numChannels, layout);

        progress = 0.96f;
        float gain = 1.0f;

        if (target.normaliseByLUFS)
        {
            const auto readings = measureLoudness (section);
            progress = 0.98f;

            // Nothing passed the loudness gates: there's no level to bring it to
            if (readings.integratedValid)
            {
                auto gainDb = target.normaliseToLevelDb - readings.integratedLufs;

                if (target.limitTruePeak && readings.truePeakDb > Loudness::silence)
                    gainDb = std::min (gainDb, target.truePeakCeilingDb - readings.truePeakDb);

                gain = juce::jlimit (0.0f, 100.0f, Fader::gainFromDecibels ((float) gainDb));
            }
        }
        else if (target.normaliseByRMS)
        {
            const auto rms = rmsNum > 0 ? (float) (rmsTotal / (double) rmsNum) : 0.0f;
            gain = juce::jlimit (0.0f, 100.0f, Fader::gainFromDecibels (target.normaliseToLevelDb) / (rms + 2.0f / 32768.0f));
        }
        else if (target.normalise)
        {
            gain = juce::jlimit (0.0f, 100.0f, Fader::gainFromDecibels (target.normaliseToLevelDb) * (1.0f / (peak * 1.005f + 2.0f / 32768.0f)));
        }

        const int blockSize = 16384;
        juce::AudioBuffer<float> buffer ((int) reader->numChannels, blockSize + 256);

        for (juce::int64 pos = 0; pos < section.length;)
        {
            if (cancelled)
            {
                problem = "Cancelled";
                return false;
            }

            auto num = (int) std::min ((juce::int64) blockSize, section.length - pos);
            section.read (buffer, pos, num);
            buffer.applyGain (0, num, gain);

            if (finalMeter != nullptr)
                finalMeter->process (buffer.getArrayOfReadPointers(), num);

            if (! out->write (buffer.getArrayOfReadPointers(), num))
            {
                problem = "Couldn't write to target file";
                return false;
            }

            pos += num;
        }

        if (finalMeter != nullptr)
            out->setLoudness (loudnessOf (*finalMeter));

        if (! out->close())
        {
            problem = "Couldn't write to target file";
            return false;
        }

        return true;
    }

    /** The section's loudness, as normalising to a loudness always measures it. */
    Loudness::Readings measureLoudness (Finished& section) const
    {
        const int blockSize = 16384;
        const auto numChannels = (int) section.reader.numChannels;

        Loudness meter;
        meter.prepare (section.reader.sampleRate, Loudness::weightsFor (numChannels, FileWriting::channelMaskOf (layout)));
        juce::AudioBuffer<float> buffer (numChannels, blockSize);

        for (juce::int64 pos = 0; pos < section.length;)
        {
            auto num = (int) std::min ((juce::int64) blockSize, section.length - pos);
            section.read (buffer, pos, num);
            meter.process (buffer.getArrayOfReadPointers(), num);
            pos += num;
        }

        return meter.getReadings();
    }
};

//==============================================================================
struct RenderQueue::Job::Running
{
    std::unique_ptr<EngineRender> engine;
    std::shared_ptr<te::EditRenderer::Handle> tracktion;

    float getProgress() const
    {
        if (engine != nullptr)      return engine->getProgress();
        if (tracktion != nullptr)   return tracktion->getProgress();
        return 0.0f;
    }

    void cancel()
    {
        if (engine != nullptr)      engine->cancel();
        if (tracktion != nullptr)   tracktion->cancel();
    }
};

std::shared_ptr<RenderQueue::Job::Running> RenderQueue::Job::getRunning() const
{
    const std::lock_guard lock (runningLock);
    return running;
}

std::shared_ptr<RenderQueue::Job::Running> RenderQueue::Job::setRunning (std::shared_ptr<Running> r)
{
    std::shared_ptr<Running> previous;

    {
        const std::lock_guard lock (runningLock);
        previous = std::exchange (running, std::move (r));
    }

    // Handed back rather than dropped under the lock: dropping it waits for its thread
    return previous;
}

float RenderQueue::Job::getProgress() const
{
    if (state == State::completed)
        return 1.0f;

    if (auto r = getRunning())
        return r->getProgress();

    return 0.0f;
}

void RenderQueue::Job::cancel()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (state == State::pending)
    {
        state = State::cancelled;
    }
    else if (state == State::active)
    {
        state = State::cancelled;

        if (auto r = getRunning())
            r->cancel();
    }
}

//==============================================================================
RenderQueue::~RenderQueue()
{
    JUCE_ASSERT_MESSAGE_THREAD
    *alive = false;
    cancelAll();

    // Wait for whatever's rendering to stop, then take away its partial file
    for (auto& job : jobs)
    {
        if (auto r = job->setRunning (nullptr))
        {
            r.reset();

            if (! job->renderSucceeded)
                job->planned.params.destFile.deleteFile();
        }

        job->muteScope.reset();
    }
}

namespace
{
    /** A file's channels for a layout asked for by name (or, with none named, by how many):
        the song's left and right first, silence in the rest. */
    void channelsFor (const std::string& name, int numChannels, RenderQueue::Settings& s)
    {
        if (name == "stereo" || (name.empty() && numChannels == 2))   s.layout = juce::AudioChannelSet::stereo();
        else if (name == "5.1" || (name.empty() && numChannels == 6)) s.layout = juce::AudioChannelSet::create5point1();
        else if (name == "7.1" || (name.empty() && numChannels == 8)) s.layout = juce::AudioChannelSet::create7point1();
        else if (numChannels == 1)                                      s.layout = juce::AudioChannelSet::mono();
        else                                                            s.layout = juce::AudioChannelSet::discreteChannels (numChannels);

        s.channelSources.clear();

        for (int i = 0; i < s.layout.size(); ++i)
            s.channelSources.push_back (i < 2 ? i : -1);
    }
}

RenderQueue::Settings RenderQueue::settingsFor (const RenderPlanning::SongRender& job)
{
    const auto& spec = job.job.spec;
    const auto& p = job.job.plan;
    Settings s;
    s.edit = job.edit;

    if (s.edit == nullptr)
        return s;

    // The tracks to do, in the song's order (the plan has their places in it)
    const auto all = te::getAllTracks (*s.edit);

    for (int i = 0; i < all.size(); ++i)
        if (std::find (p.tracksToDo.begin(), p.tracksToDo.end(), i) != p.tracksToDo.end())
            s.tracks.push_back (all[i]->itemID.getRawID());

    if (! p.tracksToDo.empty())
        s.keepPlaying = p.tracksToMute;

    s.clips = p.clips;
    s.devices = spec.usePlugins;
    s.master = spec.useMasterPlugins;
    s.start = p.start;
    s.end = p.end;
    s.sampleRate = spec.sampleRate;
    s.realTime = spec.realTime;
    s.destination = juce::File (juce::String (spec.destination));
    s.midi = p.midi;
    s.format = p.midi ? nullptr : RenderPlanning::writerFor (s.edit->engine, spec.format);

    if (! p.midi)
    {
        s.endAllowance = p.endAllowance;
        s.bitDepth = spec.bitDepth;
        s.quality = spec.quality;
        s.normalise = spec.normalise;
        s.normaliseByRMS = spec.normaliseByRMS;
        s.normaliseByLUFS = spec.normaliseByLUFS;
        s.normaliseToLevelDb = spec.normaliseToLevelDb;
        s.limitTruePeak = spec.limitTruePeak;
        s.truePeakCeilingDb = spec.truePeakCeilingDb;
        s.trimSilence = p.trimSilence;
        s.dither = spec.dither;
        s.metadata = RenderPlanning::metadataFor (spec.metadata, spec.format);
        s.wrapRemainder = p.wrapRemainder;

        if (p.mono)
            s.mono = true;
        else
            channelsFor (spec.channelLayout, p.numChannels, s);
    }

    return s;
}

RenderQueue::Settings RenderQueue::settingsFor (const te::Renderer::Parameters& r)
{
    Settings s;
    s.edit = r.edit;

    if (r.edit != nullptr && ! r.tracksToDo.isZero())
        for (auto* t : te::toTrackArray (*r.edit, r.tracksToDo))
            s.tracks.push_back (t->itemID.getRawID());

    for (auto id : r.tracksToProcessWhileMuted)
        s.keepPlaying.push_back (id.getRawID());

    for (auto* c : r.allowedClips)
        s.clips.push_back (c->itemID.getRawID());

    s.devices = r.usePlugins;
    s.master = r.useMasterPlugins;
    s.start = r.time.getStart().inSeconds();
    s.end = r.time.getEnd().inSeconds();
    s.endAllowance = r.endAllowance.inSeconds();
    s.sampleRate = r.sampleRateForAudio;
    s.blockSize = r.blockSizeForAudio;
    s.destination = r.destFile;
    s.format = r.audioFormat;
    s.midi = r.createMidiFile;
    s.bitDepth = r.bitDepth;
    s.quality = r.quality;
    s.dither = r.ditheringEnabled;
    s.normalise = r.shouldNormalise;
    s.normaliseByRMS = r.shouldNormaliseByRMS;
    s.normaliseByLUFS = r.shouldNormaliseByLUFS;
    s.normaliseToLevelDb = r.normaliseToLevelDb;
    s.limitTruePeak = r.limitTruePeak;
    s.truePeakCeilingDb = r.truePeakCeilingDb;
    s.trimSilence = r.trimSilenceAtEnds;
    s.wrapRemainder = r.wrapRemainder;
    s.realTime = r.realTimeRender;
    s.mono = r.mustRenderInMono;
    s.metadata = r.metadata;

    if (! r.mustRenderInMono && ! r.channelConfig.isEmpty())
    {
        for (size_t i = 0; i < r.channelConfig.getNumChannels(); ++i)
        {
            const auto from = r.channelConfig[i].indexInDevice;
            s.channelSources.push_back (from == 0 || from == 1 ? from : -1);
        }

        s.layout = r.channelConfig.toChannelSet();
    }

    return s;
}

juce::String RenderQueue::differencesFromTracktion (const RenderPlanning::SongRender& job)
{
    const auto a = settingsFor (job);
    const auto b = settingsFor (RenderPlanning::tracktionJobFor (job).params);
    juce::StringArray d;
    auto same = [&] (const char* what, bool ok) { if (! ok) d.add (what); };

    same ("edit", a.edit == b.edit);
    same ("tracks", a.tracks == b.tracks);
    same ("kept playing", a.keepPlaying == b.keepPlaying);
    same ("clips", a.clips == b.clips);
    same ("devices", a.devices == b.devices && a.master == b.master);
    same ("time", a.start == b.start && a.end == b.end && a.endAllowance == b.endAllowance);
    same ("rate", a.sampleRate == b.sampleRate && a.blockSize == b.blockSize);
    same ("file", a.destination == b.destination && a.format == b.format && a.midi == b.midi);
    same ("bits", a.bitDepth == b.bitDepth && a.quality == b.quality && a.dither == b.dither);
    same ("normalising", a.normalise == b.normalise && a.normaliseByRMS == b.normaliseByRMS && a.normaliseByLUFS == b.normaliseByLUFS
                           && a.normaliseToLevelDb == b.normaliseToLevelDb && a.limitTruePeak == b.limitTruePeak && a.truePeakCeilingDb == b.truePeakCeilingDb);
    same ("finishing", a.trimSilence == b.trimSilence && a.wrapRemainder == b.wrapRemainder && a.realTime == b.realTime);
    same ("channels", a.mono == b.mono && a.channelSources == b.channelSources && a.layout == b.layout);
    same ("metadata", a.metadata == b.metadata);
    return d.joinIntoString (", ");
}

RenderQueue::JobPtr RenderQueue::addJob (RenderPlanning::SongRender planned)
{
    JUCE_ASSERT_MESSAGE_THREAD
    jobs.push_back (JobPtr (new Job (std::move (planned))));
    return jobs.back();
}

void RenderQueue::addJobs (std::vector<RenderPlanning::SongRender> planned)
{
    for (auto& p : planned)
        addJob (std::move (p));
}

void RenderQueue::start()
{
    JUCE_ASSERT_MESSAGE_THREAD
    started = true;

    for (auto& job : jobs)
        if (job->state == Job::State::active || job->getRunning() != nullptr)
            return;

    startNextJob();
}

void RenderQueue::cancelAll()
{
    JUCE_ASSERT_MESSAGE_THREAD

    for (auto& job : jobs)
        job->cancel();
}

bool RenderQueue::hasFinished() const
{
    if (! started)
        return false;

    for (auto& job : jobs)
        if (job->state == Job::State::pending || job->state == Job::State::active)
            return false;

    return true;
}

float RenderQueue::getTotalProgress() const
{
    if (jobs.empty())
        return 0.0f;

    float total = 0.0f;

    for (auto& job : jobs)
        total += job->getProgress();

    return total / (float) jobs.size();
}

void RenderQueue::startNextJob()
{
    JUCE_ASSERT_MESSAGE_THREAD

    // By index, with a copy of the pointer: onJobStarted may add jobs
    for (size_t i = 0; i < jobs.size(); ++i)
    {
        auto jobPtr = jobs[i];

        if (jobPtr->state != Job::State::pending)
            continue;

        auto& job = *jobPtr;
        auto& params = job.planned.params;
        job.state = Job::State::active;

        if (! job.planned.tracksToMute.isEmpty() && params.edit != nullptr)
            job.muteScope = std::make_unique<te::ScopedTrackMuter> (*params.edit, job.planned.tracksToMute);

        // A file already there goes first: writing over it would add to its end
        if (params.destFile.existsAsFile() && params.edit != nullptr)
            FileInfo::deleteFile (params.edit->engine, params.destFile);

        if (onJobStarted != nullptr)
            onJobStarted (job);

        if (job.state != Job::State::active)
        {
            job.muteScope.reset();
            continue;
        }

        // Finishes on the render's thread; carries on on the message thread
        auto done = [a = std::weak_ptr<bool> (alive), this, jobPtr] (bool ok, juce::String error)
        {
            jobPtr->renderSucceeded = ok;

            juce::MessageManager::callAsync ([a, this, jobPtr, ok, error]
            {
                if (auto stillAlive = a.lock(); stillAlive != nullptr && *stillAlive)
                    jobFinished (*jobPtr, ok, error);
            });
        };

        auto running = std::make_shared<Job::Running>();
        juce::String whyNot;
        running->engine = EngineRender::start (settingsFor (job.render), done, whyNot);
        job.byEngine = running->engine != nullptr;
        job.whyNot = whyNot;

        if (job.byEngine)
        {
            juce::Logger::writeToLog ("Render: " + job.getName() + " on the engine");
        }
        else
        {
            juce::Logger::writeToLog ("Render: " + job.getName() + " on Tracktion (" + whyNot + ")");
            running->tracktion = te::EditRenderer::render (params, [done] (tl::expected<juce::File, std::string> result)
            {
                done (result.has_value(), result.has_value() ? juce::String() : juce::String (result.error()));
            });
        }

        job.setRunning (std::move (running));
        return;
    }

    if (onFinished != nullptr)
        onFinished();
}

//==============================================================================
namespace
{
    /** One of Tracktion's blocking renders played by the engine, run as Tracktion runs its
        own: as a job behind the progress bar, or straight through. */
    struct FileRenderTask final : te::ThreadPoolJobWithProgress
    {
        explicit FileRenderTask (const juce::String& name) : ThreadPoolJobWithProgress (name) {}
        ~FileRenderTask() override      { prepareForJobDeletion(); }

        JobStatus runJob() override
        {
            if (shouldExit() && render != nullptr)
                render->cancel();

            if (! finished)
                std::this_thread::sleep_for (std::chrono::milliseconds (5));

            return finished ? jobHasFinished : jobNeedsRunningAgain;
        }

        float getCurrentTaskProgress() override     { return render != nullptr ? render->getProgress() : 0.0f; }
        bool canCancel() const override             { return true; }

        static inline std::atomic<int> numByEngine { 0 }, numMeasuredByEngine { 0 };

        std::unique_ptr<EngineRender> render;
        std::atomic<bool> finished { false };
        juce::String error;
    };
}

void RenderQueue::installForFiles()
{
    te::Renderer::fileRenderer = [] (const te::Renderer::Parameters& p, const juce::String& description, bool showProgress, juce::String& error)
    {
        return renderToFile (p, description, showProgress, error);
    };
}

namespace
{
    /** Plays a blocking render on the engine, as Tracktion would run it: false if the engine
        can't play it, or true once it's done. */
    bool playOnEngine (const te::Renderer::Parameters& p, const juce::String& name, bool showProgress,
                       juce::String& error, te::Renderer::Statistics* statistics = nullptr)
    {
        FileRenderTask task (name);
        juce::String whyNot;

        task.render = EngineRender::start (RenderQueue::settingsFor (p), [&task] (bool ok, juce::String problem)
        {
            if (! ok)
                task.error = problem;

            task.finished = true;
        }, whyNot);

        if (task.render == nullptr)
        {
            juce::Logger::writeToLog ("Render: " + name + " on Tracktion (" + whyNot + ")");
            return false;
        }

        juce::Logger::writeToLog ("Render: " + name + " on the engine");

        if (showProgress && p.engine != nullptr)
            p.engine->getUIBehaviour().runTaskWithProgressBar (task);

        // Straight through, or what's left if the progress bar was closed
        while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
        {}

        if (statistics != nullptr)
            *statistics = task.render->getStatistics();

        task.render.reset();
        error = task.error;
        return true;
    }
}

bool RenderQueue::renderToFile (const te::Renderer::Parameters& p, const juce::String& description, bool showProgress, juce::String& error)
{
    if (! playOnEngine (p, description.isNotEmpty() ? description : p.destFile.getFileName(), showProgress, error))
        return false;

    ++FileRenderTask::numByEngine;
    return true;
}

bool RenderQueue::renderNow (te::Edit& edit, const RenderPlan::Spec& spec, const juce::String& description, juce::String& error)
{
    auto job = RenderPlanning::plan (edit, spec, error);

    if (! job.has_value())
        return false;

    const auto planned = RenderPlanning::tracktionJobFor (*job);
    const auto& r = planned.params;
    te::Track::Array tracks;

    for (auto bit = r.tracksToDo.findNextSetBit (0); bit != -1; bit = r.tracksToDo.findNextSetBit (bit + 1))
        tracks.add (te::getAllTracks (edit)[bit]);

    {
        const te::FreezePointPlugin::ScopedTrackSoloIsolator isolator (edit, tracks);
        const te::Renderer::ScopedClipSlotDisabler slotDisabler (edit, tracks);
        te::TransportControl::stopAllTransports (edit.engine, false, true);
        te::Renderer::turnOffAllPlugins (edit);

        if (renderToFile (r, description, true, error))
        {
            if (error.isNotEmpty())
                r.destFile.deleteFile();
        }
        else
        {
            error = {};
            te::Renderer::renderToFile (description, r);
        }

        te::Renderer::turnOffAllPlugins (edit);
    }

    if (error.isEmpty() && ! r.destFile.existsAsFile())
        error = "Nothing was written";

    return error.isEmpty();
}

te::Renderer::Statistics RenderQueue::measure (const juce::String& description, te::Edit& edit, te::TimeRange range,
                                               const juce::BigInteger& tracks, int blockSize, double sampleRate)
{
    if (! isOwn() || tracks.countNumberOfSetBits() == 0)
        return te::Renderer::measureStatistics (description, edit, range, tracks, blockSize, sampleRate);

    te::Renderer::Statistics result;

    {
        // As Tracktion measures: the transport stopped and devices reset either side
        const te::Edit::ScopedRenderStatus srs (edit, true);
        te::TransportControl::stopAllTransports (edit.engine, false, true);
        te::Renderer::turnOffAllPlugins (edit);

        te::Renderer::Parameters r (edit);
        r.audioFormat = edit.engine.getAudioFileFormatManager().getDefaultFormat();
        r.blockSizeForAudio = blockSize;
        r.sampleRateForAudio = sampleRate;
        r.time = range;
        r.tracksToDo = tracks;

        juce::String error;
        const bool played = playOnEngine (r, description, true, error, &result);
        te::Renderer::turnOffAllPlugins (edit);

        if (played)
        {
            ++FileRenderTask::numMeasuredByEngine;
            return error.isEmpty() ? result : te::Renderer::Statistics();
        }
    }

    return te::Renderer::measureStatistics (description, edit, range, tracks, blockSize, sampleRate);
}

int RenderQueue::getNumMeasuredByEngine()
{
    return FileRenderTask::numMeasuredByEngine;
}

int RenderQueue::getNumFileRendersByEngine()
{
    return FileRenderTask::numByEngine;
}

int RenderQueue::renderAndWait (const std::vector<RenderPlanning::SongRender>& planned, int timeoutMs)
{
    RenderQueue queue;
    queue.addJobs (planned);
    bool finished = false;
    queue.onFinished = [&finished] { finished = true; };
    queue.start();

    const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;

    while (! finished && juce::Time::getMillisecondCounter() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

    int byEngine = 0;

    for (auto& job : queue.getJobs())
    {
        if (job->playedByEngine())
            ++byEngine;

        if (job->getState() == Job::State::failed)
            juce::Logger::writeToLog ("Render failed: " + job->getName() + ": " + job->getError());
    }

    if (! finished)
        juce::Logger::writeToLog ("Render timed out");

    return byEngine;
}

void RenderQueue::jobFinished (Job& job, bool ok, const juce::String& error)
{
    JUCE_ASSERT_MESSAGE_THREAD

    job.setRunning (nullptr).reset();
    job.muteScope.reset();

    if (job.state == Job::State::active)
    {
        if (ok)
        {
            job.state = Job::State::completed;
            job.resultFile = job.planned.params.destFile;
        }
        else
        {
            job.state = Job::State::failed;
            job.error = error;
        }
    }

    // A job that failed or was cancelled leaves nothing behind
    if (job.state != Job::State::completed)
        job.planned.params.destFile.deleteFile();

    if (onJobFinished != nullptr)
        onJobFinished (job);

    startNextJob();
}

} // namespace elsewhere::engine
