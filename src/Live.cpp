// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Live.h"
#include "RealtimeAudio.h"
#include "TalkMic.h"
#include "Common.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/AudioDevices.h"

// libdatachannel's headers don't build cleanly with JUCE's strict warning set
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wextra-semi"
#pragma clang diagnostic ignored "-Winconsistent-missing-destructor-override"
#pragma clang diagnostic ignored "-Wshadow-field-in-constructor"
#pragma clang diagnostic ignored "-Wshadow-all"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#include <rtc/rtc.hpp>
#pragma clang diagnostic pop

#include <opus.h>
#include <deque>
#include <map>

namespace elsewhere
{
namespace Live
{
//==============================================================================
/**
    Master-bus plugin: captures your output per interval and mixes in collaborators'
    previous interval. The audio thread never blocks: shared state is guarded by a
    spin lock that the audio thread only try-locks (skipping a block if it's busy),
    and finished captures are handed over through per-slot atomic states.
*/
class LiveTapPlugin : public te::Plugin
{
public:
    static const char* xmlTypeName;

    LiveTapPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        for (auto& g : peerGains)
            g = 1.0f;
    }
    ~LiveTapPlugin() override   { notifyListenersOfDeletion(); }

    juce::String getName() const override                  { return "Live Session"; }
    juce::String getPluginType() override                  { return xmlTypeName; }
    juce::String getSelectableDescription() override       { return "Live Session"; }
    int getNumOutputChannelsGivenInputs (int n) override   { return juce::jmin (n, 2); }
    BusLayout getBusses() const override                   { return BusLayout::singleStereoInOut(); }
    bool producesAudioWhenNoAudioInput() override          { return true; }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        laneScratch.setSize (maxLanes * 2, juce::jmax (info.blockSizeSamples, 4096));
    }

    void deinitialise() override {}

    //==============================================================================
    // Recording each collaborator onto their own track (what you hear from them)
    static constexpr int maxLanes = 16;

    struct LaneResult { double startSeconds = -1.0; juce::int64 samples = 0; };

    /** Starts writing a player's audio to a file (message thread). */
    void startLane (int peer, std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer)
    {
        if (! juce::isPositiveAndBelow (peer, maxLanes))
            return;

        auto& lane = lanes[(size_t) peer];
        const juce::SpinLock::ScopedLockType sl (lane.lock);
        lane.writer = std::move (writer);
        lane.startSeconds = -1.0;
        lane.written = 0;
        anyLaneActive = true;
    }

    /** Stops a lane; the file is complete when this returns (message thread). */
    LaneResult stopLane (int peer)
    {
        if (! juce::isPositiveAndBelow (peer, maxLanes))
            return {};

        auto& lane = lanes[(size_t) peer];
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> old;
        LaneResult result;
        {
            const juce::SpinLock::ScopedLockType sl (lane.lock);
            old = std::move (lane.writer);
            result = { lane.startSeconds, lane.written };
        }
        old.reset();    // flushes and closes the file

        bool any = false;
        for (auto& l : lanes) { const juce::SpinLock::ScopedLockType sl (l.lock); any = any || l.writer != nullptr; }
        anyLaneActive = any;
        return result;
    }

    //==============================================================================
    // Message-thread side
    struct Capture
    {
        juce::AudioBuffer<float> buffer;
        std::atomic<int> state { 0 };        // 0 free, 1 being written, 2 finished
        juce::int64 interval = -1;
        int startOffset = 0, numSamples = 0;
        double sampleRate = 0.0;
    };

    static constexpr int numCaptures = 4, maxRemote = 24;

    /** Sets tempo and interval length; (re)allocates capture buffers. Call while not in a hurry. */
    void configure (double bpm, double beatsPerInterval)
    {
        auto sr = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
        auto intervalSamples = (int) std::ceil (beatsPerInterval * 60.0 / bpm * sr) + 4096;

        std::array<juce::AudioBuffer<float>, numCaptures> fresh;
        for (auto& b : fresh)
            b.setSize (2, intervalSamples);

        const juce::SpinLock::ScopedLockType sl (lock);
        tempoBpm = bpm;
        intervalBeats = beatsPerInterval;
        current = nullptr;

        for (int i = 0; i < numCaptures; ++i)
        {
            std::swap (captures[(size_t) i].buffer, fresh[(size_t) i]);
            captures[(size_t) i].state = 0;
        }

        configured = true;
    }

    Capture* getFinishedCapture()
    {
        for (auto& c : captures)
            if (c.state == 2)
                return &c;

        return nullptr;
    }

    void releaseCapture (Capture& c)    { c.state = 0; }

    struct RemoteAudio
    {
        int peer = -1;
        juce::int64 interval = -1;
        int startOffset = 0;
        std::shared_ptr<juce::AudioBuffer<float>> buffer;
    };

    void addRemote (RemoteAudio r)
    {
        const juce::SpinLock::ScopedLockType sl (lock);

        // Replace the oldest slot for this peer (or an empty one)
        int target = -1;
        juce::int64 oldest = std::numeric_limits<juce::int64>::max();

        for (int i = 0; i < maxRemote; ++i)
        {
            auto& s = remote[(size_t) i];

            if (s.buffer == nullptr) { target = i; break; }
            if (s.interval < oldest) { oldest = s.interval; target = i; }
        }

        remote[(size_t) target] = std::move (r);
    }

    void setPeerGain (int peer, float gain)
    {
        if (juce::isPositiveAndBelow (peer, (int) peerGains.size()))
            peerGains[(size_t) peer] = gain;
    }

    float getPeerLevel (int peer)
    {
        if (! juce::isPositiveAndBelow (peer, (int) peerLevels.size()))
            return 0.0f;

        return peerLevels[(size_t) peer].exchange (0.0f);
    }

    juce::int64 getCurrentInterval() const   { return currentInterval; }
    double getIntervalProgress() const       { return intervalProgress; }

    std::array<std::atomic<float>, 16> peerGains {}, peerLevels {};

    //==============================================================================
    // Real-time (low-latency) mode: continuous streams instead of intervals.
    // One lock-free FIFO carries our output to the sender thread; one FIFO per
    // collaborator is filled by the network thread and drained here. Each of those
    // is a jitter buffer: playback waits until it holds `targetSamples`, and if it
    // drifts far above that, the excess is skipped so latency can't creep up.
    std::atomic<bool> realtime { false };
    static constexpr int rtCapacity = Realtime::capacity;

    using Stream = Realtime::JitterBuffer;       // shared with Somewhere monitoring

    juce::AbstractFifo sendFifo { rtCapacity };
    juce::AudioBuffer<float> sendBuffer { 2, rtCapacity };
    std::array<Stream, 16> streams;

    /** Sender thread: takes up to `max` samples of our output. */
    int popSend (juce::AudioBuffer<float>& dest, int max)
    {
        int s1, n1, s2, n2;
        sendFifo.prepareToRead (juce::jmin (max, sendFifo.getNumReady()), s1, n1, s2, n2);

        for (int ch = 0; ch < 2; ++ch)
        {
            dest.copyFrom (ch, 0, sendBuffer, ch, s1, n1);
            if (n2 > 0) dest.copyFrom (ch, n1, sendBuffer, ch, s2, n2);
        }

        sendFifo.finishedRead (n1 + n2);
        return n1 + n2;
    }

    /** The interface's rate. (The plug-in's own isn't set until the engine has put it into the
        playback graph, which is after a session starts: until then it reads 44100.) */
    double getSampleRate() const
    {
        auto rate = engine::AudioDevices::getSampleRate (edit.engine);
        return rate > 0.0 ? rate : sampleRate;
    }

    //==============================================================================
    // Audio thread

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        recordingThisBlock = anyLaneActive.load() && fc.isPlaying && ! fc.isRendering
                             && fc.bufferNumSamples <= laneScratch.getNumSamples();
        if (recordingThisBlock)
            laneScratch.clear (0, fc.bufferNumSamples);

        applyToBufferInternal (fc);

        if (recordingThisBlock)
            writeLanes (fc.editTime.getStart().inSeconds(), fc.bufferNumSamples);
    }

    void applyToBufferInternal (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer != nullptr && realtime)
        {
            // An export or bounce passes through untouched: nobody's live playing goes into the
            // file, and the render (faster than real time) isn't sent to the others
            if (fc.isRendering)
                return;

            return processRealtime (*fc.destBuffer, fc.bufferStartSample, fc.bufferNumSamples);
        }

        if (fc.destBuffer == nullptr || ! configured)
            return;

        const juce::SpinLock::ScopedTryLockType sl (lock);

        if (! sl.isLocked())
            return;

        if (! fc.isPlaying || fc.isRendering)
        {
            finishCurrent();
            return;
        }

        const double sr = sampleRate;
        const double samplesPerBeat = 60.0 / tempoBpm * sr;
        const auto intervalLength = (juce::int64) std::llround (intervalBeats * samplesPerBeat);

        if (intervalLength <= 0)
            return;

        const double startBeat = fc.editTime.getStart().inSeconds() * tempoBpm / 60.0;
        auto k = (juce::int64) std::floor (startBeat / intervalBeats);
        auto pos = (juce::int64) std::llround ((startBeat - (double) k * intervalBeats) * samplesPerBeat);

        auto& buffer = *fc.destBuffer;
        const int numChannels = juce::jmin (2, buffer.getNumChannels());
        int done = 0;

        while (done < fc.bufferNumSamples)
        {
            if (pos >= intervalLength)
            {
                finishCurrent();
                ++k;
                pos -= intervalLength;
            }

            const int n = (int) juce::jmin ((juce::int64) (fc.bufferNumSamples - done), intervalLength - pos);
            const int start = fc.bufferStartSample + done;

            // 1. Capture what we're playing (before adding anyone else's audio)
            if (current == nullptr || current->interval != k || current->startOffset + current->numSamples != (int) pos)
            {
                finishCurrent();
                startCapture (k, (int) pos);
            }

            if (current != nullptr)
            {
                auto space = current->buffer.getNumSamples() - current->numSamples;
                auto toCopy = juce::jmin (n, space);

                for (int ch = 0; ch < 2; ++ch)
                    current->buffer.copyFrom (ch, current->numSamples, buffer, juce::jmin (ch, numChannels - 1), start, toCopy);

                current->numSamples += toCopy;
            }

            // 2. Mix in collaborators' previous interval, lined up to our bars
            for (auto& r : remote)
            {
                if (r.buffer == nullptr || r.interval != k - 1)
                    continue;

                auto srcStart = (int) pos - r.startOffset;
                auto available = r.buffer->getNumSamples() - srcStart;
                auto skip = juce::jmax (0, -srcStart);
                auto count = juce::jmin (n - skip, available - skip);

                if (count <= 0)
                    continue;

                auto gain = juce::isPositiveAndBelow (r.peer, (int) peerGains.size()) ? peerGains[(size_t) r.peer].load() : 1.0f;

                for (int ch = 0; ch < numChannels; ++ch)
                    buffer.addFrom (ch, start + skip, *r.buffer, juce::jmin (ch, r.buffer->getNumChannels() - 1), srcStart + skip, count, gain);

                if (recordingThisBlock && juce::isPositiveAndBelow (r.peer, maxLanes))
                    for (int ch = 0; ch < 2; ++ch)
                        laneScratch.addFrom (r.peer * 2 + ch, done + skip, *r.buffer, juce::jmin (ch, r.buffer->getNumChannels() - 1), srcStart + skip, count);

                if (juce::isPositiveAndBelow (r.peer, (int) peerLevels.size()))
                {
                    auto peak = r.buffer->getMagnitude (srcStart + skip, count) * gain;
                    auto& lvl = peerLevels[(size_t) r.peer];
                    lvl = juce::jmax (lvl.load(), peak);
                }
            }

            done += n;
            pos += n;
        }

        currentInterval = k;
        intervalProgress = (double) pos / (double) intervalLength;
    }

private:
    struct RecordLane
    {
        juce::SpinLock lock;
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
        double startSeconds = -1.0;
        juce::int64 written = 0;
    };

    std::array<RecordLane, maxLanes> lanes;
    juce::AudioBuffer<float> laneScratch;
    std::atomic<bool> anyLaneActive { false };
    bool recordingThisBlock = false;

    void writeLanes (double blockStartSeconds, int n)
    {
        for (int i = 0; i < maxLanes; ++i)
        {
            auto& lane = lanes[(size_t) i];
            const juce::SpinLock::ScopedTryLockType sl (lane.lock);

            if (! sl.isLocked() || lane.writer == nullptr)
                continue;

            if (lane.startSeconds < 0.0)
                lane.startSeconds = blockStartSeconds;

            const float* chans[] = { laneScratch.getReadPointer (i * 2), laneScratch.getReadPointer (i * 2 + 1) };
            if (lane.writer->write (chans, n))
                lane.written += n;
        }
    }

    juce::SpinLock lock;
    std::array<Capture, numCaptures> captures;
    std::array<RemoteAudio, maxRemote> remote;
    Capture* current = nullptr;
    double tempoBpm = 120.0, intervalBeats = 16.0;   // (sampleRate comes from te::Plugin)
    std::atomic<bool> configured { false };
    std::atomic<juce::int64> currentInterval { -1 };
    std::atomic<double> intervalProgress { 0.0 };

    void processRealtime (juce::AudioBuffer<float>& buffer, int start, int n)
    {
        const int numChannels = juce::jmin (2, buffer.getNumChannels());

        // Our output -> sender thread (dropped if it has fallen behind)
        {
            int s1, n1, s2, n2;
            sendFifo.prepareToWrite (n, s1, n1, s2, n2);

            for (int ch = 0; ch < 2; ++ch)
            {
                auto src = juce::jmin (ch, numChannels - 1);
                sendBuffer.copyFrom (ch, s1, buffer, src, start, n1);
                if (n2 > 0) sendBuffer.copyFrom (ch, s2, buffer, src, start + n1, n2);
            }

            sendFifo.finishedWrite (n1 + n2);
        }

        // Everyone else, through their jitter buffers
        for (size_t i = 0; i < streams.size(); ++i)
        {
            auto& st = streams[i];

            if (! st.active)
                continue;

            auto ready = st.fifo.getNumReady();
            auto target = st.targetSamples.load();

            if (! st.primed)
            {
                if (ready < target)
                    continue;

                st.primed = true;
                st.resuming = true;
            }

            // Too much queued (e.g. after a network hiccup): skip ahead to keep latency low
            if (ready > target * 2 + 2048)
            {
                st.fifo.finishedRead (ready - target);
                ready = target;
            }

            auto toRead = juce::jmin (n, ready);
            auto gain = peerGains[i].load();
            int s1, n1, s2, n2;
            st.fifo.prepareToRead (toRead, s1, n1, s2, n2);

            // Running dry fades out and starting again fades in (about 1.5 ms), so a network
            // hiccup is a dip, not a click
            const bool runningDry = toRead < n;
            const int fade = juce::jmin (64, toRead);

            auto add = [&] (int from, int count, float g0, float g1)     // a stretch of what's being read
            {
                for (int ch = 0; ch < numChannels && count > 0; ++ch)
                {
                    const int first = juce::jlimit (0, count, n1 - from);     // how much of it is before the wrap

                    if (first > 0)
                        buffer.addFromWithRamp (ch, start + from, st.buffer.getReadPointer (ch, s1 + from), first,
                                                g0, g0 + (g1 - g0) * (float) first / (float) count);

                    if (count > first)
                        buffer.addFromWithRamp (ch, start + from + first, st.buffer.getReadPointer (ch, s2 + from + first - n1), count - first,
                                                g0 + (g1 - g0) * (float) first / (float) count, g1);
                }
            };

            if (st.resuming || runningDry)
            {
                const int in = st.resuming ? fade : 0, out = runningDry ? juce::jmin (fade, toRead - in) : 0;
                add (0, in, 0.0f, gain);
                add (in, toRead - in - out, gain, gain);
                add (toRead - out, out, gain, 0.0f);
            }
            else
            {
                add (0, toRead, gain, gain);
            }

            st.resuming = false;

            if (recordingThisBlock && (int) i < maxLanes)
                for (int ch = 0; ch < 2; ++ch)
                {
                    laneScratch.addFrom ((int) i * 2 + ch, 0, st.buffer, ch, s1, n1);
                    if (n2 > 0) laneScratch.addFrom ((int) i * 2 + ch, n1, st.buffer, ch, s2, n2);
                }

            auto peak = st.buffer.getMagnitude (s1, n1) * gain;
            peerLevels[i] = juce::jmax (peerLevels[i].load(), peak);
            st.fifo.finishedRead (n1 + n2);

            if (runningDry)
            {
                ++st.underruns;      // ran dry: wait to refill before playing again
                st.primed = false;
            }
        }
    }

    void startCapture (juce::int64 k, int pos)
    {
        current = nullptr;

        for (auto& c : captures)
        {
            if (c.state == 0)
            {
                c.interval = k;
                c.startOffset = pos;
                c.numSamples = 0;
                c.sampleRate = sampleRate;
                c.state = 1;
                current = &c;
                return;
            }
        }
        // All slots busy (encoder is behind): skip this interval
    }

    void finishCurrent()
    {
        if (current != nullptr)
        {
            current->state = current->numSamples > 0 ? 2 : 0;
            current = nullptr;
        }
    }
};

const char* LiveTapPlugin::xmlTypeName = tapPluginType;

te::Plugin::Ptr createTapPlugin (const te::PluginCreationInfo& info)
{
    return new LiveTapPlugin (info);
}

void removeTapPlugins (te::Edit& edit)
{
    for (auto p : edit.getMasterPluginList().getPlugins())
        if (p->getPluginType() == tapPluginType)
            engine::edits::deleteDevice (*p);
}

//==============================================================================
// Wire format (binary data-channel messages; first byte is the type)
enum MessageType : uint8_t { helloMsg = 1, chunkMsg = 2, pingMsg = 3, pongMsg = 4, audioPacketMsg = 5, launcherMsg = 6,
                             opsMsg = 7,          // project edits (Collab ops, as log lines), sent in parts
                             presenceMsg = 8,     // where someone is and what they're pointing at
                             eventMsg = 9,        // a moment: a pointer ping, "bring everyone here"
                             statusMsg = 10,      // whether they're playing along (live audio) right now
                             talkPacketMsg = 11,  // talk mic audio (real-time channel)
                             mediaWantMsg = 12,   // audio files our clips are waiting for
                             mediaPartMsg = 13 }; // a piece of one of them

inline const juce::Identifier liveModeProp { "elsewhereLiveMode" };
static constexpr int opusRate = 48000, opusFrame = 240;   // 5 ms frames

//==============================================================================
/** Streaming resampler (device rate <-> 48 kHz); see RealtimeAudio.h. */
using StreamResampler = Realtime::Resampler;

//==============================================================================
/** Keeps the tap plugin (which owns the jitter buffers) alive. A base class listed before the
    Receiver, so it's released only after the Receiver has finished with the buffer. */
struct TapHolder
{
    te::Plugin::Ptr tap;
};

/** Decodes one collaborator's real-time stream into their jitter buffer. Runs on the network thread. */
struct RealtimeReceiver : TapHolder, Realtime::Receiver
{
    RealtimeReceiver (LiveTapPlugin& p, int index, double deviceRate)
        : TapHolder { &p },
          // Test aid: pretend the other player's clock runs fast/slow by ELSEWHERE_TEST_DRIFT_PPM
          Realtime::Receiver (p.streams[(size_t) index], opusRate, deviceRate,
                              juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_DRIFT_PPM", "0").getDoubleValue())
    {
        int err = 0;
        decoder = opus_decoder_create (opusRate, 2, &err);
        correctDrift = juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_NO_DRIFT_FIX", {}).isEmpty();
    }

    ~RealtimeReceiver() override
    {
        if (decoder != nullptr) opus_decoder_destroy (decoder);
    }

    void handlePacket (const std::byte* data, size_t size)
    {
        if (size < 4 || decoder == nullptr)
            return;

        uint32_t seq;
        std::memcpy (&seq, data, 4);

        if (haveSeq)
        {
            auto gap = (int32_t) (seq - expected);

            if (gap < -500)
                gap = 0;   // far behind: they started sending again, counting from zero
            else if (gap < 0)
                return;    // late duplicate / reordered: too late to use

            // Lost packets: let Opus conceal them (up to a few)
            for (int i = 0; i < juce::jmin (gap, 3); ++i)
                decode (nullptr, 0);
        }

        haveSeq = true;
        expected = seq + 1;
        decode (reinterpret_cast<const unsigned char*> (data + 4), (int) size - 4);
    }

    void decode (const unsigned char* packet, int size)
    {
        float pcm[opusFrame * 2];
        auto n = opus_decode_float (decoder, packet, size, pcm, opusFrame, 0);

        if (n <= 0)
            return;

        float l[opusFrame], r[opusFrame];
        for (int i = 0; i < n; ++i) { l[i] = pcm[i * 2]; r[i] = pcm[i * 2 + 1]; }

        add (l, r, n, (double) opusFrame / opusRate);
    }

    OpusDecoder* decoder = nullptr;
    uint32_t expected = 0;
    bool haveSeq = false;
};
static constexpr size_t chunkSize = 16 * 1024;

static rtc::binary makeMessage (MessageType type, const void* header, size_t headerSize, const void* payload = nullptr, size_t payloadSize = 0)
{
    rtc::binary b (1 + headerSize + payloadSize);
    b[0] = (std::byte) type;
    if (headerSize > 0)  std::memcpy (b.data() + 1, header, headerSize);
    if (payloadSize > 0) std::memcpy (b.data() + 1 + headerSize, payload, payloadSize);
    return b;
}

#pragma pack (push, 1)
struct ChunkHeader
{
    int64_t interval;
    int32_t startOffset;
    int32_t sampleRate;
    uint16_t index, count;
};

/** A text message too big for one data-channel message (a big edit, or catching up), in parts.
    The reliable channel keeps them in order. */
struct PartHeader
{
    uint32_t id;
    uint32_t index, count;
};

/** A piece of an audio file someone asked for, followed by its path then its bytes. */
struct MediaHeader
{
    uint32_t id;
    uint64_t offset, total;
    uint16_t pathLength;
};
#pragma pack (pop)

static constexpr size_t partSize = 48 * 1024;

//==============================================================================
struct Session::Impl : private juce::Timer
{
    Impl (Project& p, Collab::Session& c) : project (p), edit (p.getEdit()), collab (c) {}

    ~Impl() override
    {
        stopLink();
    }

    //==============================================================================
    struct Peer
    {
        juce::String userId, name;
        juce::Colour colour;
        int index = 0;                                  // slot in the plugin's gain/level arrays
        bool isOfferer = false;
        std::shared_ptr<rtc::PeerConnection> pc;
        std::shared_ptr<rtc::DataChannel> dc, rtDc;          // reliable control/interval channel, real-time audio channel
        /** The receiver the network thread hands audio packets to (swapped by the message thread). */
        struct RxSlot
        {
            juce::SpinLock lock;
            std::shared_ptr<RealtimeReceiver> rx;

            void set (std::shared_ptr<RealtimeReceiver> r)  { const juce::SpinLock::ScopedLockType sl (lock); rx = std::move (r); }
            std::shared_ptr<RealtimeReceiver> get()         { const juce::SpinLock::ScopedLockType sl (lock); return rx; }
        };

        std::shared_ptr<RxSlot> rxSlot = std::make_shared<RxSlot>();

        /** Their voice, when they talk (the talk mic): handed packets by the network thread too. */
        struct TalkSlot
        {
            juce::SpinLock lock;
            std::shared_ptr<TalkMic::Voice> voice;

            void set (std::shared_ptr<TalkMic::Voice> v)    { const juce::SpinLock::ScopedLockType sl (lock); voice = std::move (v); }
            std::shared_ptr<TalkMic::Voice> get()           { const juce::SpinLock::ScopedLockType sl (lock); return voice; }
        };

        std::shared_ptr<TalkSlot> talkSlot = std::make_shared<TalkSlot>();
        int lastUnderruns = 0, stableSeconds = 0;
        juce::String theirMode;
        juce::String nonce, handledNonce;
        juce::int64 attemptStarted = 0;
        juce::int64 unconnectedSince = juce::Time::currentTimeMillis();   // since we last had a connection to them
        bool cantConnect = false;           // tried for a while and couldn't (see cantConnectMs)
        bool answerApplied = false, connected = false;
        juce::String state = "Waiting...";
        double rttMs = 0.0, theirBpm = 0.0;
        juce::int64 lastInterval = -1;
        float gain = 1.0f;
        bool muted = false;
        bool theirAudio = false;            // they're playing along (gone live), so they want our audio
        bool recordsTogether = false;       // they record their own takes when we do (older versions don't)
        juce::String partsText;             // a text message arriving in parts
        uint32_t partsId = 0;

        struct Incoming { std::vector<juce::MemoryBlock> chunks; int received = 0; int32_t startOffset = 0, sampleRate = 0; };
        std::map<juce::int64, Incoming> incoming;
    };

    Project& project;
    te::Edit& edit;
    Collab::Session& collab;
    bool active = false;        // playing along: our audio goes out and theirs comes in
    bool linked = false;        // connected, for edits and presence (also while not playing)
    uint32_t nextPartsId = 1;
    LiveTapPlugin* tap = nullptr;
    te::Plugin::Ptr tapRef;
    std::map<juce::String, std::shared_ptr<Peer>> peers;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    juce::ThreadPool pool { 2 };
    int tick = 0, intervalsSent = 0, intervalsReceived = 0, nextPeerIndex = 0;
    double configuredBpm = 0.0, configuredBeats = 0.0, configuredRate = 0.0, modeRate = 0.0;
    std::function<void()> onPeersChanged;
    std::function<void (const juce::String&, const juce::var&)> onLauncherAction;
    std::function<void (const juce::String&, const juce::var&)> onEvent;

    //==============================================================================
    // Recording together. Press Record while you're playing along and everyone else who's
    // playing along starts recording too, each on their own computer, onto the tracks they have
    // armed; Stop stops everyone. Each person's takes are their own clips, so they come to the
    // others like any edit, and the audio files straight after (see the media transfer).
    bool wasRecording = false;

    void shareRecording()
    {
        auto recording = Playback (edit).isRecording();

        if (recording == wasRecording)
            return;

        wasRecording = recording;

        if (! active)
            return;

        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("kind", "record");
        o->setProperty ("on", recording);
        o->setProperty ("at", Playback (edit).getPosition());
        auto text = juce::JSON::toString (juce::var (o.get()), true).toStdString();

        for (auto& [id, p] : peers)
            if (p->connected && p->theirAudio && p->recordsTogether && p->dc && p->dc->isOpen())
                try { p->dc->send (makeMessage (eventMsg, text.data(), text.size())); } catch (...) {}
    }

    /** Someone playing along pressed Record or Stop. */
    void recordWith (Peer& peer, const juce::var& e)
    {
        Playback transport (edit);
        bool on = (bool) e["on"];

        if (! active || ! peer.theirAudio || on == transport.isRecording())
            return;

        if (on && ! transport.isPlaying())
            transport.setPosition (juce::jmax (0.0, (double) e["at"]));

        Playback (edit).toggleRecord();
        wasRecording = transport.isRecording();     // theirs: not ours to pass on
        std::cout << "LIVE-RECORD " << (on ? "started" : "stopped") << " with " << peer.name << std::endl;

        if (onRecordingWith)
            onRecordingWith (peer.name, on);
    }

    std::function<void (const juce::String&, bool)> onRecordingWith;

    // Players on older versions don't record themselves: while you record, their audio (as you
    // hear it) goes to its own file; when you stop, it becomes a track lined up on the timeline
    struct LiveTake { juce::String name; juce::Colour colour; juce::File file; };
    std::map<int, LiveTake> takes;
    juce::TimeSliceThread recordThread { "Elsewhere live recorder" };

    void updateRecording()
    {
        const bool shouldRecord = tap != nullptr && Playback (edit).isRecording();

        if (shouldRecord)
        {
            for (auto& [id, p] : peers)
                if (p->connected && p->theirAudio && ! p->recordsTogether && takes.count (p->index) == 0)
                    startTake (*p);
        }
        else if (! takes.empty())
        {
            finishTakes();
        }
    }

    void startTake (Peer& p)
    {
        auto folder = project.getFolder().getChildFile ("Samples/Live");
        folder.createDirectory();
        auto base = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M%S ") + juce::File::createLegalFileName (p.name.isNotEmpty() ? p.name : juce::String ("Player"));
        auto file = folder.getNonexistentChildFile (base, ".wav", false);

        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (stream == nullptr)
            return;

        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (tap->getSampleRate())
                                                                                       .withNumChannels (2).withBitsPerSample (24));
        if (writer == nullptr)
            return;

        if (! recordThread.isThreadRunning())
            recordThread.startThread();

        // ~5 s of buffering between the audio thread and the disk
        tap->startLane (p.index, std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (writer.release(), recordThread,
                                                                                             juce::roundToInt (tap->getSampleRate() * 5.0)));
        takes[p.index] = { p.name.isNotEmpty() ? p.name : juce::String ("Player"), p.colour, file };
    }

    void finishTakes()
    {
        for (auto& [index, take] : takes)
        {
            auto result = tap != nullptr ? tap->stopLane (index) : LiveTapPlugin::LaneResult();
            const double rate = tap != nullptr ? tap->getSampleRate() : 44100.0;
            const double seconds = (double) result.samples / rate;

            if (result.startSeconds < 0.0 || seconds < 0.5)
            {
                take.file.deleteFile();
                continue;
            }

            auto tracks = te::getAudioTracks (edit);
            auto track = engine::edits::insertNewAudioTrack (edit, nullptr, tracks.getLast());
            if (track == nullptr)
                continue;

            engine::edits::setName (*track, take.name + " (live)");
            if (! take.colour.isTransparent()) engine::edits::setColour (*track, take.colour);
            track->getClipSlotList().ensureNumberOfSlots (edit.getSceneList().getScenes().size());

            const auto start = te::TimePosition::fromSeconds (result.startSeconds);
            engine::edits::insertWaveClip (*track, take.name + " live", take.file, { { start, start + te::TimeDuration::fromSeconds (seconds) }, {} });
            std::cout << "LIVE-REC " << take.name << " " << juce::String (seconds, 1) << "s at " << juce::String (result.startSeconds, 2) << "s" << std::endl;
        }

        takes.clear();
    }

    void sendLauncherAction (const juce::var& v)
    {
        auto text = juce::JSON::toString (v, true).toStdString();
        for (auto& [id, p] : peers)
            if (p->connected && p->dc && p->dc->isOpen())
                try { p->dc->send (makeMessage (launcherMsg, text.data(), text.size())); } catch (...) {}
    }

    juce::File getFolder() const    { return collab.getFolder().getChildFile ("live"); }

    //==============================================================================
    // Real-time mode
    bool isRealtime() const         { return edit.state[liveModeProp].toString() == "realtime"; }

    struct Sender : public juce::Thread
    {
        Sender (Impl& o) : juce::Thread ("Elsewhere live sender"), owner (o)
        {
            int err = 0;
            encoder = opus_encoder_create (opusRate, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
            opus_encoder_ctl (encoder, OPUS_SET_BITRATE (128000));
            opus_encoder_ctl (encoder, OPUS_SET_COMPLEXITY (5));
        }

        ~Sender() override
        {
            stopThread (1000);
            opus_encoder_destroy (encoder);
        }

        void run() override
        {
            auto* livePlugin = owner.tap;
            resampler.setRates (livePlugin->getSampleRate() > 0 ? livePlugin->getSampleRate() : opusRate, opusRate);
            juce::AudioBuffer<float> in (2, 4096), frame (2, opusFrame);
            int frameFill = 0;
            uint32_t seq = 0;

            while (! threadShouldExit())
            {
                auto got = livePlugin->popSend (in, 4096);

                if (got == 0)
                {
                    wait (1);
                    continue;
                }

                auto feed = [&] (const float* l, const float* r, int n)
                {
                    for (int i = 0; i < n; ++i)
                    {
                        frame.setSample (0, frameFill, l[i]);
                        frame.setSample (1, frameFill, r[i]);

                        if (++frameFill == opusFrame)
                        {
                            sendFrame (frame, seq++);
                            frameFill = 0;
                        }
                    }
                };

                if (resampler.isPassThrough())
                {
                    feed (in.getReadPointer (0), in.getReadPointer (1), got);
                }
                else
                {
                    resampler.addInput (in.getReadPointer (0), in.getReadPointer (1), got);
                    float l[512], r[512];

                    while (auto n = resampler.produce (l, r, 256))
                        feed (l, r, n);
                }
            }
        }

        void sendFrame (const juce::AudioBuffer<float>& frame, uint32_t seq)
        {
            float interleaved[opusFrame * 2];
            for (int i = 0; i < opusFrame; ++i) { interleaved[i * 2] = frame.getSample (0, i); interleaved[i * 2 + 1] = frame.getSample (1, i); }

            unsigned char packet[1500];
            std::memcpy (packet, &seq, 4);
            auto bytes = opus_encode_float (encoder, interleaved, opusFrame, packet + 4, (opus_int32) sizeof (packet) - 4);

            if (bytes <= 0)
                return;

            auto msg = makeMessage (audioPacketMsg, packet, (size_t) bytes + 4);
            std::vector<std::shared_ptr<rtc::DataChannel>> channels;

            {
                const juce::ScopedLock sl (owner.rtChannelsLock);
                channels = owner.rtChannels;
            }

            for (auto& c : channels)
                if (c->isOpen())
                    try { c->send (msg); } catch (...) {}
        }

        Impl& owner;
        OpusEncoder* encoder = nullptr;
        StreamResampler resampler;
    };

    std::unique_ptr<Sender> sender;
    juce::CriticalSection rtChannelsLock;
    std::vector<std::shared_ptr<rtc::DataChannel>> rtChannels;

    void updateRealtimeChannels()
    {
        std::vector<std::shared_ptr<rtc::DataChannel>> channels;

        // Only while we're playing along, and to people who are too
        for (auto& [id, p] : peers)
            if (active && p->connected && p->theirAudio && p->rtDc != nullptr)
                channels.push_back (p->rtDc);

        // Talking goes to everyone connected, playing along or not
        std::vector<std::shared_ptr<rtc::DataChannel>> talk;

        for (auto& [id, p] : peers)
            if (p->connected && p->rtDc != nullptr)
                talk.push_back (p->rtDc);

        const juce::ScopedLock sl (rtChannelsLock);
        rtChannels = std::move (channels);
        talkChannels = std::move (talk);
    }

    //==============================================================================
    // The talk mic
    std::unique_ptr<TalkMic> talkMic;
    std::vector<std::shared_ptr<rtc::DataChannel>> talkChannels;     // under rtChannelsLock

    void sendTalkPacket (const unsigned char* packet, size_t size)
    {
        auto msg = makeMessage (talkPacketMsg, packet, size);
        std::vector<std::shared_ptr<rtc::DataChannel>> channels;

        {
            const juce::ScopedLock sl (rtChannelsLock);
            channels = talkChannels;
        }

        for (auto& c : channels)
            if (c->isOpen())
                try { c->send (msg); } catch (...) {}
    }

    juce::StringArray getTalkingUserIds()
    {
        juce::StringArray ids;

        for (auto& [id, p] : peers)
            if (auto v = p->talkSlot->get(); v != nullptr && v->isTalking())
                ids.add (id);

        return ids;
    }

    /** A mixer slot nobody present is using (each has its own jitter buffer, gain and meter), with
        the gain a new arrival should start at. */
    int freePeerIndex()
    {
        for (int tries = 0; tries < 16; ++tries)
        {
            auto index = nextPeerIndex++ % 16;
            bool taken = false;

            for (auto& [id, p] : peers)
                taken = taken || p->index == index;

            if (! taken)
            {
                if (tap != nullptr)
                    tap->setPeerGain (index, 1.0f);

                return index;
            }
        }

        return nextPeerIndex++ % 16;    // more than 16 people: slots are shared
    }

    /** Starts or stops the real-time path to match the project's live mode. */
    void applyMode()
    {
        if (tap == nullptr)
            return;

        bool wantRealtime = isRealtime();

        // (The interface's rate too: the sender and receivers convert to and from it)
        auto rate = tap->getSampleRate();

        if (wantRealtime == tap->realtime.load() && (sender != nullptr) == wantRealtime
             && (! wantRealtime || juce::approximatelyEqual (rate, modeRate)))
            return;

        modeRate = rate;
        sender.reset();
        tap->realtime = wantRealtime;

        for (auto& [id, p] : peers)
            p->rxSlot->set (nullptr);

        if (wantRealtime)
        {
            for (auto& [id, p] : peers)
                if (p->connected)
                    startReceiver (*p);

            tap->sendFifo.reset();
            sender = std::make_unique<Sender> (*this);
            sender->startThread (juce::Thread::Priority::highest);
        }
    }

    void startReceiver (Peer& p)
    {
        if (tap != nullptr && tap->realtime)
            p.rxSlot->set (std::make_shared<RealtimeReceiver> (*tap, p.index, engine::AudioDevices::getSampleRate (edit.engine)));
    }

    /** Grows a jitter buffer when it runs dry, shrinks it slowly when things are steady. */
    void adaptJitterBuffers()
    {
        if (tap == nullptr || ! tap->realtime)
            return;

        auto sr = tap->getSampleRate() > 0 ? tap->getSampleRate() : 48000.0;

        for (auto& [id, p] : peers)
            tap->streams[(size_t) p->index].adapt (p->lastUnderruns, p->stableSeconds, sr);
    }
    juce::String myId() const       { return collab.getIdentity().userId; }

    //==============================================================================
    /** Connects to whoever else has the project open (for edits and presence). */
    void startLink()
    {
        if (linked)
            return;

        static bool loggerStarted = false;
        if (! loggerStarted) { rtc::InitLogger (rtc::LogLevel::Warning); loggerStarted = true; }

        getFolder().createDirectory();
        linked = true;
        collab.onLocalOps = [this] (const juce::String& lines) { sendText (opsMsg, lines); };
        talkMic = std::make_unique<TalkMic> (engine::AudioDevices::getSetup (edit.engine),
                                             [this] (const unsigned char* packet, size_t size) { sendTalkPacket (packet, size); });
        writePresence();
        startTimer (50);
    }

    void stopLink()
    {
        if (! linked)
            return;

        stop();
        stopTimer();
        collab.onLocalOps = nullptr;
        collab.setNumConnected (0);
        *alive = false;
        alive = std::make_shared<std::atomic<bool>> (true);

        for (auto& [id, peer] : peers)
            closePeer (*peer);

        peers.clear();
        updateRealtimeChannels();
        talkMic.reset();
        pool.removeAllJobs (true, 2000);

        // Tidy our signalling files
        for (auto f : getFolder().findChildFiles (juce::File::findFiles, false, "*.json"))
            if (f.getFileName().contains (myId()))
                f.deleteFile();

        linked = false;
        notifyPeersChanged();
    }

    /** Starts playing along: our output goes to the others, theirs comes in. */
    void start()
    {
        if (active)
            return;

        startLink();
        removeTapPlugins (edit);

        // (Custom plugin types have to be created from a state tree: creating by type name
        // only knows the engine's built-in plugins)
        juce::ValueTree tapState (te::IDs::PLUGIN);
        tapState.setProperty (te::IDs::type, tapPluginType, nullptr);

        if (auto p = edit.getPluginCache().createNewPlugin (tapState))
        {
            // Before the master meter, so the meter shows what you hear
            auto& list = edit.getMasterPluginList();
            int index = list.size();

            for (int i = 0; i < list.size(); ++i)
                if (dynamic_cast<te::LevelMeterPlugin*> (list[i]) != nullptr)
                    index = i;

            engine::edits::insertDevice (list, p, index, nullptr);
            tapRef = p;
            tap = dynamic_cast<LiveTapPlugin*> (p.get());
        }

        active = true;
        reconfigureIfNeeded();

        for (auto& [id, p] : peers)
            if (p->connected)
                startReceiver (*p);

        applyMode();
        updateRealtimeChannels();
        sendStatus();
    }

    /** Stops playing along. The connection stays up for edits while the project's shared. */
    void stop()
    {
        if (! active)
            return;

        finishTakes();
        sender.reset();

        for (auto& [id, p] : peers)
        {
            p->rxSlot->set (nullptr);
            p->incoming.clear();
        }

        // Decoding jobs still running hold `this` and check the tap, which is going
        pool.removeAllJobs (true, 2000);

        if (tapRef != nullptr)
            engine::edits::deleteDevice (*tapRef);

        tap = nullptr;
        tapRef = nullptr;
        active = false;
        updateRealtimeChannels();
        sendStatus();
    }

    //==============================================================================
    // Edits, presence and events

    /** Sends text to everyone connected, in parts if it's long. */
    void sendText (MessageType type, const juce::String& text)
    {
        if (text.isEmpty())
            return;

        for (auto& [id, p] : peers)
            sendText (*p, type, text);
    }

    void sendText (Peer& p, MessageType type, const juce::String& text)
    {
        if (! p.connected || p.dc == nullptr || ! p.dc->isOpen() || text.isEmpty())
            return;

        auto utf8 = text.toStdString();

        try
        {
            if (type != opsMsg)
            {
                p.dc->send (makeMessage (type, utf8.data(), utf8.size()));
                return;
            }

            auto count = (uint32_t) ((utf8.size() + partSize - 1) / partSize);
            PartHeader h { nextPartsId++, 0, count };

            for (uint32_t i = 0; i < count; ++i)
            {
                h.index = i;
                auto offset = (size_t) i * partSize;
                p.dc->send (makeMessage (type, &h, sizeof (h), utf8.data() + offset, juce::jmin (partSize, utf8.size() - offset)));
            }
        }
        catch (...) {}
    }

    void sendStatus()
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("audio", active);
        sendText (statusMsg, juce::JSON::toString (juce::var (o.get()), true));
    }

    int getNumConnected() const
    {
        int n = 0;

        for (auto& [id, p] : peers)
            n += p->connected ? 1 : 0;

        return n;
    }

    //==============================================================================
    double getBpm() const               { return edit.tempoSequence.getTempo (0)->getBpm(); }

    int getBarsPerInterval() const
    {
        auto bars = (int) edit.state.getProperty (barsPerIntervalProp, 4);
        return juce::jlimit (1, 16, bars);
    }

    double getBeatsPerInterval() const
    {
        auto* ts = edit.tempoSequence.getTimeSig (0);
        auto beatsPerBar = ts->numerator.get() * 4.0 / ts->denominator.get();
        return getBarsPerInterval() * beatsPerBar;
    }

    void reconfigureIfNeeded()
    {
        if (tap == nullptr)
            return;

        auto bpm = getBpm(), beats = getBeatsPerInterval();

        auto rate = tap->getSampleRate();

        // (The rate as well: an interval is a different number of samples at another rate)
        if (! juce::approximatelyEqual (bpm, configuredBpm) || ! juce::approximatelyEqual (beats, configuredBeats)
             || ! juce::approximatelyEqual (rate, configuredRate))
        {
            tap->configure (bpm, beats);
            configuredBpm = bpm;
            configuredBeats = beats;
            configuredRate = rate;
        }
    }

    //==============================================================================
    /** How long someone has to be here without a connection before we say we can't reach them.
        A connection usually takes a few seconds; some networks never allow one (they'd need a relay). */
    static juce::int64 cantConnectMs()
    {
        static auto ms = (juce::int64) juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_CANT_CONNECT_MS", "20000").getLargeIntValue();
        return ms;
    }

    void updateCantConnect()
    {
        auto now = juce::Time::currentTimeMillis();
        bool changed = false;

        for (auto& [id, p] : peers)
        {
            if (p->connected)
                p->unconnectedSince = now;

            auto cant = ! p->connected && now - p->unconnectedSince > cantConnectMs();

            if (cant != p->cantConnect)
            {
                p->cantConnect = cant;
                changed = true;
            }
        }

        if (changed)
            notifyPeersChanged();
    }

    //==============================================================================
    // Audio files, straight over the connection. A recording reaches the others in seconds
    // rather than whenever the cloud service gets to it. Each side asks for what its clips are
    // waiting for (Collab::getWaitingMedia); whoever has it sends it, a piece at a time, paced
    // so edits never queue behind much of it. What arrives goes beside the project, not in it
    // (Project::getArrivedFolder), so the sync service only ever sees one version of a file.
    struct OutgoingMedia
    {
        juce::String peerId, path;
        uint32_t id = 0;
        juce::int64 total = 0;
        std::unique_ptr<juce::FileInputStream> in;
    };

    struct IncomingMedia
    {
        juce::String path;
        juce::File temp;
        std::unique_ptr<juce::FileOutputStream> out;
        juce::int64 total = 0, received = 0;
    };

    std::deque<OutgoingMedia> outgoingMedia;
    std::map<std::pair<juce::String, uint32_t>, IncomingMedia> incomingMedia;
    std::map<juce::String, juce::int64> mediaAskedAt;
    std::vector<std::pair<juce::String, juce::String>> heldMedia;  // (peer, path) asked for while still being written
    uint32_t nextMediaId = 1;
    static constexpr size_t mediaPieceSize = 48 * 1024, mediaQueueLimit = 512 * 1024;

    static bool isSafeMediaPath (const juce::String& path)
    {
        return path.startsWith ("Samples/") && ! path.contains ("..") && ! path.containsAnyOf ("\\:") && path.length() < 1000;
    }

    void askForMedia()
    {
        if (getNumConnected() == 0)
            return;

        auto now = juce::Time::currentTimeMillis();
        juce::Array<juce::var> paths;

        for (auto& path : collab.getWaitingMedia())
        {
            bool arriving = false;
            for (auto& [key, in] : incomingMedia)
                arriving = arriving || in.path == path;

            if (! isSafeMediaPath (path) || arriving || now - mediaAskedAt[path] < 20000)
                continue;

            mediaAskedAt[path] = now;
            paths.add (path);
        }

        if (paths.isEmpty())
            return;

        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("paths", paths);
        sendText (mediaWantMsg, juce::JSON::toString (juce::var (o.get()), true));
    }

    void sendWantedMedia (Peer& peer, const juce::var& request)
    {
        auto* paths = request["paths"].getArray();

        if (paths == nullptr)
            return;

        for (auto& p : *paths)
        {
            auto path = p.toString();

            if (! isSafeMediaPath (path))
                continue;

            bool queued = false;
            for (auto& o : outgoingMedia)
                queued = queued || (o.peerId == peer.userId && o.path == path);

            auto file = edit.filePathResolver ? edit.filePathResolver (path) : project.getFolder().getChildFile (path);

            // Only a whole file: not one still being recorded or still arriving here too. One
            // asked for the moment it's made (a recording that's just finished: its clip
            // reaches the others before it's two seconds old) is sent once it's settled, rather
            // than waiting for them to ask again
            if (queued || ! file.existsAsFile() || file.getSize() <= 0)
                continue;

            if (juce::Time::getCurrentTime() - file.getLastModificationTime() < juce::RelativeTime::seconds (2.0))
            {
                const std::pair<juce::String, juce::String> held { peer.userId, path };

                if (std::find (heldMedia.begin(), heldMedia.end(), held) == heldMedia.end())
                    heldMedia.push_back (held);

                continue;
            }

            auto in = std::make_unique<juce::FileInputStream> (file);

            if (! in->openedOk())
                continue;

            OutgoingMedia o;
            o.peerId = peer.userId;
            o.path = path;
            o.id = nextMediaId++;
            o.total = in->getTotalLength();
            o.in = std::move (in);
            outgoingMedia.push_back (std::move (o));
        }
    }

    /** Files asked for while they were still being written, sent now they've settled (those
        still settling are held again). */
    void sendHeldMedia()
    {
        auto held = std::exchange (heldMedia, {});

        for (auto& [peerId, path] : held)
            if (auto it = peers.find (peerId); it != peers.end() && it->second->connected)
            {
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty ("paths", juce::Array<juce::var> { path });
                sendWantedMedia (*it->second, juce::var (o.get()));
            }
    }

    /** Sends the next pieces, while the channel isn't holding much already. */
    void pumpMedia()
    {
        while (! outgoingMedia.empty())
        {
            auto& o = outgoingMedia.front();
            auto it = peers.find (o.peerId);

            if (it == peers.end() || ! it->second->connected || it->second->dc == nullptr || ! it->second->dc->isOpen())
            {
                outgoingMedia.pop_front();
                continue;
            }

            auto& dc = *it->second->dc;
            auto path = o.path.toStdString();
            juce::HeapBlock<char> piece (mediaPieceSize);

            while (dc.bufferedAmount() < mediaQueueLimit)
            {
                auto offset = o.in->getPosition();
                auto got = o.in->read (piece.get(), (int) mediaPieceSize);

                if (got <= 0)
                    break;

                MediaHeader h { o.id, (uint64_t) offset, (uint64_t) o.total, (uint16_t) path.size() };
                rtc::binary msg (1 + sizeof (h) + path.size() + (size_t) got);
                msg[0] = (std::byte) mediaPartMsg;
                std::memcpy (msg.data() + 1, &h, sizeof (h));
                std::memcpy (msg.data() + 1 + sizeof (h), path.data(), path.size());
                std::memcpy (msg.data() + 1 + sizeof (h) + path.size(), piece.get(), (size_t) got);

                try { dc.send (std::move (msg)); } catch (...) { break; }

                if (o.in->isExhausted())
                    break;
            }

            if (o.in->isExhausted())
            {
                std::cout << "MEDIA-SENT " << o.path << " " << o.total << " bytes" << std::endl;
                outgoingMedia.pop_front();
                continue;
            }

            return;   // the channel's full: more next time
        }
    }

    void receiveMediaPiece (Peer& peer, const char* body, size_t size)
    {
        MediaHeader h;

        if (size < sizeof (h))
            return;

        std::memcpy (&h, body, sizeof (h));

        if (size < sizeof (h) + h.pathLength)
            return;

        auto path = juce::String::fromUTF8 (body + sizeof (h), h.pathLength);
        auto* data = body + sizeof (h) + h.pathLength;
        auto dataSize = size - sizeof (h) - h.pathLength;
        auto key = std::make_pair (peer.userId, h.id);
        auto it = incomingMedia.find (key);

        if (it == incomingMedia.end())
        {
            // Only what we asked for, from the start, and only once
            if (h.offset != 0 || ! isSafeMediaPath (path) || ! collab.getWaitingMedia().contains (path))
                return;

            for (auto& [k, in] : incomingMedia)
                if (in.path == path)
                    return;

            IncomingMedia in;
            in.path = path;
            in.total = (juce::int64) h.total;
            in.temp = Project::getArrivedFolder (project.getEditFile()).getChildFile (path + ".part");
            in.temp.getParentDirectory().createDirectory();
            in.temp.deleteFile();
            in.out = std::make_unique<juce::FileOutputStream> (in.temp);

            if (! in.out->openedOk())
                return;

            it = incomingMedia.emplace (key, std::move (in)).first;
        }

        auto& in = it->second;

        if ((juce::int64) h.offset != in.received)
        {
            // A piece missing (the channel is reliable, so it shouldn't): start again
            in.out.reset();
            in.temp.deleteFile();
            mediaAskedAt.erase (in.path);
            incomingMedia.erase (it);
            return;
        }

        in.out->write (data, dataSize);
        in.received += (juce::int64) dataSize;

        if (in.received < in.total)
            return;

        in.out.reset();
        auto dest = in.temp.getSiblingFile (in.temp.getFileNameWithoutExtension());

        if (in.temp.moveFileTo (dest))
            std::cout << "MEDIA-ARRIVED " << in.path << " " << in.total << " bytes from " << peer.name << std::endl;

        mediaAskedAt.erase (in.path);
        incomingMedia.erase (it);
        collab.checkMediaNow();
    }

    void forgetMediaFrom (const juce::String& peerId)
    {
        for (auto it = incomingMedia.begin(); it != incomingMedia.end();)
        {
            if (it->first.first == peerId)
            {
                it->second.out.reset();
                it->second.temp.deleteFile();
                mediaAskedAt.erase (it->second.path);
                it = incomingMedia.erase (it);
            }
            else
            {
                ++it;
            }
        }
    }

    void timerCallback() override
    {
        ++tick;
        collab.setNumConnected (getNumConnected());
        updateCantConnect();
        pumpMedia();

        if (tick % 40 == 0)     // every 2 seconds
        {
            askForMedia();
            sendHeldMedia();
        }

        collectCaptures();
        shareRecording();
        updateRecording();

        if (tick % 20 == 0)     // every second
        {
            applyMode();
            adaptJitterBuffers();
            reconfigureIfNeeded();
            updateSignalling();
            sendPings();
        }

        if (tick % 60 == 0)
            writePresence();
    }

    //==============================================================================
    // Sending our intervals
    void collectCaptures()
    {
        if (tap == nullptr)
            return;

        while (auto* c = tap->getFinishedCapture())
        {
            auto audio = std::make_shared<juce::AudioBuffer<float>> (2, c->numSamples);
            for (int ch = 0; ch < 2; ++ch)
                audio->copyFrom (ch, 0, c->buffer, ch, 0, c->numSamples);

            auto interval = c->interval;
            auto startOffset = c->startOffset;
            auto sr = c->sampleRate;
            tap->releaseCapture (*c);

            // Skip intervals that are pure silence (e.g. nothing playing yet)
            if (audio->getMagnitude (0, audio->getNumSamples()) < 1.0e-5f || ! hasConnectedPeer())
                continue;

            auto aliveToken = alive;
            pool.addJob ([this, aliveToken, audio, interval, startOffset, sr]
            {
                auto encoded = encode (*audio, sr);

                juce::MessageManager::callAsync ([this, aliveToken, encoded, interval, startOffset, sr]
                {
                    if (*aliveToken)
                        sendInterval (encoded, interval, startOffset, (int) sr);
                });
            });
        }
    }

    static juce::MemoryBlock encode (const juce::AudioBuffer<float>& audio, double sampleRate)
    {
        juce::MemoryBlock result;
        juce::OggVorbisAudioFormat ogg;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (result, false);

        // Quality index 4 of Vorbis's options is roughly 128 kb/s for stereo
        auto options = juce::AudioFormatWriterOptions().withSampleRate (sampleRate).withNumChannels (2)
                                                       .withBitsPerSample (16).withQualityOptionIndex (4);

        if (auto writer = ogg.createWriterFor (stream, options))
        {
            writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            writer.reset();   // flushes into result
        }

        return result;
    }

    void sendInterval (const juce::MemoryBlock& data, juce::int64 interval, int startOffset, int sampleRate)
    {
        const auto count = (uint16_t) ((data.getSize() + chunkSize - 1) / chunkSize);

        for (auto& [id, peer] : peers)
        {
            if (! peer->connected || ! peer->theirAudio || peer->dc == nullptr || ! peer->dc->isOpen())
                continue;

            for (uint16_t i = 0; i < count; ++i)
            {
                ChunkHeader h { interval, startOffset, sampleRate, i, count };
                auto offset = (size_t) i * chunkSize;
                auto size = juce::jmin (chunkSize, data.getSize() - offset);

                try { peer->dc->send (makeMessage (chunkMsg, &h, sizeof (h), (const char*) data.getData() + offset, size)); }
                catch (...) {}
            }
        }

        ++intervalsSent;
    }

    bool hasConnectedPeer() const
    {
        for (auto& [id, p] : peers)
            if (p->connected && p->theirAudio)
                return true;

        return false;
    }

    //==============================================================================
    // Receiving
    void handleMessage (Peer& peer, const rtc::binary& msg)
    {
        if (msg.empty())
            return;

        auto type = (MessageType) msg[0];
        auto* body = reinterpret_cast<const char*> (msg.data() + 1);
        auto bodySize = msg.size() - 1;

        if (type == helloMsg)
        {
            auto json = juce::JSON::parse (juce::String::fromUTF8 (body, (int) bodySize));
            peer.name = json["name"].toString();
            peer.colour = juce::Colour::fromString (json["colour"].toString());
            peer.theirBpm = (double) json["bpm"];
            peer.theirMode = json["mode"].toString();

            // (Versions before edits went over the connection were only ever connected while live)
            peer.theirAudio = json.hasProperty ("audio") ? (bool) json["audio"] : true;
            peer.recordsTogether = (bool) json["recordsTogether"];
            updateRealtimeChannels();

            // Catch them up on our changes they haven't had (made before they connected, say)
            if (json.hasProperty ("progress"))
                sendText (peer, opsMsg, collab.getOwnOpsAfter (json["progress"]));

            sendText (peer, presenceMsg, juce::JSON::toString (collab.makePresence(), true));
            notifyPeersChanged();
        }
        else if (type == statusMsg)
        {
            auto json = juce::JSON::parse (juce::String::fromUTF8 (body, (int) bodySize));
            peer.theirAudio = (bool) json["audio"];

            if (! peer.theirAudio)
                peer.incoming.clear();

            updateRealtimeChannels();
            notifyPeersChanged();
        }
        else if (type == opsMsg && bodySize >= sizeof (PartHeader))
        {
            PartHeader h;
            std::memcpy (&h, body, sizeof (h));

            if (h.index == 0 || h.id != peer.partsId)
            {
                peer.partsId = h.id;
                peer.partsText.clear();
            }

            peer.partsText += juce::String::fromUTF8 (body + sizeof (h), (int) (bodySize - sizeof (h)));

            if (h.index + 1 == h.count)
            {
                auto text = std::move (peer.partsText);
                peer.partsText.clear();
                collab.receiveOps (text);
            }
        }
        else if (type == presenceMsg)
        {
            collab.receivePresence (peer.userId, juce::JSON::parse (juce::String::fromUTF8 (body, (int) bodySize)));
        }
        else if (type == mediaWantMsg)
        {
            sendWantedMedia (peer, juce::JSON::parse (juce::String::fromUTF8 (body, (int) bodySize)));
        }
        else if (type == mediaPartMsg)
        {
            receiveMediaPiece (peer, body, bodySize);
        }
        else if (type == eventMsg)
        {
            auto json = juce::JSON::parse (juce::String::fromUTF8 (body, (int) bodySize));
            if (json["kind"] == "record")
                recordWith (peer, json);
            else if (onEvent && json.isObject())
                onEvent (peer.userId, json);
        }
        else if (type == launcherMsg)
        {
            auto json = juce::JSON::parse (juce::String::fromUTF8 (body, (int) bodySize));
            if (onLauncherAction && json.isObject())
                onLauncherAction (peer.name, json);
        }
        else if (type == pingMsg && bodySize >= sizeof (double))
        {
            if (peer.dc && peer.dc->isOpen())
                try { peer.dc->send (makeMessage (pongMsg, body, sizeof (double))); } catch (...) {}
        }
        else if (type == pongMsg && bodySize >= sizeof (double))
        {
            double sent;
            std::memcpy (&sent, body, sizeof (double));
            peer.rttMs = juce::Time::getMillisecondCounterHiRes() - sent;
        }
        else if (type == chunkMsg && bodySize >= sizeof (ChunkHeader))
        {
            ChunkHeader h;
            std::memcpy (&h, body, sizeof (h));
            auto& in = peer.incoming[h.interval];

            if (in.chunks.size() != h.count)
                in.chunks.assign (h.count, {});

            if (h.index < h.count && in.chunks[h.index].isEmpty())
            {
                in.chunks[h.index].append (body + sizeof (h), bodySize - sizeof (h));
                in.startOffset = h.startOffset;
                in.sampleRate = h.sampleRate;

                if (++in.received == h.count)
                {
                    juce::MemoryBlock whole;
                    for (auto& c : in.chunks)
                        whole.append (c.getData(), c.getSize());

                    // (from the header: erasing frees what `in` refers to)
                    peer.incoming.erase (h.interval);
                    decodeAndInstall (peer, std::move (whole), h.interval, h.startOffset, h.sampleRate);
                }
            }

            // Forget partial intervals that are long gone
            for (auto it = peer.incoming.begin(); it != peer.incoming.end();)
                it = (it->first < h.interval - 4) ? peer.incoming.erase (it) : std::next (it);
        }
    }

    void decodeAndInstall (Peer& peer, juce::MemoryBlock data, juce::int64 interval, int startOffset, int theirRate)
    {
        auto aliveToken = alive;
        auto peerIndex = peer.index;
        auto userId = peer.userId;
        auto ourRate = tap != nullptr ? engine::AudioDevices::getSampleRate (edit.engine) : 0.0;

        pool.addJob ([this, aliveToken, encoded = std::move (data), interval, startOffset, theirRate, peerIndex, userId, ourRate]
        {
            juce::OggVorbisAudioFormat ogg;
            std::unique_ptr<juce::AudioFormatReader> reader (ogg.createReaderFor (new juce::MemoryInputStream (encoded, false), true));

            if (reader == nullptr)
                return;

            auto audio = std::make_shared<juce::AudioBuffer<float>> (2, (int) reader->lengthInSamples);
            reader->read (audio.get(), 0, (int) reader->lengthInSamples, 0, true, true);
            auto offset = startOffset;

            // Different sample rates on the two machines: resample to ours
            if (ourRate > 0.0 && theirRate > 0 && ! juce::approximatelyEqual (ourRate, (double) theirRate))
            {
                auto ratio = (double) theirRate / ourRate;
                auto numIn = audio->getNumSamples();
                auto outLength = (int) std::ceil (numIn / ratio);
                auto resampled = std::make_shared<juce::AudioBuffer<float>> (2, outLength);

                // The interpolator reads a little past the last sample it needs: give it the
                // last sample held, not whatever follows the buffer in memory
                const int padding = (int) std::ceil (ratio) + 8;
                audio->setSize (2, numIn + padding, true, true, false);

                for (int ch = 0; ch < 2; ++ch)
                {
                    for (int i = 0; i < padding && numIn > 0; ++i)
                        audio->setSample (ch, numIn + i, audio->getSample (ch, numIn - 1));

                    juce::LagrangeInterpolator interp;
                    interp.process (ratio, audio->getReadPointer (ch), resampled->getWritePointer (ch), outLength);
                }

                audio = resampled;
                offset = (int) std::llround (offset / ratio);
            }

            juce::MessageManager::callAsync ([this, aliveToken, audio, interval, offset, peerIndex, userId]
            {
                if (! *aliveToken || tap == nullptr)
                    return;

                tap->addRemote ({ peerIndex, interval, offset, audio });
                ++intervalsReceived;

                if (auto it = peers.find (userId); it != peers.end())
                    it->second->lastInterval = interval;
            });
        });
    }

    //==============================================================================
    // Connecting: signalling through the shared folder
    void writePresence()
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("name", collab.getIdentity().name);
        o->setProperty ("colour", collab.getIdentity().colour.toString());
        o->setProperty ("time", juce::Time::currentTimeMillis());
        getFolder().getChildFile ("presence-" + myId() + ".json").replaceWithText (juce::JSON::toString (juce::var (o.get())));
    }

    juce::File offerFile (const juce::String& offerer, const juce::String& answerer) const
    {
        return getFolder().getChildFile ("offer-" + offerer + "-" + answerer + ".json");
    }

    juce::File answerFile (const juce::String& offerer, const juce::String& answerer) const
    {
        return getFolder().getChildFile ("answer-" + offerer + "-" + answerer + ".json");
    }

    void updateSignalling()
    {
        // Who else is live right now?
        std::set<juce::String> seen;

        for (auto f : getFolder().findChildFiles (juce::File::findFiles, false, "presence-*.json"))
        {
            auto uid = f.getFileNameWithoutExtension().fromFirstOccurrenceOf ("presence-", false, false);

            if (uid == myId())
                continue;

            auto json = juce::JSON::parse (f.loadFileAsString());
            auto age = juce::Time::currentTimeMillis() - (juce::int64) json["time"];

            if (age > 60000)
                continue;

            seen.insert (uid);
            auto& peer = peers[uid];

            if (peer == nullptr)
            {
                peer = std::make_shared<Peer>();
                peer->userId = uid;
                peer->index = freePeerIndex();
                peer->isOfferer = myId() < uid;   // the lower ID makes the offer
                notifyPeersChanged();
            }

            peer->name = json["name"].toString();
            peer->colour = juce::Colour::fromString (json["colour"].toString());
        }

        // People who left
        for (auto it = peers.begin(); it != peers.end();)
        {
            // Presence comes through the synced folder, which can lag by minutes (and the two
            // computers' clocks can disagree): a connection that's up doesn't depend on it.
            // When they really leave, the connection closes, and then this applies
            if (! seen.count (it->first) && ! it->second->connected)
            {
                closePeer (*it->second);
                it = peers.erase (it);
                notifyPeersChanged();
            }
            else
            {
                ++it;
            }
        }

        for (auto& [uid, peer] : peers)
            peer->isOfferer ? progressOfferer (*peer) : progressAnswerer (*peer);
    }

    void progressOfferer (Peer& peer)
    {
        auto now = juce::Time::currentTimeMillis();

        // (Re)start if never tried, or it's been too long without connecting
        if (peer.pc == nullptr || (! peer.connected && now - peer.attemptStarted > 90000))
        {
            closePeer (peer);
            peer.nonce = juce::Uuid().toDashedString();
            peer.attemptStarted = now;
            peer.answerApplied = false;
            peer.state = "Connecting...";
            createConnection (peer);
            peer.dc = peer.pc->createDataChannel ("elsewhere");
            attachChannel (peer, peer.dc);

            // Real-time audio: unordered and never retransmitted (a late packet is useless)
            rtc::DataChannelInit rtInit;
            rtInit.reliability.unordered = true;
            rtInit.reliability.maxRetransmits = 0;
            peer.rtDc = peer.pc->createDataChannel ("elsewhere-rt", rtInit);
            attachRealtimeChannel (peer, peer.rtDc);
            peer.pc->setLocalDescription();   // offer; written to the folder once ICE gathering completes
            return;
        }

        if (! peer.answerApplied)
        {
            auto f = answerFile (myId(), peer.userId);
            auto json = juce::JSON::parse (f.loadFileAsString());

            if (json["nonce"].toString() == peer.nonce && json["sdp"].toString().isNotEmpty())
            {
                try
                {
                    peer.pc->setRemoteDescription (rtc::Description (json["sdp"].toString().toStdString(), "answer"));
                    peer.answerApplied = true;
                    peer.state = "Connecting (answer received)...";
                }
                catch (...) {}
            }
        }
    }

    void progressAnswerer (Peer& peer)
    {
        auto json = juce::JSON::parse (offerFile (peer.userId, myId()).loadFileAsString());
        auto nonce = json["nonce"].toString();

        if (nonce.isEmpty() || nonce == peer.handledNonce || json["sdp"].toString().isEmpty())
            return;

        // A fresh offer: start a new connection for it
        closePeer (peer);
        peer.handledNonce = nonce;
        peer.nonce = nonce;
        peer.state = "Connecting...";
        createConnection (peer);

        try { peer.pc->setRemoteDescription (rtc::Description (json["sdp"].toString().toStdString(), "offer")); }
        catch (...) { peer.state = "Couldn't read their connection details"; }
    }

    void createConnection (Peer& peer)
    {
        rtc::Configuration config;
        config.iceServers.emplace_back ("stun:stun.l.google.com:19302");
        config.iceServers.emplace_back ("stun:stun1.l.google.com:19302");
        config.maxMessageSize = 256 * 1024;

        // (Self-tests) a network that never allows a direct connection: relays only, and there are none
        if (juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TEST_NO_DIRECT", {}).isNotEmpty())
            config.iceTransportPolicy = rtc::TransportPolicy::Relay;

        auto pc = std::make_shared<rtc::PeerConnection> (config);
        peer.pc = pc;

        auto aliveToken = alive;
        auto uid = peer.userId;
        std::weak_ptr<rtc::PeerConnection> weakPc = pc;

        // Once all our addresses are known, write the offer/answer for the other side to pick up
        pc->onGatheringStateChange ([this, aliveToken, uid, weakPc] (rtc::PeerConnection::GatheringState s)
        {
            if (s != rtc::PeerConnection::GatheringState::Complete)
                return;

            auto pcLocked = weakPc.lock();
            if (pcLocked == nullptr)
                return;

            auto desc = pcLocked->localDescription();
            if (! desc.has_value())
                return;

            auto sdp = juce::String (std::string (*desc));
            auto type = juce::String (desc->typeString());

            juce::MessageManager::callAsync ([this, aliveToken, uid, sdp, type]
            {
                if (! *aliveToken)
                    return;

                auto it = peers.find (uid);
                if (it == peers.end())
                    return;

                auto& p = *it->second;
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty ("nonce", p.nonce);
                o->setProperty ("sdp", sdp);

                auto file = type == "offer" ? offerFile (myId(), uid) : answerFile (uid, myId());
                file.replaceWithText (juce::JSON::toString (juce::var (o.get())));
                p.state = type == "offer" ? "Waiting for " + p.name + " to answer..." : "Answered, connecting...";
                notifyPeersChanged();
            });
        });

        pc->onStateChange ([this, aliveToken, uid] (rtc::PeerConnection::State s)
        {
            juce::MessageManager::callAsync ([this, aliveToken, uid, s]
            {
                if (! *aliveToken)
                    return;

                if (auto it = peers.find (uid); it != peers.end())
                {
                    auto& p = *it->second;

                    if (s == rtc::PeerConnection::State::Failed)
                    {
                        p.connected = false;
                        p.state = "Couldn't connect (retrying)";
                        p.attemptStarted = 0;   // offerer will retry
                        if (! p.isOfferer) p.handledNonce = {};
                    }
                    else if (s == rtc::PeerConnection::State::Disconnected || s == rtc::PeerConnection::State::Closed)
                    {
                        p.connected = false;
                        p.state = "Disconnected";
                    }

                    updateRealtimeChannels();

                    notifyPeersChanged();
                }
            });
        });

        // The answering side receives the channel the offerer created
        pc->onDataChannel ([this, aliveToken, uid] (std::shared_ptr<rtc::DataChannel> dc)
        {
            juce::MessageManager::callAsync ([this, aliveToken, uid, dc]
            {
                if (! *aliveToken)
                    return;

                if (auto it = peers.find (uid); it != peers.end())
                {
                    if (dc->label() == "elsewhere-rt")
                    {
                        it->second->rtDc = dc;
                        attachRealtimeChannel (*it->second, dc);
                        updateRealtimeChannels();
                        return;
                    }

                    it->second->dc = dc;
                    attachChannel (*it->second, dc);

                    if (dc->isOpen())
                        onChannelOpen (uid);
                }
            });
        });
    }

    void attachChannel (Peer& peer, std::shared_ptr<rtc::DataChannel> dc)
    {
        auto aliveToken = alive;
        auto uid = peer.userId;

        dc->onOpen ([this, aliveToken, uid]
        {
            juce::MessageManager::callAsync ([this, aliveToken, uid] { if (*aliveToken) onChannelOpen (uid); });
        });

        dc->onClosed ([this, aliveToken, uid]
        {
            juce::MessageManager::callAsync ([this, aliveToken, uid]
            {
                if (! *aliveToken) return;
                if (auto it = peers.find (uid); it != peers.end())
                {
                    it->second->connected = false;
                    it->second->state = "Disconnected";
                    notifyPeersChanged();
                }
            });
        });

        dc->onMessage ([this, aliveToken, uid] (rtc::message_variant data)
        {
            if (! std::holds_alternative<rtc::binary> (data))
                return;

            auto bytes = std::make_shared<rtc::binary> (std::move (std::get<rtc::binary> (data)));

            juce::MessageManager::callAsync ([this, aliveToken, uid, bytes]
            {
                if (! *aliveToken) return;
                if (auto it = peers.find (uid); it != peers.end())
                    handleMessage (*it->second, *bytes);
            });
        });
    }

    /** Audio packets are decoded right on the network thread, straight into the jitter buffer. */
    void attachRealtimeChannel (Peer& peer, std::shared_ptr<rtc::DataChannel> dc)
    {
        auto slot = peer.rxSlot;
        auto talkSlot = peer.talkSlot;

        dc->onMessage ([slot, talkSlot] (rtc::message_variant data)
        {
            auto* bytes = std::get_if<rtc::binary> (&data);

            if (bytes == nullptr || bytes->size() <= 1)
                return;

            if ((*bytes)[0] == (std::byte) audioPacketMsg)
            {
                if (auto rx = slot->get())
                    rx->handlePacket (bytes->data() + 1, bytes->size() - 1);
            }
            else if ((*bytes)[0] == (std::byte) talkPacketMsg)
            {
                if (auto voice = talkSlot->get())
                    voice->handlePacket (bytes->data() + 1, bytes->size() - 1);
            }
        });

        auto aliveToken = alive;
        dc->onOpen ([this, aliveToken] { juce::MessageManager::callAsync ([this, aliveToken] { if (*aliveToken) updateRealtimeChannels(); }); });
    }

    void onChannelOpen (const juce::String& uid)
    {
        auto it = peers.find (uid);
        if (it == peers.end())
            return;

        auto& p = *it->second;

        if (p.connected)
            return;

        p.connected = true;
        p.state = "Connected";
        startReceiver (p);

        if (talkMic != nullptr)
            p.talkSlot->set (talkMic->createVoice());
        updateRealtimeChannels();

        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("name", collab.getIdentity().name);
        o->setProperty ("colour", collab.getIdentity().colour.toString());
        o->setProperty ("bpm", getBpm());
        o->setProperty ("bars", getBarsPerInterval());
        o->setProperty ("mode", isRealtime() ? "realtime" : "interval");
        o->setProperty ("audio", active);
        o->setProperty ("recordsTogether", true);
        o->setProperty ("progress", collab.getProgress());
        auto text = juce::JSON::toString (juce::var (o.get()), true).toStdString();

        try { p.dc->send (makeMessage (helloMsg, text.data(), text.size())); } catch (...) {}
        notifyPeersChanged();
    }

    void sendPings()
    {
        auto now = juce::Time::getMillisecondCounterHiRes();

        for (auto& [id, p] : peers)
            if (p->connected && p->dc && p->dc->isOpen())
                try { p->dc->send (makeMessage (pingMsg, &now, sizeof (now))); } catch (...) {}
    }

    void closePeer (Peer& peer)
    {
        peer.rxSlot->set (nullptr);
        peer.talkSlot->set (nullptr);
        forgetMediaFrom (peer.userId);
        if (peer.rtDc) { peer.rtDc->resetCallbacks(); try { peer.rtDc->close(); } catch (...) {} }
        peer.rtDc = nullptr;
        if (peer.dc) { peer.dc->resetCallbacks(); try { peer.dc->close(); } catch (...) {} }
        if (peer.pc) { peer.pc->resetCallbacks(); try { peer.pc->close(); } catch (...) {} }
        peer.dc = nullptr;
        peer.pc = nullptr;
        peer.connected = false;
        peer.incoming.clear();
        updateRealtimeChannels();
    }

    /** Peak level of a peer's audio over roughly the last quarter second. The plugin's value
        resets when read, so it's sampled here and shared by everyone who asks (UI, tests). */
    float getLevel (int index)
    {
        if (tap == nullptr || ! juce::isPositiveAndBelow (index, (int) levelCache.size()))
            return 0.0f;

        auto now = juce::Time::getMillisecondCounter();
        auto& c = levelCache[(size_t) index];
        auto fresh = tap->getPeerLevel (index);

        if (fresh > c.level || now - c.time > 250)
        {
            c.level = juce::jmax (fresh, now - c.time > 250 ? 0.0f : c.level);
            c.time = now;
        }

        return c.level;
    }

    struct LevelCache { float level = 0.0f; juce::uint32 time = 0; };
    std::array<LevelCache, 16> levelCache;

    void notifyPeersChanged()
    {
        if (onPeersChanged)
            onPeersChanged();
    }
};

//==============================================================================
Session::Session (Project& p, Collab::Session& c) : impl (std::make_unique<Impl> (p, c))
{
    removeTapPlugins (p.getEdit());
    impl->onPeersChanged = [this] { if (onPeersChanged) onPeersChanged(); };
    impl->onLauncherAction = [this] (const juce::String& from, const juce::var& v) { if (onLauncherAction) onLauncherAction (from, v); };
    impl->onEvent = [this] (const juce::String& from, const juce::var& v) { if (onEvent) onEvent (from, v); };
    impl->onRecordingWith = [this] (const juce::String& from, bool on) { if (onRecordingWith) onRecordingWith (from, on); };
}

Session::~Session() = default;

void Session::start()            { impl->start(); }
bool Session::isActive() const   { return impl->active; }

void Session::stop()
{
    impl->stop();

    if (! impl->collab.isActive())
        impl->stopLink();
}

void Session::setLinked (bool shouldBeLinked)
{
    if (shouldBeLinked)
        impl->startLink();
    else
        impl->stopLink();
}

bool Session::isLinked() const               { return impl->linked; }
int Session::getNumConnected() const         { return impl->getNumConnected(); }

void Session::setTalking (bool b)            { if (impl->talkMic != nullptr) impl->talkMic->setTalking (b); }
bool Session::isTalking() const              { return impl->talkMic != nullptr && impl->talkMic->isTalking(); }
bool Session::hasMicrophone() const          { return impl->talkMic != nullptr && impl->talkMic->hasMicrophone(); }
float Session::getMicLevel() const           { return impl->talkMic != nullptr ? impl->talkMic->getMicLevel() : 0.0f; }
juce::StringArray Session::getTalkingUserIds() const { return impl->getTalkingUserIds(); }

juce::StringArray Session::getUnreachableUserIds() const
{
    juce::StringArray ids;

    for (auto& [id, p] : impl->peers)
        if (p->cantConnect)
            ids.add (id);

    return ids;
}

float Session::getTalkLevel (const juce::String& userId)
{
    if (auto it = impl->peers.find (userId); it != impl->peers.end())
        if (auto v = it->second->talkSlot->get())
            return v->takePeak();

    return 0.0f;
}
void Session::setTalkTestTone (bool b)       { if (impl->talkMic != nullptr) impl->talkMic->setTestTone (b); }

void Session::sendPresence (const juce::var& presence)
{
    impl->sendText (presenceMsg, juce::JSON::toString (presence, true));
}

void Session::sendEvent (const juce::var& event)
{
    impl->sendText (eventMsg, juce::JSON::toString (event, true));
}

int Session::getBarsPerInterval() const  { return impl->getBarsPerInterval(); }

void Session::setBarsPerInterval (int bars)
{
    engine::edits::setProperty (impl->edit, impl->edit.state, barsPerIntervalProp, juce::jlimit (1, 16, bars), false);
    impl->reconfigureIfNeeded();
}

std::vector<PeerStatus> Session::getPeers() const
{
    std::vector<PeerStatus> result;

    for (auto& [id, p] : impl->peers)
    {
        PeerStatus s;
        s.userId = p->userId;
        s.name = p->name;
        s.colour = p->colour;
        s.state = p->cantConnect ? juce::String ("Can't connect directly (still trying). Edits sync through the shared folder, more slowly") : p->state;
        s.connected = p->connected;
        s.cantConnect = p->cantConnect;
        s.roundTripMs = p->rttMs;
        s.lastIntervalReceived = p->lastInterval;
        s.level = impl->getLevel (p->index);
        s.gain = p->gain;
        s.muted = p->muted;
        s.theirBpm = p->theirBpm;
        s.theirMode = p->theirMode;
        s.playingAlong = p->theirAudio;

        if (impl->tap != nullptr && impl->tap->realtime)
        {
            auto& st = impl->tap->streams[(size_t) p->index];
            auto sr = impl->tap->getSampleRate() > 0 ? impl->tap->getSampleRate() : 48000.0;
            s.jitterBufferMs = st.targetSamples.load() * 1000.0 / sr;
            s.underruns = st.underruns.load();
            s.bufferedMs = st.fifo.getNumReady() * 1000.0 / sr;
            s.clockDriftPpm = st.driftPpm.load();

            // One way: half the round trip + their 5 ms frame + our jitter buffer + one audio block each end
            auto blockMs = engine::AudioDevices::getBlockSize (impl->edit.engine) * 1000.0 / sr;
            s.estimatedLatencyMs = p->rttMs * 0.5 + opusFrame * 1000.0 / opusRate + s.jitterBufferMs + 2.0 * blockMs;
        }

        result.push_back (s);
    }

    return result;
}

Stats Session::getStats() const
{
    Stats s;

    if (impl->tap != nullptr)
    {
        s.currentInterval = impl->tap->getCurrentInterval();
        s.intervalProgress = impl->tap->getIntervalProgress();
    }

    s.intervalsSent = impl->intervalsSent;
    s.realtime = impl->isRealtime();

    s.intervalsReceived = impl->intervalsReceived;
    return s;
}

bool Session::isRealtime() const     { return impl->isRealtime(); }

static const juce::Identifier shareLaunchesProp { "elsewhereLiveShareLaunches" };

bool Session::isSharingLaunches() const
{
    return (bool) impl->edit.state.getProperty (shareLaunchesProp, true);
}

void Session::setSharingLaunches (bool share)
{
    engine::edits::setProperty (impl->edit, impl->edit.state, shareLaunchesProp, share, false);
}

void Session::sendLauncherAction (const juce::var& v)
{
    if (isActive() && isSharingLaunches())
        impl->sendLauncherAction (v);
}

void Session::setRealtime (bool shouldBeRealtime)
{
    // Stored in the project, so it syncs and everyone switches together
    engine::edits::setProperty (impl->edit, impl->edit.state, liveModeProp, shouldBeRealtime ? "realtime" : "interval", false);
    impl->applyMode();
}

void Session::setPeerGain (const juce::String& userId, float gain)
{
    if (auto it = impl->peers.find (userId); it != impl->peers.end())
    {
        it->second->gain = gain;

        if (impl->tap != nullptr)
            impl->tap->setPeerGain (it->second->index, it->second->muted ? 0.0f : gain);
    }
}

void Session::setPeerMuted (const juce::String& userId, bool muted)
{
    if (auto it = impl->peers.find (userId); it != impl->peers.end())
    {
        it->second->muted = muted;

        if (impl->tap != nullptr)
            impl->tap->setPeerGain (it->second->index, muted ? 0.0f : it->second->gain);
    }
}

} // namespace Live

} // namespace elsewhere
