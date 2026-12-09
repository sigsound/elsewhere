// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AudioIo.h"
#include "Backends.h"
#include "PretendAudio.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace elsewhere::io
{
std::vector<std::unique_ptr<AudioBackend>> AudioBackend::createAll()
{
    std::vector<std::unique_ptr<AudioBackend>> all;

   #if defined (__APPLE__)
    all.push_back (createCoreAudioBackend());
   #elif defined (_WIN32)
    all.push_back (createWasapiBackend());
   #endif

    if (PretendAudio::isEnabled())
        all.push_back (createPretendBackend());

    return all;
}

std::vector<int> standardBufferSizes (int minSize, int maxSize)
{
    static constexpr int common[] = { 16, 32, 48, 64, 96, 128, 160, 192, 256, 384, 448, 480, 512, 768, 1024, 1536, 2048, 3072, 4096 };
    std::vector<int> sizes;

    for (auto s : common)
        if (s >= minSize && s <= maxSize)
            sizes.push_back (s);

    if (sizes.empty() && maxSize > 0)
        sizes.push_back (std::max (minSize, 1));

    return sizes;
}

std::vector<double> standardSampleRates (const std::vector<std::pair<double, double>>& ranges)
{
    static constexpr double common[] = { 22050, 24000, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000 };
    std::vector<double> rates;

    for (auto r : common)
        for (auto& [lo, hi] : ranges)
            if (r >= lo - 0.5 && r <= hi + 0.5)
            {
                rates.push_back (r);
                break;
            }

    // A device that only runs at an unusual rate still gets listed
    for (auto& [lo, hi] : ranges)
        if (std::abs (hi - lo) < 0.5 && std::find_if (rates.begin(), rates.end(), [only = lo] (double r) { return std::abs (r - only) < 0.5; }) == rates.end())
            rates.push_back (lo);

    std::sort (rates.begin(), rates.end());
    return rates;
}

//==============================================================================
namespace
{
    /** Single-producer, single-consumer FIFO of non-interleaved frames. */
    class FrameFifo
    {
    public:
        void prepare (int channels, int capacityFrames)
        {
            numChannels = channels;
            capacity = std::max (capacityFrames, 1);
            data.assign ((size_t) (numChannels * capacity), 0.0f);
            readPos.store (0);
            writePos.store (0);
        }

        int available() const noexcept
        {
            return (int) (writePos.load (std::memory_order_acquire) - readPos.load (std::memory_order_acquire));
        }

        void write (const float* const* channels, int numFrames) noexcept
        {
            auto w = writePos.load (std::memory_order_relaxed);
            const auto r = readPos.load (std::memory_order_acquire);
            numFrames = std::min (numFrames, capacity - (int) (w - r));   // full: drop the newest

            for (int ch = 0; ch < numChannels; ++ch)
                for (int i = 0; i < numFrames; ++i)
                    data[(size_t) ch * (size_t) capacity + (size_t) ((w + (std::uint64_t) i) % (std::uint64_t) capacity)] = channels[ch][i];

            writePos.store (w + (std::uint64_t) numFrames, std::memory_order_release);
        }

        /** Reads numFrames, padding with silence if fewer are there. Returns how many were real. */
        int read (float* const* channels, int numFrames) noexcept
        {
            const auto r = readPos.load (std::memory_order_relaxed);
            const auto n = std::min (numFrames, available());

            for (int ch = 0; ch < numChannels; ++ch)
            {
                for (int i = 0; i < n; ++i)
                    channels[ch][i] = data[(size_t) ch * (size_t) capacity + (size_t) ((r + (std::uint64_t) i) % (std::uint64_t) capacity)];

                std::fill (channels[ch] + n, channels[ch] + numFrames, 0.0f);
            }

            readPos.store (r + (std::uint64_t) n, std::memory_order_release);
            return n;
        }

        void skip (int numFrames) noexcept
        {
            readPos.fetch_add ((std::uint64_t) std::min (numFrames, available()), std::memory_order_acq_rel);
        }

    private:
        int numChannels = 0, capacity = 1;
        std::vector<float> data;
        std::atomic<std::uint64_t> readPos { 0 }, writePos { 0 };
    };

    class DuplexStream final : public AudioStream
    {
    public:
        DuplexStream (std::unique_ptr<AudioStream> in, std::unique_ptr<AudioStream> out)
            : input (std::move (in)), output (std::move (out))
        {
            combined = output->info();
            combined.inputChannels = input->info().inputChannels;
            // The FIFO holds back one of the output's buffers so the two clocks can wander a little
            combined.inputLatency = input->info().inputLatency + combined.bufferSize;

            const int maxBlock = std::max (input->info().bufferSize, output->info().bufferSize);
            fifo.prepare (combined.numInputs(), std::max (8 * maxBlock, 8192));
            inputScratch.assign ((size_t) combined.numInputs(), std::vector<float> ((size_t) std::max (maxBlock * 2, 16384)));
            inputPtrs.resize (inputScratch.size());
            for (size_t i = 0; i < inputScratch.size(); ++i)
                inputPtrs[i] = inputScratch[i].data();

            auto changed = [this] { if (onDeviceChanged) onDeviceChanged(); };
            input->onDeviceChanged = changed;
            output->onDeviceChanged = changed;
        }

        ~DuplexStream() override    { stop(); }

        bool start (AudioCallback* cb) override
        {
            stop();
            user = cb;
            fifo.prepare (combined.numInputs(), std::max (8 * std::max (input->info().bufferSize, output->info().bufferSize), 8192));
            primed = false;

            if (user != nullptr)
                user->audioStarting (combined);

            if (! input->start (&inputSide))
            {
                error = input->lastError();
                return false;
            }

            if (! output->start (&outputSide))
            {
                input->stop();
                error = output->lastError();
                return false;
            }

            running = true;
            return true;
        }

        void stop() override
        {
            if (! running)
                return;

            output->stop();
            input->stop();
            running = false;

            if (user != nullptr)
                user->audioStopped();
        }

        bool isRunning() const override                 { return running; }
        const AudioStreamInfo& info() const override    { return combined; }
        const std::string& lastError() const override   { return error; }
        int xruns() const override                      { return input->xruns() + output->xruns() + fifoXruns.load(); }
        void* osWorkgroup() const override              { return output->osWorkgroup(); }

    private:
        struct InputSide : AudioCallback
        {
            DuplexStream& owner;
            explicit InputSide (DuplexStream& o) : owner (o) {}
            void audioStarting (const AudioStreamInfo&) override {}
            void audioStopped() override {}
            void audioProcess (const float* const* ins, int, float* const*, int, int numFrames, const AudioTime&) override
            {
                owner.fifo.write (ins, numFrames);
            }
        };

        struct OutputSide : AudioCallback
        {
            DuplexStream& owner;
            explicit OutputSide (DuplexStream& o) : owner (o) {}
            void audioStarting (const AudioStreamInfo&) override {}
            void audioStopped() override {}
            void audioProcess (const float* const*, int, float* const* outs, int numOuts, int numFrames, const AudioTime& t) override
            {
                owner.process (outs, numOuts, numFrames, t);
            }
        };

        void process (float* const* outs, int numOuts, int numFrames, const AudioTime& t)
        {
            // Keep about two buffers in hand (or one of each side's, if the input's are bigger)
            const int target = std::max (numFrames * 2, input->info().bufferSize + numFrames);
            const int have = fifo.available();

            if (! primed)
            {
                if (have >= target)
                    primed = true;
            }
            else if (have > target + std::max (numFrames, input->info().bufferSize) * 3)
            {
                fifo.skip (have - target);          // the input ran ahead: catch up
                fifoXruns.fetch_add (1);
            }

            const int frames = std::min (numFrames, inputScratch.empty() ? numFrames : (int) inputScratch[0].size());

            if (primed)
            {
                if (fifo.read (inputPtrs.data(), frames) < frames)
                {
                    fifoXruns.fetch_add (1);        // the input fell behind: start over
                    primed = false;
                }
            }
            else
            {
                for (auto& s : inputScratch)
                    std::fill (s.begin(), s.begin() + frames, 0.0f);
            }

            AudioTime time = t;
            time.inputHostTime = 0;

            if (user != nullptr)
                user->audioProcess (inputPtrs.data(), (int) inputPtrs.size(), outs, numOuts, numFrames, time);
            else
                for (int ch = 0; ch < numOuts; ++ch)
                    std::memset (outs[ch], 0, sizeof (float) * (size_t) numFrames);
        }

        std::unique_ptr<AudioStream> input, output;
        AudioStreamInfo combined;
        AudioCallback* user = nullptr;
        InputSide inputSide { *this };
        OutputSide outputSide { *this };
        FrameFifo fifo;
        std::vector<std::vector<float>> inputScratch;
        std::vector<float*> inputPtrs;
        bool running = false, primed = false;
        std::atomic<int> fifoXruns { 0 };
        std::string error;
    };
}

std::unique_ptr<AudioStream> makeDuplexStream (std::unique_ptr<AudioStream> input, std::unique_ptr<AudioStream> output)
{
    if (input == nullptr) return output;
    if (output == nullptr) return input;
    return std::make_unique<DuplexStream> (std::move (input), std::move (output));
}

} // namespace elsewhere::io
