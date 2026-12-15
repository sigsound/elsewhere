// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../RenderPlan.h"
#include "RenderPlanning.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/**
    Runs renders (an export's mix and stems, a batch, mastering's renders) one after another,
    playing each through the engine when it can.

    Jobs are planned by the engine (RenderPlanning::plan from a RenderPlan::Spec) and carried
    in its terms (RenderPlanning::SongRender); Tracktion's render parameters are made from
    them inside, for what still takes them. A job the
    engine can play is played by it, on a thread of its own, and written as renders always have
    been (the same file formats, dither, normalising and loudness), but for a mono file (the
    song's two sides averaged) and trimmed silence (keeping the last sample of sound). A job it
    can't play yet (something in the song it doesn't play: a MIDI file, some clips only, or
    without devices) is
    handed to Tracktion's renderer instead, with the reason logged; so is every job while the
    engine is switched off (see OwnEngine.h).

    Message thread only, apart from Job::getProgress().
*/
class RenderQueue
{
public:
    class Job
    {
    public:
        enum class State
        {
            pending,        ///< not started yet
            active,         ///< rendering
            completed,      ///< written, see getFile()
            failed,         ///< see getError()
            cancelled
        };

        State getState() const                                  { return state; }
        juce::String getName() const                            { return planned.name; }
        /** What it renders, as the engine planned it. */
        const RenderPlanning::SongRender& getRender() const     { return render; }

        /** 0 to 1. From any thread. */
        float getProgress() const;

        juce::File getFile() const                              { return resultFile; }
        juce::String getError() const                           { return error; }

        /** Once it's started: whether the engine played it, and if not, why not. */
        bool playedByEngine() const                             { return byEngine; }
        juce::String whyNotByEngine() const                     { return whyNot; }

        /** Skips a pending job, or stops one that's rendering. */
        void cancel();

        struct Running;

    private:
        friend class RenderQueue;
        explicit Job (RenderPlanning::SongRender r)
            : render (std::move (r)), planned (RenderPlanning::tracktionJobFor (render)) {}

        RenderPlanning::SongRender render;
        te::PlannedRenderJob planned;       // Tracktion's parameters for it, for what still takes them
        std::atomic<State> state { State::pending };
        juce::File resultFile;
        juce::String error, whyNot;
        bool byEngine = false;
        std::atomic<bool> renderSucceeded { false };
        std::unique_ptr<te::ScopedTrackMuter> muteScope;

        mutable std::mutex runningLock;
        std::shared_ptr<Running> running;

        std::shared_ptr<Running> getRunning() const;
        std::shared_ptr<Running> setRunning (std::shared_ptr<Running>);

        JUCE_DECLARE_NON_COPYABLE (Job)
    };

    using JobPtr = std::shared_ptr<Job>;

    RenderQueue() = default;

    /** Cancels whatever's pending or rendering, and waits for it to stop. */
    ~RenderQueue();

    JobPtr addJob (RenderPlanning::SongRender);
    void addJobs (std::vector<RenderPlanning::SongRender>);

    /** Starts on the jobs in order. Safe to call again after adding more. */
    void start();
    void cancelAll();

    const std::vector<JobPtr>& getJobs() const      { return jobs; }
    bool hasFinished() const;
    float getTotalProgress() const;

    std::function<void (Job&)> onJobStarted;    ///< as each job starts
    std::function<void (Job&)> onJobFinished;   ///< as each job finishes
    std::function<void()> onFinished;           ///< once there's nothing left to do

    /** Renders some jobs and waits for them, keeping the message thread turning (for tests).
        Returns how many were played by the engine. */
    static int renderAndWait (const std::vector<RenderPlanning::SongRender>&, int timeoutMs = 60000);

    /** Has the engine do Tracktion's blocking renders to a file (a track's bounce and freeze,
        and the like) when it can play them, behind the same progress bar; the rest are left to
        Tracktion, with the reason logged. Once, at start-up. */
    static void installForFiles();

    /** One of those renders, now: false if the engine can't play it (Tracktion's to do), or
        true once it's done, with `error` set if it failed. */
    static bool renderToFile (const te::Renderer::Parameters&, const juce::String& description,
                              bool showProgress, juce::String& error);

    /** How many of those the engine has done (for tests). */
    static int getNumFileRendersByEngine();

    /** Renders one now, asked for in the engine's terms, behind a progress bar: planned and
        played by the engine (by Tracktion on its engine). The tracks asked for play as they
        sound whatever else is soloed or playing in scenes; the transport stops first. True if
        the file was written; if not, `error` says why. */
    static bool renderNow (te::Edit&, const RenderPlan::Spec&, const juce::String& description, juce::String& error);

    /** Measures some tracks' mix over a time (its loudest sample, its average level and how
        long it sounds), played by the engine when it can, else by Tracktion. Blocks, behind a
        progress bar. */
    static te::Renderer::Statistics measure (const juce::String& description, te::Edit&, te::TimeRange,
                                             const juce::BigInteger& tracks, int blockSize, double sampleRate);

    /** How many measures the engine has done (for tests). */
    static int getNumMeasuredByEngine();

private:
    std::vector<JobPtr> jobs;
    bool started = false;
    std::shared_ptr<bool> alive { std::make_shared<bool> (true) };

    void startNextJob();
    void jobFinished (Job&, bool ok, const juce::String& errorOrNothing);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RenderQueue)
};

} // namespace elsewhere::engine
