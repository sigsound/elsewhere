// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PerfTest.h"
#include "Project.h"
#include "engine/adapters/LivePlayback.h"
#include "engine/adapters/OwnEngine.h"
#include "engine/adapters/RenderQueue.h"

namespace elsewhere::PerfTest
{
namespace
{
    /** Elsewhere's own engine settings (so devices get the names projects route to), with no
        system audio devices and a chosen number of audio threads. */
    struct Behaviour : public ElsewhereEngineBehaviour
    {
        explicit Behaviour (int cpus) : ElsewhereEngineBehaviour (false), numCpus (cpus) {}

        bool addSystemAudioIODeviceTypes() override     { return false; }
        void createAudioIODeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>&) override {}   // no audio devices
        int getNumberOfCPUsToUseForAudio() override     { return numCpus; }

        int numCpus;
    };

    struct Result
    {
        int cpus = 0, blocks = 0, overruns = 0;
        double budgetMs = 0, meanMs = 0, p99Ms = 0, maxMs = 0;
        bool onEngine = false;          ///< Elsewhere's engine played it, every block
        juce::String whyNotEngine;      ///< if it was meant to and didn't
        std::pair<int, int> workers;    ///< the engine's workers, and how many ran in real time
        juce::int64 engineBlocks = 0;   ///< how many blocks reached the engine
    };

    /** The "host" playhead: playing from the start, moving on one buffer per call. */
    struct HostPlayHead : public juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (true);
            info.setTimeInSamples (samples);
            info.setTimeInSeconds ((double) samples / rate);
            info.setBpm (bpm);
            info.setTimeSignature (TimeSignature { 4, 4 });
            info.setPpqPosition ((double) samples / rate * bpm / 60.0);
            return info;
        }

        juce::int64 samples = 0;
        double rate = 44100.0, bpm = 120.0;
    };

    /** Calls the engine once per buffer period from a real-time thread, like a device. */
    struct Driver : public juce::Thread
    {
        Driver (te::HostedAudioDeviceInterface& h, te::Edit& e, int block, double rate, int numBlocks)
            : juce::Thread ("Perf audio"), hosted (h), sync (e), blockSize (block), sampleRate (rate), total (numBlocks)
        {
            playHead.rate = rate;
            playHead.bpm = e.tempoSequence.getTempo (0)->getBpm();
        }

        void run() override
        {
            juce::AudioBuffer<float> buffer (2, blockSize);
            juce::MidiBuffer midi;
            auto period = blockSize / sampleRate;
            auto next = juce::Time::getMillisecondCounterHiRes();

            for (int i = 0; i < total && ! threadShouldExit(); ++i)
            {
                buffer.clear();
                auto t0 = juce::Time::getMillisecondCounterHiRes();
                sync.synchronise (playHead);
                hosted.processBlock (buffer, midi);
                times.push_back (juce::Time::getMillisecondCounterHiRes() - t0);
                playHead.samples += blockSize;
                peak = std::max (peak, buffer.getMagnitude (0, blockSize));

                next += period * 1000.0;
                auto wait = next - juce::Time::getMillisecondCounterHiRes();

                if (wait > 0)
                    juce::Thread::sleep ((int) wait);
            }
        }

        te::HostedAudioDeviceInterface& hosted;
        te::ExternalPlayheadSynchroniser sync;
        HostPlayHead playHead;
        int blockSize;
        double sampleRate;
        int total;
        std::vector<double> times;
        float peak = 0;
    };

    /** A song to measure with, the same every time: tracks of chords on every beat, each into
        Elsewhere's polysynth and then its echo. */
    void generate (te::Engine& engine, const juce::File& editFile, int numTracks)
    {
        editFile.getParentDirectory().createDirectory();
        auto edit = te::createEmptyEdit (engine, editFile);
        edit->ensureNumberOfAudioTracks (numTracks);
        int index = 0;

        for (auto t : te::getAudioTracks (*edit))
        {
            const int root = 36 + (index++ % 24);

            if (auto clip = t->insertMIDIClip ("chords", { 0_tp, te::TimePosition::fromSeconds (120.0) }, nullptr))
                for (int beat = 0; beat < 240; ++beat)
                    for (int n : { root, root + 4, root + 7, root + 12 })
                        clip->getSequence().addNote (n, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.8),
                                                     90, 0, nullptr);

            t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewherePoly", {}), 0, nullptr);
            t->pluginList.insertPlugin (edit->getPluginCache().createNewPlugin ("elsewhereEcho", {}), 1, nullptr);
        }

        te::EditFileOperations (*edit).save (true, true, false);
    }

    int generatedTracks = 0;    // --perf-test generated:<tracks>: a song made to measure with

    //==============================================================================
    /** The songs the benchmark plays, made the same every time. */
    enum class SongKind { instruments, mix, audio };

    struct BenchSong
    {
        juce::String name;
        SongKind kind;
        int tracks;
    };

    /** A sound file to play from, the same every time: two minutes of chords of sines with a
        little noise, swelling and fading, in stereo. */
    juce::File benchAudioFile (const juce::File& folder)
    {
        auto file = folder.getChildFile ("bench.wav");

        if (file.existsAsFile())
            return file;

        folder.createDirectory();
        const double rate = 44100.0;
        const int length = (int) (rate * 120.0);
        juce::AudioBuffer<float> buffer (2, length);
        juce::Random random (1234);

        for (int i = 0; i < length; ++i)
        {
            const double t = i / rate;
            const double swell = 0.5 + 0.5 * std::sin (t * 0.7);
            const double tone = std::sin (t * 2.0 * juce::MathConstants<double>::pi * 110.0)
                                  + 0.5 * std::sin (t * 2.0 * juce::MathConstants<double>::pi * 165.0)
                                  + 0.3 * std::sin (t * 2.0 * juce::MathConstants<double>::pi * 220.0);
            buffer.setSample (0, i, (float) (0.2 * swell * tone + 0.02 * (random.nextFloat() - 0.5f)));
            buffer.setSample (1, i, (float) (0.2 * (1.0 - swell) * tone + 0.02 * (random.nextFloat() - 0.5f)));
        }

        juce::WavAudioFormat wav;

        if (auto out = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (new juce::FileOutputStream (file), rate, 2, 24, {}, 0)))
            out->writeFromAudioSampleBuffer (buffer, 0, length);

        return file;
    }

    void chords (te::AudioTrack& t, int root)
    {
        if (auto clip = t.insertMIDIClip ("chords", { 0_tp, te::TimePosition::fromSeconds (120.0) }, nullptr))
            for (int beat = 0; beat < 240; ++beat)
                for (int n : { root, root + 4, root + 7, root + 12 })
                    clip->getSequence().addNote (n, te::BeatPosition::fromBeats (beat), te::BeatDuration::fromBeats (0.8),
                                                 90, 0, nullptr);
    }

    /** Makes one of the benchmark's songs:
        - instruments: tracks of chords, each into a polysynth and an echo;
        - mix: tracks of chords into three kinds of instrument, a filter and a compressor each,
          in submix folders of eight with an EQ of their own, every track sent to a reverb on a
          return, and an EQ and a compressor on the song's output;
        - audio: tracks of a sound file in four clips with fades, an EQ and a compressor each. */
    void generateBench (te::Engine& engine, const juce::File& editFile, const BenchSong& song)
    {
        editFile.getParentDirectory().createDirectory();
        auto edit = te::createEmptyEdit (engine, editFile);
        auto& e = *edit;
        e.editFileRetriever = [editFile] { return editFile; };    // (so files are kept relative to it, as a project's are)

        auto add = [&] (te::Track& t, const juce::String& type)
        {
            auto p = e.getPluginCache().createNewPlugin (type, {});
            t.pluginList.insertPlugin (p, -1, nullptr);
            return p;
        };

        if (song.kind == SongKind::instruments)
        {
            e.ensureNumberOfAudioTracks (song.tracks);
            int index = 0;

            for (auto t : te::getAudioTracks (e))
            {
                chords (*t, 36 + (index++ % 24));
                add (*t, "elsewherePoly");
                add (*t, "elsewhereEcho");
            }
        }
        else if (song.kind == SongKind::mix)
        {
            const char* instruments[] = { "elsewherePoly", "elsewhereMono", "elsewhereOrganic" };
            te::Track* after = nullptr;
            int index = 0;

            for (int folder = 0; folder < (song.tracks + 7) / 8; ++folder)
            {
                auto sub = e.insertNewFolderTrack (te::TrackInsertPoint (nullptr, after), nullptr, true);
                add (*sub, "elsewhereEQ");
                te::Track* previous = nullptr;

                for (int i = 0; i < 8 && index < song.tracks; ++i, ++index)
                {
                    auto t = e.insertNewAudioTrack (te::TrackInsertPoint (sub.get(), previous), nullptr);
                    chords (*t, 36 + (index % 24));
                    add (*t, instruments[index % 3]);
                    add (*t, "elsewhereFilter");
                    add (*t, "elsewhereCompressor");

                    if (auto s = dynamic_cast<te::AuxSendPlugin*> (add (*t, te::AuxSendPlugin::xmlTypeName).get()))
                        s->busNumber = 0;

                    previous = t.get();
                }

                after = sub.get();
            }

            auto ret = e.insertNewAudioTrack (te::TrackInsertPoint (nullptr, after), nullptr);

            if (auto r = dynamic_cast<te::AuxReturnPlugin*> (add (*ret, te::AuxReturnPlugin::xmlTypeName).get()))
                r->busNumber = 0;

            add (*ret, "elsewhereReverb");
            e.getMasterPluginList().insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereEQ", {}), -1, nullptr);
            e.getMasterPluginList().insertPlugin (e.getPluginCache().createNewPlugin ("elsewhereCompressor", {}), -1, nullptr);
        }
        else
        {
            const auto file = benchAudioFile (editFile.getParentDirectory().getChildFile ("Samples"));
            e.ensureNumberOfAudioTracks (song.tracks);
            int index = 0;

            for (auto t : te::getAudioTracks (e))
            {
                for (int part = 0; part < 4; ++part)
                {
                    const double start = part * 30.0 + (index % 4) * 0.25;
                    const te::ClipPosition where { { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (start + 29.0) },
                                                   te::TimeDuration::fromSeconds (index * 1.5) };

                    if (auto clip = t->insertWaveClip ("bench", file, where, false))
                    {
                        clip->getSourceFileReference().setToFile (file, te::SourceFileReference::PathStyle::alwaysAbsolute, false);   // (made each run: kept where it is)
                        clip->setFadeIn (te::TimeDuration::fromSeconds (0.5));
                        clip->setFadeOut (te::TimeDuration::fromSeconds (1.0));
                    }
                }

                add (*t, "elsewhereEQ");
                add (*t, "elsewhereCompressor");
                ++index;
            }
        }

        te::EditFileOperations (e).save (true, true, false);
    }

    juce::File benchSongFile (const juce::File& folder, const BenchSong& song)
    {
        return folder.getChildFile ("songs").getChildFile (song.name.replaceCharacter (' ', '-'))
                     .getChildFile (song.name.replaceCharacter (' ', '-') + ".elsewhere");
    }

    /** Runs a task asked to show progress straight through, there and then (there's no
        window to show it in): renders, on either engine. */
    struct InlineUI : public te::UIBehaviour
    {
        void runTaskWithProgressBar (te::ThreadPoolJobWithProgress& t) override
        {
            while (t.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
            {}
        }
    };

    struct RenderResult
    {
        double ms = 0, seconds = 0;
        float peak = 0;
        bool onEngine = false;
        juce::String error;
    };

    /** How long a song takes to render to a file (bounced as an export is), on one engine. */
    RenderResult measureRender (const juce::File& editFile, double seconds, int blockSize, bool own)
    {
        RenderResult r;
        const bool wasOwn = elsewhere::engine::isOwn();
        elsewhere::engine::setOwn (own);

        {
            te::Engine engine ("Elsewhere Perf", std::make_unique<InlineUI>(), std::make_unique<Behaviour> (juce::SystemStats::getNumCpus()));
            elsewhere::engine::LivePlayback::install (engine);
            elsewhere::engine::RenderQueue::installForFiles();
            Project project (engine, editFile);
            auto& edit = project.getEdit();

            auto file = editFile.getParentDirectory().getChildFile (own ? "render-engine.wav" : "render-tracktion.wav");
            file.deleteFile();
            juce::WavAudioFormat wav;
            te::Renderer::Parameters p (edit);
            p.destFile = file;
            p.tracksToDo = te::toBitSet (te::getAllTracks (edit));
            p.audioFormat = &wav;
            p.bitDepth = 24;
            p.blockSizeForAudio = blockSize;
            p.sampleRateForAudio = 44100.0;
            p.time = { te::TimePosition(), te::TimePosition::fromSeconds (seconds) };
            p.useMasterPlugins = true;
            p.canRenderInMono = false;
            p.ditheringEnabled = false;
            p.checkNodesForAudio = false;

            const auto byEngine = elsewhere::engine::RenderQueue::getNumFileRendersByEngine();
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            te::Renderer::renderToFile ("Benchmark", p);
            r.ms = juce::Time::getMillisecondCounterHiRes() - t0;
            r.onEngine = elsewhere::engine::RenderQueue::getNumFileRendersByEngine() > byEngine;

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();

            if (std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file)); reader != nullptr)
            {
                r.seconds = (double) reader->lengthInSamples / reader->sampleRate;
                juce::Range<float> ranges[2];
                reader->readMaxLevels (0, reader->lengthInSamples, ranges, (int) std::min (2u, reader->numChannels));
                r.peak = std::max ({ std::abs (ranges[0].getStart()), std::abs (ranges[0].getEnd()),
                                     std::abs (ranges[1].getStart()), std::abs (ranges[1].getEnd()) });
            }
            else
            {
                r.error = "no file written";
            }
        }

        elsewhere::engine::setOwn (wasOwn);
        return r;
    }

    Result measure (const juce::File& editFile, int cpus, int blockSize, double seconds, bool own, juce::String& log)
    {
        const double rate = 44100.0;
        Result r;
        r.cpus = cpus;

        // Elsewhere's engine plays it live where it can, or Tracktion does
        const bool wasOwn = elsewhere::engine::isOwn();
        elsewhere::engine::setOwn (own);

        te::Engine engine ("Elsewhere Perf", nullptr, std::make_unique<Behaviour> (cpus));
        auto& hosted = engine.getDeviceManager().getHostedAudioDeviceInterface();
        elsewhere::engine::LivePlayback::install (engine);   // as the app does at launch

        if (generatedTracks > 0 && ! editFile.existsAsFile())
            generate (engine, editFile, generatedTracks);
        te::HostedAudioDeviceInterface::Parameters params;
        params.sampleRate = rate;
        params.blockSize = blockSize;
        params.inputChannels = 0;
        params.outputChannels = 2;
        hosted.initialise (params);
        hosted.prepareToPlay (rate, blockSize);

        {
            Project project (engine, editFile);
            auto& edit = project.getEdit();
            int tracks = 0, clips = 0;

            for (auto t : te::getAudioTracks (edit))
            {
                ++tracks;
                clips += t->getClips().size();

                // Play from the start, from files on disk (not the rendered proxies' wait)
                for (auto* c : t->getClips())
                    if (auto* a = dynamic_cast<te::AudioClipBase*> (c))
                        a->beginRenderingNewProxyIfNeeded();
            }

            // Let any background renders (warped copies, proxies) finish first
            for (int i = 0; i < 1200; ++i)
            {
                bool busy = false;

                for (auto t : te::getAudioTracks (edit))
                    for (auto* c : t->getClips())
                        if (auto* a = dynamic_cast<te::AudioClipBase*> (c))
                            busy = busy || a->isGeneratingPlaybackFile();

                if (! busy)
                    break;

                juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            }

            Playback transport (edit);
            transport.connect();
            transport.setPosition (0.0);

            // Like a plug-in: the host's playhead says it's playing, and the edit follows it
            Driver driver (hosted, edit, blockSize, rate, (int) (seconds * rate / blockSize));
            const auto blocksBefore = elsewhere::engine::LivePlayback::getNumBlocksPlayed();
            driver.startRealtimeThread (juce::Thread::RealtimeOptions().withPeriodMs (blockSize / rate * 1000.0));

            while (driver.isThreadRunning())
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

            const auto engineBlocks = elsewhere::engine::LivePlayback::getNumBlocksPlayed() - blocksBefore;
            // (Under too much load the device mutes a late buffer rather than play it, so not
            // every block reaches whichever engine is playing)
            r.onEngine = own && elsewhere::engine::LivePlayback::playsOnEngine (edit, &r.whyNotEngine) && engineBlocks > 0;
            r.engineBlocks = engineBlocks;
            r.workers = elsewhere::engine::LivePlayback::getWorkers (edit);

            if (own && ! r.onEngine && r.whyNotEngine.isEmpty())
                r.whyNotEngine = "the engine played none of it";


            if (cpus == 1)
                log << "transport playing " << (int) transport.isPlaying() << ", position " << juce::String (transport.getPosition(), 2)
                    << " s, context " << (int) transport.isConnected() << "\n";

            transport.stopAndDisconnect();

            auto times = driver.times;
            r.blocks = (int) times.size();
            r.budgetMs = blockSize / rate * 1000.0;

            if (! times.empty())
            {
                r.meanMs = std::accumulate (times.begin(), times.end(), 0.0) / (double) times.size();
                r.overruns = (int) std::count_if (times.begin(), times.end(), [&] (double t) { return t > r.budgetMs; });
                std::sort (times.begin(), times.end());
                r.p99Ms = times[(size_t) ((double) (times.size() - 1) * 0.99)];
                r.maxMs = times.back();
            }

            if (cpus == 1)
            {
                double firstClip = 1.0e9;
                for (auto t : te::getAudioTracks (edit))
                    for (auto* c : t->getClips())
                        firstClip = std::min (firstClip, c->getPosition().getStart().inSeconds());

                log << tracks << " audio tracks, " << clips << " clips (first at " << juce::String (firstClip, 2)
                    << " s); output peak " << juce::String (driver.peak, 3) << ", output device "
                    << (engine.getDeviceManager().getDefaultWaveOutDevice() != nullptr ? engine.getDeviceManager().getDefaultWaveOutDevice()->getName() : "none") << "\n";
            }
        }

        elsewhere::engine::setOwn (wasOwn);
        return r;
    }
}

int run (const juce::StringArray& args)
{
    auto i = args.indexOf ("--perf-test");
    auto outDir = juce::File (args[i + 2]);
    auto editFile = juce::File::isAbsolutePath (args[i + 1]) ? juce::File (args[i + 1]) : juce::File();

    if (args[i + 1].startsWith ("generated:"))
    {
        generatedTracks = std::max (1, args[i + 1].fromFirstOccurrenceOf (":", false, false).getIntValue());
        editFile = outDir.getChildFile ("Generated Project/Generated.elsewhere");
        editFile.getParentDirectory().deleteRecursively();
    }
    auto blockSize = args[i + 3].getIntValue() > 0 ? args[i + 3].getIntValue() : 256;
    auto seconds = args[i + 4].getDoubleValue() > 0 ? args[i + 4].getDoubleValue() : 20.0;

    juce::String log;
    log << "Playing " << editFile.getFileName() << " for " << seconds << " s, buffer " << blockSize << " at 44.1 kHz\n";

    // --strategies: every thread pool strategy, with all the CPUs
    std::vector<std::pair<int, int>> runs;   // CPUs, strategy (-1 = the engine's default)

    if (args.contains ("--strategies"))
        for (int strategy = 0; strategy < 6; ++strategy)
            runs.push_back ({ juce::SystemStats::getNumCpus(), strategy });
    else
        for (auto cpus : { 1, 2, 4, juce::SystemStats::getNumCpus() })
            runs.push_back ({ cpus, -1 });

    const char* strategyNames[] = { "conditionVariable", "realTime", "hybrid", "semaphore", "lightweightSemaphore", "lightweightSemHybrid" };

    // Each on Tracktion, then on Elsewhere's engine (--tracktion-engine or --own-engine for one)
    std::vector<bool> engines;

    if (! args.contains ("--own-engine"))       engines.push_back (false);
    if (! args.contains ("--tracktion-engine")) engines.push_back (true);

    for (auto [cpus, strategy] : runs)
    {
        if (strategy >= 0)
            te::EditPlaybackContext::setThreadPoolStrategy (strategy);

        for (auto own : engines)
        {
            auto r = measure (editFile, cpus, blockSize, seconds, own, log);

            if (strategy >= 0)
                log << strategyNames[strategy] << ": ";

            log << (own ? "engine    " : "Tracktion ")
                << juce::String (r.cpus).paddedLeft (' ', 2) << " CPUs (" << (own ? r.workers.first : r.cpus - 1) << " worker threads";

            if (own)
                log << ", " << r.workers.second << " real-time";

            log << "): mean " << juce::String (r.meanMs, 3) << " ms, 99% " << juce::String (r.p99Ms, 3) << " ms, worst "
                << juce::String (r.maxMs, 3) << " ms of " << juce::String (r.budgetMs, 2) << " ms; late "
                << r.overruns << "/" << r.blocks;

            if (own && ! r.onEngine)
                log << "  (Tracktion played it: " << r.whyNotEngine << ")";
            else if (own && r.engineBlocks < r.blocks)
                log << "  (" << (r.blocks - r.engineBlocks) << " didn't reach it: before its graph was in, or muted late)";

            log << "\n";
        }
    }

    outDir.createDirectory();
    outDir.getChildFile ("perf.txt").replaceWithText (log);
    std::cout << log;
    return 0;
}

//==============================================================================
namespace
{
    struct Row
    {
        juce::String song, test, engine, note;
        int block = 0, cpus = 0, late = 0, blocks = 0;
        double budgetMs = 0, meanMs = 0, p99Ms = 0, worstMs = 0, renderMs = 0, songSeconds = 0;

        juce::String key() const    { return song + "|" + test + "|" + juce::String (block) + "|" + juce::String (cpus) + "|" + engine; }

        static juce::String header()
        {
            return "song\ttest\tblock\tcpus\tengine\tmean_ms\tp99_ms\tworst_ms\tlate\tblocks\tbudget_ms\trender_ms\tsong_s\tnote";
        }

        juce::String line() const
        {
            juce::StringArray f { song, test, juce::String (block), juce::String (cpus), engine,
                                  juce::String (meanMs, 4), juce::String (p99Ms, 4), juce::String (worstMs, 4),
                                  juce::String (late), juce::String (blocks), juce::String (budgetMs, 3),
                                  juce::String (renderMs, 1), juce::String (songSeconds, 1), note };
            return f.joinIntoString ("\t");
        }

        static std::optional<Row> parse (const juce::String& text)
        {
            juce::StringArray f;
            f.addTokens (text, "\t", {});

            if (f.size() < 13 || f[0] == "song")
                return std::nullopt;

            Row r;
            r.song = f[0]; r.test = f[1]; r.block = f[2].getIntValue(); r.cpus = f[3].getIntValue(); r.engine = f[4];
            r.meanMs = f[5].getDoubleValue(); r.p99Ms = f[6].getDoubleValue(); r.worstMs = f[7].getDoubleValue();
            r.late = f[8].getIntValue(); r.blocks = f[9].getIntValue(); r.budgetMs = f[10].getDoubleValue();
            r.renderMs = f[11].getDoubleValue(); r.songSeconds = f[12].getDoubleValue(); r.note = f[13];
            return r;
        }
    };

    juce::String machine()
    {
        return juce::SystemStats::getCpuModel().trim() + ", " + juce::String (juce::SystemStats::getNumPhysicalCpus()) + " cores ("
                 + juce::String (juce::SystemStats::getNumCpus()) + " threads), " + juce::SystemStats::getOperatingSystemName();
    }

    juce::String ratio (double engine, double tracktion)
    {
        return tracktion > 0 ? juce::String (engine / tracktion, 2) + "x" : juce::String ("-");
    }
}

namespace
{
    struct Rendered
    {
        juce::AudioBuffer<float> audio;
        double rate = 44100.0;
    };

    Rendered readWav (const juce::File& f)
    {
        Rendered r;
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        if (std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f)); reader != nullptr)
        {
            r.rate = reader->sampleRate;
            r.audio.setSize (2, (int) reader->lengthInSamples);
            reader->read (&r.audio, 0, (int) reader->lengthInSamples, 0, true, true);
        }

        return r;
    }

    double toDb (double x)     { return x > 0 ? 20.0 * std::log10 (x) : -200.0; }

    /** How two renders of a song differ: the offset that lines them up best (a plug-in's latency
        handled differently would show here), then the difference, overall and second by second. */
    juce::String compare (const Rendered& a, const Rendered& b)
    {
        juce::String out;
        const int n = std::min (a.audio.getNumSamples(), b.audio.getNumSamples());

        if (n == 0)
            return "  nothing to compare\n";

        // The loudest two seconds, to line the two up on
        const int win = (int) (2 * a.rate);
        int loudest = 0;
        double most = 0;

        for (int s = 0; s + win <= n; s += win / 2)
            if (auto e = a.audio.getRMSLevel (0, s, win); e > most)
                most = e, loudest = s;

        int lag = 0;
        double best = 1.0e30;

        for (int l = -2048; l <= 2048; ++l)
        {
            double d = 0;

            for (int i = std::max (loudest, -l); i < std::min (loudest + win, n - std::max (l, 0)); i += 4)
            {
                auto x = a.audio.getSample (0, i) - b.audio.getSample (0, i + l);
                d += x * x;
            }

            if (d < best)
                best = d, lag = l;
        }

        double sig = 0, diff = 0, peakDiff = 0, peak = 0;
        std::vector<double> perSecond;
        const int sec = (int) a.rate;

        for (int c = 0; c < 2; ++c)
            for (int i = std::max (0, -lag); i < n - std::max (lag, 0); ++i)
            {
                auto x = a.audio.getSample (c, i), y = b.audio.getSample (c, i + lag);
                auto d = std::abs (x - y);
                sig += (double) x * x;
                diff += (double) d * d;
                peak = std::max (peak, (double) std::abs (x));
                peakDiff = std::max (peakDiff, (double) d);

                if ((size_t) (i / sec) >= perSecond.size())
                    perSecond.resize ((size_t) (i / sec) + 1, 0.0);

                perSecond[(size_t) (i / sec)] = std::max (perSecond[(size_t) (i / sec)], (double) d);
            }

        out << "  lined up at an offset of " << lag << " samples\n"
            << "  peak " << juce::String (toDb (peak), 1) << " dBFS; difference " << juce::String (toDb (std::sqrt (diff / std::max (sig, 1.0e-30))), 1)
            << " dB below the music, largest " << juce::String (toDb (peakDiff), 1) << " dBFS\n";

        juce::StringArray loud;

        for (size_t s = 0; s < perSecond.size(); ++s)
            if (toDb (perSecond[s]) > -60.0)
                loud.add (juce::String ((int) s) + " s (" + juce::String (toDb (perSecond[s]), 0) + ")");

        out << "  seconds differing by more than -60 dBFS: " << loud.size() << " of " << (int) perSecond.size();

        if (! loud.isEmpty())
            out << ": " << loud.joinIntoString (", ").substring (0, 600);

        return out + "\n";
    }
}

int songCheck (const juce::StringArray& args)
{
    const auto i = args.indexOf ("--song-check");
    const juce::File editFile (args[i + 1]);
    const juce::File outDir (args[i + 2]);
    const double liveSeconds = args.indexOf ("--live-seconds") >= 0 ? args[args.indexOf ("--live-seconds") + 1].getDoubleValue() : 30.0;
    outDir.createDirectory();

    juce::String log;
    log << "# " << editFile.getFileName() << "\n\n";
    double length = 0;

    // What's in it, and whether the engine plays it
    {
        elsewhere::engine::setOwn (true);
        te::Engine engine ("Elsewhere Song Check", std::make_unique<InlineUI>(), std::make_unique<Behaviour> (juce::SystemStats::getNumCpus()));
        elsewhere::engine::LivePlayback::install (engine);
        Project project (engine, editFile);
        auto& edit = project.getEdit();
        length = edit.getLength().inSeconds();

        log << "Length " << juce::String (length, 1) << " s, " << te::getAllTracks (edit).size() << " tracks\n";

        for (auto* t : te::getAllTracks (edit))
        {
            juce::StringArray plugins;

            for (auto* p : t->pluginList)
                plugins.add (p->getName() + (p->isEnabled() ? "" : " (off)"));

            int clips = 0;

            if (auto* c = dynamic_cast<te::ClipTrack*> (t))
                clips = c->getClips().size();

            log << "- " << t->getName() << " [" << (t->isAudioTrack() ? "audio" : t->isFolderTrack() ? "folder" : t->isMasterTrack() ? "master" : t->isTempoTrack() ? "tempo" : t->isMarkerTrack() ? "marker" : t->isChordTrack() ? "chord" : t->isArrangerTrack() ? "arranger" : "other") << "], " << clips << " clips: " << plugins.joinIntoString (", ") << "\n";
        }

        juce::String why;
        log << "\nPlays on the engine: " << (elsewhere::engine::LivePlayback::playsOnEngine (edit, &why) ? juce::String ("yes") : "no, " + why) << "\n";
    }

    // Rendered on both, then compared
    const auto renderSeconds = args.indexOf ("--render-seconds") >= 0 ? args[args.indexOf ("--render-seconds") + 1].getDoubleValue() : length;
    log << "\n## Render, " << juce::String (renderSeconds, 1) << " s\n";

    // --renders <n>: render that many times, the engines taking turns to go first
    const int renders = args.indexOf ("--renders") >= 0 ? std::max (1, args[args.indexOf ("--renders") + 1].getIntValue()) : 1;

    for (int pass = 0; pass < renders * 2; ++pass)
    {
        const bool own = (pass % 2 == 0) == ((pass / 2) % 2 == 0);
        const auto r = measureRender (editFile, renderSeconds, 512, own);
        log << (own ? "engine:    " : "Tracktion: ") << juce::String (r.ms / 1000.0, 2) << " s"
            << (own && ! r.onEngine ? " (Tracktion rendered it)" : "") << ", " << juce::String (r.seconds, 1) << " s long, peak " << juce::String (r.peak, 3)
            << (r.error.isNotEmpty() ? ", " + r.error : juce::String()) << "\n";
        editFile.getSiblingFile (own ? "render-engine.wav" : "render-tracktion.wav")
            .copyFileTo (outDir.getChildFile (own ? "render-engine.wav" : "render-tracktion.wav"));
    }

    log << compare (readWav (outDir.getChildFile ("render-engine.wav")), readWav (outDir.getChildFile ("render-tracktion.wav")));

    if (args.contains ("--no-live"))
    {
        outDir.getChildFile ("song-check.md").replaceWithText (log);
        std::cout << log;
        return 0;
    }

    // Played live, from the start
    log << "\n## Live, " << liveSeconds << " s from the start\n";
    int measurement = 0;

    for (auto block : { 256, 128 })
        for (auto cpus : { 1, 4, juce::SystemStats::getNumCpus() })
            for (auto own : (measurement++ % 2 == 0 ? std::vector<bool> { true, false } : std::vector<bool> { false, true }))
            {
                auto r = measure (editFile, cpus, block, liveSeconds, own, log);
                log << "block " << block << ", " << cpus << " CPUs, " << (own ? "engine:    " : "Tracktion: ") << "mean " << juce::String (r.meanMs, 3)
                    << " ms, 99% " << juce::String (r.p99Ms, 3) << ", worst " << juce::String (r.maxMs, 3) << " of " << juce::String (r.budgetMs, 2)
                    << ", late " << r.overruns << "/" << r.blocks;

                if (own && ! r.onEngine)
                    log << " (Tracktion played it: " << r.whyNotEngine << ")";

                log << "\n";
                std::cout << log.fromLastOccurrenceOf ("\nblock", true, false).trimStart() << std::flush;
            }

    outDir.getChildFile ("song-check.md").replaceWithText (log);
    std::cout << "\n" << log;
    return 0;
}

int benchmark (const juce::StringArray& args)
{
    const auto i = args.indexOf ("--benchmark");
    const juce::File outDir (args[i + 1]);
    const bool quick = args.contains ("--quick");
    const auto against = args.indexOf ("--against") >= 0 ? juce::File (args[args.indexOf ("--against") + 1]) : juce::File();

    std::vector<BenchSong> songs;

    if (quick)
        songs = { { "8 instruments", SongKind::instruments, 8 }, { "a mix of 16", SongKind::mix, 16 }, { "8 audio tracks", SongKind::audio, 8 } };
    else
        songs = { { "8 instruments", SongKind::instruments, 8 }, { "64 instruments", SongKind::instruments, 64 },
                  { "a mix of 32", SongKind::mix, 32 }, { "32 audio tracks", SongKind::audio, 32 } };

    // --only <part of a song's name>: just those songs, to look at one closely
    if (const auto o = args.indexOf ("--only"); o >= 0)
        songs.erase (std::remove_if (songs.begin(), songs.end(), [&] (const BenchSong& b)
                                     { return ! juce::String (b.name).containsIgnoreCase (args[o + 1]); }), songs.end());

    const std::vector<int> blockSizes = quick ? std::vector<int> { 256 } : std::vector<int> { 64, 256, 1024 };
    std::vector<int> cpuCounts = quick ? std::vector<int> { 1, juce::SystemStats::getNumCpus() }
                                       : std::vector<int> { 1, 4, juce::SystemStats::getNumCpus() };
    cpuCounts.erase (std::unique (cpuCounts.begin(), cpuCounts.end()), cpuCounts.end());
    const double liveSeconds = quick ? 4.0 : 10.0, renderSeconds = quick ? 10.0 : 60.0;

    outDir.createDirectory();
    juce::String log;
    std::vector<Row> rows;

    // The songs, made once
    {
        te::Engine engine ("Elsewhere Perf", nullptr, std::make_unique<Behaviour> (1));

        for (auto& song : songs)
        {
            auto file = benchSongFile (outDir, song);
            file.getParentDirectory().deleteRecursively();
            generateBench (engine, file, song);
        }
    }

    // The table, kept as it is (written after each song, so a run cut short keeps what it measured)
    auto writeTable = [&]
    {
        juce::StringArray tsv;
        tsv.add ("# " + machine() + (quick ? ", quick" : ""));
        tsv.add (Row::header());

        for (auto& r : rows)
            tsv.add (r.line());

        outDir.getChildFile ("benchmark.tsv").replaceWithText (tsv.joinIntoString ("\n") + "\n");
    };

    // Both engines played briefly first and not counted, so the first measurement isn't also
    // the one that pays for starting up (the system's clocks, caches and first allocations)
    if (! songs.empty())
    {
        const auto file = benchSongFile (outDir, songs.front());
        juce::String ignored;

        for (auto own : { false, true })
            measure (file, 1, blockSizes.front(), quick ? 1.0 : 3.0, own, ignored);
    }

    for (auto& song : songs)
    {
        const auto file = benchSongFile (outDir, song);
        std::cout << "Benchmark: " << song.name << std::endl;

        // Live: callbacks timed against their deadline, as a device would call them. Which engine
        // goes first alternates, so neither always plays straight after the other.
        int measurement = 0;

        for (auto block : blockSizes)
            for (auto cpus : cpuCounts)
            {
                const bool engineFirst = measurement++ % 2 == 1;

                for (auto second : { false, true })
                {
                    const bool own = engineFirst ? ! second : second;
                    juce::String ignored;
                    const auto r = measure (file, cpus, block, liveSeconds, own, ignored);
                    Row row;
                    row.song = song.name; row.test = "live"; row.block = block; row.cpus = cpus;
                    row.engine = own ? "engine" : "tracktion";
                    row.meanMs = r.meanMs; row.p99Ms = r.p99Ms; row.worstMs = r.maxMs;
                    row.late = r.overruns; row.blocks = r.blocks; row.budgetMs = r.budgetMs;

                    if (own && ! r.onEngine)
                        row.note = "Tracktion played it: " + r.whyNotEngine;

                    rows.push_back (row);
                }
            }

        // Rendered to a file, with every thread (the engine first, as Tracktion went first live
        // at the start of the song)
        for (auto own : { true, false })
        {
            const auto r = measureRender (file, renderSeconds, 512, own);
            Row row;
            row.song = song.name; row.test = "render"; row.block = 512; row.cpus = juce::SystemStats::getNumCpus();
            row.engine = own ? "engine" : "tracktion";
            row.renderMs = r.ms; row.songSeconds = renderSeconds;

            if (own && ! r.onEngine)
                row.note = "Tracktion rendered it";

            auto problem = r.error;

            if (problem.isEmpty() && (r.peak < 1.0e-4f || r.seconds < renderSeconds * 0.99))
                problem = "rendered " + juce::String (r.seconds, 2) + " s, peak " + juce::String (r.peak, 4);

            if (problem.isNotEmpty())
                row.note = (row.note.isNotEmpty() ? row.note + "; " : juce::String()) + problem;

            rows.push_back (row);
        }

        writeTable();
    }

    // And a summary to read

    std::map<juce::String, const Row*> byKey;
    for (auto& r : rows)
        byKey[r.key()] = &r;

    auto other = [&] (const Row& r) -> const Row*
    {
        auto k = r.song + "|" + r.test + "|" + juce::String (r.block) + "|" + juce::String (r.cpus) + "|tracktion";
        auto f = byKey.find (k);
        return f != byKey.end() ? f->second : nullptr;
    };

    log << "# Benchmark\n\n" << machine() << (quick ? " (quick)" : "") << "\n\n";
    log << "## Live: time per audio callback (mean and 99th percentile, ms), the engine against Tracktion\n\n";
    log << "| Song | Buffer | Threads | Tracktion mean | Engine mean | Engine / Tracktion | Tracktion 99% | Engine 99% | Late (T / E) |\n";
    log << "|---|---|---|---|---|---|---|---|---|\n";

    for (auto& r : rows)
        if (r.test == "live" && r.engine == "engine")
            if (auto* t = other (r))
                log << "| " << r.song << " | " << r.block << " | " << r.cpus << " | " << juce::String (t->meanMs, 3) << " | "
                    << juce::String (r.meanMs, 3) << " | " << ratio (r.meanMs, t->meanMs) << " | " << juce::String (t->p99Ms, 3)
                    << " | " << juce::String (r.p99Ms, 3) << " | " << t->late << " / " << r.late << " of " << r.blocks
                    << (r.note.isNotEmpty() ? " (" + r.note + ")" : juce::String()) << " |\n";

    log << "\n## Rendered to a file: time to render (ms), with every thread\n\n";
    log << "| Song | Length | Tracktion | Engine | Engine / Tracktion | Engine, times real time |\n|---|---|---|---|---|---|\n";

    for (auto& r : rows)
        if (r.test == "render" && r.engine == "engine")
            if (auto* t = other (r))
                log << "| " << r.song << " | " << juce::String (r.songSeconds, 0) << " s | " << juce::String (t->renderMs, 0) << " | "
                    << juce::String (r.renderMs, 0) << " | " << ratio (r.renderMs, t->renderMs) << " | "
                    << (r.renderMs > 0 ? juce::String (r.songSeconds * 1000.0 / r.renderMs, 1) + "x" : juce::String ("-"))
                    << (r.note.isNotEmpty() ? " (" + r.note + ")" : juce::String()) << " |\n";

    // Against an earlier run: the engine's times then and now, any much slower called out
    int slower = 0;

    if (against.existsAsFile())
    {
        std::map<juce::String, Row> before;
        juce::StringArray lines;
        lines.addLines (against.loadFileAsString());

        for (auto& l : lines)
            if (auto r = Row::parse (l))
                before[r->key()] = *r;

        log << "\n## Against " << against.getFileName() << ": the engine then and now\n\n";
        log << "| Song | Test | Buffer | Threads | Then | Now | Now / then |\n|---|---|---|---|---|---|---|\n";

        for (auto& r : rows)
        {
            if (r.engine != "engine")
                continue;

            auto f = before.find (r.key());

            if (f == before.end())
                continue;

            const auto then = r.test == "live" ? f->second.meanMs : f->second.renderMs;
            const auto now = r.test == "live" ? r.meanMs : r.renderMs;
            const bool much = then > 0 && now > then * 1.15;
            slower += much ? 1 : 0;
            log << "| " << r.song << " | " << r.test << " | " << r.block << " | " << r.cpus << " | " << juce::String (then, 3)
                << " | " << juce::String (now, 3) << " | " << ratio (now, then) << (much ? " slower" : "") << " |\n";
        }

        log << "\n" << slower << " more than 15% slower.\n";
    }

    outDir.getChildFile ("benchmark.md").replaceWithText (log);
    std::cout << log;
    return slower > 0 ? 2 : 0;
}

} // namespace elsewhere::PerfTest
