// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RenderQueue.h"
#include "OwnEngine.h"
#include "SongFromEdit.h"
#include "../Render.h"

#include <thread>

namespace elsewhere::engine
{
namespace
{
    /** One ditherer a channel, as renders have always dithered. */
    struct Ditherers
    {
        Ditherers (int num, int bitDepth) : each ((size_t) num)
        {
            for (auto& d : each)
                d.reset (bitDepth);
        }

        void apply (juce::AudioBuffer<float>& buffer, int numSamples)
        {
            for (int c = 0; c < buffer.getNumChannels(); ++c)
                each[(size_t) c].process (buffer.getWritePointer (c), numSamples);
        }

        std::vector<te::Ditherer> each;
    };

    /** Why the engine can't play a render like this yet, or nothing if it can. */
    juce::String whyNotForRender (const te::Renderer::Parameters& p)
    {
        if (! isOwn())                                  return "the engine is switched off";
        if (p.edit == nullptr || p.engine == nullptr)   return "no song";
        if (p.createMidiFile)                           return "a MIDI file";
        if (p.audioFormat == nullptr)                   return "no file format";
        if (p.realTimeRender)                           return "a render in real time";
        if (! p.allowedClips.isEmpty())                 return "a render of some clips only";
        if (! p.usePlugins)                             return "a render without devices";
        if (p.trimSilenceAtEnds)                        return "trimming silence";
        if (p.shouldNormaliseByRMS)                     return "normalising by RMS";
        if (p.wrapRemainder)                            return "a tail wrapped round to the start";
        if (p.mustRenderInMono)                         return "a mono render";
        if (p.time.getLength() <= te::TimeDuration())   return "nothing to render";

        if (! p.channelConfig.isEmpty())
        {
            const auto& c = p.channelConfig;

            if (c.getNumChannels() != 2 || c[0].indexInDevice != 0 || c[1].indexInDevice != 1)
                return "a render in other than stereo";
        }

        return {};
    }

    /** Reads a whole file through a loudness meter, as normalising to a loudness always has. */
    te::LoudnessMeter::Readings measureLoudness (juce::AudioFormatReader& reader)
    {
        const int blockSize = 16384;
        const auto numChannels = (int) reader.numChannels;

        te::LoudnessMeter meter;
        meter.prepare (reader.sampleRate, numChannels, blockSize);
        juce::AudioBuffer<float> buffer (numChannels, blockSize);

        for (juce::int64 pos = 0; pos < reader.lengthInSamples;)
        {
            auto num = (int) std::min ((juce::int64) blockSize, reader.lengthInSamples - pos);
            reader.read (&buffer, 0, num, pos, true, numChannels > 1);
            meter.process (buffer.getArrayOfReadPointers(), numChannels, num);
            pos += num;
        }

        meter.flush();
        return meter.getReadings();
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
    static std::unique_ptr<EngineRender> start (const te::Renderer::Parameters& p, Done done, juce::String& whyNot)
    {
        whyNot = whyNotForRender (p);

        if (whyNot.isNotEmpty())
            return {};

        SongChoices choices;

        if (! p.tracksToDo.isZero())
            choices.tracks = te::toTrackArray (*p.edit, p.tracksToDo);

        choices.keepPlaying = p.tracksToProcessWhileMuted;
        choices.outputDevices = p.useMasterPlugins;

        Song song;
        TempoMap tempo;

        if (! songFromEdit (*p.edit, song, tempo, whyNot, choices))
            return {};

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
        s.audioDuration = (float) ((double) written / r.sampleRateForAudio);
        return s;
    }

private:
    te::Renderer::Parameters target, r;
    std::unique_ptr<te::Edit::ScopedRenderStatus> renderStatus;
    std::unique_ptr<HostedPluginsRendering> hosted;     // (made before the session, so it goes after it)
    Render::Session session;
    std::unique_ptr<juce::TemporaryFile> intermediate;
    std::unique_ptr<te::AudioFileWriter> writer;
    bool normalising = false;
    Done done;
    std::thread thread;
    std::atomic<bool> cancelled { false };
    std::atomic<float> progress { 0.0f };
    float peak = 0.0001f;
    double rmsTotal = 0.0;
    int rmsNum = 0;
    juce::int64 written = 0, rangeSamples = 0;

    explicit EngineRender (const te::Renderer::Parameters& p) : target (p), r (p) {}

    bool prepare (const Song& song, const TempoMap& tempo, juce::String& whyNot)
    {
        renderStatus = std::make_unique<te::Edit::ScopedRenderStatus> (*r.edit, false);

        Render::Options o;
        o.sampleRate = r.sampleRateForAudio;
        o.blockSize = r.blockSizeForAudio;
        o.startSeconds = r.time.getStart().inSeconds();
        o.endSeconds = r.time.getEnd().inSeconds();
        o.tailSeconds = r.endAllowance.inSeconds();
        o.numChannels = 2;
        o.transport = transportStateOf (*r.edit);

        std::string error;
        hosted = std::make_unique<HostedPluginsRendering> (song);

        if (! session.prepare (song, tempo, o, error))
        {
            whyNot = error;
            return false;
        }

        hosted->flush (o.sampleRate, o.blockSize);

        rangeSamples = te::toSamples (r.time.getLength(), r.sampleRateForAudio) + session.getLatencySamples();

        // Only measuring: nothing's written
        if (r.destFile == juce::File())
            return true;

        // Normalising renders to a float file first, then writes the file asked for from it
        if (r.shouldNormalise || r.shouldNormaliseByLUFS)
        {
            normalising = true;
            r.audioFormat = r.engine->getAudioFileFormatManager().getFrozenFileFormat();
            intermediate = std::make_unique<juce::TemporaryFile> (r.destFile.withFileExtension (r.audioFormat->getFileExtensions()[0]));
            r.destFile = intermediate->getFile();
            r.shouldNormalise = false;
            r.shouldNormaliseByLUFS = false;
        }

        te::AudioFileUtils::addBWAVStartToMetadata (r.metadata, te::toSamples (r.time.getStart(), r.sampleRateForAudio));

        writer = std::make_unique<te::AudioFileWriter> (te::AudioFile (*r.engine, r.destFile), r.audioFormat, 2, r.sampleRateForAudio,
                                                        r.bitDepth, r.metadata, r.quality, te::ChannelConfiguration::stereo().toChannelSet());

        if (! writer->isOpen())
            writer = std::make_unique<te::AudioFileWriter> (te::AudioFile (*r.engine, r.destFile), r.audioFormat, 2, r.sampleRateForAudio,
                                                            r.bitDepth, r.metadata, r.quality);

        if (! writer->isOpen())
        {
            whyNot = "the file can't be written";      // Tracktion says so in its own words
            return false;
        }

        return true;
    }

    void run()
    {
        juce::FloatVectorOperations::disableDenormalisedNumberSupport();

        Ditherers ditherers (2, r.bitDepth);
        const bool dither = r.ditheringEnabled && r.bitDepth < 32;
        bool writeFailed = false;
        std::string error;

        const bool ok = session.run ([&] (float* const* channels, int numChannels, int num)
        {
            if (cancelled)
                return false;

            juce::AudioBuffer<float> buffer (channels, numChannels, num);

            if (dither)
                ditherers.apply (buffer, num);

            peak = std::max (peak, buffer.getMagnitude (0, num));

            for (int c = numChannels; --c >= 0;)
            {
                rmsTotal += buffer.getRMSLevel (c, 0, num);
                ++rmsNum;
            }

            if (num > 0 && writer != nullptr && ! writer->appendBuffer (buffer, num))
            {
                writeFailed = true;
                return false;
            }

            written += num;
            auto p = (float) written / (float) std::max ((juce::int64) 1, rangeSamples);
            progress = juce::jlimit (0.0f, 1.0f, normalising ? p * 0.9f : p);
            return true;
        }, error);

        if (writer != nullptr)
            writer->closeForWriting();

        hosted->finish();       // hosted plug-ins back to playing in real time, as soon as it's over

        if (cancelled)
        {
            if (writer != nullptr)
                r.destFile.deleteFile();

            return done (false, "Cancelled");
        }

        if (writeFailed)
            return done (false, "Couldn't write to target file");

        if (! ok)
            return done (false, error);

        if (normalising)
        {
            juce::String problem;

            if (! normalise (problem))
                return done (false, problem);
        }

        progress = 1.0f;
        done (true, {});
    }

    /** Writes the file asked for from the float one, at the gain that brings it to its level. */
    bool normalise (juce::String& problem)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*target.engine, r.destFile));

        if (reader == nullptr)
        {
            problem = "Couldn't read intermediate file";
            return false;
        }

        te::AudioFileWriter out (te::AudioFile (*target.engine, target.destFile), target.audioFormat, (int) reader->numChannels,
                                 target.sampleRateForAudio, target.bitDepth, target.metadata, target.quality, reader->getChannelLayout());

        if (! out.isOpen())
        {
            problem = "Couldn't write to target file";
            return false;
        }

        progress = 0.96f;
        float gain = 1.0f;

        if (target.shouldNormaliseByLUFS)
        {
            const auto readings = measureLoudness (*reader);
            progress = 0.98f;

            // Nothing passed the loudness gates: there's no level to bring it to
            if (readings.integratedValid)
            {
                auto gainDb = target.normaliseToLevelDb - readings.integratedLufs;

                if (target.limitTruePeak && readings.truePeakDb > te::LoudnessMeter::silenceFloorDb)
                    gainDb = std::min (gainDb, target.truePeakCeilingDb - readings.truePeakDb);

                gain = juce::jlimit (0.0f, 100.0f, te::dbToGain (gainDb));
            }
        }
        else if (target.shouldNormalise)
        {
            gain = juce::jlimit (0.0f, 100.0f, te::dbToGain (target.normaliseToLevelDb) * (1.0f / (peak * 1.005f + 2.0f / 32768.0f)));
        }

        Ditherers ditherers ((int) reader->numChannels, target.bitDepth);
        const int blockSize = 16384;
        juce::AudioBuffer<float> buffer ((int) reader->numChannels, blockSize + 256);

        for (juce::int64 pos = 0; pos < reader->lengthInSamples;)
        {
            if (cancelled)
            {
                problem = "Cancelled";
                return false;
            }

            auto num = (int) std::min ((juce::int64) blockSize, reader->lengthInSamples - pos);
            reader->read (&buffer, 0, num, pos, true, reader->numChannels > 1);
            buffer.applyGain (0, num, gain);

            if (target.ditheringEnabled && target.bitDepth < 32)
                ditherers.apply (buffer, num);

            if (! out.appendBuffer (buffer, num))
            {
                problem = "Couldn't write to target file";
                return false;
            }

            pos += num;
        }

        return true;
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

RenderQueue::JobPtr RenderQueue::addJob (te::PlannedRenderJob planned)
{
    JUCE_ASSERT_MESSAGE_THREAD
    jobs.push_back (JobPtr (new Job (std::move (planned))));
    return jobs.back();
}

void RenderQueue::addJobs (std::vector<te::PlannedRenderJob> planned)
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
            te::AudioFile (params.edit->engine, params.destFile).deleteFile();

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
        running->engine = EngineRender::start (params, done, whyNot);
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

        task.render = EngineRender::start (p, [&task] (bool ok, juce::String problem)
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

int RenderQueue::renderAndWait (const std::vector<te::PlannedRenderJob>& planned, int timeoutMs)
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
