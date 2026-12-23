// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "../RealtimeThread.h"
#include "LivePlayback.h"
#include "SongState.h"
#include "EditTransport.h"
#include "AutomationWriting.h"
#include "../../LambdaTimer.h"
#include "../BeatClock.h"
#include "../Lagrange.h"
#include "EditSongWriter.h"
#include "OwnEngine.h"
#include "Recording.h"
#include "Launching.h"
#include "LiveMidiInputNode.h"
#include "InputSettings.h"
#include "MidiIntakeHost.h"
#include "MidiSendingHost.h"
#include "RecordedMidiPlacement.h"
#include "SongFromEdit.h"
#include "../Click.h"
#include "../Graph.h"
#include "../LiveInputs.h"
#include "../LiveCallback.h"
#include "../LiveTiming.h"
#include "Meters.h"
#include "../TransportPlan.h"
#include "../BlockState.h"
#include "../../io/adapters/DeviceLayer.h"
#include "../InputRouting.h"
#include "../SongGraph.h"
#include "../TempoMap.h"
#include "../Transport.h"
#include "../Values.h"
#include "../../devices/DeviceBase.h"
#include "VolumeAndPanPlugin.h"
#include "HostedPlugin.h"

#include <mutex>

#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>
#include <tracktion_engine/playback/graph/tracktion_ClickNode.h>

#include <map>
#include <set>
#include <shared_mutex>
#include <thread>

namespace elsewhere::engine
{
namespace
{
    std::atomic<int64_t> blocksPlayed { 0 }, clickBlocksPlayed { 0 }, blocksTimed { 0 }, blocksStepped { 0 };
    std::atomic<int> startsPlanned { 0 }, movesPlanned { 0 }, playHeadsSetUp { 0 };

    /** What the engine's transport plan reads of a song. */
    TransportPlan::Song transportSongOf (te::TransportControl& tc)
    {
        auto& edit = tc.edit;
        auto& tempo = edit.tempoSequence;
        TransportPlan::Song song;
        const auto brace = loopBraceOf (edit);
        song.position = putPositionOf (edit);
        song.looping = brace.looping;
        song.punching = brace.punching;
        song.loopStart = brace.start;
        song.loopEnd = brace.end;
        song.countInBeats = edit.getNumCountInBeats();
        song.toBeats = [&tempo] (double t) { return tempo.toBeats (te::TimePosition::fromSeconds (t)).inBeats(); };
        song.toTime = [&tempo] (double b) { return tempo.toTime (te::BeatPosition::fromBeats (b)).inSeconds(); };
        return song;
    }

    /** Where the play head moves, as the engine decides. */
    struct EngineMoves final : te::TransportControl::HostMoves
    {
        te::TimePosition moveTo (te::TransportControl& tc, te::TimePosition requested) override
        {
            movesPlanned.fetch_add (1, std::memory_order_relaxed);
            return te::TimePosition::fromSeconds (TransportPlan::moveTo (transportSongOf (tc), isPlayingNow (tc.edit), requested.inSeconds()));
        }

        te::TimePosition afterRecording (te::TransportControl& tc, te::TimePosition stoppedAt, te::TimePosition loopedAt, bool discarded) override
        {
            movesPlanned.fetch_add (1, std::memory_order_relaxed);
            return te::TimePosition::fromSeconds (TransportPlan::afterRecording (transportSongOf (tc), timeWhenStarted (tc.edit),
                                                                                 stoppedAt.inSeconds(), loopedAt.inSeconds(), discarded));
        }
    };
    std::atomic<int64_t> declinedNotLive { 0 }, declinedNoGraph { 0 }, declinedOther { 0 };

    /** Why each graph the engine couldn't play was so (main thread, for tests). */
    juce::StringArray& failedBuilds()
    {
        static juce::StringArray list;
        return list;
    }

    /** Why the engine can't play an edit live, beyond what songFromEdit() refuses; empty if
        it can. */
    juce::String whyNotLive (te::Edit& edit)
    {
        if (! isOwn())
            return "the engine is switched off";

        if (edit.getIsPreviewEdit())
            return "a preview";

        // (a track sent to another output, audio or MIDI, plays there through the engine, and
        // so does a track played into another, unless it's recorded there: as the song has it
        // where there's no context of Tracktion's, holding no instances of the inputs)
        if (edit.getCurrentPlaybackContext() == nullptr)
        {
            for (auto& routes : edits::songInputRoutes (edit))
            {
                auto& device = *routes.device;

                if (! device.isTrackDevice())
                    continue;

                for (auto& [target, armed] : routes.targets)
                    if (armed)
                        return "a track recorded on another (" + device.getName() + ")";

                if (! routes.targets.empty() && ! device.isEnabled())
                    return "a track played into another that isn't sending (" + device.getName() + ")";
            }

            return {};
        }

        for (auto* input : edit.getAllInputDevices())
        {
            auto& device = input->getInputDevice();

            if (! device.isTrackDevice())
                continue;

            for (auto target : input->getTargets())
                if (input->isRecordingEnabled (target))
                    return "a track recorded on another (" + device.getName() + ")";

            if (! input->getTargets().isEmpty() && ! device.isEnabled())
                return "a track played into another that isn't sending (" + device.getName() + ")";
        }

        return {};
    }

    //==============================================================================
    /** What one of a track's live inputs brought in for one block, handed from where Tracktion plays
        it to the track in the engine's graph. Written and read on the audio thread. */
    struct LiveInputSlot
    {
        explicit LiveInputSlot (int channels) : audio ((size_t) std::max (0, channels)) {}

        std::vector<std::vector<float>> audio;
        int numChannels = 0, numSamples = 0;
        MidiBuffer midi;
        int64_t block = -1;     // the block it was filled for
    };

    //==============================================================================
    /** What a track's clips play through on their own, as Tracktion plays them: silenced
        (fading out over a block) while something records over them, and straight back
        afterwards. It reads only the track's ClipsMuting, which the takes recording onto the
        track count themselves in and out of, and which it holds, so a take finishing (or the
        inputs being made again) never leaves it reading what's gone. */
    class ClipsGate final : public Processor
    {
    public:
        explicit ClipsGate (std::shared_ptr<const Recording::ClipsMuting> m) : muting (std::move (m)) {}

        void process (ProcessContext& ctx) override
        {
            const bool playingNow = ! muting->muted();

            const bool justMuted = wasPlaying && ! playingNow;
            wasPlaying = playingNow;

            if (! wasPlaying && ! justMuted)
            {
                for (int c = 0; c < ctx.audio.numChannels; ++c)
                    std::fill (ctx.audio.channel (c), ctx.audio.channel (c) + ctx.numSamples, 0.0f);

                if (ctx.midi != nullptr)
                    ctx.midi->clear();
            }
            else if (justMuted && ctx.audio.numChannels > 0)
            {
                juce::AudioBuffer<float> b (ctx.audio.channels, ctx.audio.numChannels, ctx.numSamples);
                b.applyGainRamp (0, ctx.numSamples, 1.0f, 0.0f);
            }
        }

    private:
        std::shared_ptr<const Recording::ClipsMuting> muting;
        bool wasPlaying = true;
    };

    /** One of a track's live inputs in the engine's graph: what it brought in this block,
        as Tracktion played it. */
    class LiveSource final : public Processor
    {
    public:
        LiveSource (std::shared_ptr<LiveInputSlot> s, const std::atomic<int64_t>& b)
            : slot (std::move (s)), block (b)
        {
        }

        void process (ProcessContext& ctx) override
        {
            if (slot == nullptr || slot->block != block.load (std::memory_order_relaxed))
                return;

            const auto num = std::min (ctx.numSamples, slot->numSamples);

            for (int c = 0; c < std::min (ctx.audio.numChannels, slot->numChannels); ++c)
                juce::FloatVectorOperations::add (ctx.audio.channel (c), slot->audio[(size_t) c].data(), num);

            if (ctx.midi != nullptr)
                ctx.midi->append (slot->midi);
        }

    private:
        std::shared_ptr<LiveInputSlot> slot;
        const std::atomic<int64_t>& block;
    };

    //==============================================================================
    /** The device's input channels as the engine reads them, handed over by Tracktion's
        device manager for each block, one for each engine (kept, as the device manager may
        tell it at any time while it runs). */
    struct EngineInputs final : public te::DeviceManager::InputListener
    {
        LiveInputs inputs;

        void inputBlock (const float* const* channels, int numChannels, int numSamples) override
        {
            inputs.setBlock (channels, numChannels, numSamples);

            if (channels != nullptr)
                Meters::feedInputs (inputs);
        }
    };

    LiveInputs& liveInputsForEngine (te::Engine& engine);

    std::atomic<int64_t> songGuestBlocks { 0 }, songGuestMutedBlocks { 0 }, hostDrivenBlocks { 0 };
    std::atomic<int64_t> songGraphsFromTracktion { 0 }, inputRebuilds { 0 }, songRebuildsAlone { 0 };
    std::atomic<bool> songsRebuiltAlone { true };
    std::atomic<bool> muteLateBlocks { true };
    std::atomic<bool> inputsSkippedWhenUnused { true };
    std::atomic<int> planLatenciesCompared { 0 }, planLatencyDifferences { 0 };
    std::atomic<int> planOutputsCompared { 0 }, planOutputDifferences { 0 };
    std::atomic<int64_t> inputsHandedBlocks { 0 }, inputsSkippedBlocks { 0 };
    std::atomic<int> stallMicroseconds { 0 };
    std::atomic<bool> declineEveryBlock { false };   // (tests: Tracktion's graph plays every song)   // (tests: makes each block run late)

    /** The song played through a device on the device layer, with the engine on: the engine
        hands each block to Tracktion's device manager itself, in pieces no longer than the
        device's own blocks, with the engine's reading of the inputs set for each piece; and
        when a block took longer than it lasts it lets the next one go silent to catch up
        (unless recording, when every sample's kept). With the engine off, JUCE's device
        manager plays it as before. Device thread, apart from starting and stopping. */
    /** The songs the engine plays, each played its piece by the engine itself, Tracktion's
        context told to leave it alone (defined further on). Device thread. */
    void playGuestSongs (te::Engine&, float* const* outs, int numOuts, int numSamples) noexcept;

    class EngineSongGuest final : public LiveCallback::Guest
    {
    public:
        EngineSongGuest (te::Engine& e) : engine (e) {}

        std::atomic<bool> putInLate { false };   // put in for a device already playing
        std::atomic<int> songsHeld { 0 };        // the engine's songs it holds with no context

        void setDevice (juce::AudioIODevice& d, juce::AudioIODeviceCallback* juceCallback)
        {
            device = &d;
            juceManager = juceCallback;
        }

        void starting (const LiveCallback::Setup& s) override
        {
            setup = s;
            late = false;
            liveInputs = &liveInputsForEngine (engine);

            if (juceManager != nullptr)
                juceManager->audioDeviceAboutToStart (device);
        }

        void process (const float* const* ins, int numIns, float* const* outs, int numOuts, int n, std::uint64_t ns) override
        {
            juce::AudioIODeviceCallbackContext context;
            context.hostTimeNs = ns != 0 ? &ns : nullptr;

            // (a device its engine's device manager no longer plays through, still running, as one
            // is with the hosted interface taken over: nothing played, as the interface plays the
            // songs, so none's played on two threads at once)
            if (engine.getDeviceManager().isHostedAudioDeviceInterfaceInUse()
                 || engine.getDeviceManager().deviceManager.getCurrentAudioDevice() != device)
                return;

            // (put in for a device already playing, as the app's is: the engine plays through it
            // only while it holds a song itself; anything else goes on as it did, through JUCE's
            // device manager and Tracktion's)
            if (putInLate.load (std::memory_order_relaxed) && songsHeld.load (std::memory_order_relaxed) == 0)
            {
                if (juceManager != nullptr)
                    juceManager->audioDeviceIOCallbackWithContext (ins, numIns, outs, numOuts, n, context);

                return;
            }

            if (! isOwn() || liveInputs == nullptr)
            {
                if (juceManager != nullptr)
                    juceManager->audioDeviceIOCallbackWithContext (ins, numIns, outs, numOuts, n, context);

                return;
            }

            // The last block ran late: this one's silent, to catch up (the outputs are clear)
            if (late && muteLateBlocks.load (std::memory_order_relaxed))
            {
                late = false;
                songGuestMutedBlocks.fetch_add (1, std::memory_order_relaxed);
                return;
            }

            const auto began = std::chrono::steady_clock::now();
            auto& dm = engine.getDeviceManager();
            const int pieceSize = setup.blockSize > 0 ? setup.blockSize : n;
            juce::FloatVectorOperations::disableDenormalisedNumberSupport();

            numIns = std::min (numIns, (int) inPieces.size());
            numOuts = std::min (numOuts, (int) outPieces.size());

            // Each piece played by the engine itself (the outputs come cleared): Tracktion's
            // device manager only does what's still its around the songs' blocks
            for (int start = 0; start < n; start += pieceSize)
            {
                const int num = std::min (pieceSize, n - start);
                pieces (ins, numIns, start, inPieces);
                pieces (outs, numOuts, start, outPieces);
                liveInputs->setBlock (inPieces.data(), numIns, num);
                Meters::feedInputs (*liveInputs);

                // The inputs handed to Tracktion's only while one of its graphs played the
                // last piece (a song the engine declined, or one it doesn't play): the engine
                // reads, meters and records them itself
                const bool handInputs = graphPlayedLast || ! inputsSkippedWhenUnused.load (std::memory_order_relaxed);

                // The engine's songs played by the engine itself first; the device manager's turn
                // leaves them alone
                if (! dm.isHostSuspended())
                    playGuestSongs (engine, outPieces.data(), numOuts, num);

                if (dm.hostBlockStarting (inPieces.data(), numIns, num, handInputs))
                {
                    const auto graphBefore = te::EditPlaybackContext::graphBlocksPlayed.load (std::memory_order_relaxed);
                    dm.hostPlaysSongs (outPieces.data(), numOuts, num);
                    dm.hostBlockEnded (num);
                    graphPlayedLast = te::EditPlaybackContext::graphBlocksPlayed.load (std::memory_order_relaxed) != graphBefore;
                    hostDrivenBlocks.fetch_add (1, std::memory_order_relaxed);
                    (handInputs ? inputsHandedBlocks : inputsSkippedBlocks).fetch_add (1, std::memory_order_relaxed);
                }

                liveInputs->setBlock (nullptr, 0, 0);
            }

            // Nothing but numbers reaches the device: anything else (NaN, infinite, or too
            // small to be anything but noise) goes silent
            for (int c = 0; c < numOuts; ++c)
                if (auto* out = outs[c])
                    for (int i = 0; i < n; ++i)
                        if (! std::isnormal (out[i]))
                            out[i] = 0.0f;

            if (const auto stall = stallMicroseconds.load (std::memory_order_relaxed); stall > 0)
                std::this_thread::sleep_for (std::chrono::microseconds (stall));

            const auto took = std::chrono::duration<double> (std::chrono::steady_clock::now() - began).count();
            late = setup.sampleRate > 0 && took > 0.98 * (double) n / setup.sampleRate;
            songGuestBlocks.fetch_add (1, std::memory_order_relaxed);
        }

        void stopped() override
        {
            if (juceManager != nullptr)
                juceManager->audioDeviceStopped();
        }

    private:
        te::Engine& engine;
        juce::AudioIODevice* device = nullptr;
        juce::AudioIODeviceCallback* juceManager = nullptr;
        LiveInputs* liveInputs = nullptr;
        LiveCallback::Setup setup;
        bool late = false;
        bool graphPlayedLast = true;   // (till the first piece says otherwise)
        std::array<const float*, 256> inPieces {};
        std::array<float*, 256> outPieces {};

        template <typename T, size_t N>
        static void pieces (T* const* channels, int num, int start, std::array<T*, N>& into)
        {
            for (int c = 0; c < std::min (num, (int) N); ++c)
                into[(size_t) c] = channels[c] != nullptr ? channels[c] + start : nullptr;
        }
    };

    /** A song guest for each device an engine plays through, made the first time the device
        runs the song: each its own, so one only ever plays for the device it's in (an
        engine's songs, played through the device the engine plays through now, alone). */
    using GuestKey = std::pair<te::Engine*, juce::AudioIODevice*>;
    std::map<GuestKey, std::unique_ptr<EngineSongGuest>>& songGuests()
    {
        static std::map<GuestKey, std::unique_ptr<EngineSongGuest>> guests;
        return guests;
    }

    /** How many songs an engine holds itself, told to each of its guests. */
    void countHeldSongs (te::Engine& engine, int change)
    {
        for (auto& [key, guest] : songGuests())
            if (key.first == &engine)
                guest->songsHeld.fetch_add (change);
    }

    LiveInputs& liveInputsForEngine (te::Engine& engine)
    {
        static std::map<te::Engine*, std::unique_ptr<EngineInputs>> all;
        auto& kept = all[&engine];

        if (kept == nullptr)
            kept = std::make_unique<EngineInputs>();

        engine.getDeviceManager().inputListener.store (kept.get(), std::memory_order_release);
        return kept->inputs;
    }

    /** One of a track's inputs from the audio device in the engine's graph: the device's
        channels it reads, with the input's gain, read by the engine in the block they came in. */
    class DeviceInputSource final : public Processor
    {
    public:
        DeviceInputSource (const LiveInputs& l, const std::atomic<int>& from, te::WaveInputDevice& d,
                           std::vector<int> deviceChannels, int numChannels, int blockSize)
            : live (l), offset (from), device (d), input (std::move (deviceChannels)), channels (numChannels),
              scratch ((size_t) std::max (1, blockSize))
        {
        }

        void process (ProcessContext& ctx) override
        {
            if (ctx.audio.channels == nullptr)
                return;

            input.gainDb.store (settings->gainDb.load (std::memory_order_relaxed), std::memory_order_relaxed);
            live.addInto (input, ctx.audio.channels, std::min (ctx.audio.numChannels, channels),
                          std::min (ctx.numSamples, (int) scratch.size()), scratch.data(),
                          offset.load (std::memory_order_relaxed));
        }

    private:
        const LiveInputs& live;
        const std::atomic<int>& offset;     // where in the device's block the piece playing starts
        te::WaveInputDevice& device;
        std::shared_ptr<inputs::Store::Entry> settings { inputSettingsEntryOf (device) };   // the input's gain, the engine's
        LiveInputs::Input input;
        int channels;
        std::vector<float> scratch;
    };

    //==============================================================================
    /** A click sound at the rate it plays at: the one chosen in the settings, or the one
        that comes with Elsewhere, read and resampled as it always has been. */
std::vector<std::vector<float>> loadClickSound (te::Edit& edit, double sampleRate, bool big)
    {
        auto read = [sampleRate] (const void* data, size_t size) -> juce::AudioBuffer<float>
        {
            auto in = new juce::MemoryInputStream (data, size, false);
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::AudioFormatReader> r (wavFormat.createReaderFor (in, true));

            if (r == nullptr)
                return {};

            auto ratio = r->sampleRate / sampleRate;
            auto targetLength = (int) (static_cast<double> (r->lengthInSamples) / ratio);
            juce::AudioBuffer<float> buf ((int) r->numChannels, targetLength);

            juce::AudioFormatReaderSource readerSource (r.get(), false);
            juce::ResamplingAudioSource resamplerSource (&readerSource, false, (int) r->numChannels);
            resamplerSource.setResamplingRatio (ratio);
            resamplerSource.prepareToPlay (targetLength, sampleRate);

            juce::AudioSourceChannelInfo info;
            info.buffer = &buf;
            info.startSample = 0;
            info.numSamples = targetLength;
            resamplerSource.getNextAudioBlock (info);
            return buf;
        };

        juce::AudioBuffer<float> buffer;
        juce::File file (te::Click::getClickWaveFile (edit.engine, big));

        if (file.existsAsFile())
        {
            juce::MemoryBlock mb;
            file.loadFileAsData (mb);
            buffer = read (mb.getData(), mb.getSize());
        }

        if (buffer.getNumSamples() == 0)
            buffer = big ? read (te::TracktionBinaryData::bigclick_wav, (size_t) te::TracktionBinaryData::bigclick_wavSize)
                         : read (te::TracktionBinaryData::littleclick_wav, (size_t) te::TracktionBinaryData::littleclick_wavSize);

        std::vector<std::vector<float>> sound ((size_t) buffer.getNumChannels());

        for (int c = 0; c < buffer.getNumChannels(); ++c)
            sound[(size_t) c].assign (buffer.getReadPointer (c), buffer.getReadPointer (c) + buffer.getNumSamples());

        return sound;
    }

    //==============================================================================
    struct TapBuffer;

    /** What the engine plays in place of Tracktion's graph for a song, as the graph last built
        for it has things, if it can: the song into the main output, with the master level meter
        and the click, and what it sends to other outputs into theirs, each as late as the graph
        would have it; and nothing else in the graph (no inputs played by Tracktion, no master
        fade, racks, inserts or MIDI clock). Made when a graph's prepared, on the main thread,
        and played on the audio thread. */
    struct HostGraph
    {
        static constexpr int maxChannels = 32;

        bool eligible = false;
        const char* whyNot = "Tracktion plays the song";   // why not, if it isn't eligible (a literal)
        double sampleRate = 0.0;
        int latency = 0;                    // the whole graph's, for the audible time
        int songLatency = 0;                // the song's own on the main output, which the click waits for
        int numDeviceChannels = 0;
        std::array<int, maxChannels> deviceIndex {};   // where each of the song's channels goes on the main output
        bool clickHere = false;             // the click plays on the main output
        std::unique_ptr<Delay> mainDelay;   // the main output, up to the graph's latency (null for none)

        /** What the song sends to another output: an audio output's channels, or a MIDI
            output; brought up to the graph's latency. */
        struct Tap
        {
            std::shared_ptr<TapBuffer> buffer;
            std::array<int, 2> deviceIndex { -1, -1 };
            te::MidiOutputDeviceInstance* midiOut = nullptr;
            std::shared_ptr<MidiSendingHost::SongSender> sender;   // the engine's sending to it (not the context's)
            std::unique_ptr<Delay> delay;   // null for none
            te::MidiMessageArray midi;      // what goes to the MIDI output, each piece
        };

        std::vector<Tap> taps;
        std::vector<Player::Tap> tapArgs;
    };

    //==============================================================================
    bool rebuildInputsAlone (te::Edit&, bool inputsChanged = true);

    /** One song as the engine plays it live: the player that runs on the audio thread, and
        the song and graph it was last given. Kept while any of Tracktion's graphs for the
        edit holds it, so a new graph (Tracktion rebuilds often) carries on where the last one
        was, devices and all. Main thread, apart from process() and the audio-thread calls. */
    class LiveSong : private juce::ValueTree::Listener,
                     private juce::AsyncUpdater,
                     private juce::Timer
    {
    public:
        explicit LiveSong (te::Edit& e) : edit (e), state (e.state), liveInputs (liveInputsForEngine (e.engine)), player (workersFor (e, *this))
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

        /** One of a track's live inputs, as it comes from the graph Tracktion is building: how
            many channels of sound it brings (0 for MIDI alone), or the track it plays into this
            one, and whether that's monitored. */
        struct Input
        {
            int channels = 0;
            te::AudioTrack* fromTrack = nullptr;
            bool monitored = false;
            te::WaveInputDevice* device = nullptr;  ///< one from the audio device, read by the engine
            std::vector<int> deviceChannels;        ///< the device's channels it reads, in its order
            std::shared_ptr<LiveMidiInputShare> midi;   ///< a MIDI input, played by the engine
            std::string midiInputId;                ///< which, to carry it on in the next graph
        };

        using Inputs = std::map<te::EditItemID, std::vector<Input>>;

        /** Whether two sets of live inputs play the same (the same MIDI inputs carried on). */
        static bool sameInputs (const Inputs& a, const Inputs& b)
        {
            auto same = [] (const Input& x, const Input& y)
            {
                return x.channels == y.channels && x.fromTrack == y.fromTrack && x.monitored == y.monitored
                        && x.device == y.device && x.deviceChannels == y.deviceChannels
                        && x.midi == y.midi && x.midiInputId == y.midiInputId;
            };

            return a.size() == b.size()
                    && std::equal (a.begin(), a.end(), b.begin(), [&same] (const auto& x, const auto& y)
                                   {
                                       return x.first == y.first && std::equal (x.second.begin(), x.second.end(),
                                                                                y.second.begin(), y.second.end(), same);
                                   });
        }

        /** Describes the song and hands its graph over; false, with the reason, if the
            engine can't play it. */
        bool build (double sampleRate, int blockSize, juce::String& whyNot)
        {
            // The graph it plays now carries on playing while the next is built, and is only
            // let go if the next can't be: a rebuild as the song plays leaves no gap
            auto fail = [this] { live = false; return false; };
            whyNot = whyNotLive (edit);

            if (whyNot.isNotEmpty())
                return fail();

            Song newSong;
            auto newTempo = std::make_shared<TempoMap>();
            SongChoices choices;
            choices.meters = true;
            choices.frozen = true;
            std::vector<SessionTrack> newSessionTracks;
            choices.liveInputs = [this, blockSize, &newSessionTracks] (te::AudioTrack& t, Song::Track& track,
                                                                       const std::function<int (te::Track&)>& songIdOf)
            {
                addLiveInput (t, track, blockSize, songIdOf);

                if (track.session != nullptr)
                    newSessionTracks.push_back ({ &t, track.session });
            };
            choices.session = &sessionMemory;
            choices.otherOutputsTapped = true;

            // Each automated control's automation, kept from one graph to the next so it can
            // change as the song plays
            std::map<te::AutomatableParameter*, KeptAutomation> newAutomations;
            choices.automation = [this, &newAutomations] (te::AutomatableParameter& p)
            {
                auto& kept = newAutomations[&p];

                if (kept.automation == nullptr)
                {
                    auto old = automations.find (&p);
                    kept.automation = old != automations.end() ? old->second.automation : std::make_shared<LiveAutomation>();
                    kept.device = p.getPlugin();
                    kept.modulator = dynamic_cast<te::Modifier*> (&p.automatableEditElement);
                    kept.param = &p;
                    kept.automation->set (playedAutomationOf (p));
                }

                return kept.automation;
            };

            // Each modulator the engine plays carries on where it was in the next graph, and
            // how far each moves its controls can change as the song plays
            std::map<te::Modifier*, KeptModulator> newModulators;
            choices.modulator = [this, &newModulators] (te::Modifier& m)
            {
                auto& kept = newModulators[&m];

                if (kept.state == nullptr)
                {
                    auto old = modulators.find (&m);
                    kept.state = old != modulators.end() ? old->second.state : engineModulatorFor (m);
                    kept.modulator = &m;
                }

                return kept.state;
            };

            std::map<te::AutomatableParameter::ModifierAssignment*, KeptAmount> newAmounts;
            choices.amount = [this, &newAmounts] (te::AutomatableParameter::ModifierAssignment& a)
            {
                auto& kept = newAmounts[&a];

                if (kept.amount == nullptr)
                {
                    auto old = amounts.find (&a);
                    kept.amount = old != amounts.end() ? old->second.amount : std::make_shared<LiveAmount>();
                    kept.assignment = &a;
                    kept.amount->set (amountOf (a));
                }

                return kept.amount;
            };

            // Each clip's level, kept from one graph to the next and set as it's changed
            std::map<uint64_t, std::shared_ptr<ClipLevel>> newClipLevels;
            choices.clipLevel = [this, &newClipLevels] (const juce::ValueTree& clip, const Node& node)
            {
                const auto id = te::EditItemID::fromID (clip).getRawID();
                auto& kept = newClipLevels[id];

                if (kept == nullptr)
                {
                    auto old = clipLevels.find (id);
                    kept = old != clipLevels.end() ? old->second : std::make_shared<ClipLevel>();
                    kept->set (node);
                }

                return kept;
            };

            if (! songFromEdit (edit, newSong, *newTempo, whyNot, choices))
                return fail();

            // The workers join the audio device's work as it is now
            {
                const juce::SpinLock::ScopedLockType sl (workgroupLock);
                workgroup = edit.engine.getDeviceManager().deviceManager.getDeviceAudioWorkgroup();
                workgroupChanges.fetch_add (1, std::memory_order_release);
            }

            // (as long as a block can be with the speed compensated, up to a tenth faster, so
            // it's played whole, as the device's are)
            const ProcessSpec newSpec { sampleRate, mostSamplesPerBlock (blockSize), Playback (edit).getPosition() };
            std::string error;
            auto newGraph = SongGraph::build (newSong, newSpec, player.getPrepared(), error);

            if (newGraph == nullptr || ! player.setGraph (*newGraph, newSpec, error))
            {
                whyNot = error;
                return fail();
            }

            song = std::move (newSong);
            automations = std::move (newAutomations);
            modulators = std::move (newModulators);
            amounts = std::move (newAmounts);
            {
                const std::scoped_lock sl (clipLevelsLock);
                clipLevels = std::move (newClipLevels);
            }

            if (automations.empty())
                viewTimer.stopTimer();
            else if (! viewTimer.isTimerRunning())
                viewTimer.startTimerHz (30);

            sessionTracks = std::move (newSessionTracks);
            graph = std::move (newGraph);
            setTempo (std::move (newTempo));
            spec = newSpec;
            deviceBlockSize = std::max (1, blockSize);
            latency = player.getLatestPlan()->getLatencySamples();
            player.collectGarbage();
            live = true;
            return true;
        }

        /** Whether the last build() made a song the engine plays. */
        bool isLive() const noexcept                { return live.load (std::memory_order_acquire); }

        /** Where a modulator the engine plays is now: its place in its cycle and its output. */
        std::optional<std::pair<float, float>> shownModulator (const te::Modifier& m) const
        {
            auto found = modulators.find (const_cast<te::Modifier*> (&m));

            if (! live || found == modulators.end())
                return {};

            auto& out = found->second.state->output();
            return std::pair { out.phase.load (std::memory_order_relaxed), out.value.load (std::memory_order_relaxed) };
        }

        int getLatencySamples() const noexcept      { return latency; }

        /** How late what the song sends to another output is (numbered as Song::Track::otherOutput
            numbers them), or -1 if it sends nothing there. */
        int getTapLatencySamples (int key) const noexcept
        {
            auto* plan = player.getLatestPlan();
            return plan != nullptr ? plan->getTapLatencySamples (key) : -1;
        }

        /** Every other output the song sends to, by number, and how late it is. */
        std::vector<std::pair<int, int>> getTapLatencies() const
        {
            auto* plan = player.getLatestPlan();
            return plan != nullptr ? plan->getTapLatencies() : std::vector<std::pair<int, int>> {};
        }

        /** Notes the live inputs of the graph Tracktion is building, before build(), keeping
            each MIDI input's state to carry on with in the next. */
        void setInputs (Inputs i)
        {
            inputs = std::move (i);
            std::map<std::pair<te::EditItemID, std::string>, std::shared_ptr<LiveMidiInput>> kept;

            for (auto& [track, list] : inputs)
                for (auto& in : list)
                    if (in.midi != nullptr)
                        kept[{ track, in.midiInputId }] = inputOf (*in.midi);

            midiInputs = std::move (kept);
        }

        /** The live inputs of the graph last built. */
        const Inputs& getInputs() const noexcept    { return inputs; }

        /** Keeps the receivers of the MIDI inputs the engine made itself, building the song
            alone (with any new ones), for as long as the song's inputs have them; those it no
            longer has kept one build more, as the graph before plays on until the new one
            takes over. Main thread. */
        void keepReceivers (std::vector<LiveMidiInputParts> made)
        {
            for (auto& m : made)
                ownReceivers.push_back (std::move (m));

            olderReceivers.clear();

            auto used = [this] (const LiveMidiInputParts& p)
            {
                for (auto& [_, list] : inputs)
                    for (auto& in : list)
                        if (in.midi == p.share)
                            return true;

                return false;
            };

            for (auto it = ownReceivers.begin(); it != ownReceivers.end();)
            {
                if (used (*it))
                {
                    ++it;
                }
                else
                {
                    olderReceivers.push_back (std::move (*it));
                    it = ownReceivers.erase (it);
                }
            }
        }

        /** Whether every live input of the graph Tracktion last built is the engine's (none is
            a node Tracktion made), so the engine can build a new graph with new inputs alone. */
        void setInputsAllOwn (bool b) noexcept      { inputsAllOwn = b; }
        bool areInputsAllOwn() const noexcept       { return inputsAllOwn; }

        /** Builds a new graph with new live inputs, without Tracktion building one: false if
            the engine can't play it. Main thread. */
        bool rebuildWith (Inputs i)
        {
            juce::String whyNot;
            setInputs (std::move (i));
            return build (spec.sampleRate, deviceBlockSize, whyNot);
        }

        /** The MIDI input a track last played from an input, to carry on with. */
        std::shared_ptr<LiveMidiInput> carriedMidiInput (te::EditItemID track, const std::string& inputId) const
        {
            auto i = midiInputs.find ({ track, inputId });
            return i != midiInputs.end() ? i->second : nullptr;
        }

        /** The slot one of a track's live inputs is handed over in (made if it's new). */
        std::shared_ptr<LiveInputSlot> slotFor (te::EditItemID track, size_t index, int channels, int blockSize)
        {
            auto& s = slots[{ track, index }];

            if (s == nullptr || (int) s->audio.size() < channels
                 || (! s->audio.empty() && (int) s->audio.front().size() < blockSize))
            {
                s = std::make_shared<LiveInputSlot> (channels);

                for (auto& c : s->audio)
                    c.resize ((size_t) std::max (1, blockSize));

                s->midi.reserve (256, 4096);
            }

            return s;
        }

        te::Edit& getEdit() const noexcept          { return edit; }

        /** The click the engine plays when it plays the song's whole block, made at the rate
            it plays at with the sounds chosen now, and kept while they stay the same. Main
            thread; the one to play is read on the audio thread with getHostClick(). */
        void prepareHostClick (double sampleRate)
        {
            const auto big = te::Click::getClickWaveFile (edit.engine, true);
            const auto little = te::Click::getClickWaveFile (edit.engine, false);

            if (hostClick != nullptr && juce::exactlyEqual (hostClickRate, sampleRate) && hostClickFiles == big + "|" + little)
                return;

            auto click = std::make_shared<Click>();
            Click::Sounds sounds;
            sounds.big = loadClickSound (edit, sampleRate, true);
            sounds.little = loadClickSound (edit, sampleRate, false);
            click->setSounds (std::move (sounds));

            if (hostClick != nullptr)
                retiredClicks.push_back (hostClick);     // (the audio thread may still be playing it)

            hostClick = std::move (click);
            hostClickRate = sampleRate;
            hostClickFiles = big + "|" + little;
            hostClickNow.store (hostClick.get(), std::memory_order_release);
        }

        Click* getHostClick() const noexcept        { return hostClickNow.load (std::memory_order_acquire); }

        /** Whether (and how) the engine plays the song's whole block itself, as the graph last
            prepared for it has things: set on the main thread (null until a graph's ready), read
            on the audio thread. One that's replaced is kept a while, as the audio thread may
            still be playing it. */
        void setHostGraph (std::shared_ptr<HostGraph> g)
        {
            if (currentHostGraph != nullptr)
                retiredHostGraphs.emplace_back (currentHostGraph, juce::Time::getMillisecondCounter());

            currentHostGraph = std::move (g);
            hostGraph.store (currentHostGraph.get(), std::memory_order_release);
        }

        HostGraph* getHostGraph() const noexcept    { return hostGraph.load (std::memory_order_acquire); }

        /** Whether the engine plays the song's whole block itself now. Main thread. */
        bool playsWhole() const noexcept            { return currentHostGraph != nullptr && currentHostGraph->eligible; }

        /** The rate and longest block the song was last built for, and the device's block size
            it was built for. */
        ProcessSpec getSpec() const noexcept        { return spec; }
        int getDeviceBlockSize() const noexcept     { return deviceBlockSize; }

        /** The most samples a block can be for a device's blocks of this size: a tenth more,
            as the speed can be compensated by up to a tenth. */
        static int mostSamplesPerBlock (int blockSize) noexcept
        {
            blockSize = std::max (1, blockSize);
            return blockSize + (blockSize + 9) / 10 + 1;
        }

        /** Why the engine doesn't play the whole block itself; empty if it does. Main thread. */
        const char* whyNotHosted() const noexcept   { return currentHostGraph == nullptr ? "Tracktion plays the song" : currentHostGraph->whyNot; }

        /** What the tempo map the song plays to now says, as a number (0 for none); any thread. */
        uint64_t getTempoHash() const noexcept      { return tempoHash.load (std::memory_order_acquire); }

        /** The tempo map the song plays to now; safe to read on the audio thread. */
        const TempoMap* getTempo() const noexcept   { return tempo.load (std::memory_order_acquire); }

        /** Starts a block on the audio thread, before its live inputs are handed over;
            returns its number. */
        int64_t beginBlock() noexcept               { return block.fetch_add (1, std::memory_order_relaxed) + 1; }

        /** A piece of a block about to play, and played: where in the device's block its
            inputs are read from (audio thread). */
        void beginInputPiece() noexcept             { inputOffset.store (liveInputs.pieceStart (inputReader), std::memory_order_relaxed); }
        void endInputPiece (int numSamples) noexcept { LiveInputs::pieceEnd (inputReader, numSamples); }

        /** Plays a block on the audio thread. */
        void process (float* const* channels, int numChannels, int numSamples, int64_t startSample,
                      te::TimeRange editTime, bool playing, bool jumped, bool firstOfLoop, bool lastOfLoop,
                      double monotonicBeat, Player::Tap* taps, int numTaps) noexcept
        {
            ProcessContext ctx;
            ctx.audio = { channels, numChannels, numSamples };
            ctx.numSamples = numSamples;
            ctx.startSample = startSample;
            ctx.startSeconds = editTime.getStart().inSeconds();
            ctx.endSeconds = playing ? editTime.getEnd().inSeconds() : ctx.startSeconds;
            ctx.playing = playing;
            ctx.jumped = jumped;
            ctx.firstOfLoop = firstOfLoop;
            ctx.lastOfLoop = lastOfLoop;
            ctx.monotonicBeat = monotonicBeat;
            ctx.transport = transportStateOf (edit);
            ctx.tempo = getTempo();
            player.process (ctx, taps, numTaps);
            blocksPlayed.fetch_add (1, std::memory_order_relaxed);
        }

        int getNumRealtimeWorkers() const noexcept      { return player.getNumRealtimeWorkers(); }
        int getNumWorkers() const noexcept              { return player.getNumWorkers(); }

    private:
        te::Edit& edit;
        juce::ValueTree state;
        LiveInputs& liveInputs;                 // the device's inputs, read by the song's tracks
        std::map<std::pair<te::EditItemID, std::string>, std::shared_ptr<LiveMidiInput>> midiInputs;
        LiveInputs::Reader inputReader;         // where the song is in the device's block (audio thread)
        std::shared_ptr<HostGraph> currentHostGraph;
        std::atomic<HostGraph*> hostGraph { nullptr };
        std::vector<std::pair<std::shared_ptr<HostGraph>, juce::uint32>> retiredHostGraphs;
        std::shared_ptr<Click> hostClick;
        std::vector<std::shared_ptr<Click>> retiredClicks;
        std::atomic<Click*> hostClickNow { nullptr };
        double hostClickRate = 0.0;
        juce::String hostClickFiles;
        std::atomic<int> inputOffset { 0 };     // where the piece playing starts in it

        // Each control kept with the device or modulator it belongs to, so it's never kept past it
        struct KeptAutomation
        {
            te::Plugin::Ptr device;
            te::Modifier::Ptr modulator;
            te::AutomatableParameter* param = nullptr;
            std::shared_ptr<LiveAutomation> automation;
        };

        struct KeptModulator
        {
            te::Modifier::Ptr modulator;
            std::shared_ptr<EngineModulator> state;
        };

        struct KeptAmount
        {
            te::AutomatableParameter::ModifierAssignment::Ptr assignment;
            std::shared_ptr<LiveAmount> amount;
        };

        std::map<te::AutomatableParameter*, KeptAutomation> automations;
        std::map<te::Modifier*, KeptModulator> modulators;
        std::map<te::AutomatableParameter::ModifierAssignment*, KeptAmount> amounts;
        std::map<uint64_t, std::shared_ptr<ClipLevel>> clipLevels;     // by the clip's id
        std::mutex clipLevelsLock;
        elsewhere::LambdaTimer curveTimer { [this] { curvesChanged(); } };

        // An input armed or disarmed for a track, which decides whether an input monitored
        // automatically is heard: Tracktion builds a new graph as one's armed, but not as one's
        // disarmed, so the engine builds its own anew either way, or has Tracktion build one
        elsewhere::LambdaTimer armingTimer { [this]
        {
            armingTimer.stopTimer();

            if (live && ! rebuildInputsAlone (edit))
                edit.restartPlayback();
        } };

        // An input routed to a track, or taken from it, as a song the engine holds alone plays:
        // its inputs built anew (a context's instances of Tracktion's see to it for a song
        // played through one)
        elsewhere::LambdaTimer routingTimer { [this]
        {
            routingTimer.stopTimer();

            if (live && edit.getCurrentPlaybackContext() == nullptr && ! rebuildInputsAlone (edit))
                edit.restartPlayback();
        } };
        elsewhere::LambdaTimer viewTimer { [this] { followCurves(); } };

        // The audio device's work, which the workers join so the system schedules them with
        // the audio thread (by its deadline, on the fast cores); set before the player starts
        juce::AudioWorkgroup workgroup;
        juce::SpinLock workgroupLock;
        std::atomic<uint64_t> workgroupChanges { 0 };

        Player player;

        /** As many workers as the CPUs set for audio, up to as many as can run at once
            (none for a preview), run as real-time audio work in the audio device's workgroup. */
        static Player::Workers workersFor (te::Edit& e, LiveSong& song)
        {
            Player::Workers w;

            if (e.getIsPreviewEdit())
                return w;

            const auto wg = e.engine.getDeviceManager().deviceManager.getDeviceAudioWorkgroup();
            // As many as the device's work can have running at once beside its own thread; with
            // no device, as many as the fast cores hold (where real-time threads are kept: any
            // more only queue for them, and get in the way)
            const auto most = wg ? (int) wg.getMaxParallelThreadCount() - 1 : numFastThreads() - 1;
            w.count = std::max (0, std::min (e.engine.getEngineBehaviour().getNumberOfCPUsToUseForAudio() - 1, most));
            w.realtime = true;
            w.beforeEachBlock = [&song] { song.joinWorkgroup(); };
            return w;
        }

        /** On a worker: joins the audio device's workgroup, again whenever it changes. */
        void joinWorkgroup() noexcept
        {
            thread_local juce::WorkgroupToken token;
            thread_local uint64_t joined = 0;
            const auto changes = workgroupChanges.load (std::memory_order_acquire);

            if (changes == joined)
                return;

            joined = changes;
            token.reset();
            const juce::SpinLock::ScopedLockType sl (workgroupLock);

            if (workgroup)
                workgroup.join (token);
        }

        Song song;
        std::unique_ptr<Graph> graph;

        // What carries on between graphs for the Session's clips, and each track that has them
        Session::Memory sessionMemory;

        struct SessionTrack
        {
            te::AudioTrack::Ptr track;
            std::shared_ptr<Session::Switch> session;
        };

        std::vector<SessionTrack> sessionTracks;

        /** Once one of a track's Session clips is playing, the track plays its Session clips
            alone (no longer its Arrangement too), until the Arrangement's brought back. */
        struct PlaySlotsUpdater final : public te::SharedTimer::Listener
        {
            explicit PlaySlotsUpdater (LiveSong& s) : song (s) {}

            void sharedTimerCallback() override
            {
                if (! song.live)
                    return;

                for (auto& t : song.sessionTracks)
                    for (auto& slot : t.session->getSlots())
                        if (slot->getLaunchHandle().getPlayingStatus() == Launcher::LaunchHandle::PlayState::playing)
                        {
                            t.track->playSlotClips = true;
                            break;
                        }
            }

            LiveSong& song;
        };

        PlaySlotsUpdater playSlotsUpdater { *this };
        te::ScopedListener playSlotsListener { edit.engine.getBackToArrangerUpdateTimer(), playSlotsUpdater };
        ProcessSpec spec;
        int deviceBlockSize = 1;
        int latency = 0;
        std::atomic<bool> live { false };   // (read on the audio thread by the song's clock)
        bool inputsAllOwn = false;
        std::vector<LiveMidiInputParts> ownReceivers, olderReceivers;

        Inputs inputs;
        std::map<std::pair<te::EditItemID, size_t>, std::shared_ptr<LiveInputSlot>> slots;
        std::atomic<int64_t> block { 0 };

        // The tempo map the audio thread reads, and the ones it may still be reading
        std::shared_ptr<const TempoMap> currentTempo;
        std::atomic<const TempoMap*> tempo { nullptr };
        std::vector<std::pair<std::shared_ptr<const TempoMap>, juce::uint32>> retiredTempos;

        std::atomic<uint64_t> tempoHash { 0 };

        void setTempo (std::shared_ptr<const TempoMap> t)
        {
            if (currentTempo != nullptr)
                retiredTempos.emplace_back (currentTempo, juce::Time::getMillisecondCounter());

            currentTempo = std::move (t);
            tempoHash.store (currentTempo != nullptr ? hashOf (*currentTempo) : 0, std::memory_order_release);
            tempo.store (currentTempo.get(), std::memory_order_release);
        }

        /** What a tempo map says, as a number: the same for the same tempos and time signatures. */
        static uint64_t hashOf (const TempoMap& map)
        {
            uint64_t h = 1469598103934665603ull;
            auto add = [&h] (auto v) { h = (h ^ std::hash<decltype (v)>() (v)) * 1099511628211ull; };

            for (auto& t : map.tempos())
            {
                add (t.beat);
                add (t.bpm);
                add (t.curve);
            }

            for (auto& t : map.timeSigs())
            {
                add (t.beat);
                add (t.numerator);
                add (t.denominator);
                add (t.triplets);
            }

            return h == 0 ? 1 : h;
        }

        void addLiveInput (te::AudioTrack& t, Song::Track& track, int blockSize, const std::function<int (te::Track&)>& songIdOf)
        {
            // Something recording onto it (as it was when the graph was built): its clips go
            // quiet while a take says so
            // (as the song has it where there's no context of Tracktion's, holding no instances)
            bool recording = false;

            if (edit.getCurrentPlaybackContext() == nullptr)
                for (auto& in : edits::inputsGoingTo (edit, t.itemID))
                    recording = recording || in.armed;

            for (auto* in : edit.getAllInputDevices())
                recording = recording || (in->isRecordingActive (t.itemID) && in->getTargets().contains (t.itemID));

            if (recording)
                track.clipsGate = std::make_shared<ClipsGate> (Recording::clipsMutingOf (edit, t.itemID.getRawID()));

            if (auto i = inputs.find (t.itemID); i != inputs.end())
                for (size_t n = 0; n < i->second.size(); ++n)
                {
                    auto& in = i->second[n];

                    if (in.fromTrack != nullptr)
                    {
                        Song::Track::LiveInput fromTrack;
                        fromTrack.fromTrack = songIdOf (*in.fromTrack);
                        fromTrack.monitored = in.monitored;

                        if (fromTrack.fromTrack != 0)
                            track.liveInputs.push_back (fromTrack);

                        continue;
                    }

                    if (in.midi != nullptr)
                    {
                        track.liveInputs.push_back ({ makeLiveMidiInputPlayer (in.midi), 0 });
                        continue;
                    }

                    if (in.device != nullptr)
                    {
                        track.liveInputs.push_back ({ std::make_shared<DeviceInputSource> (liveInputs, inputOffset, *in.device, in.deviceChannels,
                                                                                           in.channels, blockSize),
                                                      in.channels });
                        continue;
                    }

                    track.liveInputs.push_back ({ std::make_shared<LiveSource> (slotFor (t.itemID, n, in.channels, blockSize), block),
                                                  in.channels });
                }
        }

        // Muting, soloing and switching tracks or devices on and off don't make Tracktion
        // build a new graph (its own reads them as it plays); the engine's graph is built
        // with them, so it builds a new one itself
        void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id) override
        {
            if (id == te::IDs::mute || id == te::IDs::solo || id == te::IDs::soloIsolate
                || id == te::IDs::process || id == te::IDs::enabled)
                triggerAsyncUpdate();

            if (v.hasType (te::IDs::POINT) || v.hasType (te::IDs::AUTOMATIONCURVE))
                curveTimer.startTimer (10);

            if (id == te::IDs::armed && v.hasType (te::IDs::INPUTDEVICEDESTINATION))
                armingTimer.startTimer (1);
            else if (v.hasType (te::IDs::INPUTDEVICEDESTINATION) || v.hasType (te::IDs::INPUTDEVICE))
                routingTimer.startTimer (1);

            // A clip's level, pan or muting, changed as it plays, heard straight away
            if (id == te::IDs::gain || id == te::IDs::pan || id == te::IDs::volDb || id == te::IDs::mute)
                clipLevelChanged (v);

            // How far a modulator moves a control, changed as it plays, heard straight away
            if (v.getParent().hasType (te::IDs::MODIFIERASSIGNMENTS))
                for (auto& [a, kept] : amounts)
                    if (kept.assignment->state == v)
                        kept.amount->set (amountOf (*kept.assignment));
        }

        // Automation edited as the song plays is handed to the engine shortly after (as
        // Tracktion takes it); a control a modulator's newly assigned to, or taken from, needs
        // a new graph
        void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child) override      { treeChanged (parent, child); }
        void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int) override  { treeChanged (parent, child); }
        void valueTreeChildOrderChanged (juce::ValueTree& parent, int, int) override
        {
            if (parent.hasType (te::IDs::AUTOMATIONCURVE))
                curveTimer.startTimer (10);
        }

        void clipLevelChanged (const juce::ValueTree& v)
        {
            std::shared_ptr<ClipLevel> level;

            {
                const std::scoped_lock sl (clipLevelsLock);

                if (clipLevels.empty())
                    return;

                if (auto it = clipLevels.find (te::EditItemID::fromID (v).getRawID()); it != clipLevels.end())
                    level = it->second;
            }

            if (level == nullptr)
                return;

            // Read as the song's tree keeps them (the tree's own copy may not have caught up yet)
            auto number = [&v] (const juce::Identifier& p) { return v.hasProperty (p) ? (float) Values::toDouble (v[p].toString().toStdString()) : 0.0f; };
            const bool isGain = ! (v.hasType (te::IDs::MIDICLIP) || v.hasType (te::IDs::STEPCLIP));
            const bool muted = v.hasProperty (te::IDs::mute) && Values::toBool (v[te::IDs::mute].toString().toStdString());

            level->set (isGain ? number (te::IDs::gain) : number (te::IDs::volDb),
                        isGain ? number (te::IDs::pan) : 0.0f,
                        muted);
        }

        void treeChanged (const juce::ValueTree& parent, const juce::ValueTree& child)
        {
            if (parent.hasType (te::IDs::AUTOMATIONCURVE) || child.hasType (te::IDs::AUTOMATIONCURVE))
                curveTimer.startTimer (10);

            if (parent.hasType (te::IDs::MODIFIERASSIGNMENTS) || child.hasType (te::IDs::MODIFIERASSIGNMENTS))
                triggerAsyncUpdate();

            if (parent.hasType (te::IDs::INPUTDEVICES) || parent.hasType (te::IDs::INPUTDEVICE)
                 || child.hasType (te::IDs::INPUTDEVICEDESTINATION))
                routingTimer.startTimer (1);
        }

        /** A control's automation as the engine plays it: none while it's held as automation's
            written, so it plays where it's set. */
        static std::shared_ptr<const Automation> playedAutomationOf (te::AutomatableParameter& p)
        {
            return isHeld (p) ? nullptr : automationOf (p);
        }

        /** Whether a control's held as automation's written, by its device's id and its own. */
        static bool isHeld (te::AutomatableParameter& p)
        {
            const auto* d = p.getPlugin();
            return AutomationWriting::isHeld (p.getEdit(), d != nullptr ? d->itemID.getRawID() : p.getOwnerID().getRawID(),
                                              p.paramID.toStdString());
        }

    public:
        void controlHeldChanged (uint64_t device, const std::string& control)
        {
            for (auto& [p, kept] : automations)
            {
                const auto* d = p->getPlugin();

                if ((d != nullptr ? d->itemID.getRawID() : p->getOwnerID().getRawID()) == device && p->paramID.toStdString() == control)
                    kept.automation->set (playedAutomationOf (*p));
            }
        }

    private:
        void curvesChanged()
        {
            curveTimer.stopTimer();

            for (auto& [p, kept] : automations)
                kept.automation->set (playedAutomationOf (*kept.param));

            // A control of one of Elsewhere's devices that's just been given automation is
            // played from it in a new graph
            if (! live)
                return;

            for (auto* plugin : te::getAllPlugins (edit, true))
                for (auto* control : plugin->getAutomatableParameters())
                    if (control->getCurve().getNumPoints() > 0 && automations.count (control) == 0 && engineMovesControl (*control))
                    {
                        triggerAsyncUpdate();
                        return;
                    }

            for (auto& [m, kept] : modulators)
                for (auto* control : kept.modulator->getAutomatableParameters())
                    if (control->getCurve().getNumPoints() > 0 && automations.count (control) == 0)
                    {
                        triggerAsyncUpdate();
                        return;
                    }
        }

        /** Tracktion's side of each automated control follows its automation too, for the
            views, as the engine plays it (while automation is being written, Tracktion moves
            them itself). */
        void followCurves()
        {
            auto& arm = edit.getAutomationRecordManager();

            if (! live || ! arm.isReadingAutomation() || arm.isWritingAutomation())
                return;

            const auto at = te::TimePosition::fromSeconds (Playback (edit).getPosition());

            for (auto& [p, kept] : automations)
                if (kept.automation->get() != nullptr && ! isHeld (*kept.param))
                    kept.param->updateToFollowCurve (at);
        }

        void handleAsyncUpdate() override
        {
            juce::String whyNot;

            // If it can't play any more, Tracktion's next graph is its own
            if (! build (spec.sampleRate, deviceBlockSize, whyNot))
                edit.restartPlayback();
        }

        void timerCallback() override
        {
            player.collectGarbage();

            for (auto& [p, kept] : automations)
                kept.automation->collectGarbage();

            // A block is long over a second after its tempo map was replaced
            const auto now = juce::Time::getMillisecondCounter();
            retiredHostGraphs.erase (std::remove_if (retiredHostGraphs.begin(), retiredHostGraphs.end(),
                                                     [now] (auto& r) { return now - r.second > 1000; }),
                                     retiredHostGraphs.end());
            retiredTempos.erase (std::remove_if (retiredTempos.begin(), retiredTempos.end(),
                                                 [now] (auto& r) { return now - r.second > 1000; }),
                                 retiredTempos.end());
        }
    };

    /** Each edit's live song, while one of Tracktion's graphs holds it. Main thread. */
    class LiveSongNode;

    /** The song's node in the graph being built for each edit, for the other outputs' nodes
        made just after it (main thread). */
    std::map<te::Edit*, LiveSongNode*>& songNodes()
    {
        static std::map<te::Edit*, LiveSongNode*> nodes;
        return nodes;
    }

    std::map<te::Edit*, std::weak_ptr<LiveSong>>& liveSongs()
    {
        static std::map<te::Edit*, std::weak_ptr<LiveSong>> songs;
        return songs;
    }

    /** Lets go of a song on the main thread, where it has to go, from wherever a graph
        lets go of it. */
    template <typename Kept>
    void releaseOnMainThread (std::shared_ptr<Kept>& kept)
    {
        if (! juce::MessageManager::getInstance()->isThisTheMessageThread())
            juce::MessageManager::callAsync ([s = std::move (kept)] {});
    }

    //==============================================================================
    /** What the song sends to another output in one block, handed from the song's node to the
        node playing that output. Written and read on the audio thread. */
    struct TapBuffer
    {
        TapBuffer (int k, int channels, int blockSize)
            : key (k), capacity (std::max (1, blockSize)), audio ((size_t) channels, std::vector<float> ((size_t) capacity))
        {
            for (auto& c : audio)
                pointers.push_back (c.data());

            midi.reserve (512, 8192);
        }

        int key;
        int capacity;
        te::OutputDevice* device = nullptr;     // where it plays
        int latency = 0;                        // how late the song has it
        std::vector<std::vector<float>> audio;
        std::vector<float*> pointers;
        MidiBuffer midi;    // a MIDI output's MIDI, timed from the block's start
        int numSamples = 0;
    };

    static bool hasInsert (te::Edit& edit)
    {
        for (auto* p : te::getAllPlugins (edit, false))
            if (dynamic_cast<te::InsertPlugin*> (p) != nullptr)
                return true;

        return false;
    }

    /** Whether the engine holds the song itself, playing it with no context of Tracktion's.
        Main thread. */
    bool heldWithoutContext (te::Edit&);

    /** What the engine plays in place of Tracktion's graph for a song, if it can, as the song
        has it: the whole of it as late as the latest of what the song plays into (its main
        output, or another it sends to), and the other outputs it sends to. Main thread. */
    std::shared_ptr<HostGraph> planFor (LiveSong& song, double sampleRate, int blockSize, bool tracktionInputs)
    {
        auto plan = std::make_shared<HostGraph>();
        plan->sampleRate = sampleRate;
        plan->songLatency = song.getLatencySamples();
        plan->latency = plan->songLatency;

        struct Out { int key; int latency; te::OutputDevice* device; };
        std::vector<Out> outs;

        for (auto [key, latency] : song.getTapLatencies())
            if (auto* d = otherOutputFor (song.getEdit().engine, key))
                outs.push_back ({ key, latency, d });

        for (auto& o : outs)
            plan->latency = std::max (plan->latency, o.latency);

        auto refuse = [&plan] (const char* why) { plan->whyNot = why; return plan; };

        auto& edit = song.getEdit();
        auto& dm = edit.engine.getDeviceManager();
        auto* device = dm.getDefaultWaveOutDevice();
        auto* context = edit.getCurrentPlaybackContext();

        if (! isOwn())
            return refuse ("the engine's off");

        // (a song the engine holds itself plays with no main output, as a context's graph
        // does: to nowhere, till there is one, as when the device's outputs are still being
        // listed as the app starts; it's built again for it as they're reloaded)
        const bool held = context == nullptr && heldWithoutContext (edit);
        const bool noMain = device == nullptr || ! device->isEnabled();

        if (noMain && ! held)
            return refuse ("no main output");

        if (context == nullptr && ! held)
            return refuse ("no context, and not held");

        if (edit.getIsPreviewEdit())
            return refuse ("a preview");

        if (tracktionInputs)
            return refuse ("an input Tracktion plays");

        if (edit.masterFadeIn.get() > te::TimeDuration() || edit.masterFadeOut.get() > te::TimeDuration()
             || edit.getRackList().size() > 0 || hasInsert (edit))
            return refuse ("a master fade, a rack or an insert");

        for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
            if (auto* m = dm.getMidiOutDevice (i); m != nullptr && m->isEnabled()
                 && (m->isSendingClock() || m->isSendingTimecode() || m->isSendingControllerMidiClock()))
                return refuse ("MIDI clock or timecode sent");

        // The click, if it goes anywhere, on the main output
        for (int i = 0; i < dm.getNumOutputDevices(); ++i)
            if (auto* d = dm.getOutputDeviceAt (i); d != nullptr && d != device && edit.isClickTrackDevice (*d))
                return refuse ("the click on another output");

        if (! noMain)
        {
            const auto& channels = device->getChannels();

            if ((int) channels.size() != 2 || (int) channels.size() > HostGraph::maxChannels)
                return refuse ("the main output's channels aren't the song's");

            plan->numDeviceChannels = (int) channels.size();

            for (size_t c = 0; c < channels.size(); ++c)
                plan->deviceIndex[c] = channels[c].indexInDevice;
        }

        ProcessSpec spec;
        spec.sampleRate = sampleRate;
        spec.maxBlockSize = std::max (blockSize, 16384);     // as long as a block the engine plays whole can be

        auto delayFor = [&spec] (int samples) -> std::unique_ptr<Delay>
        {
            if (samples <= 0)
                return {};

            auto d = std::make_unique<Delay> (samples);
            d->prepare (spec);
            return d;
        };

        plan->mainDelay = delayFor (plan->latency - plan->songLatency);

        // What the song sends to other outputs
        for (auto& o : outs)
        {
            HostGraph::Tap t;
            t.buffer = std::make_shared<TapBuffer> (o.key, 2, blockSize);

            if (auto* wave = dynamic_cast<te::WaveOutputDevice*> (o.device))
            {
                const auto& waveChannels = wave->getChannels();

                if (waveChannels.size() != 2)
                    return refuse ("another output's channels aren't the song's");

                for (size_t c = 0; c < 2; ++c)
                    t.deviceIndex[c] = waveChannels[c].indexInDevice;
            }
            else if (auto* port = dynamic_cast<te::MidiOutputDevice*> (o.device); port != nullptr && ! dm.isHostedAudioDeviceInterfaceInUse())
            {
                // Sent by the engine itself (Tracktion's context only for its hosted outputs)
                t.sender = MidiSendingHost::senderFor (edit, *port);
                t.midi.reserve (1024);
            }
            else if (auto* out = context != nullptr ? dynamic_cast<te::MidiOutputDeviceInstance*> (context->getOutputFor (o.device)) : nullptr)
            {
                t.midiOut = out;
                t.midi.reserve (1024);
            }
            else
            {
                return refuse ("an output the engine can't play into");
            }

            // An audio output's sound comes out with the main output's, as Tracktion's graph
            // lines them up; a MIDI output's is handed over as it's played, as Tracktion's is
            // (its sending schedules it), so it isn't held back
            if (t.midiOut == nullptr && t.sender == nullptr)
                t.delay = delayFor (plan->latency - o.latency);

            Player::Tap arg;
            arg.key = t.buffer->key;
            arg.audio = { t.buffer->pointers.data(), (int) t.buffer->pointers.size(), 0 };
            arg.midi = &t.buffer->midi;
            plan->tapArgs.push_back (arg);
            plan->taps.push_back (std::move (t));
        }

        plan->clickHere = ! noMain && edit.isClickTrackDevice (*device);

        if (plan->clickHere)
            song.prepareHostClick (sampleRate);

        plan->eligible = true;
        plan->whyNot = "";
        return plan;
    }

    //==============================================================================
    /** Where the engine's song sits in Tracktion's graph: every track and the song's output
        chain, playing into the main output. The tracks' live inputs play in Tracktion's graph
        first, and are handed to the engine's tracks each block. */
    class LiveSongNode final : public tracktion::graph::Node,
                               public te::TracktionEngineNode
    {
    public:
        struct Input
        {
            std::unique_ptr<tracktion::graph::Node> node;
            std::shared_ptr<LiveInputSlot> slot;
        };

        LiveSongNode (te::ProcessState& ps, std::shared_ptr<LiveSong> s, std::vector<Input> in,
                      std::vector<std::unique_ptr<LiveMidiInputReceiver>> r, size_t id)
            : TracktionEngineNode (ps), song (std::move (s)), inputs (std::move (in)), receivers (std::move (r)), nodeID (id)
        {
        }

        ~LiveSongNode() override
        {
            receivers.clear();
            inputs.clear();
            releaseOnMainThread (song);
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

        std::vector<tracktion::graph::Node*> getDirectInputNodes() override
        {
            std::vector<tracktion::graph::Node*> nodes;

            for (auto& i : inputs)
                nodes.push_back (i.node.get());

            return nodes;
        }

        bool isReadyToProcess() override
        {
            for (auto& i : inputs)
                if (! i.node->hasProcessed())
                    return false;

            return true;
        }

        void prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo& info) override
        {
            // The MIDI inputs' receivers hear their inputs from now (the last graph's, still
            // playing, go with it; each input plays only through its newest player)
            for (auto& r : receivers)
                r->prepare (info.sampleRate, info.blockSize);

            song->setHostGraph (hostGraphFor (info));
        }

        /** Whether one of the tracks' live inputs is a node Tracktion's graph plays. */
        bool hasTracktionInputs() const noexcept
        {
            for (auto& i : inputs)
                if (i.slot != nullptr)
                    return true;

            return false;
        }

        void process (ProcessContext& pc) override
        {
            const auto blockNum = song->beginBlock();

            for (auto& i : inputs)
            {
                auto out = i.node->getProcessedOutput();
                auto& slot = *i.slot;
                slot.numChannels = std::min ((int) out.audio.getNumChannels(), (int) slot.audio.size());
                slot.numSamples = slot.audio.empty() ? (int) out.audio.getNumFrames()
                                                     : std::min ((int) out.audio.getNumFrames(), (int) slot.audio.front().size());

                for (int c = 0; c < slot.numChannels; ++c)
                {
                    auto src = out.audio.getChannel ((choc::buffer::ChannelCount) c);

                    for (int s = 0; s < slot.numSamples; ++s)
                        slot.audio[(size_t) c][(size_t) s] = src.getSample (0, (choc::buffer::FrameCount) s);
                }

                slot.midi.clear();

                for (auto& m : out.midi)
                    slot.midi.add (m.getRawData(), (size_t) m.getRawDataSize(), m.getTimeStamp(), m.mpeSourceID);

                slot.block = blockNum;
            }

            auto buffer = tracktion::graph::toAudioBuffer (pc.buffers.audio);
            auto& playHead = getPlayHead();
            const auto numSamples = buffer.getNumSamples();

            for (size_t t = 0; t < taps.size(); ++t)
            {
                taps[t]->numSamples = std::min (numSamples, taps[t]->capacity);
                tapArgs[t].audio.numSamples = taps[t]->numSamples;
            }

            song->beginInputPiece();
            song->process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), numSamples,
                           getTimelineSampleRange().getStart(), getEditTimeRange(),
                           playHead.isPlaying(), getPlayHeadState().didPlayheadJump(),
                           getPlayHeadState().isFirstBlockOfLoop(), getPlayHeadState().isLastBlockOfLoop(),
                           getProcessState().getSyncRange().start.monotonicBeat.v.inBeats(),
                           tapArgs.data(), (int) tapArgs.size());
            song->endInputPiece (numSamples);
        }

        /** Plays what the song sends to another output into a buffer each block, for the node
            that plays it there. Only while the graph is being built. */
        void addTap (std::shared_ptr<TapBuffer> tap)
        {
            Player::Tap t;
            t.key = tap->key;
            t.audio = { tap->pointers.data(), (int) tap->pointers.size(), 0 };
            t.midi = &tap->midi;
            tapArgs.push_back (t);
            taps.push_back (std::move (tap));
        }

    private:
        std::shared_ptr<LiveSong> song;
        std::vector<Input> inputs;
        std::vector<std::unique_ptr<LiveMidiInputReceiver>> receivers;
        size_t nodeID;
        std::vector<std::shared_ptr<TapBuffer>> taps;
        std::vector<Player::Tap> tapArgs;

        /** What the engine plays in place of the graph this is in, if it can: as the song has
            it, compared with Tracktion's graph build (each other output the song plays into, as
            late, and the whole of it as late as Tracktion's graph lines it up). */
        std::shared_ptr<HostGraph> hostGraphFor (const tracktion::graph::PlaybackInitialisationInfo& info)
        {
            auto plan = planFor (*song, info.sampleRate, std::max (info.blockSize, song->getSpec().maxBlockSize), hasTracktionInputs());

            std::vector<std::pair<int, int>> ours, theirs;

            for (auto [key, latency] : song->getTapLatencies())
                if (otherOutputFor (song->getEdit().engine, key) != nullptr)
                    ours.emplace_back (key, latency);

            for (auto& tap : taps)
                theirs.emplace_back (tap->key, tap->latency);

            std::sort (ours.begin(), ours.end());
            std::sort (theirs.begin(), theirs.end());
            bool same = ours == theirs;

            for (auto& tap : taps)
                same = same && otherOutputFor (song->getEdit().engine, tap->key) == tap->device;

            planOutputsCompared.fetch_add (1, std::memory_order_relaxed);

            if (! same)
                planOutputDifferences.fetch_add (1, std::memory_order_relaxed);

            const auto tracktions = info.nodeGraph.rootNode != nullptr ? info.nodeGraph.rootNode->getNodeProperties().latencyNumSamples : 0;
            planLatenciesCompared.fetch_add (1, std::memory_order_relaxed);

            if (tracktions != plan->latency)
                planLatencyDifferences.fetch_add (1, std::memory_order_relaxed);

            return plan;
        }
    };

    //==============================================================================
    /** What the engine's song sends to another audio output, where Tracktion plays that
        output: taken from the song's node each block, as late as the engine says it is. */
    class LiveTapNode final : public tracktion::graph::Node
    {
    public:
        LiveTapNode (tracktion::graph::Node& songNode, std::shared_ptr<TapBuffer> t, int latencySamples, size_t id)
            : source (songNode), tap (std::move (t)), latency (latencySamples), nodeID (id)
        {
        }

        tracktion::graph::NodeProperties getNodeProperties() override
        {
            tracktion::graph::NodeProperties props;
            props.hasAudio = true;
            props.hasMidi = true;
            props.numberOfChannels = (int) tap->pointers.size();
            props.latencyNumSamples = latency;
            props.nodeID = nodeID;
            return props;
        }

        std::vector<tracktion::graph::Node*> getDirectInputNodes() override     { return { &source }; }
        bool isReadyToProcess() override                                        { return source.hasProcessed(); }
        void prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo&) override {}

        void process (ProcessContext& pc) override
        {
            auto buffer = tracktion::graph::toAudioBuffer (pc.buffers.audio);
            const auto n = std::min (buffer.getNumSamples(), tap->numSamples);

            for (int c = 0; c < buffer.getNumChannels(); ++c)
            {
                if (c < (int) tap->pointers.size() && n > 0)
                    std::copy (tap->pointers[(size_t) c], tap->pointers[(size_t) c] + n, buffer.getWritePointer (c));

                if (n < buffer.getNumSamples())
                    std::fill (buffer.getWritePointer (c) + std::max (0, n), buffer.getWritePointer (c) + buffer.getNumSamples(), 0.0f);
            }

            auto& midi = pc.buffers.midi;
            midi.clear();
            midi.isAllNotesOff = tap->midi.allNotesOff;

            for (auto m : tap->midi)
                midi.addMidiMessage (juce::MidiMessage (m.data, (int) m.size, m.time), m.time, (te::MPESourceID) m.source);
        }

    private:
        tracktion::graph::Node& source;
        std::shared_ptr<TapBuffer> tap;
        int latency;
        size_t nodeID;
    };

    //==============================================================================
    /** The click, played by the engine where Tracktion plays its own: after the song's level
        meter and fade, while the song plays the engine's way. */
    /** Where a song's play head is, as the engine has it: its transport (while the song's
        connected) and the time being heard (while the engine plays the song's block). */
    struct SongPlayHead
    {
        std::atomic<Transport*> transport { nullptr };
        std::atomic<LiveTiming*> timing { nullptr };           // its play waiting for the next block, and where it goes then
        std::atomic<double> audible { std::numeric_limits<double>::quiet_NaN() };
        std::atomic<bool> recording { false };                  // from punching in until recording stops
        std::atomic<bool> recordAsked { false };                // from recording being asked for (its count-in and all) until it stops
        mutable std::atomic<bool> clickDiffered { false };      // whether the click's last read of it differed from Tracktion's (audio thread)
    };

    std::atomic<int64_t> clickRecordingReads { 0 }, clickRecordingDifferences { 0 }, clickRecordingSteps { 0 };
    std::atomic<int64_t> rateReads { 0 }, rateDifferences { 0 }, partsMade { 0 };
    std::atomic<int64_t> clockStartsCompared { 0 }, clockStartsDiffering { 0 }, rangesCompared { 0 }, rangesDiffering { 0 };
    std::atomic<double> lastRateGiven { 0.0 }, lastRateTaken { 0.0 };
    std::atomic<bool> lastRateFirst { false };

    /** Whether any of the song's takes is recording, for the click: the engine's count
        (compared with Tracktion's context's count, while there's a context). Audio thread. */
    bool anyRecording (const Recording::TakeFeed& feed, const te::EditPlaybackContext* context) noexcept
    {
        const bool ours = Recording::numTakesRecording (feed) >= 1;

        if (context != nullptr)
            Recording::countRecordingRead (ours, context->getNumActivelyRecordingDevices() >= 1);

        return ours;
    }

    /** Whether the click's "only while recording" clicks: from recording being asked for, as
        the engine has it (compared with Tracktion's transport, which it's read in step with).
        The engine's and Tracktion's are set one just after the other on the main thread, so
        a read can fall between the two: a read that differs counts as a difference only if
        the one before it did too (otherwise it's counted as a step, the two out of step for
        one block). */
    bool clickHearsRecording (const SongPlayHead* head, bool tracktions) noexcept
    {
        if (head == nullptr)
            return tracktions;

        const bool ours = head->recordAsked.load (std::memory_order_relaxed);
        clickRecordingReads.fetch_add (1, std::memory_order_relaxed);

        if (ours == tracktions)
            head->clickDiffered.store (false, std::memory_order_relaxed);
        else if (head->clickDiffered.exchange (true, std::memory_order_relaxed))
            clickRecordingDifferences.fetch_add (1, std::memory_order_relaxed);
        else
            clickRecordingSteps.fetch_add (1, std::memory_order_relaxed);

        return ours;
    }

    std::map<te::Edit*, std::weak_ptr<SongPlayHead>>& songPlayHeads()
    {
        static std::map<te::Edit*, std::weak_ptr<SongPlayHead>> m;
        return m;
    }

    /** The song's play head, made if it hasn't one. Main thread. */
    std::shared_ptr<SongPlayHead> songPlayHeadFor (te::Edit& edit)
    {
        auto& m = songPlayHeads();

        for (auto i = m.begin(); i != m.end();)
            i = i->second.expired() ? m.erase (i) : std::next (i);

        if (auto i = m.find (&edit); i != m.end())
            if (auto existing = i->second.lock())
                return existing;

        auto made = std::make_shared<SongPlayHead>();
        m[&edit] = made;
        return made;
    }

    class LiveClickNode final : public tracktion::graph::Node
    {
    public:
        LiveClickNode (te::Edit& e, std::shared_ptr<LiveSong> s, int channels, tracktion::graph::PlayHead& ph)
            : edit (e), song (std::move (s)), numChannels (channels), playHead (ph),
              context (edit.getTransport().getCurrentPlaybackContext()), songHead (songPlayHeadFor (edit)),
              feed (Recording::takeFeedFor (edit))
        {
        }

        ~LiveClickNode() override
        {
            releaseOnMainThread (song);
            releaseOnMainThread (songHead);
            releaseOnMainThread (feed);
        }

        tracktion::graph::NodeProperties getNodeProperties() override
        {
            tracktion::graph::NodeProperties props;
            props.hasAudio = true;
            props.numberOfChannels = numChannels;
            auto pid = edit.getProjectItemRef().getProjectItemID();
            props.nodeID = pid ? (size_t) pid->getRawID() : size_t (0);
            return props;
        }

        std::vector<tracktion::graph::Node*> getDirectInputNodes() override     { return {}; }
        bool isReadyToProcess() override                                        { return true; }

        void prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo& info) override
        {
            if (juce::exactlyEqual (sampleRate, info.sampleRate))
                return;

            sampleRate = info.sampleRate;
            Click::Sounds sounds;
            sounds.big = loadClickSound (edit, sampleRate, true);
            sounds.little = loadClickSound (edit, sampleRate, false);
            click.setSounds (std::move (sounds));
        }

        void process (ProcessContext& pc) override
        {
            if (playHead.isUserDragging() || ! playHead.isPlaying())
                return;

            const auto* tempo = song->getTempo();

            if (tempo == nullptr)
                return;

            const auto split = tracktion::graph::referenceSampleRangeToSplitTimelineRange (playHead, pc.referenceSampleRange);
            const auto editTime = tracktion::timeRangeFromSamples (split.timelineRange1, sampleRate);
            const auto range = edit.getClickTrackRange();

            Click::Settings s;
            s.on = edit.clickTrackEnabled.get();
            s.recordingOnly = edit.clickTrackRecordingOnly.get();
            const bool takesRecording = anyRecording (*feed, context);
            s.recording = clickHearsRecording (songHead.get(), edit.getTransport().isRecording()) || takesRecording;
            s.emphasiseBars = edit.clickTrackEmphasiseBars.get();
            s.gain = edit.getClickTrackVolume();
            s.rangeStart = range.getStart().inSeconds();
            s.rangeEnd = range.getEnd().inSeconds();

            auto buffer = tracktion::graph::toAudioBuffer (pc.buffers.audio);
            click.process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), buffer.getNumSamples(), sampleRate,
                           editTime.getStart().inSeconds(), editTime.getEnd().inSeconds(), *tempo, s);
            clickBlocksPlayed.fetch_add (1, std::memory_order_relaxed);
        }

    private:
        te::Edit& edit;
        std::shared_ptr<LiveSong> song;
        int numChannels;
        tracktion::graph::PlayHead& playHead;
        const te::EditPlaybackContext* context;
        std::shared_ptr<SongPlayHead> songHead;
        std::shared_ptr<Recording::TakeFeed> feed;     // the song's takes, to know what's recording
        double sampleRate = 0.0;
        Click click;
    };

    //==============================================================================
    /** The track whose sound or MIDI a track's input device plays into other tracks. */
    te::AudioTrack* trackPlaying (te::Edit& edit, te::InputDevice& device)
    {
        for (auto t : te::getAudioTracks (edit))
            if (static_cast<te::InputDevice*> (&t->getWaveInputDevice()) == &device
                 || static_cast<te::InputDevice*> (&t->getMidiInputDevice()) == &device)
                return t;

        return nullptr;
    }

    /** Whether another track played into a track is heard there, as Tracktion decides. */
    bool monitorsTrack (te::InputDeviceInstance& in)
    {
        switch (in.owner.getMonitorMode())
        {
            case te::InputDevice::MonitorMode::on:          return true;
            case te::InputDevice::MonitorMode::automatic:   return in.isRecordingActive();
            case te::InputDevice::MonitorMode::off:         return false;
        }

        return false;
    }

    std::atomic<int64_t> trackInputsRead { 0 }, trackInputsDiffering { 0 };

    /** Whether a track's own input goes to a track, and is heard there, as the song has it
        (the input's monitoring: always, while it's armed anywhere, or never); compared with
        Tracktion's instance of it, where there's one. */
    std::pair<bool, bool> trackInputOn (const Node* songInputs, te::InputDevice& device, te::InputDeviceInstance* in, te::AudioTrack& t)
    {
        const auto* source = trackPlaying (t.edit, device);
        const auto* node = songInputs == nullptr || source == nullptr ? nullptr
            : inputs::findTrackInput (*songInputs, source->itemID.toString().toStdString(), dynamic_cast<te::MidiInputDevice*> (&device) != nullptr);
        const bool goes = node != nullptr && device.isEnabled() && inputs::goesTo (*node, t.itemID.toString().toStdString());
        bool heard = false;

        switch (device.getMonitorMode())
        {
            case te::InputDevice::MonitorMode::on:          heard = true; break;
            case te::InputDevice::MonitorMode::automatic:   heard = node != nullptr && inputs::isArmedAnywhere (*node); break;
            case te::InputDevice::MonitorMode::off:         heard = false; break;
        }

        if (in != nullptr)
        {
            trackInputsRead.fetch_add (1, std::memory_order_relaxed);

            if (goes != in->getTargets().contains (t.itemID) || (goes && heard != monitorsTrack (*in)))
                trackInputsDiffering.fetch_add (1, std::memory_order_relaxed);
        }

        return { goes, heard };
    }

    /** An input's settings: the engine's. */
    inputs::Settings settingsOf (te::InputDevice& device)
    {
        return inputSettingsOf (device);
    }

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

    /** The song's own transport, as the engine's play head for it plays it (null if the
        engine hasn't made one). Main thread. */
    std::shared_ptr<const Transport> songTransportFor (te::Edit&);

    std::atomic<int64_t> midiInputsMadeAlone { 0 };

    std::unique_ptr<tracktion::graph::Node> nodeFor (te::Edit& edit, const te::CreateNodeParams& params)
    {
        auto song = liveSongFor (edit);
        song->setHostGraph (nullptr);   // until the graph being built is ready, Tracktion plays it

        // Each track's live inputs, as Tracktion would play them
        std::vector<std::tuple<te::EditItemID, size_t, std::unique_ptr<tracktion::graph::Node>>> made;
        std::vector<std::unique_ptr<LiveMidiInputReceiver>> receivers;     // MIDI inputs' receivers
        LiveSong::Inputs channels;
        bool allAligned = true;
        songGraphsFromTracktion.fetch_add (1, std::memory_order_relaxed);

        if (whyNotLive (edit).isEmpty())
        {
            // The song's inputs, and where they go, as the song has them
            EditSongWriter songNow (edit);
            const auto* songInputs = songNow.nodeFor (edit.state.getChildWithName (te::IDs::INPUTDEVICES));

            for (auto t : te::getAudioTracks (edit))
            {
                // The inputs Tracktion's nodes are for, in the same order
                juce::Array<te::InputDeviceInstance*> all, ins;

                if (! params.forRendering)
                    if (auto context = edit.getCurrentPlaybackContext())
                        for (auto in : context->getAllInputs())
                        {
                            all.add (in);

                            if ((in->isLivePlayEnabled (*t) || in->getInputDevice().isTrackDevice()) && in->getTargets().contains (t->itemID))
                                ins.add (in);
                        }

                auto nodes = te::createLiveInputNodesForTrack (*t, params.processState.playHeadState, params);
                const bool aligned = (int) nodes.size() == ins.size();
                allAligned = allAligned && aligned;
                auto& list = channels[t->itemID];
                size_t next = 0;

                for (auto* in : (aligned ? all : ins))
                {
                    const bool tracktions = ins.contains (in);
                    std::unique_ptr<tracktion::graph::Node> node;

                    if (tracktions && next < nodes.size())
                        node = std::move (nodes[next++]);

                    auto& device = in->getInputDevice();

                    // One from the audio device: heard as the song and its settings say, and read
                    // by the engine (its input goes on taking the device's sound, for recording)
                    if (aligned && ! device.isTrackDevice())
                        if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&device))
                        {
                            const auto* inputNode = songInputs == nullptr ? nullptr
                                : inputs::find (*songInputs, wave->getDeviceID().toStdString(), wave->getName().toStdString());

                            if (inputNode != nullptr
                                 && inputs::heardOn (*inputNode, t->itemID.toString().toStdString(), settingsOf (*wave), t->acceptsInput()))
                            {
                                LiveSong::Input heard;
                                heard.channels = node != nullptr ? (int) node->getNodeProperties().numberOfChannels
                                                                 : std::max (1, wave->getChannelSet().size());
                                heard.device = wave;
                                heard.deviceChannels = deviceChannelsOf (*wave);
                                list.push_back (heard);
                            }

                            continue;
                        }

                    // A MIDI input (not one of Tracktion's hosted ones, nor a track's): heard as
                    // the song and its settings say, and played by the engine; Tracktion's input
                    // goes on taking its messages, for recording, handing them to the receiver, which
                    // the song's node keeps (not a node in Tracktion's graph)
                    if (aligned && ! device.isTrackDevice())
                        if (auto* midiIn = dynamic_cast<te::MidiInputDevice*> (&device))
                            if (! te::HostedAudioDeviceInterface::isHostedMidiInputDevice (*midiIn))
                            {
                                const auto* inputNode = songInputs == nullptr ? nullptr
                                    : inputs::find (*songInputs, midiIn->getDeviceID().toStdString(), midiIn->getName().toStdString());

                                if (inputNode != nullptr
                                     && inputs::heardOn (*inputNode, t->itemID.toString().toStdString(), settingsOf (*midiIn), t->acceptsInput()))
                                {
                                    LiveSong::Input heard;
                                    heard.midiInputId = midiIn->getDeviceID().toStdString();
                                    auto parts = makeLiveMidiInput (edit, in, *midiIn, songTransportFor (edit), t->itemID,
                                                                    song->carriedMidiInput (t->itemID, heard.midiInputId));
                                    heard.midi = parts.share;
                                    receivers.push_back (std::move (parts.receiver));
                                    list.push_back (heard);
                                }

                                continue;
                            }

                    if (! tracktions || node == nullptr)
                        continue;

                    // MIDI inputs played through the engine in place of Tracktion's node for them
                    if (aligned && isTracktionLiveMidiInputNode (*node))
                        if (auto* midiIn = dynamic_cast<te::MidiInputDevice*> (&device))
                            node = makeLiveMidiInputNode (*in, *midiIn, params.processState.playHeadState, t->itemID);

                    // Another track played into it is played by the engine, from that track
                    if (aligned && device.isTrackDevice())
                    {
                        LiveSong::Input from;
                        from.fromTrack = trackPlaying (edit, device);
                        from.monitored = trackInputOn (songInputs, device, in, *t).second;
                        list.push_back (from);
                        continue;
                    }

                    made.emplace_back (t->itemID, list.size(), std::move (node));
                    list.push_back ({ (int) std::get<2> (made.back())->getNodeProperties().numberOfChannels });
                }
            }
        }

        song->setInputs (channels);
        song->keepReceivers ({});
        song->setInputsAllOwn (allAligned && made.empty());
        juce::String whyNot;

        if (! song->build (params.sampleRate, params.blockSize, whyNot))
        {
            failedBuilds().add (whyNot);
            return {};
        }

        std::vector<LiveSongNode::Input> inputs;

        for (auto& [id, index, n] : made)
            inputs.push_back ({ std::move (n), song->slotFor (id, index, channels[id][index].channels, params.blockSize) });

        auto node = std::make_unique<LiveSongNode> (params.processState, std::move (song), std::move (inputs), std::move (receivers),
                                                    (size_t) std::hash<const void*>() (&edit) ^ 0x5f3759df);
        songNodes()[&edit] = node.get();
        return node;
    }

    std::atomic<int64_t> inputListsRead { 0 }, inputListsDiffering { 0 }, inputsAheadOfContext { 0 };
    juce::String& lastInputListDifference()     { static juce::String d; return d; }    // (main thread)

    /** An input a song may hear: the device, and Tracktion's instance of it, if there's one. */
    struct InputSource
    {
        te::InputDevice* device = nullptr;
        te::InputDeviceInstance* instance = nullptr;
    };

    /** The inputs a song may hear, from the device manager's own (those turned on), in the
        order Tracktion's context keeps its instances of them: the audio inputs, then the
        tracks' (the context's, while there's one), then the MIDI inputs, then the tracks'.
        Compared with the context's list. Main thread. */
    std::vector<InputSource> inputSourcesOf (te::Edit& edit, te::EditPlaybackContext* context)
    {
        auto& dm = edit.engine.getDeviceManager();
        std::vector<InputSource> sources;
        auto instanceOf = [context] (te::InputDevice& d) { return context != nullptr ? context->getInputFor (&d) : nullptr; };

        auto tracks = [&] (bool midi)
        {
            for (auto t : te::getAudioTracks (edit))
                if (auto& d = midi ? static_cast<te::InputDevice&> (t->getMidiInputDevice()) : static_cast<te::InputDevice&> (t->getWaveInputDevice()); d.isEnabled())
                    sources.push_back ({ &d, instanceOf (d) });
        };

        for (int i = 0; i < dm.getNumWaveInDevices(); ++i)
            if (auto* wi = dm.getWaveInDevice (i); wi != nullptr && wi->isEnabled())
                sources.push_back ({ wi, instanceOf (*wi) });

        tracks (false);

        for (int i = 0; i < dm.getNumMidiInDevices(); ++i)
            if (auto mi = dm.getMidiInDevice (i); mi != nullptr && mi->isEnabled())
                sources.push_back ({ mi.get(), instanceOf (*mi) });

        tracks (true);

        if (context != nullptr)
        {
            // (an input just turned on that the context hasn't made an instance of yet, as it
            // makes them a moment later, is counted apart: the engine's list is the newer)
            const auto theirs = context->getAllInputs();
            std::vector<te::InputDeviceInstance*> ours;

            for (auto& src : sources)
                if (src.instance != nullptr)
                    ours.push_back (src.instance);
                else
                    inputsAheadOfContext.fetch_add (1, std::memory_order_relaxed);

            bool same = (int) ours.size() == theirs.size();

            for (size_t i = 0; same && i < ours.size(); ++i)
                same = ours[i] == theirs[(int) i];

            inputListsRead.fetch_add (1, std::memory_order_relaxed);

            if (! same)
            {
                inputListsDiffering.fetch_add (1, std::memory_order_relaxed);
                juce::String d = "ours:";

                for (auto& src : sources)
                    d << " " << src.device->getName() << (src.device->isTrackDevice() ? "(t)" : "") << (src.instance == nullptr ? "(no instance)" : "");

                d << "; theirs:";

                for (auto* in : theirs)
                    d << " " << in->getInputDevice().getName() << (in->getInputDevice().isTrackDevice() ? "(t)" : "");

                lastInputListDifference() = d;
            }
        }

        return sources;
    }

    /** An input's monitoring changed: the song's graph built anew by the engine with the inputs
        now heard, without Tracktion building one, where every input's the engine's and the
        MIDI inputs it plays are the same ones (each keeps its receiver in the song's node).
        False if Tracktion's to build it. Main thread. */
    /** The song's live inputs, as the engine would play them, building the song alone: each
        track's inputs as the song and the inputs' settings have them; MIDI inputs it heard
        before (in `before`) carried on with, new ones made (into `made`, their receivers to
        be kept by the song). Empty if an input's one only Tracktion plays. Main thread. */
    std::optional<LiveSong::Inputs> inputsAlone (te::Edit& edit, LiveSong& song, te::EditPlaybackContext* context,
                                                 const LiveSong::Inputs& before, std::vector<LiveMidiInputParts>& made)
    {
        EditSongWriter songNow (edit);
        const auto* songInputs = songNow.nodeFor (edit.state.getChildWithName (te::IDs::INPUTDEVICES));
        LiveSong::Inputs channels;
        const auto sources = inputSourcesOf (edit, context);

        for (auto t : te::getAudioTracks (edit))
        {
            auto& list = channels[t->itemID];
            auto was = before.find (t->itemID);
            const auto* wasList = was != before.end() ? &was->second : nullptr;

            for (auto& source : sources)
            {
                auto* in = source.instance;
                auto& device = *source.device;
                const auto [trackGoes, trackHeard] = device.isTrackDevice() ? trackInputOn (songInputs, device, in, *t) : std::pair { false, false };
                const bool tracktions = device.isTrackDevice() ? trackGoes
                                                               : in != nullptr && in->isLivePlayEnabled (*t) && in->getTargets().contains (t->itemID);

                if (! device.isTrackDevice())
                {
                    if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&device))
                    {
                        const auto* inputNode = songInputs == nullptr ? nullptr
                            : inputs::find (*songInputs, wave->getDeviceID().toStdString(), wave->getName().toStdString());

                        if (inputNode != nullptr
                             && inputs::heardOn (*inputNode, t->itemID.toString().toStdString(), settingsOf (*wave), t->acceptsInput()))
                        {
                            LiveSong::Input heard;
                            heard.channels = std::max (1, wave->getChannelSet().size());
                            heard.device = wave;
                            heard.deviceChannels = deviceChannelsOf (*wave);
                            list.push_back (heard);
                        }

                        continue;
                    }

                    if (auto* midiIn = dynamic_cast<te::MidiInputDevice*> (&device))
                    {
                        if (te::HostedAudioDeviceInterface::isHostedMidiInputDevice (*midiIn))
                            return std::nullopt;

                        const auto* inputNode = songInputs == nullptr ? nullptr
                            : inputs::find (*songInputs, midiIn->getDeviceID().toStdString(), midiIn->getName().toStdString());

                        if (inputNode != nullptr
                             && inputs::heardOn (*inputNode, t->itemID.toString().toStdString(), settingsOf (*midiIn), t->acceptsInput()))
                        {
                            // The same one, still fed by its receiver (kept by the song's node)
                            const auto id = midiIn->getDeviceID().toStdString();
                            const LiveSong::Input* same = nullptr;

                            if (wasList != nullptr)
                                for (auto& w : *wasList)
                                    if (w.midi != nullptr && w.midiInputId == id)
                                        same = &w;

                            if (same != nullptr)
                            {
                                list.push_back (*same);
                            }
                            else
                            {
                                // A new one: made by the engine, its receiver kept by the song
                                auto transport = songTransportFor (edit);

                                if (transport == nullptr)
                                    return std::nullopt;

                                LiveSong::Input heard;
                                heard.midiInputId = id;
                                // (no instance of Tracktion's to compare with: the song keeps it,
                                // which may be longer than Tracktion's context keeps its instances)
                                auto parts = makeLiveMidiInput (edit, nullptr, *midiIn, std::move (transport), t->itemID,
                                                                song.carriedMidiInput (t->itemID, id));
                                heard.midi = parts.share;
                                made.push_back (std::move (parts));
                                list.push_back (heard);
                            }
                        }

                        continue;
                    }
                }

                if (! tracktions)
                    continue;

                if (! device.isTrackDevice())
                    return std::nullopt;   // (one only Tracktion plays)

                LiveSong::Input from;
                from.fromTrack = trackPlaying (edit, device);
                from.monitored = trackHeard;
                list.push_back (from);
            }

        }

        return channels;
    }

    bool rebuildInputsAlone (te::Edit& edit, bool inputsChanged)
    {
        auto context = edit.getCurrentPlaybackContext();

        if (context == nullptr && ! heldWithoutContext (edit))
            return true;    // (nothing's playing it: its next graph reads the settings)

        auto found = liveSongs().find (&edit);
        auto song = found != liveSongs().end() ? found->second.lock() : nullptr;

        if (song == nullptr || ! song->isLive() || ! song->areInputsAllOwn() || ! whyNotLive (edit).isEmpty())
            return false;

        std::vector<LiveMidiInputParts> made;   // new MIDI inputs
        auto collected = inputsAlone (edit, *song, context, song->getInputs(), made);

        if (! collected.has_value())
            return false;

        auto channels = std::move (*collected);

        // The new MIDI inputs hear their inputs from now (as the graph's node's would, as it's
        // about to play)
        const auto spec = song->getSpec();

        for (auto& m : made)
            m.receiver->prepare (spec.sampleRate, song->getDeviceBlockSize());

        if (! song->rebuildWith (std::move (channels)))
            return false;

        midiInputsMadeAlone.fetch_add ((int64_t) made.size(), std::memory_order_relaxed);
        song->keepReceivers (std::move (made));

        if (inputsChanged)
            inputRebuilds.fetch_add (1, std::memory_order_relaxed);

        return true;
    }

    /** The song changed while the engine plays its whole block: built anew by the engine with
        its inputs as they are now, and the plan it plays by made from it, without Tracktion
        building a graph (its last goes unplayed, as the engine plays every block). False if
        Tracktion's to build one: the engine's not playing the whole block now, or wouldn't once
        it's changed, the device's rate or block size has changed, or an input's one only
        Tracktion plays. Main thread. */
    bool rebuildSongAlone (te::Edit& edit)
    {
        if (! songsRebuiltAlone.load() || ! isOwn() || (edit.getCurrentPlaybackContext() == nullptr && ! heldWithoutContext (edit)))
            return false;

        auto found = liveSongs().find (&edit);
        auto song = found != liveSongs().end() ? found->second.lock() : nullptr;

        if (song == nullptr || ! song->isLive() || ! song->playsWhole())
            return false;

        auto& dm = edit.engine.getDeviceManager();
        const auto spec = song->getSpec();

        if (! juce::exactlyEqual (dm.getSampleRate(), spec.sampleRate) || dm.getBlockSize() != song->getDeviceBlockSize())
            return false;

        if (! rebuildInputsAlone (edit, false))
            return false;

        auto plan = planFor (*song, spec.sampleRate, spec.maxBlockSize, false);

        if (! plan->eligible)
            return false;

        song->setHostGraph (std::move (plan));
        songRebuildsAlone.fetch_add (1, std::memory_order_relaxed);
        return true;
    }

    std::optional<float> shownValueOf (const te::AutomatableParameter& p)
    {
        auto* device = deviceOf<ElsewhereDevice> (p.getPlugin());
        auto* fader = dynamic_cast<VolumeAndPanPlugin*> (p.getPlugin());
        auto* hosted = dynamic_cast<te::ExternalPlugin*> (p.getPlugin());
        auto* ownHosted = dynamic_cast<HostedPlugin*> (p.getPlugin());

        if (device == nullptr && fader == nullptr && hosted == nullptr && ownHosted == nullptr)
            return {};

        // A hosted plug-in's control the engine moves: where the plug-in has it
        if (hosted != nullptr && (p.getCurve().getNumPoints() == 0 && p.getAssignments().isEmpty()))
            return {};

        auto existing = liveSongs().find (&p.getEdit());

        if (existing == liveSongs().end())
            return {};

        if (auto song = existing->second.lock(); song == nullptr || ! song->isLive())
            return {};

        if (hosted != nullptr)
        {
            if (engineMovesControl (p))
                if (auto* instance = hosted->getAudioPluginInstance())
                    if (auto* param = instance->getParameters()[hosted->getHostedParameterIndexFor (p)])
                        return param->getValue();

            return {};
        }

        if (fader != nullptr)
        {
            auto& control = &p == fader->volParam.get() ? fader->getProcessor().volume : fader->getProcessor().pan;

            if ((&p == fader->volParam.get() || &p == fader->panParam.get()) && control.isAutomated())
                return control.get();

            return {};
        }

        auto automatedIn = [&p] (auto& d) -> std::optional<float>
        {
            for (size_t i = 0; i < d.getNumControls(); ++i)
                if (&d.getTracktionControl (i) == &p)
                    if (auto& control = d.getEngineControl (i); control.isAutomated())
                        return control.get();

            return {};
        };

        return ownHosted != nullptr ? automatedIn (*ownHosted) : automatedIn (*device);
    }

    std::optional<std::pair<float, float>> shownModulatorOf (const te::Modifier& m)
    {
        auto existing = liveSongs().find (&m.edit);

        if (existing == liveSongs().end())
            return {};

        if (auto song = existing->second.lock())
            return song->shownModulator (m);

        return {};
    }

    std::unique_ptr<tracktion::graph::Node> otherOutputNodeFor (te::Edit& edit, const te::CreateNodeParams& params, te::OutputDevice& device)
    {
        // Only alongside the engine playing the song (its node was made just before)
        auto existing = liveSongs().find (&edit);
        auto songNode = songNodes().find (&edit);

        if (existing == liveSongs().end() || songNode == songNodes().end())
            return {};

        auto song = existing->second.lock();
        const auto key = otherOutputOf (edit.engine, device);

        if (song == nullptr || ! song->isLive() || key == 0)
            return {};

        const auto latency = song->getTapLatencySamples (key);

        if (latency < 0)
            return {};

        auto tap = std::make_shared<TapBuffer> (key, 2, params.blockSize);
        tap->device = &device;
        tap->latency = latency;
        songNode->second->addTap (tap);
        return std::make_unique<LiveTapNode> (*songNode->second, std::move (tap), latency,
                                              ((size_t) std::hash<const void*>() (&edit) ^ 0x5f3759df) + (size_t) key);
    }

    std::unique_ptr<tracktion::graph::Node> clickNodeFor (te::Edit& edit, const te::CreateNodeParams& params, int numChannels)
    {
        // Only alongside the engine playing the song (this graph's song was built just before)
        auto existing = liveSongs().find (&edit);

        if (existing == liveSongs().end())
            return {};

        auto song = existing->second.lock();

        if (song == nullptr || ! song->isLive())
            return {};

        return std::make_unique<LiveClickNode> (edit, std::move (song), numChannels, params.processState.playHeadState.playHead);
    }
}

//==============================================================================
namespace
{
    std::atomic<int64_t> blocksClocked { 0 }, clockDifferences { 0 }, blocksClockedOwn { 0 };
    std::atomic<int64_t> tempoMovesByEngine { 0 }, tempoMovesCompared { 0 }, tempoMoveDifferences { 0 };
    std::atomic<int64_t> blocksStretched { 0 }, wholeBlocksPlayed { 0 }, wholeBlocksLost { 0 };
    std::atomic<bool> wholeBlocksByEngine { true };
    std::atomic<bool> tracktionKeptInStep { false };   // (tests: Tracktion's process state kept in step, to compare)
    std::atomic<int64_t> blocksHosted { 0 };

    /** Plays a song's whole block itself, in place of Tracktion's graph, whenever the graph
        last prepared for it has nothing the engine doesn't play (see HostGraph): each piece of
        the block (split round the end of the loop and at tempo changes, as Tracktion splits it),
        the song into the main output's channels with the master level meter and the click, what
        it sends to other outputs into theirs, each as late as the graph would have it, and the
        audible time kept up. Otherwise Tracktion's graph plays the block, the song in it,
        carrying on from the same song. Audio thread. */
    /** The engine's transport behind a play head, if it's the engine's. */
    Transport* engineTransportOf (tracktion::graph::PlayHead&);

    std::atomic<int64_t> blockStatesCompared { 0 }, blockStateDifferences { 0 }, splitsCompared { 0 }, splitDifferences { 0 };


    std::atomic<int64_t> playingReads { 0 }, playingDifferences { 0 };
    std::atomic<int64_t> recordingReads { 0 }, recordingDifferences { 0 };
    std::atomic<int> punchesPlanned { 0 }, punchesDiffering { 0 }, punchesFromContext { 0 }, goesGiven { 0 };
    std::mutex punchDifferenceLock;
    std::string lastPunchDifference;

    std::shared_ptr<SongPlayHead> connectedPlayHead (te::Edit& edit)
    {
        auto& m = songPlayHeads();
        const auto i = m.find (&edit);
        return i != m.end() ? i->second.lock() : nullptr;
    }

    te::SyncPoint toTracktion (const SyncPoint& p)
    {
        return { p.referenceSample, { te::BeatPosition::fromBeats (p.monotonicBeat) }, te::TimePosition::fromSeconds (p.unloopedTime),
                 te::TimePosition::fromSeconds (p.time), te::BeatPosition::fromBeats (p.beat) };
    }

    SyncPoint fromTracktion (const te::SyncPoint& p)
    {
        return { p.referenceSamplePosition, p.monotonicBeat.v.inBeats(), p.unloopedTime.inSeconds(), p.time.inSeconds(), p.beat.inBeats() };
    }

    /** A song's clock as it plays live, as far as Tracktion's concerned: the engine's, kept
        from its own play head and tempo map whenever the engine plays the song, carrying on
        from Tracktion's count when it takes over. Tracktion still works its own out each
        block, which is compared. */
    class EngineClock final : public te::HostSongClock
    {
    public:
        explicit EngineClock (std::shared_ptr<LiveSong> s) : song (std::move (s)) {}

        ~EngineClock() override
        {
            releaseOnMainThread (song);
        }

        std::optional<te::SyncRange> advance (juce::Range<int64_t> reference, juce::Range<int64_t> timeline,
                                              int64_t unloopedEnd, double sampleRate, const te::SyncRange& worked) override
        {
            const auto* tempo = song != nullptr && song->isLive() ? song->getTempo() : nullptr;

            if (tempo == nullptr)
            {
                following = false;
                advancedOwn = false;
                clock.continueFrom (fromTracktion (worked.end));
                return std::nullopt;
            }

            if (! following)
            {
                clock.continueFrom (fromTracktion (worked.start));
                following = true;
            }

            // Moved on already by the engine's block player, or here
            const auto r = std::exchange (advancedOwn, false)
                             ? clock.getSyncRange()
                             : clock.advance ({ reference.getStart(), reference.getEnd() }, { timeline.getStart(), timeline.getEnd() },
                                              unloopedEnd, sampleRate, *tempo);
            blocksClocked.fetch_add (1, std::memory_order_relaxed);

            auto apart = [] (const SyncPoint& a, const te::SyncPoint& b)
            {
                return std::abs (a.monotonicBeat - b.monotonicBeat.v.inBeats()) > 1.0e-6 || std::abs (a.beat - b.beat.inBeats()) > 1.0e-6
                    || std::abs (a.time - b.time.inSeconds()) > 1.0e-9 || a.referenceSample != b.referenceSamplePosition;
            };

            if (apart (r.start, worked.start) || apart (r.end, worked.end))
                clockDifferences.fetch_add (1, std::memory_order_relaxed);

            return te::SyncRange { toTracktion (r.start), toTracktion (r.end) };
        }

        /** A piece the engine's block player plays: the clock moved on by the engine itself,
            from where its transport has the piece; Tracktion's update of its process state,
            which follows, takes it and compares its own. Audio thread. */
        void advanceOwn (SampleRange reference, SampleRange timeline, int64_t unloopedEnd, double sampleRate,
                         std::optional<SyncPoint> startFrom) noexcept
        {
            const auto* tempo = song != nullptr && song->isLive() ? song->getTempo() : nullptr;

            if (tempo == nullptr)
                return;

            // Not yet keeping it: from where Tracktion's count had got to, if Tracktion's update
            // won't start it (or it moves it on, as before the engine played it)
            if (! following)
            {
                if (! startFrom.has_value())
                    return;

                clock.continueFrom (*startFrom);
                following = true;
            }

            clock.advance (reference, timeline, unloopedEnd, sampleRate, *tempo);
            advancedOwn = true;
            blocksClockedOwn.fetch_add (1, std::memory_order_relaxed);
        }

        /** Whether it's keeping the song's beats yet. Audio thread. */
        bool isFollowing() const noexcept       { return following.load (std::memory_order_relaxed); }

        /** Where its count has got to, keeping the song's beats or not (Tracktion's moves it on
            as Tracktion plays the song; nothing has, the beginning). Audio thread. */
        SyncPoint countSoFar() const noexcept   { return clock.getSyncPoint(); }

        /** Where the last piece started and ended, if the engine's keeping its clock. */
        std::optional<SyncRange> getSyncRange() const noexcept
        {
            if (! following)
                return std::nullopt;

            return clock.getSyncRange();
        }

        /** Where the song is now, if the engine's keeping its clock. Any thread. */
        std::optional<SyncPoint> getSyncPoint() const noexcept
        {
            if (! following)
                return std::nullopt;

            return clock.getSyncPoint();
        }

    private:
        std::shared_ptr<LiveSong> song;
        BeatClock clock;
        std::atomic<bool> following { false };
        bool advancedOwn = false;   // (audio thread)
    };

    std::map<te::Edit*, std::weak_ptr<EngineClock>>& engineClocks()
    {
        static std::map<te::Edit*, std::weak_ptr<EngineClock>> clocks;
        return clocks;
    }

    //==============================================================================
    /** The play head a song keeps time with as it plays live, as far as Tracktion's concerned:
        every call goes to the engine's Transport. */
    class SongParts;

    class EnginePlayHead final : public tracktion::graph::PlayHead
    {
    public:
        using Range = juce::Range<int64_t>;

        /** Plays the transport of the song's parts, keeping them while it's there. */
        EnginePlayHead (std::shared_ptr<SongParts> p, Transport& t) : parts (std::move (p)), transport (t) {}

        SongParts* getParts() const noexcept    { return parts.get(); }

        void setPosition (int64_t p) override                       { transport.setPosition (p); }
        void play (Range r, bool looped) override                   { transport.play (to (r), looped); }
        void play() override                                        { transport.play(); }
        void playSyncedToRange (Range r) override                   { transport.playSyncedToRange (to (r)); }
        void stop() override                                        { transport.stop(); }
        int64_t getPosition() const override                        { return transport.getPosition(); }
        int64_t getUnloopedPosition() const override                { return transport.getUnloopedPosition(); }
        void overridePosition (int64_t p) override                  { transport.overridePosition (p); }
        bool isPlaying() const noexcept override                    { return transport.isPlaying(); }
        bool isStopped() const noexcept override                    { return transport.isStopped(); }
        bool isLooping() const noexcept override                    { return transport.isLooping(); }
        bool isRollingIntoLoop() const noexcept override            { return transport.isRollingIntoLoop(); }
        Range getLoopRange() const noexcept override                { return from (transport.getLoopRange()); }
        void setLoopRange (bool loop, Range r, bool update) override { transport.setLoopRange (loop, to (r), update); }
        void setRollInToLoop (int64_t p) override                   { transport.setRollInToLoop (p); }
        void setUserIsDragging (bool b) override                    { transport.setUserIsDragging (b); }
        bool isUserDragging() const override                        { return transport.isUserDragging(); }
        std::chrono::system_clock::time_point getLastUserInteractionTime() const override { return transport.getLastUserInteractionTime(); }
        void setScrubbingBlockLength (int64_t n) override           { transport.setScrubbingBlockLength (n); }
        int64_t getScrubbingBlockLength() const override            { return transport.getScrubbingBlockLength(); }
        int64_t getPlayoutSyncPosition() const override             { return transport.getPlayoutSyncPosition(); }
        Range getReferenceSampleRange() const override              { return from (transport.getReferenceSampleRange()); }

        int64_t referenceSamplePositionToTimelinePosition (int64_t p) const override
        {
            return transport.referenceSamplePositionToTimelinePosition (p);
        }

        int64_t referenceSamplePositionToTimelinePositionUnlooped (int64_t p) const override
        {
            return transport.referenceSamplePositionToTimelinePositionUnlooped (p);
        }

        Range referenceSampleRangeToSourceRangeUnlooped (Range r) const override
        {
            return from (transport.referenceSampleRangeToSourceRangeUnlooped (to (r)));
        }

        void setReferenceSampleRange (Range r) override
        {
            transport.setReferenceSampleRange (to (r));
            blocksTimed.fetch_add (1, std::memory_order_relaxed);
        }

        Transport& getTransport() noexcept      { return transport; }

    private:
        std::shared_ptr<SongParts> parts;
        Transport& transport;

        static SampleRange to (Range r) noexcept        { return { r.getStart(), r.getEnd() }; }
        static Range from (SampleRange r) noexcept      { return { r.start, r.end }; }
    };

    Transport* engineTransportOf (tracktion::graph::PlayHead& p)
    {
        auto* own = dynamic_cast<EnginePlayHead*> (&p);
        return own != nullptr ? &own->getTransport() : nullptr;
    }

    /** A song's timing from block to block, as far as Tracktion's concerned: every call goes to
        the engine's LiveTiming, on the song's Transport. */
    class EngineTiming final : public te::EditPlaybackContext::HostTiming
    {
    public:
        EngineTiming (Transport& t, te::Edit& e)
            : transport (t), edit (e), timing (t), feed (Recording::takeFeedFor (e)), playHead (songPlayHeadFor (e)),
              song (liveSongFor (e))
        {
            Recording::setFedByEngine (*feed, true);
            playHead->transport.store (&transport);
            playHead->timing.store (&timing);
        }

        ~EngineTiming() override
        {
            releaseOnMainThread (song);
            Recording::setFedByEngine (*feed, false);

            if (playHead->transport.load() == &transport)
            {
                playHead->transport.store (nullptr);
                playHead->timing.store (nullptr);
            }
        }

        void postPlay() override                                    { timing.postPlay(); }
        bool isPlayPending() const override                         { return timing.isPlayPending(); }
        void postPosition (double s, std::optional<double> when) override { timing.postPosition (s, when); }
        void postRollInToLoop (double s) override                   { timing.postRollInToLoop (s); }
        std::optional<double> getPendingPosition() const override   { return timing.getPendingPosition(); }
        void setSpeedCompensation (double p) override               { timing.setSpeedCompensation (p); }
        void setTempoAdjustment (double p) override                 { timing.setTempoAdjustment (p); }
        void blockStarted() override
        {
            timing.blockStarted();

            // Where the song is as the block that's come in starts (as if it hadn't looped),
            // from the device's time for it: once a pending play's begun, before a pending
            // jump moves it
            feedFrom.reset();

            if (transport.isPlaying())
            {
                const auto streamTime = edit.engine.getDeviceManager().getCurrentStreamTime();
                const auto streamSample = static_cast<int64_t> (streamTime * sampleRate() + 0.5);
                feedFrom = transport.referenceSamplePositionToTimelinePositionUnlooped (streamSample);
            }
        }
        void resync (juce::Range<int64_t> r, double rate) override  { compareRate (rate); timing.resync ({ r.getStart(), r.getEnd() }, rate); }
        void applyPending (double rate) override                    { compareRate (rate); timing.applyPending (rate); }

        juce::Range<int64_t> nextBlock (int numSamples, int& numToPlay, double& speedRatio) override
        {
            // The song's takes are fed the block that's come in, from where the song was as it
            // started
            if (feedFrom.has_value())
                Recording::feedTakes (*feed, (double) *feedFrom / sampleRate(), numSamples);

            feedFrom.reset();

            const auto block = timing.nextBlock (numSamples);
            numToPlay = block.numSamples;
            speedRatio = block.speedRatio;
            blocksStepped.fetch_add (1, std::memory_order_relaxed);
            keepBeatAcrossTempoChange();
            return { block.reference.start, block.reference.end };
        }

        bool keepsBeatsAcrossTempoChanges() const override          { return keepingBeats; }

        /** Where the block last moved on to ends, in beats, if the engine's keeping the beat. */
        std::optional<double> getLastBeat() const noexcept          { return keepingBeats ? lastBeat : std::nullopt; }

        void tracktionWouldMoveTo (std::optional<int64_t> theirs) override
        {
            if (! theirs.has_value() && ! movedTo.has_value())
                return;

            tempoMovesCompared.fetch_add (1, std::memory_order_relaxed);

            if (theirs != movedTo)
                tempoMoveDifferences.fetch_add (1, std::memory_order_relaxed);
        }

        juce::Range<int64_t> getReferenceSampleRange() const override
        {
            const auto r = timing.currentReference();
            return { r.start, r.end };
        }

    private:
        /** The tempo changed as the song plays: the play head kept on the beat it had got to,
            moved to where that beat falls now, as the song's tempo map has it. Then where this
            block ends, in beats, for the next to keep to. Audio thread. */
        void keepBeatAcrossTempoChange()
        {
            const auto* tempo = song != nullptr && song->isLive() && isOwn() ? song->getTempo() : nullptr;
            const auto hash = song != nullptr ? song->getTempoHash() : 0;
            const auto rate = sampleRate();
            movedTo.reset();
            keepingBeats = tempo != nullptr && rate > 0.0;

            if (! keepingBeats)
            {
                lastHash = 0;
                lastBeat.reset();
                return;
            }

            if (lastBeat.has_value() && lastHash != 0 && hash != lastHash)
            {
                const auto seconds = tempo->toSeconds (*lastBeat);
                const auto to = static_cast<int64_t> (seconds * rate + (seconds >= 0.0 ? 0.5 : -0.5));
                transport.overridePosition (to);
                movedTo = to;
                tempoMovesByEngine.fetch_add (1, std::memory_order_relaxed);
            }

            lastHash = hash;
            const auto split = transport.referenceSampleRangeToSplitTimelineRange (timing.currentReference());
            lastBeat = tempo->toBeats ((double) (split.isSplit ? split.second : split.first).end / rate);
        }

    public:
        /** What plays the song, which says the rate it plays at (its graph's, made again at a
            new rate as the device's changes): Tracktion's context, for now. Main thread. */
        void playedBy (const te::EditPlaybackContext* c) noexcept     { player.store (c, std::memory_order_release); }

        /** The rate the song plays at, as what plays it says (the device's, with nothing
            playing it). */
        double sampleRate() const
        {
            if (const auto* c = player.load (std::memory_order_acquire))
                return c->getSampleRate();

            return edit.engine.getDeviceManager().getSampleRate();
        }

        /** The rate a block's played at, compared with what the timing takes it to be. Audio
            thread. */
        void compareRate (double given) noexcept
        {
            rateReads.fetch_add (1, std::memory_order_relaxed);

            if (given != sampleRate())
            {
                rateDifferences.fetch_add (1, std::memory_order_relaxed);
                lastRateGiven.store (given);
                lastRateTaken.store (sampleRate());
                lastRateFirst.store (player.load() == nullptr);
            }
        }

        std::atomic<const te::EditPlaybackContext*> player { nullptr };

        Transport& transport;
        te::Edit& edit;
        LiveTiming timing;
        std::shared_ptr<Recording::TakeFeed> feed;
        std::shared_ptr<SongPlayHead> playHead;
        std::optional<int64_t> feedFrom;
        std::shared_ptr<LiveSong> song;
        bool keepingBeats = false;
        uint64_t lastHash = 0;
        std::optional<double> lastBeat;     // where the last block ended, in beats
        std::optional<int64_t> movedTo;     // where this block's tempo change moved the play head
    };

    /** What the engine plays a song with, made by the engine for the song each time it's
        made ready to play: its transport, its clock and its timing from block to block. None
        of it needs Tracktion's context. Main thread to make, audio thread to play. */
    class EngineBlockPlayer;

    class SongParts
    {
    public:
        explicit SongParts (te::Edit& e)
            : edit (e), clock (std::make_shared<EngineClock> (liveSongFor (e))),
              timing (std::make_shared<EngineTiming> (transport, e))
        {
            partsMade.fetch_add (1, std::memory_order_relaxed);
        }

        te::Edit& edit;
        Transport transport;
        std::shared_ptr<EngineClock> clock;
        std::shared_ptr<EngineTiming> timing;
        std::atomic<EngineBlockPlayer*> player { nullptr };             // what plays its blocks, while it's there
        std::atomic<te::EditPlaybackContext*> context { nullptr };      // Tracktion's, for now, told what's played
        std::atomic<double> audible { 0.0 };    // where it's heard, where there's no context to keep it
        std::atomic<bool> inStepWithDevice { false };   // (where there's no context: its clock lined up with the device's; cleared as the device restarts)
    };

    /** The songs the guest plays itself, as the device thread reads them: changed on the main
        thread under the lock, read on the device thread only if it can have it at once. */
    struct GuestPlaying
    {
        std::shared_mutex lock;
        std::vector<SongParts*> songs;
    };

    GuestPlaying& guestPlaying()
    {
        static GuestPlaying playing;
        return playing;
    }

    std::atomic<int64_t> guestBlocksPlayed { 0 }, guestBlocksDeclined { 0 }, guestBusyPieces { 0 }, guestPieceStartsMissing { 0 };
    std::atomic<int64_t> heldBlocksPlayed { 0 }, heldBlocksDeclined { 0 };     // songs the engine holds, with no context

    /** The songs the guest plays: each song's parts, the latest made for it. Main thread. */
    std::map<te::Edit*, std::weak_ptr<SongParts>>& guestSongs()
    {
        static std::map<te::Edit*, std::weak_ptr<SongParts>> songs;
        return songs;
    }

    /** A song's parts, made by the engine and kept as the guest's for the song (in place of
        any it had). Main thread. */
    std::shared_ptr<SongParts> makeSongParts (te::Edit& edit)
    {
        auto& songs = guestSongs();

        for (auto i = songs.begin(); i != songs.end();)
            i = i->second.expired() ? songs.erase (i) : std::next (i);

        auto parts = std::make_shared<SongParts> (edit);
        songs[&edit] = parts;

        auto& clocks = engineClocks();

        for (auto i = clocks.begin(); i != clocks.end();)
            i = i->second.expired() ? clocks.erase (i) : std::next (i);

        clocks[&edit] = parts->clock;
        return parts;
    }

    /** The parts the guest keeps for a song, the latest made, if any. Main thread. */
    std::shared_ptr<SongParts> latestPartsFor (te::Edit& edit)
    {
        auto i = guestSongs().find (&edit);
        return i != guestSongs().end() ? i->second.lock() : nullptr;
    }

    std::shared_ptr<const Transport> songTransportFor (te::Edit& edit)
    {
        auto parts = latestPartsFor (edit);
        return parts != nullptr ? std::shared_ptr<const Transport> (parts, &parts->transport) : nullptr;
    }

    /** The parts of the song a play head plays, if the engine made it. */
    SongParts* partsOf (tracktion::graph::PlayHead* p)
    {
        auto* own = dynamic_cast<EnginePlayHead*> (p);
        return own != nullptr ? own->getParts() : nullptr;
    }

    std::atomic<int64_t> songsBuiltFirstAlone { 0 }, standInsHeard { 0 };
    // Why the engine last declined a whole block (see canPlayWhole): a test had it; the song's
    // no longer one it plays (handed back to Tracktion's graph, as it should be); or the rest,
    // which a song it built shouldn't meet
    enum { wholeDeclinedUnknown, wholeDeclinedByTest, wholeDeclinedNotLive, wholeDeclinedNoTiming, wholeDeclinedBlockSize, wholeDeclinedPlan, wholeDeclinedChannels, numWholeDeclineReasons };
    const juce::StringArray declineReasons { "?", "a test", "not live", "no timing", "block size", "plan", "channels" };
    std::atomic<int> lastDeclineWhy { 0 };
    std::array<std::atomic<int64_t>, numWholeDeclineReasons> standInsByWhy {};    // stand-ins asked to play, by why
    std::atomic<bool> firstBuildsAlone { true };
    std::atomic<int> firstBuildsSlowedBy { 0 };   // ms (tests: a song that takes a while to build)

    /** Edits whose next graph Tracktion's to build: their stand-in was asked to play a block
        the engine declined. Main thread. */
    std::set<te::Edit*>& tracktionBuildsNext()
    {
        static std::set<te::Edit*> edits;
        return edits;
    }

    /** What stands in for the graph of a song the engine built itself, in Tracktion's context:
        plays nothing (the engine plays every block), as late as the engine's plan for it. */
    class SongStandInNode final : public tracktion::graph::Node
    {
    public:
        SongStandInNode (std::shared_ptr<LiveSong> s, int latencySamples, size_t id)
            : song (std::move (s)), latency (latencySamples), nodeID (id), edit (&song->getEdit())
        {
        }

        ~SongStandInNode() override         { releaseOnMainThread (song); }

        tracktion::graph::NodeProperties getNodeProperties() override
        {
            tracktion::graph::NodeProperties props;
            props.hasAudio = true;
            props.numberOfChannels = 2;
            props.latencyNumSamples = latency;
            props.nodeID = nodeID;
            return props;
        }

        std::vector<tracktion::graph::Node*> getDirectInputNodes() override    { return {}; }
        bool isReadyToProcess() override                                        { return true; }

        void process (ProcessContext& pc) override
        {
            pc.buffers.audio.clear();
            pc.buffers.midi.clear();

            // A block the engine declined (it plays every block it can, so this shouldn't be):
            // Tracktion's graph built in its place, so nothing's left unplayed again
            if (! heard.exchange (true, std::memory_order_relaxed))
            {
                const auto why = juce::jlimit (0, (int) numWholeDeclineReasons - 1, lastDeclineWhy.load (std::memory_order_relaxed));
                standInsByWhy[(size_t) why].fetch_add (1, std::memory_order_relaxed);
                standInsHeard.fetch_add (1, std::memory_order_relaxed);
                fallBack.triggerAsyncUpdate();
            }
        }

    private:
        std::shared_ptr<LiveSong> song;
        int latency;
        size_t nodeID;
        std::atomic<bool> heard { false };

        struct FallBack final : public juce::AsyncUpdater
        {
            explicit FallBack (te::Edit* e) : edit (e) {}
            ~FallBack() override    { cancelPendingUpdate(); }

            void handleAsyncUpdate() override
            {
                auto* e = edit.get();
                auto* context = e != nullptr ? e->getCurrentPlaybackContext() : nullptr;

                if (e != nullptr)
                    if (context != nullptr)
                    {
                        tracktionBuildsNext().insert (e);
                        context->reallocate();
                    }
            }

            te::SafeSelectable<te::Edit> edit;
        };

        te::Edit* edit;
        FallBack fallBack { edit };
    };

    /** The song built by the engine itself as Tracktion's context would build its graph, and
        the plan it plays by made from it: a node to stand in for the graph, or null if
        Tracktion's to build it (the engine won't play it, won't play its whole blocks, or an
        input's one only Tracktion plays). Main thread. */
    std::unique_ptr<tracktion::graph::Node> buildSongAlone (te::EditPlaybackContext& context, double sampleRate, int blockSize)
    {
        auto& edit = context.edit;

        if (tracktionBuildsNext().erase (&edit) > 0)
            return {};

        if (! firstBuildsAlone.load() || ! songsRebuiltAlone.load() || ! isOwn() || declineEveryBlock.load()
             || ! wholeBlocksByEngine.load() || ! whyNotLive (edit).isEmpty())
            return {};

        // (the plan it plays by now left as it is until the next's ready: if the context's
        // building anew as it plays, the stand-in before has the engine play on meanwhile,
        // with no graph of Tracktion's to play it instead)
        auto song = liveSongFor (edit);
        std::vector<LiveMidiInputParts> made;
        auto channels = inputsAlone (edit, *song, &context, {}, made);

        if (! channels.has_value())
            return {};

        if (const auto ms = firstBuildsSlowedBy.load(); ms > 0)
            juce::Thread::sleep (ms);

        song->setInputs (*channels);
        song->setInputsAllOwn (true);
        juce::String whyNot;

        if (! song->build (sampleRate, blockSize, whyNot))
        {
            failedBuilds().add (whyNot);
            return {};
        }

        auto plan = planFor (*song, sampleRate, std::max (blockSize, song->getSpec().maxBlockSize), false);

        if (! plan->eligible)
            return {};

        for (auto& m : made)
            m.receiver->prepare (sampleRate, blockSize);

        midiInputsMadeAlone.fetch_add ((int64_t) made.size(), std::memory_order_relaxed);
        song->keepReceivers (std::move (made));
        const int latency = plan->latency;
        song->setHostGraph (std::move (plan));
        songsBuiltFirstAlone.fetch_add (1, std::memory_order_relaxed);
        return std::make_unique<SongStandInNode> (std::move (song), latency, (size_t) std::hash<const void*>() (&edit) ^ 0x7f4a7c15);
    }

    class EngineBlockPlayer final : public te::EditPlaybackContext::HostBlockPlayer
    {
    public:
        /** Plays the song with its parts (its transport, clock and timing), as the engine made them. */
        /** Plays the song's blocks: told by Tracktion's context, or by the guest alone where the
            engine holds the song with no context (null). */
        EngineBlockPlayer (te::Edit& e, te::EditPlaybackContext* context, std::shared_ptr<LiveSong> s, std::shared_ptr<SongParts> p)
            : edit (e), playbackContext (context), song (std::move (s)), master (Meters::masterOf (e)),
              playHead (songPlayHeadFor (e)), parts (std::move (p)),
              timing (parts != nullptr ? parts->timing : nullptr), feed (Recording::takeFeedFor (e))
        {
            if (parts != nullptr)
            {
                ownTransport = &parts->transport;
                clock = parts->clock.get();
                parts->player.store (this, std::memory_order_release);
            }

            for (auto& c : scratch)
                c.resize (maxSamples);

            for (auto& c : clickScratch)
                c.resize (maxSamples);

            for (auto& c : clickDelay)
                c.resize (delayCapacity);

            for (auto& c : stretchScratch)
                c.resize ((size_t) maxStretchSamples);
        }

        ~EngineBlockPlayer() override
        {
            if (parts != nullptr)
            {
                auto* self = this;
                parts->player.compare_exchange_strong (self, nullptr);
            }

            releaseOnMainThread (song);
            releaseOnMainThread (feed);
        }

        /** The device's whole block, played by the engine, Tracktion's context only passing it on:
            the timing moved on a block (keeping the beat if the tempo's changed), what's pending
            done to the play head, and the song's block played, stretched to the device's if the
            speed's compensated, as the context does it. Only taken once nothing can turn it
            down, so the timing never moves on twice for a block. */
        bool playWhole (float* const* allChannels, int numChannels, int numSamples, te::ProcessState& tracktionState,
                        std::atomic<double>& audibleTime) override
        {
            return playWholeWith (allChannels, numChannels, numSamples, &tracktionState, audibleTime);
        }

        /** The device's whole block, played by the engine with no process state of Tracktion's
            (the guest's, playing the song itself), where nothing turns it down. */
        bool playWholeAlone (float* const* allChannels, int numChannels, int numSamples, std::atomic<double>& audibleTime)
        {
            return playWholeWith (allChannels, numChannels, numSamples, nullptr, audibleTime);
        }

        bool playWholeWith (float* const* allChannels, int numChannels, int numSamples, te::ProcessState* ps,
                            std::atomic<double>& audibleTime)
        {
            if (! canPlayWhole (ps, numChannels, numSamples))
                return false;

            // Tracktion's process state left alone (nothing reads it while the engine plays the
            // whole block), but where a test keeps it in step to compare
            inStep = ps != nullptr && tracktionKeptInStep.load (std::memory_order_relaxed);
            lastStart.reset();
            int numToPlay = numSamples;
            double speedRatio = 1.0;
            timing->nextBlock (numSamples, numToPlay, speedRatio);

            if (inStep)
                ps->setPlaybackSpeedRatio (speedRatio);

            const auto reference = timing->getReferenceSampleRange();
            timing->applyPending (timing->sampleRate());

            const bool played = processWholeWith (allChannels, numChannels, numSamples, numToPlay, reference, ps, audibleTime)
                                 || (numToPlay == numSamples
                                      && processWith (choc::buffer::createChannelArrayView (allChannels, (choc::buffer::ChannelCount) numChannels,
                                                                                        (choc::buffer::FrameCount) numToPlay),
                                                  reference, ps, audibleTime));

            (played ? wholeBlocksPlayed : wholeBlocksLost).fetch_add (1, std::memory_order_relaxed);
            inStep = true;
            return true;
        }

        std::optional<double> lastPieceStart() const override      { return lastStart; }
        std::optional<double> beatLeftAt() const override          { return timing != nullptr ? timing->getLastBeat() : std::nullopt; }

        std::optional<te::SyncPoint> syncPoint() const override
        {
            auto& clocks = engineClocks();

            if (auto i = clocks.find (&edit); i != clocks.end())
                if (auto clock = i->second.lock())
                    if (auto p = clock->getSyncPoint())
                        return toTracktion (*p);

            return std::nullopt;
        }

        bool process (const choc::buffer::ChannelArrayView<float>& audio, juce::Range<int64_t> referenceSampleRange,
                      te::ProcessState& tracktionState, std::atomic<double>& audibleTime) override
        {
            return processWith (audio, referenceSampleRange, &tracktionState, audibleTime);
        }

        bool processWith (const choc::buffer::ChannelArrayView<float>& audio, juce::Range<int64_t> referenceSampleRange,
                          te::ProcessState* ps, std::atomic<double>& audibleTime)
        {
            const Block pc { audio, referenceSampleRange, audio.getNumFrames() };

            if (song == nullptr || ! song->isLive())
                return decline (declinedNotLive);

            if (declineEveryBlock.load (std::memory_order_relaxed))
                return decline (declinedOther);

            if (pc.numSamples > maxSamples || pc.numSamples == 0)
                return decline (declinedOther);

            // Where the song is, read from the engine's own transport
            if (ownTransport == nullptr)
                return decline (declinedOther);

            plan = song->getHostGraph();

            if (plan == nullptr || plan->sampleRate <= 0.0)
                return decline (declinedNoGraph);

            if (! plan->eligible || plan->songLatency < 0 || plan->songLatency > delayCapacity - (int) maxSamples)
                return decline (declinedOther);

            for (int c = 0; c < plan->numDeviceChannels; ++c)
                if (plan->deviceIndex[(size_t) c] >= (int) pc.audio.getNumChannels())
                    return decline (declinedOther);

            if (! hosting)
            {
                hosting = true;
                updateReferencePositionOnJump = false;   // carrying on from the graph's
            }

            // Split round the end of the loop where the engine's transport says the block goes
            // (compared with where Tracktion's reading of the same play head would split it)
            const SampleRange reference { pc.referenceSampleRange.getStart(), pc.referenceSampleRange.getEnd() };
            // (the song's timing has already put the block's range on its transport: compared)
            rangesCompared.fetch_add (1, std::memory_order_relaxed);

            if (! (ownTransport->getReferenceSampleRange() == reference))
                rangesDiffering.fetch_add (1, std::memory_order_relaxed);

            blocksTimed.fetch_add (1, std::memory_order_relaxed);
            const auto split = ownTransport->referenceSampleRangeToSplitTimelineRange (reference);

            if (inStep)
                compareLoopSplit (ps->playHeadState.playHead, split);

            if (split.isSplit)
            {
                const auto firstLength = split.first.length();
                playRange (pc, ps, pc.referenceSampleRange.withLength (firstLength), audibleTime);
                playRange (pc, ps, pc.referenceSampleRange.withStart (pc.referenceSampleRange.getStart() + firstLength), audibleTime);
            }
            else
            {
                playRange (pc, ps, pc.referenceSampleRange, audibleTime);
            }

            blocksHosted.fetch_add (1, std::memory_order_relaxed);
            return true;
        }

        /** The device's whole block: where the speed's compensated, the song's block (longer or
            shorter) played into the engine's own channels and stretched to the device's, added
            into its channels, as Tracktion's context stretches it; and once one has been, every
            block after it, so the stretching carries on smoothly. Otherwise left to the context,
            which hands the block over as it is. */
        bool processWhole (float* const* allChannels, int numChannels, int destNumSamples, int numToPlay,
                           juce::Range<int64_t> referenceSampleRange, te::ProcessState& tracktionState, std::atomic<double>& audibleTime) override
        {
            return processWholeWith (allChannels, numChannels, destNumSamples, numToPlay, referenceSampleRange, &tracktionState, audibleTime);
        }

        bool processWholeWith (float* const* allChannels, int numChannels, int destNumSamples, int numToPlay,
                               juce::Range<int64_t> referenceSampleRange, te::ProcessState* ps, std::atomic<double>& audibleTime)
        {
            if (! stretching && numToPlay == destNumSamples)
                return false;

            if (numChannels > maxStretchChannels || numToPlay <= 0 || numToPlay + stretchPadding > maxStretchSamples || destNumSamples <= 0)
                return false;

            float* channels[maxStretchChannels] = {};

            for (int c = 0; c < numChannels; ++c)
            {
                channels[c] = stretchScratch[(size_t) c].data();
                std::fill (channels[c], channels[c] + numToPlay, 0.0f);
            }

            const auto view = choc::buffer::createChannelArrayView (channels, (choc::buffer::ChannelCount) numChannels,
                                                                    (choc::buffer::FrameCount) numToPlay);

            if (! processWith (view, referenceSampleRange, ps, audibleTime))
                return false;

            stretching = true;
            const double ratio = numToPlay / (double) destNumSamples;

            // (the resampler can read a sample or two past the block's end: its last held there,
            // where Tracktion's reads on into the next channel's, or what an earlier block left)
            for (int c = 0; c < numChannels; ++c)
                std::fill (channels[c] + numToPlay, channels[c] + numToPlay + stretchPadding, channels[c][numToPlay - 1]);

            for (int c = 0; c < numChannels; ++c)
                stretchers[(size_t) c].processAdding (ratio, channels[c], allChannels[c], destNumSamples, 1.0f);

            blocksStretched.fetch_add (1, std::memory_order_relaxed);
            return true;
        }

    private:
        static constexpr choc::buffer::FrameCount maxSamples = 16384;
        std::shared_ptr<SongParts> parts;
        std::shared_ptr<EngineTiming> timing;
        std::shared_ptr<Recording::TakeFeed> feed;      // the song's takes, to know what's recording
        bool inStep = true;                 // Tracktion's process state kept in step with the block
        std::optional<double> lastStart;    // where the last piece of the block played whole started

        /** Whether the engine can play the whole of a device's block: what process() asks of a
            block, asked before the timing's moved on. */
        bool canPlayWhole (te::ProcessState* ps, int numChannels, int numSamples)
        {
            if (declineEveryBlock.load (std::memory_order_relaxed))
                { lastDeclineWhy.store (wholeDeclinedByTest, std::memory_order_relaxed); return false; }

            if (song == nullptr || ! song->isLive())
                { lastDeclineWhy.store (wholeDeclinedNotLive, std::memory_order_relaxed); return false; }

            if (timing == nullptr || ! wholeBlocksByEngine.load (std::memory_order_relaxed))
                { lastDeclineWhy.store (wholeDeclinedNoTiming, std::memory_order_relaxed); return false; }

            // (as long as it can be with the speed compensated, and stretched)
            const auto most = LiveSong::mostSamplesPerBlock (numSamples);

            if (numSamples <= 0 || most > (int) maxSamples || most + stretchPadding > maxStretchSamples || numChannels > maxStretchChannels)
                { lastDeclineWhy.store (wholeDeclinedBlockSize, std::memory_order_relaxed); return false; }

            const auto* next = song->getHostGraph();

            if (ownTransport == nullptr || next == nullptr || next->sampleRate <= 0.0 || ! next->eligible
                 || next->songLatency < 0 || next->songLatency > delayCapacity - (int) maxSamples)
                { lastDeclineWhy.store (wholeDeclinedPlan, std::memory_order_relaxed); return false; }

            for (int c = 0; c < next->numDeviceChannels; ++c)
                if (next->deviceIndex[(size_t) c] >= numChannels)
                    { lastDeclineWhy.store (wholeDeclinedChannels, std::memory_order_relaxed); return false; }

            return true;
        }

        // What the speed compensation's stretching keeps: the song's block before it's stretched,
        // and each channel's resampler
        static constexpr int maxStretchChannels = 32, maxStretchSamples = 8192, stretchPadding = 4;
        std::array<std::vector<float>, maxStretchChannels> stretchScratch;
        std::array<Lagrange, maxStretchChannels> stretchers;
        bool stretching = false;

        struct Block
        {
            const choc::buffer::ChannelArrayView<float>& audio;
            juce::Range<int64_t> referenceSampleRange;
            choc::buffer::FrameCount numSamples;
        };

        te::Edit& edit;
        te::EditPlaybackContext* playbackContext;   // (none where the engine holds the song)
        std::shared_ptr<LiveSong> song;
        std::shared_ptr<LevelMeter> master;     // the song's output's meter (the engine's)
        std::shared_ptr<SongPlayHead> playHead; // where it is, for the app
        std::array<std::vector<float>, 2> scratch, clickScratch;

        // The click, late by the song's latency so it's heard with it, as Tracktion's graph has it
        static constexpr int delayCapacity = 1 << 17;
        std::array<std::vector<float>, 2> clickDelay;
        int delayWrite = 0, delayLatency = -1;
        HostGraph* plan = nullptr;
        bool hosting = false;

        // The audible time, kept as Tracktion's graph keeps it, behind by the graph's latency
        bool updateReferencePositionOnJump = true;
        int64_t latencyToCountDown = 0, referencePositionOnJump = 0;

        bool decline (std::atomic<int64_t>& why) noexcept
        {
            why.fetch_add (1, std::memory_order_relaxed);
            hosting = false;
            playHead->audible.store (std::numeric_limits<double>::quiet_NaN(), std::memory_order_relaxed);
            return false;
        }

        /** A stretch of the block, never round the end of the loop: in pieces at tempo changes
            (no shorter than 128 samples), as Tracktion plays it. */
        void playRange (const Block& pc, te::ProcessState* ps,
                        juce::Range<int64_t> range, std::atomic<double>& audibleTime)
        {
            const auto wholeLength = (double) pc.referenceSampleRange.getLength();
            const auto fromProportion = (double) (range.getStart() - pc.referenceSampleRange.getStart()) / wholeLength;
            const auto toProportion = (double) (range.getEnd() - pc.referenceSampleRange.getStart()) / wholeLength;
            const auto startFrame = (choc::buffer::FrameCount) std::llround (fromProportion * pc.numSamples);
            const auto endFrame = (choc::buffer::FrameCount) std::llround (toProportion * pc.numSamples);
            const auto numFrames = endFrame - startFrame;

            if (numFrames == 0)
                return;

            ownState (range, false);

            if (inStep)
            {
                ps->playHeadState.playHead.setReferenceSampleRange (range);
                ps->update (plan->sampleRate, range, te::ProcessState::UpdateContinuityFlags::no);
                compareState (ps, false);
            }

            auto piece = [&] (double from, double to)
            {
                const auto ref = juce::Range<int64_t> (range.getStart() + (int64_t) std::llround (from * (double) range.getLength()),
                                                       range.getStart() + (int64_t) std::llround (to * (double) range.getLength()));
                const auto s0 = startFrame + (choc::buffer::FrameCount) std::llround (from * numFrames);
                const auto s1 = startFrame + (choc::buffer::FrameCount) std::llround (to * numFrames);

                if (s1 > s0)
                    playPiece (pc, ps, ref, s0, s1, audibleTime);
            };

            // Split where the song's last tempo section starts, if it's in the range and the
            // first piece is at least 128 frames (as Tracktion's graph does: it means to split at
            // every change, but only ever finds the last; kept for now so what plays is the same)
            std::optional<double> split;

            if (const auto* tempo = song->getTempo(); tempo != nullptr && ! tempo->sections().empty())
            {
                const double last = tempo->sections().back().startSeconds;
                const double length = state.endSeconds - state.startSeconds;

                if (last > state.startSeconds && last < state.endSeconds && length > 0.0)
                {
                    const double proportion = (last - state.startSeconds) / length;

                    if (std::llround (numFrames * proportion) >= 128)
                        split = proportion;
                }
            }

            if (inStep)
                compareSplit (ps, numFrames, split);

            if (split.has_value())
            {
                piece (0.0, *split);
                piece (*split, 1.0);
            }
            else
            {
                piece (0.0, 1.0);
            }
        }

        /** The engine's own reading of where a range plays (engine/BlockState.h), worked out
            alongside Tracktion's and compared with it. */
        void ownState (juce::Range<int64_t> range, bool continuity)
        {
            state.update (*ownTransport, plan->sampleRate, { range.getStart(), range.getEnd() }, continuity);
        }

        void compareState (te::ProcessState* ps, bool continuity)
        {
            blockStatesCompared.fetch_add (1, std::memory_order_relaxed);

            const auto& phs = ps->playHeadState;
            const bool same = state.timeline == SampleRange { ps->timelineSampleRange.getStart(), ps->timelineSampleRange.getEnd() }
                               && state.startSeconds == ps->editTimeRange.getStart().inSeconds()
                               && state.endSeconds == ps->editTimeRange.getEnd().inSeconds()
                               && (! continuity || (state.jumped == const_cast<tracktion::graph::PlayHeadState&> (phs).didPlayheadJump()
                                                     && state.firstOfLoop == const_cast<tracktion::graph::PlayHeadState&> (phs).isFirstBlockOfLoop()
                                                     && state.lastOfLoop == const_cast<tracktion::graph::PlayHeadState&> (phs).isLastBlockOfLoop()));

            if (! same)
                blockStateDifferences.fetch_add (1, std::memory_order_relaxed);
        }

        /** Where Tracktion's graph would have split a block round the loop, compared with the
            engine's. */
        void compareLoopSplit (tracktion::graph::PlayHead& playHead, const Transport::Split& ours)
        {
            const auto theirs = tracktion::graph::referenceSampleRangeToSplitTimelineRange (playHead, playHead.getReferenceSampleRange());
            const auto same = ours.isSplit == theirs.isSplit
                               && ours.first == SampleRange { theirs.timelineRange1.getStart(), theirs.timelineRange1.getEnd() }
                               && (! ours.isSplit || ours.second == SampleRange { theirs.timelineRange2.getStart(), theirs.timelineRange2.getEnd() });

            splitsCompared.fetch_add (1, std::memory_order_relaxed);

            if (! same)
                splitDifferences.fetch_add (1, std::memory_order_relaxed);
        }

        /** Where Tracktion's graph would have split a range at a tempo change, compared with
            the engine's. */
        void compareSplit (te::ProcessState* ps, choc::buffer::FrameCount numFrames, std::optional<double> ours)
        {
            std::optional<double> theirs;

            if (auto tempoPosition = ps->getTempoSequencePosition())
            {
                const auto timeRange = ps->editTimeRange;
                const auto next = tempoPosition->getTimeOfNextChange();

                if (next != timeRange.getStart() && timeRange.contains (next))
                {
                    const double proportion = (next - timeRange.getStart()) / timeRange.getLength();

                    if (std::llround (numFrames * proportion) >= 128)
                        theirs = proportion;
                }
            }

            splitsCompared.fetch_add (1, std::memory_order_relaxed);

            if (ours.has_value() != theirs.has_value() || (ours.has_value() && std::abs (*ours - *theirs) > 1.0e-12))
                splitDifferences.fetch_add (1, std::memory_order_relaxed);
        }

        BlockState state;
        Transport* ownTransport = nullptr;
        EngineClock* clock = nullptr;       // the song's clock, which the engine moves on

        /** Where the piece plays in the song, in seconds, as Tracktion's calls want it. */
        te::TimeRange songTime() const
        {
            return { te::TimePosition::fromSeconds (state.startSeconds), te::TimePosition::fromSeconds (state.endSeconds) };
        }

        /** One piece: the song, metered, into the main output's channels. */
        void playPiece (const Block& pc, te::ProcessState* ps, juce::Range<int64_t> ref,
                        choc::buffer::FrameCount from, choc::buffer::FrameCount to, std::atomic<double>& audibleTime)
        {
            // Where the piece plays, and the song's clock moved on, by the engine; then Tracktion's
            // process state, still kept for what reads it, compared
            ownState (ref, true);

            // (where the engine takes the song's clock up, it carries on from where its count
            // has got to, as Tracktion's count has it: compared)
            if (clock != nullptr)
            {
                if (ps != nullptr && ! inStep && ! clock->isFollowing())
                {
                    clockStartsCompared.fetch_add (1, std::memory_order_relaxed);

                    if (! (fromTracktion (ps->getSyncPoint()) == clock->countSoFar()))
                        clockStartsDiffering.fetch_add (1, std::memory_order_relaxed);
                }

                clock->advanceOwn (state.reference, state.timeline,
                                   ownTransport->referenceSamplePositionToTimelinePositionUnlooped (state.reference.end), plan->sampleRate,
                                   inStep ? std::nullopt : std::optional<SyncPoint> (clock->countSoFar()));
            }

            if (inStep)
            {
                ps->update (plan->sampleRate, ref, te::ProcessState::UpdateContinuityFlags::yes);
                compareState (ps, true);
            }

            lastStart = state.startSeconds;
            const auto clocked = clock != nullptr ? clock->getSyncRange() : std::nullopt;
            const auto monotonicBeat = clocked ? clocked->start.monotonicBeat : 0.0;
            const auto n = (int) (to - from);
            float* channels[2] = { scratch[0].data(), scratch[1].data() };

            for (auto* c : channels)
                std::fill (c, c + n, 0.0f);

            song->beginBlock();
            song->beginInputPiece();
            for (size_t t = 0; t < plan->taps.size(); ++t)
            {
                auto& tap = *plan->taps[t].buffer;
                tap.numSamples = std::min (n, tap.capacity);
                plan->tapArgs[t].audio.numSamples = tap.numSamples;
            }

            song->process (channels, 2, n, state.timeline.start, songTime(),
                           ownTransport->isPlaying(), state.jumped, state.firstOfLoop, state.lastOfLoop,
                           monotonicBeat, plan->tapArgs.data(), (int) plan->tapArgs.size());
            song->endInputPiece (n);

            master->addBlock (channels, 2, n);

            // The click, after the meter, as Tracktion's graph has it
            if (plan->clickHere)
            {
                if (! playClick (ps, n))
                    for (auto& c : clickScratch)
                        std::fill (c.begin(), c.begin() + n, 0.0f);

                delayClick (n);

                for (int c = 0; c < 2; ++c)
                    juce::FloatVectorOperations::add (channels[c], clickScratch[(size_t) c].data(), n);
            }

            // Up to the graph's latency, as Tracktion's graph lines up its outputs
            if (plan->mainDelay != nullptr)
                delay (*plan->mainDelay, channels, n, nullptr);

            auto out = tracktion::graph::toAudioBuffer (pc.audio);

            for (int c = 0; c < plan->numDeviceChannels && c < 2; ++c)
                if (const auto index = plan->deviceIndex[(size_t) c]; index >= 0)
                    out.addFrom (index, (int) from, channels[c], n);

            // What the song sends to other outputs, into theirs
            for (auto& tap : plan->taps)
                playTap (tap, out, ps, (int) from, n);

            updateAudibleTime (ps, n, audibleTime);
        }

        /** Delays a piece's sound (and MIDI) in place. */
        void delay (Delay& d, float* const* channels, int n, MidiBuffer* midi)
        {
            ProcessContext ctx;
            ctx.audio = { channels, 2, n };
            ctx.numSamples = n;
            ctx.midi = midi;
            d.process (ctx);
        }

        /** What the song sent to another output this piece: into its channels, or to its
            MIDI output (with its clock), as Tracktion's graph plays it there. */
        void playTap (HostGraph::Tap& tap, juce::AudioBuffer<float>& out, te::ProcessState* ps, int from, int n)
        {
            auto& buffer = *tap.buffer;
            const auto num = std::min (n, buffer.numSamples);

            if (tap.delay != nullptr)
            {
                const auto allNotesOff = buffer.midi.allNotesOff;
                delay (*tap.delay, buffer.pointers.data(), num, &buffer.midi);
                buffer.midi.allNotesOff = allNotesOff;
            }

            if (tap.midiOut == nullptr && tap.sender == nullptr)
            {
                for (size_t c = 0; c < 2; ++c)
                    if (const auto index = tap.deviceIndex[c]; index >= 0 && index < out.getNumChannels())
                        out.addFrom (index, from, buffer.pointers[c], num);

                return;
            }

            // (the engine's sender: the song's clock as each block starts; songs sending a MIDI
            // clock or timecode are Tracktion's to play)
            if (tap.sender != nullptr && from == 0)
                tap.sender->blockStarts (songTime().getStart().inSeconds());

            if (tap.midiOut != nullptr)
                tap.midiOut->addMidiClockMessagesToCurrentBlock (ownTransport->isPlaying(), ownTransport->isUserDragging(), songTime());

            if (buffer.midi.empty() && ! buffer.midi.allNotesOff)
                return;

            tap.midi.clear();
            tap.midi.isAllNotesOff = buffer.midi.allNotesOff;

            for (auto m : buffer.midi)
                tap.midi.addMidiMessage (juce::MidiMessage (m.data, (int) m.size, m.time), m.time, (te::MPESourceID) m.source);

            if (tap.sender != nullptr)
                tap.sender->add (tap.midi, songTime().getStart().inSeconds(), tap.midi.isAllNotesOff);
            else
                tap.midiOut->mergeInMidiMessages (tap.midi, songTime().getStart());
        }

        /** Delays the click's channels by the song's latency, in place. */
        void delayClick (int n)
        {
            if (delayLatency != plan->songLatency)
            {
                for (auto& c : clickDelay)
                    std::fill (c.begin(), c.end(), 0.0f);

                delayLatency = plan->songLatency;
                delayWrite = 0;
            }

            if (delayLatency == 0)
                return;

            for (size_t c = 0; c < 2; ++c)
            {
                auto& ring = clickDelay[c];
                auto* io = clickScratch[c].data();
                auto w = delayWrite;

                for (int i = 0; i < n; ++i)
                {
                    const auto in = io[i];
                    io[i] = ring[(size_t) ((w - delayLatency + delayCapacity) % delayCapacity)];
                    ring[(size_t) w] = in;
                    w = (w + 1) % delayCapacity;
                }
            }

            delayWrite = (delayWrite + n) % delayCapacity;
        }

        /** The click for a piece, into its own channels; false if it's silent. */
        bool playClick (te::ProcessState* ps, int n)
        {
            auto* click = song->getHostClick();
            const auto* tempo = song->getTempo();
            if (click == nullptr || tempo == nullptr || ownTransport->isUserDragging() || ! ownTransport->isPlaying())
                return false;

            const auto range = edit.getClickTrackRange();
            Click::Settings settings;
            settings.on = edit.clickTrackEnabled.get();
            settings.recordingOnly = edit.clickTrackRecordingOnly.get();
            const bool takesRecording = anyRecording (*feed, playbackContext);
            settings.recording = clickHearsRecording (playHead.get(), edit.getTransport().isRecording()) || takesRecording;
            settings.emphasiseBars = edit.clickTrackEmphasiseBars.get();
            settings.gain = edit.getClickTrackVolume();
            settings.rangeStart = range.getStart().inSeconds();
            settings.rangeEnd = range.getEnd().inSeconds();

            float* channels[2] = { clickScratch[0].data(), clickScratch[1].data() };

            for (auto* c : channels)
                std::fill (c, c + n, 0.0f);

            click->process (channels, 2, n, plan->sampleRate, state.startSeconds, state.endSeconds,
                            *tempo, settings);
            clickBlocksPlayed.fetch_add (1, std::memory_order_relaxed);
            return true;
        }

        void updateAudibleTime (te::ProcessState* ps, int64_t numSamples, std::atomic<double>& audibleTime)
        {
            auto referenceSamplePosition = state.reference.start;

            if (state.jumped || updateReferencePositionOnJump)
            {
                latencyToCountDown = plan->latency;
                referencePositionOnJump = referenceSamplePosition;
            }

            if (latencyToCountDown > 0)
                latencyToCountDown -= std::min (latencyToCountDown, numSamples);

            if (ownTransport->isPlaying() && latencyToCountDown <= 0)
                referenceSamplePosition -= plan->latency;
            else
                referenceSamplePosition = referencePositionOnJump;

            const auto timeline = ownTransport->referenceSamplePositionToTimelinePosition (referenceSamplePosition);
            audibleTime = tracktion::graph::sampleToTime (timeline, plan->sampleRate);
            playHead->audible.store (audibleTime.load (std::memory_order_relaxed), std::memory_order_relaxed);
            updateReferencePositionOnJump = false;
        }
    };

}

namespace
{
    void playGuestSongs (te::Engine& engine, float* const* outs, int numOuts, int numSamples) noexcept
    {
        // (where a test keeps Tracktion's process state in step, the contexts play them, with it)
        if (tracktionKeptInStep.load (std::memory_order_relaxed))
            return;

        auto& playing = guestPlaying();
        const std::shared_lock sl (playing.lock, std::try_to_lock);

        // (the list's being changed: the contexts play them this once)
        if (! sl.owns_lock())
        {
            guestBusyPieces.fetch_add (1, std::memory_order_relaxed);
            return;
        }


        for (auto* parts : playing.songs)
        {
            auto* player = parts->player.load (std::memory_order_acquire);
            auto* context = parts->context.load (std::memory_order_acquire);

            // (each engine's songs played through its own device alone)
            if (player == nullptr || &parts->edit.engine != &engine || parts->edit.isRendering())
                continue;

            // The block started, and played whole where the engine can; where it can't,
            // Tracktion's graph plays it, as the device manager has the context fill it (where
            // the engine holds the song with no context, there's nothing else to play it)
            // (where there's no context to line its clock up with the device's, lined up by the
            // engine as it first plays: as the device manager lines up a context's, from the
            // device's time for the block)
            if (context == nullptr && ! parts->inStepWithDevice.load (std::memory_order_acquire))
            {
                const double rate = parts->edit.engine.getDeviceManager().getSampleRate();

                if (rate > 0.0)
                {
                    const auto streamSample = static_cast<int64_t> (parts->edit.engine.getDeviceManager().getCurrentStreamTime() * rate + 0.5);
                    parts->timing->resync ({ streamSample, streamSample + numSamples }, rate);
                    parts->inStepWithDevice.store (true, std::memory_order_release);
                }
            }

            parts->timing->blockStarted();

            if (context != nullptr)
                context->hostStartedBlock();

            if (! player->playWholeAlone (outs, numOuts, numSamples, context != nullptr ? context->hostAudibleTime() : parts->audible))
            {
                (context != nullptr ? guestBlocksDeclined : heldBlocksDeclined).fetch_add (1, std::memory_order_relaxed);
                continue;
            }

            const auto start = player->lastPieceStart();

            if (! start.has_value())
                guestPieceStartsMissing.fetch_add (1, std::memory_order_relaxed);

            if (context != nullptr)
            {
                context->hostPlayedBlock();
                context->midiDispatcher.dispatchPendingMessagesForDevices (te::TimePosition::fromSeconds (start.value_or (0.0)));
            }
            else
            {
                heldBlocksPlayed.fetch_add (1, std::memory_order_relaxed);
            }

            guestBlocksPlayed.fetch_add (1, std::memory_order_relaxed);
        }
    }
}

std::pair<int64_t, int64_t> LivePlayback::getTrackInputsRead() noexcept
{
    return { trackInputsRead.load(), trackInputsDiffering.load() };
}

juce::String LivePlayback::getLastInputListDifference()
{
    return juce::String (inputsAheadOfContext.load()) + " inputs listed before the context had them; " + lastInputListDifference();
}

int64_t LivePlayback::getNumSongsBuiltFirstAlone() noexcept       { return songsBuiltFirstAlone.load(); }
int64_t LivePlayback::getNumStandInsHeard() noexcept                { return standInsHeard.load(); }
std::map<juce::String, int64_t> LivePlayback::getStandInsHeardByWhy()
{
    std::map<juce::String, int64_t> heard;

    for (int i = 0; i < (int) numWholeDeclineReasons; ++i)
        if (const auto n = standInsByWhy[(size_t) i].load(); n > 0)
            heard[declineReasons[i]] = n;

    return heard;
}
void LivePlayback::buildSongsFirstAlone (bool b) noexcept           { firstBuildsAlone.store (b); }
void LivePlayback::slowFirstBuildsForTests (int ms) noexcept        { firstBuildsSlowedBy.store (ms); }

int64_t LivePlayback::getNumMidiInputsMadeAlone() noexcept
{
    return midiInputsMadeAlone.load();
}

int64_t LivePlayback::getNumMidiSentByEngine()
{
    return MidiSendingHost::getNumSentBySongs();
}

std::pair<int64_t, int64_t> LivePlayback::getInputListsRead() noexcept
{
    return { inputListsRead.load(), inputListsDiffering.load() };
}

LivePlayback::GuestPlayed LivePlayback::getGuestPlayed() noexcept
{
    return { guestBlocksPlayed.load(), guestBlocksDeclined.load(), guestBusyPieces.load(), guestPieceStartsMissing.load() };
}

std::pair<int, int> LivePlayback::getWorkers (te::Edit& edit)
{
    if (auto existing = liveSongs().find (&edit); existing != liveSongs().end())
        if (auto song = existing->second.lock())
            return { song->getNumWorkers(), song->getNumRealtimeWorkers() };

    return {};
}

juce::String LivePlayback::whyNotWhole (te::Edit& edit)
{
    if (auto existing = liveSongs().find (&edit); existing != liveSongs().end())
        if (auto song = existing->second.lock())
            return song->whyNotHosted();

    return "no song";
}

std::optional<LivePlayback::TransportNow> LivePlayback::transportNowOf (te::Edit& edit)
{
    auto& m = songPlayHeads();
    const auto i = m.find (&edit);
    const auto head = i != m.end() ? i->second.lock() : nullptr;
    auto* transport = head != nullptr ? head->transport.load() : nullptr;
    const double rate = edit.engine.getDeviceManager().getSampleRate();

    if (transport == nullptr || rate <= 0.0)
        return std::nullopt;

    TransportNow now;
    now.playing = transport->isPlaying();
    now.looping = transport->isLooping();
    const auto loop = transport->getLoopRange();
    now.loopStart = (double) loop.start / rate;
    now.loopEnd = (double) loop.end / rate;
    now.unlooped = (double) transport->getUnloopedPosition() / rate;

    if (auto found = liveSongs().find (&edit); found != liveSongs().end())
        if (auto song = found->second.lock())
            if (const auto* plan = song->getHostGraph())
                now.latency = plan->latency;

    return now;
}

LivePlayback::SongTimes LivePlayback::songTimesOf (te::EditPlaybackContext& context)
{
    auto* head = context.getNodePlayHead();
    auto* transport = head != nullptr ? engineTransportOf (*head) : nullptr;
    const double rate = context.getSampleRate();

    if (transport == nullptr || rate <= 0.0)
        return {};

    return [transport, rate] (double streamSeconds)
    {
        const auto sample = tracktion::graph::timeToSample (streamSeconds, rate);
        return std::pair { (double) transport->referenceSamplePositionToTimelinePosition (sample) / rate,
                           (double) transport->referenceSamplePositionToTimelinePositionUnlooped (sample) / rate };
    };
}

std::optional<LivePlayback::PlayHeadNow> LivePlayback::playHeadOf (te::Edit& edit, std::optional<bool> tracktionPlaying)
{
    auto& m = songPlayHeads();
    const auto i = m.find (&edit);

    if (i == m.end())
        return std::nullopt;

    const auto head = i->second.lock();
    auto* transport = head != nullptr ? head->transport.load() : nullptr;

    if (transport == nullptr)
        return std::nullopt;

    PlayHeadNow now;
    // Playing, or about to as the next block starts
    const auto* timing = head->timing.load();
    now.playing = transport->isPlaying() || (timing != nullptr && timing->isPlayPending());
    now.sinceTouched = std::chrono::duration<double> (std::chrono::system_clock::now() - transport->getLastUserInteractionTime()).count();
    now.dragging = transport->isUserDragging();

    if (const double a = head->audible.load (std::memory_order_relaxed); ! std::isnan (a))
        now.audible = a;

    if (const double rate = edit.engine.getDeviceManager().getSampleRate(); rate > 0.0)
        now.at = toSeconds (transport->getPosition(), rate);

    if (tracktionPlaying.has_value())
    {
        playingReads.fetch_add (1, std::memory_order_relaxed);

        if (*tracktionPlaying != now.playing)
            playingDifferences.fetch_add (1, std::memory_order_relaxed);
    }

    return now;
}

int LivePlayback::getNumPlayHeadsSetUp() noexcept     { return playHeadsSetUp.load(); }

std::optional<bool> LivePlayback::recordingOf (te::Edit& edit, std::optional<bool> tracktionRecording)
{
    const auto head = connectedPlayHead (edit);

    if (head == nullptr || head->transport.load() == nullptr)
        return std::nullopt;

    const bool recording = head->recording.load();

    if (tracktionRecording.has_value())
    {
        recordingReads.fetch_add (1, std::memory_order_relaxed);

        if (*tracktionRecording != recording)
            recordingDifferences.fetch_add (1, std::memory_order_relaxed);
    }

    return recording;
}

std::pair<int64_t, int64_t> LivePlayback::getClickRecordingReads() noexcept { return { clickRecordingReads.load(), clickRecordingDifferences.load() }; }
int64_t LivePlayback::getClickRecordingSteps() noexcept { return clickRecordingSteps.load(); }

std::pair<int64_t, int64_t> LivePlayback::getRecordingReads() noexcept
{
    return { recordingReads.load(), recordingDifferences.load() };
}

std::pair<int, int> LivePlayback::getPunchesPlanned() noexcept
{
    return { punchesPlanned.load(), punchesDiffering.load() };
}

int LivePlayback::getNumPunchesFromContext() noexcept       { return punchesFromContext.load(); }
int LivePlayback::getNumGoesGiven() noexcept                { return goesGiven.load(); }

std::string LivePlayback::getLastPunchDifference()
{
    std::lock_guard l (punchDifferenceLock);
    return lastPunchDifference;
}

std::pair<int64_t, int64_t> LivePlayback::getPlayingReads() noexcept
{
    return { playingReads.load(), playingDifferences.load() };
}

LivePlayback::SongPartsMade LivePlayback::getSongPartsMade()
{
    SongPartsMade made;
    made.made = partsMade.load();
    made.rateReads = rateReads.load();
    made.rateDifferences = rateDifferences.load();
    made.clockStarts = clockStartsCompared.load();
    made.clockStartsDiffering = clockStartsDiffering.load();
    made.ranges = rangesCompared.load();
    made.rangesDiffering = rangesDiffering.load();
    made.lastDifference = "last given " + std::to_string (lastRateGiven.load()) + ", taken " + std::to_string (lastRateTaken.load())
                            + (lastRateFirst.load() ? " (with nothing playing it)" : "");

    for (auto& [edit, weak] : guestSongs())
        if (auto parts = weak.lock())
            if (auto* context = edit->getCurrentPlaybackContext())
            {
                ++made.kept;

                if (partsOf (context->getNodePlayHead()) == parts.get())
                    ++made.playedByContext;
            }

    return made;
}

std::optional<SyncPoint> LivePlayback::syncPointOf (te::Edit& edit)
{
    auto& clocks = engineClocks();

    if (auto i = clocks.find (&edit); i != clocks.end())
        if (auto clock = i->second.lock())
            return clock->getSyncPoint();

    return std::nullopt;
}

int64_t LivePlayback::getNumHostedBlocks() noexcept         { return blocksHosted.load(); }

juce::StringArray LivePlayback::getFailedBuilds()
{
    return failedBuilds();
}

LivePlayback::Declined LivePlayback::getNumDeclinedBlocks() noexcept
{
    return { declinedNotLive.load(), declinedNoGraph.load(), declinedOther.load() };
}
int64_t LivePlayback::getNumSongGuestBlocks() noexcept      { return songGuestBlocks.load(); }
int64_t LivePlayback::getNumHostDrivenBlocks() noexcept     { return hostDrivenBlocks.load(); }
int64_t LivePlayback::getNumSongGraphsFromTracktion() noexcept { return songGraphsFromTracktion.load(); }
int64_t LivePlayback::getNumInputRebuilds() noexcept        { return inputRebuilds.load(); }
int64_t LivePlayback::getNumSongRebuildsAlone() noexcept    { return songRebuildsAlone.load(); }
void LivePlayback::rebuildSongsAlone (bool b) noexcept      { songsRebuiltAlone.store (b); }
int64_t LivePlayback::getNumSongGuestMutedBlocks() noexcept { return songGuestMutedBlocks.load(); }
void LivePlayback::muteWhenLate (bool shouldMute) noexcept  { muteLateBlocks.store (shouldMute); }
void LivePlayback::skipUnusedInputs (bool skip) noexcept    { inputsSkippedWhenUnused.store (skip); }
int64_t LivePlayback::getNumInputsHandedBlocks() noexcept   { return inputsHandedBlocks.load(); }
int64_t LivePlayback::getNumInputsSkippedBlocks() noexcept  { return inputsSkippedBlocks.load(); }
void LivePlayback::stallBlocksForTests (int microseconds) noexcept  { stallMicroseconds.store (microseconds); }
void LivePlayback::declineBlocksForTests (bool decline) noexcept    { declineEveryBlock.store (decline); }
std::pair<int, int> LivePlayback::getPlanLatenciesCompared() noexcept { return { planLatenciesCompared.load(), planLatencyDifferences.load() }; }
std::pair<int, int> LivePlayback::getPlanOutputsCompared() noexcept   { return { planOutputsCompared.load(), planOutputDifferences.load() }; }
int64_t LivePlayback::getNumClockedBlocks() noexcept        { return blocksClocked.load(); }
int64_t LivePlayback::getNumBlocksClockedByPlayer() noexcept { return blocksClockedOwn.load(); }
int64_t LivePlayback::getNumBlocksStretched() noexcept     { return blocksStretched.load(); }
std::pair<int64_t, int64_t> LivePlayback::getWholeBlocks() noexcept { return { wholeBlocksPlayed.load(), wholeBlocksLost.load() }; }
void LivePlayback::playWholeBlocks (bool b) noexcept       { wholeBlocksByEngine.store (b); }
void LivePlayback::keepTracktionInStep (bool b) noexcept   { tracktionKeptInStep.store (b); }
LivePlayback::TempoMoves LivePlayback::getTempoMoves() noexcept { return { tempoMovesByEngine.load(), tempoMovesCompared.load(), tempoMoveDifferences.load() }; }
int64_t LivePlayback::getNumClockDifferences() noexcept     { return clockDifferences.load(); }

int64_t LivePlayback::getNumTimedBlocks() noexcept
{
    return blocksTimed.load();
}

int64_t LivePlayback::getNumSteppedBlocks() noexcept
{
    return blocksStepped.load();
}

std::pair<int64_t, int64_t> LivePlayback::getBlockStatesCompared() noexcept
{
    return { blockStatesCompared.load(), blockStateDifferences.load() + splitDifferences.load() };
}

int LivePlayback::getNumStartsPlanned() noexcept
{
    return startsPlanned.load();
}

int LivePlayback::getNumMovesPlanned() noexcept
{
    return movesPlanned.load();
}

namespace
{
    //==============================================================================
    /** A song the engine holds itself, played by the guest with no context of Tracktion's: its
        parts (transport, clock, timing), the play head on them, and what plays its blocks. */
    struct HeldSong
    {
        std::shared_ptr<SongParts> parts;
        std::unique_ptr<EnginePlayHead> head;
        std::shared_ptr<EngineBlockPlayer> player;
    };

    std::atomic<bool> songsHeldAlone { false };    // (off until play, stop and record go without a context)
    std::atomic<bool> songsHeldByDefault { true };   // (every song the engine plays held so; ELSEWHERE_HOLD_SONGS=0 plays them through contexts)
    std::atomic<int64_t> songsHeld { 0 }, songsHeldRefused { 0 }, songsKeptHeld { 0 };

    std::map<te::Edit*, std::unique_ptr<HeldSong>>& heldSongs()
    {
        static std::map<te::Edit*, std::unique_ptr<HeldSong>> songs;
        return songs;
    }

    /** The song let go of: no longer played by the guest (once it's done with any block it's
        in the middle of), and its parts gone. Main thread. */
    void letGoOfHeldSong (te::Edit& edit)
    {
        auto i = heldSongs().find (&edit);

        if (i == heldSongs().end())
            return;

        {
            auto& playing = guestPlaying();
            const std::unique_lock ul (playing.lock);
            auto* parts = i->second->parts.get();
            std::erase_if (playing.songs, [parts] (SongParts* p) { return p == parts; });
        }

        Recording::heldSongGoing (edit);
        heldSongs().erase (i);

        countHeldSongs (edit.engine, -1);
    }

    /** The song held by the engine itself, as Tracktion's transport would make a context for
        it: built (as the engine builds it for a context, its inputs its own) and played by the
        guest. False, and nothing held, if it can't be (Tracktion then makes a context, as
        before). Main thread. */
    std::atomic<int64_t> heldSongsRestarted { 0 };
    void restartHeldSongs (te::Engine&);
    std::mutex notHeldLock;
    std::map<juce::String, int> notHeldWhy;     // (asked to hold a song, why it wasn't, for test runs)

    bool holdSong (te::Edit& edit, bool rebuild)
    {
        auto& dm = edit.engine.getDeviceManager();
        const double rate = dm.getSampleRate();
        const int blockSize = dm.getBlockSize();

        auto refuse = [&edit]
        {
            letGoOfHeldSong (edit);
            songsHeldRefused.fetch_add (1, std::memory_order_relaxed);
            return false;
        };

        {
            juce::String no;

            if (! (songsHeldAlone.load() || songsHeldByDefault.load()))   no = "not asked";
            else if (! isOwn())                                         no = "the engine's off";
            else if (edit.isRendering())                                no = "rendering";
            else if (edit.getIsPreviewEdit())                           no = "a preview";
            else if (auto why = whyNotLive (edit); why.isNotEmpty())    no = why.upToFirstOccurrenceOf (" (", false, false);
            else if (dm.isHostedAudioDeviceInterfaceInUse())            no = "the hosted interface";
            else if (rate <= 0.0 || blockSize <= 0
                      || dm.deviceManager.getCurrentAudioDevice() == nullptr)   no = "no device";   // (none open: nothing would play it)
            else if (declineEveryBlock.load())                          no = "declining every block";
            else if (! wholeBlocksByEngine.load())                      no = "not whole blocks";

            if (no.isNotEmpty())
            {
                if (no != "not asked")
                {
                    const std::lock_guard l (notHeldLock);
                    ++notHeldWhy[no];
                }

                return heldSongs().count (&edit) > 0 ? refuse() : false;
            }
        }

        auto& held = heldSongs()[&edit];
        const bool first = held == nullptr;

        // Already held, built for the device as it is and not asked to be built again: kept
        // as it is, as a context would be (built again, its plan would be handed over a block
        // or so into playing, and the song's devices start over part way into it)
        // (and its inputs as they were: one routed to it since is built in)
        if (! first && ! rebuild && held->player != nullptr)
            if (auto song = liveSongFor (edit); song->playsWhole() && song->getSpec().sampleRate == rate
                                                   && song->getDeviceBlockSize() == blockSize)
            {
                std::vector<LiveMidiInputParts> made;

                if (auto now = inputsAlone (edit, *song, nullptr, song->getInputs(), made);
                    now.has_value() && made.empty() && LiveSong::sameInputs (*now, song->getInputs()))
                {
                    songsKeptHeld.fetch_add (1, std::memory_order_relaxed);
                    return true;
                }
            }

        if (first)
        {
            // (restarted with the device, as its device manager restarts the contexts)
            if (! dm.onHostDevicesRestarted)
                dm.onHostDevicesRestarted = [&e = edit.engine] { restartHeldSongs (e); };

            held = std::make_unique<HeldSong>();
            held->parts = makeSongParts (edit);

            countHeldSongs (edit.engine, 1);
            held->head = std::make_unique<EnginePlayHead> (held->parts, held->parts->transport);
        }

        // Built as for a context (the plan it plays by now kept until the next's ready)
        auto song = liveSongFor (edit);
        std::vector<LiveMidiInputParts> made;
        auto channels = inputsAlone (edit, *song, nullptr, song->getInputs(), made);
        auto refuseFor = [&] (const juce::String& why)
        {
            {
                const std::lock_guard l (notHeldLock);
                ++notHeldWhy[why];
            }

            return refuse();
        };

        if (! channels.has_value())
            return refuseFor ("its inputs");

        song->setInputs (*channels);
        song->setInputsAllOwn (true);
        juce::String whyNot;

        if (! song->build (rate, blockSize, whyNot))
        {
            failedBuilds().add (whyNot);
            return refuseFor ("not built: " + whyNot.upToFirstOccurrenceOf (" (", false, false));
        }

        auto plan = planFor (*song, rate, std::max (blockSize, song->getSpec().maxBlockSize), false);

        if (! plan->eligible)
            return refuseFor (juce::String ("its plan: ") + plan->whyNot);

        for (auto& m : made)
            m.receiver->prepare (rate, blockSize);

        midiInputsMadeAlone.fetch_add ((int64_t) made.size(), std::memory_order_relaxed);
        song->keepReceivers (std::move (made));
        song->setHostGraph (std::move (plan));

        if (first)
        {
            held->player = std::make_shared<EngineBlockPlayer> (edit, nullptr, std::move (song), held->parts);
            auto& playing = guestPlaying();
            const std::unique_lock ul (playing.lock);
            playing.songs.push_back (held->parts.get());
            songsHeld.fetch_add (1, std::memory_order_relaxed);
        }

        return true;
    }

    bool heldWithoutContext (te::Edit& edit)
    {
        return heldSongs().count (&edit) > 0;
    }


    /** The songs the engine holds, restarted as the device starts again or its devices are
        reloaded, as Tracktion's device manager restarts each context's: built again for the
        device as it is now, and their clocks lined up with the device's again (its time starts
        over). Message thread. */
    void restartHeldSongs (te::Engine& engine)
    {
        std::vector<te::Edit*> edits;

        for (auto& [edit, held] : heldSongs())
            if (&edit->engine == &engine)
            {
                held->parts->inStepWithDevice.store (false, std::memory_order_release);
                edits.push_back (edit);
            }

        for (auto* edit : edits)
        {
            heldSongsRestarted.fetch_add (1, std::memory_order_relaxed);
            edit->restartPlayback();
        }
    }
}

int64_t LivePlayback::getHeldSongsRestarted() noexcept     { return heldSongsRestarted.load(); }

juce::String LivePlayback::whyNotHeld()
{
    const std::lock_guard l (notHeldLock);
    juce::StringArray out;

    for (auto& [why, n] : notHeldWhy)
        out.add (why + " " + juce::String (n));

    return out.joinIntoString (", ");
}

void LivePlayback::holdSongsAlone (bool b) noexcept         { songsHeldAlone.store (b); }
void LivePlayback::useSongGuestFor (te::Engine& engine)
{
    auto& manager = engine.getDeviceManager().deviceManager;
    DeviceLayer::useSongGuest (manager);

    if (auto g = songGuests().find ({ &engine, manager.getCurrentAudioDevice() }); g != songGuests().end())
        g->second->putInLate = true;
}

void LivePlayback::holdSongsByDefault (bool b) noexcept     { songsHeldByDefault.store (b); }
bool LivePlayback::areSongsHeldByDefault() noexcept         { return songsHeldByDefault.load(); }

LivePlayback::Held LivePlayback::getHeld() noexcept
{
    return { songsHeld.load(), songsHeldRefused.load(), heldBlocksPlayed.load(), heldBlocksDeclined.load(), songsKeptHeld.load() };
}

bool LivePlayback::isHeldAlone (te::Edit& edit)             { return heldWithoutContext (edit); }

void LivePlayback::install (te::Engine& engine)
{
    songsHeldByDefault = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_HOLD_SONGS", {}) != "0";

    Recording::install (engine);     // and records what comes in
    Launching::install();            // and keeps launch handles
    MidiIntakeHost::install (engine);    // and takes in what MIDI inputs bring in
    RecordedMidiPlacement::install (engine);   // and puts what MIDI recordings made in the song
    MidiSendingHost::install (engine);   // and sends what goes out of MIDI outputs

    // An input's monitoring changed: the engine builds its graphs anew with what's now heard,
    // where it can, rather than Tracktion restarting every song's transport
    te::InputDevice::monitorChangedByHost = [] (te::InputDevice& device)
    {
        if (! isOwn())
            return false;

        for (auto* edit : device.engine.getActiveEdits().getEdits())
            if (edit != nullptr && ! rebuildInputsAlone (*edit))
                return false;

        return true;
    };

    // The song played through a device on the device layer: by the engine's own guest, which
    // hands it to Tracktion's device manager itself, in place of JUCE's
    DeviceLayer::setSongGuestMaker ([] (juce::AudioIODevice& device, juce::AudioIODeviceCallback* juceCallback) -> LiveCallback::Guest*
    {
        const auto engines = te::Engine::getEngines();
        auto& guests = songGuests();

        for (auto i = guests.begin(); i != guests.end();)
            i = engines.contains (i->first.first) ? std::next (i) : guests.erase (i);

        for (auto* e : engines)
        {
            if (e->getDeviceManager().deviceManager.getCurrentAudioDevice() != &device)
                continue;

            auto& guest = guests[{ e, &device }];

            if (guest == nullptr)
                guest = std::make_unique<EngineSongGuest> (*e);

            guest->setDevice (device, juceCallback);
            guest->putInLate = false;
            guest->songsHeld = (int) std::count_if (heldSongs().begin(), heldSongs().end(), [e] (auto& h) { return &h.first->engine == e; });
            return guest.get();
        }

        return nullptr;
    });

    // (and put in for the device the engine's device manager already plays through: opened as
    // the engine was made, before this, it would otherwise go on playing through JUCE's device
    // manager alone, which plays songs only through contexts)
    useSongGuestFor (engine);

    // While the engine plays a song, its own workers do the work: Tracktion's graph has only
    // the few things around it left, played on the audio thread
    te::EditPlaybackContext::numThreadsFor = [] (te::Edit& edit) -> std::optional<size_t>
    {
        if (auto existing = liveSongs().find (&edit); existing != liveSongs().end())
            if (auto song = existing->second.lock(); song != nullptr && song->isLive())
                return 0;

        return {};
    };

    // Each song's clock as it plays: the engine's
    te::EditPlaybackContext::makeClock = [] (te::Edit& edit) -> std::shared_ptr<te::HostSongClock>
    {
        if (! isOwn())
            return {};

        // The song's parts, just made with the context's play head
        auto parts = latestPartsFor (edit);
        return parts != nullptr ? parts->clock : nullptr;
    };

    // Each song's whole block, played by the engine where it can
    te::EditPlaybackContext::makeBlockPlayer = [] (te::EditPlaybackContext& context) -> std::shared_ptr<te::EditPlaybackContext::HostBlockPlayer>
    {
        if (! isOwn())
            return {};

        // The song's parts, just made with the context's play head (which the context, being
        // made, can't give yet)
        auto parts = latestPartsFor (context.edit);
        auto player = std::make_shared<EngineBlockPlayer> (context.edit, &context, liveSongFor (context.edit), parts);

        // The song played by the guest itself from now on
        if (parts != nullptr)
        {
            parts->context.store (&context, std::memory_order_release);
            auto& playing = guestPlaying();
            const std::unique_lock ul (playing.lock);
            playing.songs.push_back (parts.get());
        }

        return player;
    };

    // The song's parts made by the engine as Tracktion's context is made: the context's play
    // head plays their transport, and its clock and timing are theirs
    // A context going: its song no longer played by the guest (once it's done with any block
    // it's in the middle of)
    te::EditPlaybackContext::hostLetsGo = [] (te::EditPlaybackContext& context)
    {
        Recording::contextGoing (context);

        auto& playing = guestPlaying();
        const std::unique_lock ul (playing.lock);
        std::erase_if (playing.songs, [&context] (SongParts* p) { return p->context.load() == &context; });
    };

    te::EditPlaybackContext::makePlayHead = [] (te::Edit& edit) -> std::unique_ptr<tracktion::graph::PlayHead>
    {
        if (! isOwn())
            return {};

        auto parts = makeSongParts (edit);
        auto& transport = parts->transport;
        return std::make_unique<EnginePlayHead> (std::move (parts), transport);
    };

    // Where playing and recording start, and where the play head moves, decided by the engine
    te::TransportControl::hostStart = [] (te::TransportControl& tc, bool recording) -> std::optional<te::TransportControl::HostStart>
    {
        if (! isOwn())
            return std::nullopt;

        const auto song = transportSongOf (tc);
        const auto plan = recording ? TransportPlan::record (song) : TransportPlan::play (song);
        startsPlanned.fetch_add (1, std::memory_order_relaxed);

        te::TransportControl::HostStart start;
        start.whyNot = plan.whyNot;
        start.position = te::TimePosition::fromSeconds (plan.position);
        start.start = te::TimePosition::fromSeconds (plan.start);
        start.end = te::TimePosition::fromSeconds (plan.end);
        start.preroll = te::TimePosition::fromSeconds (plan.preroll);

        if (plan.click)
            start.click = te::TimeRange (te::TimePosition::fromSeconds (plan.click->first), te::TimePosition::fromSeconds (plan.click->second));

        return start;
    };

    // The play head set up to start by the engine, on its own transport
    te::TransportControl::hostSetsUpPlayHead = [] (te::TransportControl& tc, bool recording, te::TimeRange range, te::TimePosition from) -> bool
    {
        auto* context = tc.edit.getCurrentPlaybackContext();
        auto& heads = songPlayHeads();
        const auto i = heads.find (&tc.edit);

        if (! isOwn() || (context == nullptr && ! heldWithoutContext (tc.edit)) || i == heads.end())
            return false;

        const auto head = i->second.lock();
        auto* transport = head != nullptr ? head->transport.load() : nullptr;
        auto* timing = head != nullptr ? head->timing.load() : nullptr;

        if (transport == nullptr || timing == nullptr)
            return false;

        if (! recording)
            head->recording = false;

        head->recordAsked = recording;

        const double rate = context != nullptr ? context->getSampleRate() : tc.edit.engine.getDeviceManager().getSampleRate();
        const auto song = transportSongOf (tc);
        const auto setUp = recording ? TransportPlan::setUpToRecord (song, range.getStart().inSeconds(), range.getEnd().inSeconds(), from.inSeconds(), rate)
                                     : TransportPlan::setUpToPlay (range.getStart().inSeconds(), range.getEnd().inSeconds(), from.inSeconds(), song.looping, rate);

        for (size_t n = 0; n < setUp.stretches.size(); ++n)
        {
            const auto& s = setUp.stretches[n];

            if (setUp.playNow && n + 1 == setUp.stretches.size())
                transport->play ({ s.start, s.end }, s.loop);
            else
                transport->setLoopRange (s.loop, { s.start, s.end });
        }

        if (setUp.rollIn.has_value())
            transport->setRollInToLoop (*setUp.rollIn);

        // As the next block starts, so it plays from there rather than a block on
        timing->postPosition (setUp.position, std::nullopt);
        playHeadsSetUp.fetch_add (1, std::memory_order_relaxed);
        return true;
    };

    te::TransportControl::hostPunchesIn = [] (te::TransportControl& tc, te::SyncPoint contextNow,
                                              std::optional<te::TimePosition> punchInTime, te::SyncPoint theirs) -> std::optional<te::SyncPoint>
    {
        auto* context = tc.edit.getCurrentPlaybackContext();
        const auto head = connectedPlayHead (tc.edit);

        if (! isOwn() || (context == nullptr && ! heldWithoutContext (tc.edit)) || head == nullptr)
            return std::nullopt;

        // From the engine's clock, or Tracktion's context's while the engine isn't keeping it
        // yet (recording rebuilds the song just before it punches in, and the engine's clock
        // follows from the first block it plays)
        auto now = LivePlayback::syncPointOf (tc.edit);

        if (! now.has_value())
        {
            now = SyncPoint { contextNow.referenceSamplePosition, contextNow.monotonicBeat.v.inBeats(),
                              contextNow.unloopedTime.inSeconds(), contextNow.time.inSeconds(), contextNow.beat.inBeats() };
            punchesFromContext.fetch_add (1, std::memory_order_relaxed);
        }

        const auto ours = TransportPlan::punchIn (transportSongOf (tc), *now,
                                                  punchInTime ? std::optional<double> (punchInTime->inSeconds()) : std::nullopt,
                                                  context != nullptr ? context->getSampleRate() : tc.edit.engine.getDeviceManager().getSampleRate());
        head->recording = true;
        head->recordAsked = true;   // (asked for while it plays: no play head set up for it)
        punchesPlanned.fetch_add (1, std::memory_order_relaxed);

        const auto close = [] (double a, double b) { return std::abs (a - b) < 1.0e-9; };

        if (ours.referenceSample != theirs.referenceSamplePosition
             || ! close (ours.monotonicBeat, theirs.monotonicBeat.v.inBeats())
             || ! close (ours.unloopedTime, theirs.unloopedTime.inSeconds())
             || ! close (ours.time, theirs.time.inSeconds())
             || ! close (ours.beat, theirs.beat.inBeats()))
        {
            punchesDiffering.fetch_add (1, std::memory_order_relaxed);
            std::lock_guard l (punchDifferenceLock);
            lastPunchDifference = "engine " + std::to_string (ours.referenceSample) + " @ " + std::to_string (ours.time) + "s beat "
                                + std::to_string (ours.beat) + " (mono " + std::to_string (ours.monotonicBeat) + "), Tracktion "
                                + std::to_string (theirs.referenceSamplePosition) + " @ " + std::to_string (theirs.time.inSeconds())
                                + "s beat " + std::to_string (theirs.beat.inBeats()) + " (mono "
                                + std::to_string (theirs.monotonicBeat.v.inBeats()) + ")";
        }

        te::SyncPoint p;
        p.referenceSamplePosition = ours.referenceSample;
        p.monotonicBeat = { te::BeatPosition::fromBeats (ours.monotonicBeat) };
        p.unloopedTime = te::TimePosition::fromSeconds (ours.unloopedTime);
        p.time = te::TimePosition::fromSeconds (ours.time);
        p.beat = te::BeatPosition::fromBeats (ours.beat);
        return p;
    };

    te::TransportControl::hostGoes = [] (te::TransportControl& tc, te::TimePosition preroll) -> bool
    {
        const auto head = connectedPlayHead (tc.edit);
        auto* timing = head != nullptr ? head->timing.load() : nullptr;

        if (! isOwn() || timing == nullptr)
            return false;

        // From the pre-roll, as the next block starts (where the set-up put it: a block may
        // have gone by since, as the inputs got ready)
        timing->postPosition (preroll.inSeconds(), std::nullopt);
        timing->postPlay();
        goesGiven.fetch_add (1, std::memory_order_relaxed);
        return true;
    };

    te::TransportControl::hostRecordingStops = [] (te::TransportControl& tc)
    {
        if (const auto head = connectedPlayHead (tc.edit))
        {
            head->recording = false;
            head->recordAsked = false;
        }
    };

    // Where the play head's been heard, kept by the engine
    te::TransportControl::hostKeepsPosition = [] (te::TransportControl& tc, std::optional<te::TimePosition> would)
    {
        if (! isOwn())
            return false;

        return keepHeardPosition (tc.edit, would ? std::optional<double> (would->inSeconds()) : std::nullopt);
    };

    te::TransportControl::hostMoves = [] (te::TransportControl&) -> te::TransportControl::HostMoves*
    {
        static EngineMoves moves;
        return isOwn() ? &moves : nullptr;
    };

    te::EditPlaybackContext::makeTiming = [] (te::EditPlaybackContext& context, tracktion::graph::PlayHead& playHead) -> std::shared_ptr<te::EditPlaybackContext::HostTiming>
    {
        if (! isOwn())
            return {};

        if (auto* parts = partsOf (&playHead))
        {
            parts->timing->playedBy (&context);
            return parts->timing;
        }

        return {};
    };

    te::TransportControl::hostRebuilds = [] (te::TransportControl& tc)
    {
        return rebuildSongAlone (tc.edit);
    };

    // The song built by the engine itself, with no graph of Tracktion's, where it can
    te::EditPlaybackContext::hostBuildsSong = [] (te::EditPlaybackContext& context, double sampleRate, int blockSize)
    {
        return buildSongAlone (context, sampleRate, blockSize);
    };

    // The song held by the engine itself, with no context of Tracktion's, where it can
    te::TransportControl::hostHoldsSong = [] (te::TransportControl& tc, bool rebuild)  { return holdSong (tc.edit, rebuild); };
    te::TransportControl::hostLetsGoOfSong = [] (te::TransportControl& tc)  { letGoOfHeldSong (tc.edit); };

    te::TransportControl::hostStops = [] (te::TransportControl& tc)
    {
        if (auto i = heldSongs().find (&tc.edit); i != heldSongs().end())
            i->second->head->stop();
    };

    // What of recording a context would do, done by the engine where it holds the song
    te::TransportControl::hostSyncPoint = [] (te::TransportControl& tc, bool waitForNextBlock) -> std::optional<te::SyncPoint>
    {
        auto first = LivePlayback::syncPointOf (tc.edit);

        // (once a block's moved it on, as the guest plays every block: as long as the device
        // plays, which it may not, so only for a while)
        if (waitForNextBlock && first.has_value())
            for (const auto start = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - start < std::chrono::milliseconds (500);)
            {
                auto now = LivePlayback::syncPointOf (tc.edit);

                if (! now.has_value() || now->referenceSample != first->referenceSample)
                {
                    first = now;
                    break;
                }

                std::this_thread::sleep_for (std::chrono::milliseconds (1));
            }

        if (! first.has_value())
            return std::nullopt;

        return toTracktion (*first);
    };

    te::TransportControl::hostPosition = [] (te::TransportControl& tc, bool unlooped) -> te::TimePosition
    {
        auto i = heldSongs().find (&tc.edit);
        const double rate = tc.edit.engine.getDeviceManager().getSampleRate();

        if (i == heldSongs().end() || rate <= 0.0)
            return tc.getPosition();

        auto& transport = i->second->parts->transport;
        return te::TimePosition::fromSeconds ((double) (unlooped ? transport.getUnloopedPosition() : transport.getPosition()) / rate);
    };

    te::TransportControl::hostHasInputsRecording = [] (te::TransportControl& tc)    { return Recording::recordsAnyInput (tc.edit); };

    te::TransportControl::hostPutsPlayHead = [] (te::TransportControl& tc, te::TimePosition to)
    {
        auto i = heldSongs().find (&tc.edit);
        const double rate = tc.edit.engine.getDeviceManager().getSampleRate();

        if (i != heldSongs().end() && rate > 0.0)
            i->second->head->setPosition (te::toSamples (to, rate));
    };

    te::TransportControl::hostStartsRecording = [] (te::TransportControl& tc, te::TimePosition start, te::TimePosition punchIn)
    {
        return Recording::startTakesAlone (tc.edit, start, punchIn);
    };

    te::TransportControl::hostStopsRecording = [] (te::TransportControl& tc, te::TimePosition unloopedEnd, bool discard, bool letTakesFinish)
    {
        return Recording::stopTakesAlone (tc.edit, unloopedEnd, discard, letTakesFinish);
    };

    te::EditNodeBuilder::nodeForTracksAndMaster = [] (te::Edit& edit, const te::CreateNodeParams& params)
    {
        return nodeFor (edit, params);
    };

    te::EditNodeBuilder::nodeForOtherOutput = [] (te::Edit& edit, const te::CreateNodeParams& params, te::OutputDevice& device)
    {
        return otherOutputNodeFor (edit, params, device);
    };

    te::EditNodeBuilder::nodeForClick = [] (te::Edit& edit, const te::CreateNodeParams& params, int numChannels)
    {
        return clickNodeFor (edit, params, numChannels);
    };
}

bool LivePlayback::playsOnEngine (te::Edit& edit, juce::String* whyNot)
{
    juce::String reason = whyNotLive (edit);

    if (reason.isEmpty())
    {
        Song song;
        TempoMap tempo;
        Session::Memory memory;
        SongChoices choices;
        choices.meters = true;
        choices.frozen = true;
        choices.session = &memory;
        choices.otherOutputsTapped = true;
        songFromEdit (edit, song, tempo, reason, choices);
    }

    if (whyNot != nullptr)
        *whyNot = reason;

    return reason.isEmpty();
}

std::optional<float> LivePlayback::shownValue (const te::AutomatableParameter& p)
{
    return shownValueOf (p);
}

void LivePlayback::controlHeldChanged (te::Edit& edit, uint64_t device, const std::string& control)
{
    auto existing = liveSongs().find (&edit);

    if (existing != liveSongs().end())
        if (auto song = existing->second.lock())
            song->controlHeldChanged (device, control);
}

std::optional<std::pair<float, float>> LivePlayback::shownModulator (const te::Modifier& m)
{
    return shownModulatorOf (m);
}

int64_t LivePlayback::getNumBlocksPlayed() noexcept
{
    return blocksPlayed.load (std::memory_order_relaxed);
}

int64_t LivePlayback::getNumClickBlocksPlayed() noexcept
{
    return clickBlocksPlayed.load (std::memory_order_relaxed);
}

} // namespace elsewhere::engine

namespace elsewhere::engine
{
LiveInputs& liveInputsFor (te::Engine& engine)
{
    return liveInputsForEngine (engine);
}

LivePlayback::SongTimes LivePlayback::songTimesOf (te::Edit& edit)
{
    auto i = heldSongs().find (&edit);
    const double rate = edit.engine.getDeviceManager().getSampleRate();

    if (i == heldSongs().end() || rate <= 0.0)
        return {};

    auto* transport = &i->second->parts->transport;

    return [transport, rate] (double streamSeconds)
    {
        const auto sample = tracktion::graph::timeToSample (streamSeconds, rate);
        return std::pair { (double) transport->referenceSamplePositionToTimelinePosition (sample) / rate,
                           (double) transport->referenceSamplePositionToTimelinePositionUnlooped (sample) / rate };
    };
}

}

