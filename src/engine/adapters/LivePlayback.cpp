// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "LivePlayback.h"
#include "OwnEngine.h"
#include "SongFromEdit.h"
#include "../Graph.h"
#include "../SongGraph.h"
#include "../TempoMap.h"

#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>

#include <map>

namespace elsewhere::engine
{
namespace
{
    std::atomic<int64_t> blocksPlayed { 0 };

    /** Why the engine can't play an edit live, beyond what songFromEdit() refuses; empty if
        it can. */
    juce::String whyNotLive (te::Edit& edit)
    {
        if (! isOwn())
            return "the engine is switched off";

        if (edit.getIsPreviewEdit())
            return "a preview";

        auto* main = edit.engine.getDeviceManager().getDefaultWaveOutDevice();

        for (auto t : te::getAllTracks (edit))
        {
            te::TrackOutput* output = nullptr;

            if (auto at = dynamic_cast<te::AudioTrack*> (t))
                output = &at->getOutput();
            else if (auto ft = dynamic_cast<te::FolderTrack*> (t))
                output = ft->getOutput();

            if (output != nullptr && output->getDestinationTrack() == nullptr)
                if (auto* device = output->getOutputDevice (false); device != nullptr && device != main)
                    return "a track sent to another output (" + device->getName() + ")";
        }

        for (auto* input : edit.getAllInputDevices())
            if (! input->getTargets().isEmpty())
                return "a track playing an input (" + input->getInputDevice().getName() + ")";

        return {};
    }

    //==============================================================================
    /** One song as the engine plays it live: the player that runs on the audio thread, and
        the song and graph it was last given. Kept while any of Tracktion's graphs for the
        edit holds it, so a new graph (Tracktion rebuilds often) carries on where the last one
        was, devices and all. Main thread, apart from process(). */
    class LiveSong : private juce::ValueTree::Listener,
                     private juce::AsyncUpdater,
                     private juce::Timer
    {
    public:
        explicit LiveSong (te::Edit& e) : edit (e), state (e.state)
        {
            state.addListener (this);
            startTimer (500);
        }

        ~LiveSong() override
        {
            state.removeListener (this);
            cancelPendingUpdate();
            stopTimer();
        }

        /** Describes the song and hands its graph over; false, with the reason, if the
            engine can't play it. */
        bool build (double sampleRate, int blockSize, juce::String& whyNot)
        {
            whyNot = whyNotLive (edit);

            if (whyNot.isNotEmpty())
                return false;

            Song newSong;
            TempoMap newTempo;
            SongChoices choices;
            choices.meters = true;

            if (! songFromEdit (edit, newSong, newTempo, whyNot, choices))
                return false;

            const ProcessSpec newSpec { sampleRate, std::max (1, blockSize), Playback (edit).getPosition().inSeconds() };
            std::string error;
            auto newGraph = SongGraph::build (newSong, newSpec, player.getPrepared(), error);

            if (newGraph == nullptr || ! player.setGraph (*newGraph, newSpec, error))
            {
                whyNot = error;
                return false;
            }

            song = std::move (newSong);
            tempo = std::move (newTempo);
            graph = std::move (newGraph);
            spec = newSpec;
            latency = player.getLatestPlan()->getLatencySamples();
            player.collectGarbage();
            return true;
        }

        int getLatencySamples() const noexcept  { return latency; }

        /** Plays a block on the audio thread. */
        void process (float* const* channels, int numChannels, int numSamples, int64_t startSample,
                      te::TimeRange editTime, bool playing, bool jumped) noexcept
        {
            ProcessContext ctx;
            ctx.audio = { channels, numChannels, numSamples };
            ctx.numSamples = numSamples;
            ctx.startSample = startSample;
            ctx.startSeconds = editTime.getStart().inSeconds();
            ctx.endSeconds = playing ? editTime.getEnd().inSeconds() : ctx.startSeconds;
            ctx.playing = playing;
            ctx.jumped = jumped;
            ctx.tempo = &tempo;
            player.process (ctx);
            blocksPlayed.fetch_add (1, std::memory_order_relaxed);
        }

    private:
        te::Edit& edit;
        juce::ValueTree state;
        Player player;
        Song song;
        TempoMap tempo;
        std::unique_ptr<Graph> graph;
        ProcessSpec spec;
        int latency = 0;

        // Muting, soloing and switching tracks or devices on and off don't make Tracktion
        // build a new graph (its own reads them as it plays); the engine's graph is built
        // with them, so it builds a new one itself
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier& id) override
        {
            if (id == te::IDs::mute || id == te::IDs::solo || id == te::IDs::soloIsolate
                || id == te::IDs::process || id == te::IDs::enabled)
                triggerAsyncUpdate();
        }

        void handleAsyncUpdate() override
        {
            juce::String whyNot;

            // If it can't play any more, Tracktion's next graph is its own
            if (! build (spec.sampleRate, spec.maxBlockSize, whyNot))
                edit.restartPlayback();
        }

        void timerCallback() override   { player.collectGarbage(); }
    };

    /** Each edit's live song, while one of Tracktion's graphs holds it. Main thread. */
    std::map<te::Edit*, std::weak_ptr<LiveSong>>& liveSongs()
    {
        static std::map<te::Edit*, std::weak_ptr<LiveSong>> songs;
        return songs;
    }

    //==============================================================================
    /** Where the engine's song sits in Tracktion's graph: every track and the song's output
        chain, playing into the main output. */
    class LiveSongNode final : public tracktion::graph::Node,
                               public te::TracktionEngineNode
    {
    public:
        LiveSongNode (te::ProcessState& ps, std::shared_ptr<LiveSong> s, size_t id)
            : TracktionEngineNode (ps), song (std::move (s)), nodeID (id)
        {
        }

        ~LiveSongNode() override
        {
            // Tracktion lets go of its graphs on the main thread, where the song has to go
            if (! juce::MessageManager::getInstance()->isThisTheMessageThread())
                juce::MessageManager::callAsync ([s = std::move (song)] {});
        }

        tracktion::graph::NodeProperties getNodeProperties() override
        {
            tracktion::graph::NodeProperties props;
            props.hasAudio = true;
            props.numberOfChannels = 2;
            props.latencyNumSamples = song->getLatencySamples();
            props.nodeID = nodeID;
            return props;
        }

        std::vector<tracktion::graph::Node*> getDirectInputNodes() override   { return {}; }
        bool isReadyToProcess() override                                        { return true; }
        void prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo&) override {}

        void process (ProcessContext& pc) override
        {
            auto buffer = tracktion::graph::toAudioBuffer (pc.buffers.audio);
            auto& playHead = getPlayHead();
            song->process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), buffer.getNumSamples(),
                           getTimelineSampleRange().getStart(), getEditTimeRange(),
                           playHead.isPlaying(), getPlayHeadState().didPlayheadJump());
        }

    private:
        std::shared_ptr<LiveSong> song;
        size_t nodeID;
    };

    std::shared_ptr<LiveSong> liveSongFor (te::Edit& edit)
    {
        auto& songs = liveSongs();

        for (auto i = songs.begin(); i != songs.end();)
            i = i->second.expired() ? songs.erase (i) : std::next (i);

        if (auto existing = songs[&edit].lock())
            return existing;

        auto s = std::make_shared<LiveSong> (edit);
        songs[&edit] = s;
        return s;
    }

    std::unique_ptr<tracktion::graph::Node> nodeFor (te::Edit& edit, const te::CreateNodeParams& params)
    {
        auto song = liveSongFor (edit);
        juce::String whyNot;

        if (! song->build (params.sampleRate, params.blockSize, whyNot))
            return {};

        return std::make_unique<LiveSongNode> (params.processState, std::move (song),
                                               (size_t) std::hash<const void*>() (&edit) ^ 0x5f3759df);
    }
}

//==============================================================================
void LivePlayback::install (te::Engine&)
{
    te::EditNodeBuilder::nodeForTracksAndMaster = [] (te::Edit& edit, const te::CreateNodeParams& params)
    {
        return nodeFor (edit, params);
    };
}

bool LivePlayback::playsOnEngine (te::Edit& edit, juce::String* whyNot)
{
    juce::String reason = whyNotLive (edit);

    if (reason.isEmpty())
    {
        Song song;
        TempoMap tempo;
        SongChoices choices;
        choices.meters = true;
        songFromEdit (edit, song, tempo, reason, choices);
    }

    if (whyNot != nullptr)
        *whyNot = reason;

    return reason.isEmpty();
}

int64_t LivePlayback::getNumBlocksPlayed() noexcept
{
    return blocksPlayed.load (std::memory_order_relaxed);
}

} // namespace elsewhere::engine
