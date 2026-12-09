// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "RealtimeAudio.h"
#include "io/adapters/DeviceLayer.h"
#include <opus.h>

namespace elsewhere
{
//==============================================================================
/**
    Talking to the people in a shared project. While Talk is on, the microphone goes out to
    everyone connected as a voice stream (mono, 20 ms Opus packets on the real-time channel), and
    everyone's voice comes in, each through their own jitter buffer, straight to the speakers.

    It runs beside the song rather than in it: its own audio callback on the device, so talking
    never touches a track, a recording or a bounce. Live (Live.cpp) carries the packets.

    Threads: the audio callback reads the mic and plays the voices; a sender thread encodes and
    sends; the network thread decodes each voice (Voice::handlePacket).
*/
class TalkMic : private juce::AudioIODeviceCallback, private juce::Thread
{
public:
    static constexpr int voiceRate = 48000, frameSize = 960;   // 20 ms frames
    static constexpr int maxVoices = 8;

    /** Sends one packet (sequence number + Opus frame) to everyone; called on the sender thread. */
    using Send = std::function<void (const unsigned char* packet, size_t size)>;

    TalkMic (juce::AudioDeviceManager& dm, Send sendPacket)
        : juce::Thread ("Elsewhere talk"), deviceManager (dm), send (std::move (sendPacket))
    {
        for (auto& b : buffers)
            b = std::make_shared<Buffer>();

        int err = 0;
        encoder = opus_encoder_create (voiceRate, 1, OPUS_APPLICATION_VOIP, &err);
        opus_encoder_ctl (encoder, OPUS_SET_BITRATE (32000));
        opus_encoder_ctl (encoder, OPUS_SET_SIGNAL (OPUS_SIGNAL_VOICE));

        DeviceLayer::addAudioCallback (deviceManager, this);
        startThread();
    }

    ~TalkMic() override
    {
        DeviceLayer::removeAudioCallback (deviceManager, this);
        stopThread (1000);
        opus_encoder_destroy (encoder);
    }

    //==============================================================================
    void setTalking (bool shouldTalk)       { talking = shouldTalk; }
    bool isTalking() const                  { return talking; }

    /** The microphone's level while talking (0..1), for a meter. */
    float getMicLevel() const               { return micLevel; }

    /** False if the audio device has no input turned on (nothing to talk with). */
    bool hasMicrophone() const
    {
        if (testTone)
            return true;

        if (auto* d = deviceManager.getCurrentAudioDevice())
            return d->getActiveInputChannels().countNumberOfSetBits() > 0;

        return false;
    }

    /** (Self-tests) talk with a tone instead of the microphone, so it runs without an audio device. */
    void setTestTone (bool b)               { testTone = b; }

private:
    /** Where one voice waits to be played: kept alive by the voice and by this, whichever goes last. */
    struct Buffer
    {
        Realtime::JitterBuffer stream;
        std::atomic<bool> inUse { false };
    };

    /** Frees a voice's buffer for someone else once the voice has finished with it (a base listed
        before the Receiver, so it's released after the Receiver has switched the buffer off). */
    struct BufferHold
    {
        std::shared_ptr<Buffer> buffer;
        ~BufferHold()   { buffer->inUse = false; }
    };

public:
    //==============================================================================
    /** One person's voice: decoded on the network thread into its jitter buffer. */
    class Voice : private BufferHold, private Realtime::Receiver
    {
    public:
        ~Voice() override
        {
            opus_decoder_destroy (decoder);
        }

        void handlePacket (const std::byte* data, size_t size)
        {
            if (size < 4)
                return;

            uint32_t seq;
            std::memcpy (&seq, data, 4);

            if (haveSeq)
            {
                auto gap = (int32_t) (seq - expected);

                if (gap < 0 && gap > -500)
                    return;             // late or repeated: too late to use

                if (gap > 0 && gap < 5)
                    for (int i = 0; i < gap; ++i)
                        decode (nullptr, 0);   // a few lost: let Opus fill in
            }

            haveSeq = true;
            expected = seq + 1;
            decode (reinterpret_cast<const unsigned char*> (data + 4), (int) size - 4);
            lastPacketMs = juce::Time::getMillisecondCounter();
        }

        /** True while their voice is arriving. */
        bool isTalking() const  { return juce::Time::getMillisecondCounter() - lastPacketMs.load() < 300; }

        /** The loudest their voice has been since this was last asked (0..1). */
        float takePeak()        { return peak.exchange (0.0f); }

    private:
        friend class TalkMic;

        Voice (std::shared_ptr<Buffer> b, double outRate)
            : BufferHold { b }, Realtime::Receiver (b->stream, voiceRate, outRate)
        {
            int err = 0;
            decoder = opus_decoder_create (voiceRate, 1, &err);
            buffer->stream.targetSamples = (int) (outRate * 0.06);   // 60 ms: voice can wait a little, gaps sound worse
        }

        void decode (const unsigned char* packet, int size)
        {
            float pcm[frameSize];
            auto n = opus_decode_float (decoder, packet, size, pcm, frameSize, 0);

            if (n <= 0)
                return;

            float p = 0.0f;
            for (int i = 0; i < n; ++i)
                p = juce::jmax (p, std::abs (pcm[i]));

            if (p > peak.load())
                peak = p;

            add (pcm, pcm, n, (double) frameSize / voiceRate);
        }

        OpusDecoder* decoder = nullptr;
        uint32_t expected = 0;
        bool haveSeq = false;
        std::atomic<juce::uint32> lastPacketMs { 0 };
        std::atomic<float> peak { 0.0f };
    };

    /** A voice for someone who's just connected (message thread). Null if all the slots are taken. */
    std::shared_ptr<Voice> createVoice()
    {
        auto rate = deviceRate.load();

        for (auto& b : buffers)
        {
            bool expected = false;

            if (b->inUse.compare_exchange_strong (expected, true))
                return std::shared_ptr<Voice> (new Voice (b, rate > 0 ? rate : (double) voiceRate));
        }

        return nullptr;
    }

private:
    juce::AudioDeviceManager& deviceManager;
    Send send;
    std::array<std::shared_ptr<Buffer>, maxVoices> buffers;
    OpusEncoder* encoder = nullptr;
    std::atomic<bool> talking { false }, testTone { false };
    std::atomic<float> micLevel { 0.0f };
    std::atomic<double> deviceRate { 0.0 };

    // The microphone, at the device's rate, on its way from the audio thread to the sender
    juce::AbstractFifo micFifo { 1 << 15 };
    std::vector<float> micSamples = std::vector<float> (1 << 15);
    juce::HeapBlock<float> scratch;
    int scratchSize = 0;

    //==============================================================================
    void audioDeviceAboutToStart (juce::AudioIODevice* d) override
    {
        deviceRate = d->getCurrentSampleRate();
        scratchSize = d->getCurrentBufferSizeSamples() * 2 + 64;
        scratch.allocate ((size_t) scratchSize, true);
    }

    void audioDeviceStopped() override      {}

    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                           int n, const juce::AudioIODeviceCallbackContext&) override
    {
        for (int ch = 0; ch < numOut; ++ch)
            if (out[ch] != nullptr)
                juce::FloatVectorOperations::clear (out[ch], n);

        // The mic: the first input that's on
        const float* mic = nullptr;
        for (int ch = 0; ch < numIn && mic == nullptr; ++ch)
            mic = in[ch];

        if (talking && ! testTone && mic != nullptr)
        {
            micLevel = juce::FloatVectorOperations::findMaximum (mic, n) * 0.5f
                        - juce::FloatVectorOperations::findMinimum (mic, n) * 0.5f;

            int s1, n1, s2, n2;
            micFifo.prepareToWrite (n, s1, n1, s2, n2);
            std::copy (mic, mic + n1, micSamples.data() + s1);
            if (n2 > 0) std::copy (mic + n1, mic + n1 + n2, micSamples.data() + s2);
            micFifo.finishedWrite (n1 + n2);
        }
        else if (! talking)
        {
            micLevel = 0.0f;
        }

        // Everyone's voices
        if (numOut == 0 || out[0] == nullptr || n > scratchSize)
            return;

        float* left = out[0];
        float* right = numOut > 1 && out[1] != nullptr ? out[1] : scratch.get();

        for (auto& b : buffers)
            b->stream.mixInto (left, right, n, 1.0f);

        if (right == scratch.get())
            juce::FloatVectorOperations::clear (scratch.get(), n);
    }

    //==============================================================================
    void run() override
    {
        Realtime::Resampler resampler;
        double resamplerRate = 0.0;
        float frame[frameSize];
        int frameFill = 0;
        uint32_t seq = 0;
        double phase = 0.0, nextToneMs = 0.0;
        std::vector<float> chunk (4096);

        auto addSamples = [&] (const float* s, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                frame[frameFill] = s[i];

                if (++frameFill == frameSize)
                {
                    sendFrame (frame, seq++);
                    frameFill = 0;
                }
            }
        };

        while (! threadShouldExit())
        {
            if (! talking)
            {
                micFifo.reset();
                frameFill = 0;
                nextToneMs = 0.0;
                wait (10);
                continue;
            }

            if (testTone)
            {
                // A soft 440 Hz tone, a frame every 20 ms
                auto now = juce::Time::getMillisecondCounterHiRes();

                if (now < nextToneMs)
                {
                    wait (2);
                    continue;
                }

                nextToneMs = (nextToneMs == 0.0 ? now : nextToneMs) + 1000.0 * frameSize / voiceRate;
                float tone[frameSize];

                for (auto& s : tone)
                {
                    s = 0.3f * (float) std::sin (phase);
                    phase += juce::MathConstants<double>::twoPi * 440.0 / voiceRate;
                }

                micLevel = 0.3f;
                addSamples (tone, frameSize);
                continue;
            }

            auto rate = deviceRate.load();
            auto ready = juce::jmin (micFifo.getNumReady(), (int) chunk.size());

            if (ready == 0 || rate <= 0.0)
            {
                wait (2);
                continue;
            }

            int s1, n1, s2, n2;
            micFifo.prepareToRead (ready, s1, n1, s2, n2);
            std::copy (micSamples.data() + s1, micSamples.data() + s1 + n1, chunk.data());
            if (n2 > 0) std::copy (micSamples.data() + s2, micSamples.data() + s2 + n2, chunk.data() + n1);
            micFifo.finishedRead (n1 + n2);

            if (juce::approximatelyEqual (rate, (double) voiceRate))
            {
                addSamples (chunk.data(), ready);
                continue;
            }

            if (! juce::approximatelyEqual (rate, resamplerRate))
            {
                resampler = {};
                resampler.setRates (rate, voiceRate);
                resamplerRate = rate;
            }

            resampler.addInput (chunk.data(), chunk.data(), ready);
            float l[256], r[256];

            while (auto got = resampler.produce (l, r, 256))
                addSamples (l, got);
        }
    }

    void sendFrame (const float* samples, uint32_t seq)
    {
        unsigned char packet[1500];
        std::memcpy (packet, &seq, 4);
        auto bytes = opus_encode_float (encoder, samples, frameSize, packet + 4, (opus_int32) sizeof (packet) - 4);

        if (bytes > 0 && send)
            send (packet, (size_t) bytes + 4);
    }

    JUCE_DECLARE_NON_COPYABLE (TalkMic)
};

} // namespace elsewhere
