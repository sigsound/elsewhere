// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PretendAudio.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace elsewhere::io
{
namespace
{
    struct State
    {
        std::mutex lock;
        bool enabled = false;
        PretendAudio::Settings settings;
        std::function<void (int, float*, int, std::uint64_t)> input;

        // What's kept from the outputs: written on the device's thread, read on the main one
        std::mutex keptLock;
        std::vector<std::vector<float>> kept;
        size_t keepLimit = 0;

        std::atomic<std::uint64_t> blocks { 0 };
    };

    State& state()
    {
        static State s;
        return s;
    }

    std::string deviceId()     { return "pretend"; }

    //==============================================================================
    class PretendStream final : public AudioStream
    {
    public:
        PretendStream (const PretendAudio::Settings& s, const AudioStreamConfig& config)
            : settings (s)
        {
            streamInfo.sampleRate = settings.sampleRate;
            streamInfo.bufferSize = config.bufferSize > 0 ? config.bufferSize : settings.bufferSize;
            streamInfo.inputLatency = settings.inputLatency;
            streamInfo.outputLatency = settings.outputLatency;

            auto pick = [] (const std::vector<bool>& wanted, int count, std::vector<int>& into)
            {
                for (int i = 0; i < count; ++i)
                    if (wanted.empty() || (i < (int) wanted.size() && wanted[(size_t) i]))
                        into.push_back (i);
            };

            if (! config.inputDeviceId.empty())
                pick (config.inputChannels, settings.inputs, streamInfo.inputChannels);

            if (! config.outputDeviceId.empty())
                pick (config.outputChannels, settings.outputs, streamInfo.outputChannels);
        }

        ~PretendStream() override   { stop(); }

        bool start (AudioCallback* cb) override
        {
            stop();

            if (cb == nullptr)
                return false;

            callback = cb;
            callback->audioStarting (streamInfo);
            state().blocks = 0;
            running = true;
            thread = std::thread ([this] { run(); });
            return true;
        }

        void stop() override
        {
            if (! running.exchange (false))
                return;

            if (thread.joinable())
                thread.join();

            if (callback != nullptr)
                callback->audioStopped();

            callback = nullptr;
        }

        bool isRunning() const override                 { return running; }
        const AudioStreamInfo& info() const override    { return streamInfo; }
        const std::string& lastError() const override   { return error; }
        int xruns() const override                      { return 0; }

    private:
        void run()
        {
            const int n = streamInfo.bufferSize;
            const int ins = streamInfo.numInputs(), outs = streamInfo.numOutputs();
            std::vector<std::vector<float>> inputs ((size_t) ins, std::vector<float> ((size_t) n)),
                                            outputs ((size_t) outs, std::vector<float> ((size_t) n));
            std::vector<const float*> inPointers;
            std::vector<float*> outPointers;

            for (auto& b : inputs)  inPointers.push_back (b.data());
            for (auto& b : outputs) outPointers.push_back (b.data());

            const auto period = std::chrono::duration<double> (n / streamInfo.sampleRate / std::max (0.01, settings.speed));
            const auto began = std::chrono::steady_clock::now();
            std::uint64_t position = 0;

            for (std::uint64_t block = 0; running; ++block)
            {
                std::this_thread::sleep_until (began + std::chrono::duration_cast<std::chrono::steady_clock::duration> (period * (double) block));

                {
                    std::function<void (int, float*, int, std::uint64_t)> input;

                    {
                        const std::lock_guard<std::mutex> l (state().lock);
                        input = state().input;
                    }

                    for (int c = 0; c < ins; ++c)
                    {
                        std::fill (inputs[(size_t) c].begin(), inputs[(size_t) c].end(), 0.0f);

                        if (input)
                            input (streamInfo.inputChannels[(size_t) c], inputs[(size_t) c].data(), n, position);
                    }
                }

                AudioTime time;
                time.samplePosition = position;
                callback->audioProcess (inPointers.data(), ins, outPointers.data(), outs, n, time);
                keep (outputs, n);
                position += (std::uint64_t) n;
                ++state().blocks;
            }
        }

        static void keep (const std::vector<std::vector<float>>& outputs, int n)
        {
            auto& s = state();
            const std::lock_guard<std::mutex> l (s.keptLock);

            if (s.keepLimit == 0)
                return;

            if (s.kept.size() < outputs.size())
                s.kept.resize (outputs.size());

            for (size_t c = 0; c < outputs.size(); ++c)
            {
                auto& into = s.kept[c];
                const size_t room = s.keepLimit > into.size() ? s.keepLimit - into.size() : 0;
                into.insert (into.end(), outputs[c].begin(), outputs[c].begin() + (long) std::min (room, (size_t) n));
            }
        }

        PretendAudio::Settings settings;
        AudioStreamInfo streamInfo;
        AudioCallback* callback = nullptr;
        std::atomic<bool> running { false };
        std::thread thread;
        std::string error;
    };

    //==============================================================================
    class PretendBackend final : public AudioBackend
    {
    public:
        std::string name() const override   { return "Pretend"; }

        std::vector<AudioDeviceInfo> devices() override
        {
            const auto s = PretendAudio::settings();
            AudioDeviceInfo d;
            d.id = deviceId();
            d.name = s.name;

            for (int i = 0; i < s.inputs; ++i)  d.inputChannelNames.push_back ("In " + std::to_string (i + 1));
            for (int i = 0; i < s.outputs; ++i) d.outputChannelNames.push_back ("Out " + std::to_string (i + 1));

            d.sampleRates = { s.sampleRate };
            d.bufferSizes = standardBufferSizes (32, 4096);

            // (and the size it's set to, if that isn't one of them, so it can be chosen)
            if (std::find (d.bufferSizes.begin(), d.bufferSizes.end(), s.bufferSize) == d.bufferSizes.end() && s.bufferSize > 0)
                d.bufferSizes.insert (std::upper_bound (d.bufferSizes.begin(), d.bufferSizes.end(), s.bufferSize), s.bufferSize);
            d.currentSampleRate = s.sampleRate;
            d.currentBufferSize = s.bufferSize;
            d.isDefaultInput = d.isDefaultOutput = true;
            return { d };
        }

        std::unique_ptr<AudioStream> open (const AudioStreamConfig& config, std::string& error) override
        {
            const bool in = config.inputDeviceId.empty() || config.inputDeviceId == deviceId();
            const bool out = config.outputDeviceId.empty() || config.outputDeviceId == deviceId();

            if (! in || ! out)
            {
                error = "No such pretend device";
                return {};
            }

            if (config.sampleRate > 0 && config.sampleRate != PretendAudio::settings().sampleRate)
            {
                error = "The pretend device runs at one rate";
                return {};
            }

            return std::make_unique<PretendStream> (PretendAudio::settings(), config);
        }
    };
}

//==============================================================================
void PretendAudio::enable (const Settings& s)
{
    const std::lock_guard<std::mutex> l (state().lock);
    state().enabled = true;
    state().settings = s;
}

void PretendAudio::disable()
{
    const std::lock_guard<std::mutex> l (state().lock);
    state().enabled = false;
}

bool PretendAudio::isEnabled()
{
    const std::lock_guard<std::mutex> l (state().lock);
    return state().enabled;
}

PretendAudio::Settings PretendAudio::settings()
{
    const std::lock_guard<std::mutex> l (state().lock);
    return state().settings;
}

void PretendAudio::setInput (std::function<void (int, float*, int, std::uint64_t)> fn)
{
    const std::lock_guard<std::mutex> l (state().lock);
    state().input = std::move (fn);
}

void PretendAudio::keep (double seconds)
{
    const auto rate = settings().sampleRate;
    const std::lock_guard<std::mutex> l (state().keptLock);
    state().kept.clear();
    state().keepLimit = (size_t) std::max (0.0, seconds * rate);
}

std::vector<std::vector<float>> PretendAudio::kept()
{
    const std::lock_guard<std::mutex> l (state().keptLock);
    return state().kept;
}

std::uint64_t PretendAudio::blocksPlayed()
{
    return state().blocks.load();
}

std::unique_ptr<AudioBackend> createPretendBackend()
{
    return std::make_unique<PretendBackend>();
}

} // namespace elsewhere::io
