// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "DeviceLayer.h"
#include "../AudioIo.h"
#include "../HostTime.h"
#include "../MidiIo.h"

#ifndef ELSEWHERE_OWN_DEVICES
 #define ELSEWHERE_OWN_DEVICES 1
#endif

namespace elsewhere::DeviceLayer
{
#if JUCE_MAC
juce::AudioWorkgroup workgroupFor (void* osWorkgroup);   // Workgroup.mm
#endif

bool isOwn()
{
   #if ELSEWHERE_OWN_DEVICES
    static const bool own = ! juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--juce-devices")
                         && juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_JUCE_DEVICES", {}).isEmpty();
    return own;
   #else
    return false;
   #endif
}

juce::String describe()     { return isOwn() ? "Elsewhere" : "JUCE"; }

double toJuceSeconds (std::uint64_t hostTimeNs)
{
    const auto nowJuce = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const auto now = io::HostTime::now();
    const auto age = hostTimeNs != 0 && hostTimeNs < now ? (double) (now - hostTimeNs) * 1.0e-9 : 0.0;
    return nowJuce - age;
}

namespace
{
    juce::String toJuce (const std::string& s)  { return juce::String::fromUTF8 (s.c_str()); }

    /** Runs `fn` on the message thread, if `alive` still says so by then. */
    void onMessageThread (std::weak_ptr<bool> alive, std::function<void()> fn)
    {
        juce::MessageManager::callAsync ([alive = std::move (alive), fn = std::move (fn)]
        {
            if (! alive.expired())
                fn();
        });
    }

    //==============================================================================
    class OwnAudioIODevice final : public juce::AudioIODevice,
                                   private io::AudioCallback
    {
    public:
        OwnAudioIODevice (std::shared_ptr<io::AudioBackend> b, const juce::String& deviceName, const juce::String& typeName,
                          std::optional<io::AudioDeviceInfo> inputInfo, std::optional<io::AudioDeviceInfo> outputInfo)
            : juce::AudioIODevice (deviceName, typeName), backend (std::move (b)), input (std::move (inputInfo)), output (std::move (outputInfo))
        {
        }

        ~OwnAudioIODevice() override
        {
            close();
        }

        juce::StringArray getOutputChannelNames() override  { return names (output, false); }
        juce::StringArray getInputChannelNames() override   { return names (input, true); }

        juce::Array<double> getAvailableSampleRates() override
        {
            juce::Array<double> rates;
            const auto& primary = output ? output : input;

            if (primary)
                for (auto r : primary->sampleRates)
                    if (! (output && input) || std::find (input->sampleRates.begin(), input->sampleRates.end(), r) != input->sampleRates.end())
                        rates.add (r);

            if (rates.isEmpty() && primary)
                for (auto r : primary->sampleRates)
                    rates.add (r);

            return rates;
        }

        juce::Array<int> getAvailableBufferSizes() override
        {
            juce::Array<int> sizes;
            const auto& primary = output ? output : input;

            if (primary)
                for (auto s : primary->bufferSizes)
                    sizes.add (s);

            return sizes;
        }

        int getDefaultBufferSize() override
        {
            int best = 0;
            auto sizes = getAvailableBufferSizes();

            for (int i = 0; best < 512 && i < sizes.size(); ++i)
                best = sizes.getUnchecked (i);

            return best > 0 ? best : 512;
        }

        juce::String open (const juce::BigInteger& inputChannels, const juce::BigInteger& outputChannels,
                           double sampleRate, int bufferSizeSamples) override
        {
            close();
            lastIns = inputChannels;
            lastOuts = outputChannels;
            lastBufferSize = bufferSizeSamples;
            error = {};

            io::AudioStreamConfig config;
            config.sampleRate = sampleRate;
            config.bufferSize = bufferSizeSamples;

            // A device with nothing asked of it in one direction isn't opened that way
            if (input && inputChannels.countNumberOfSetBits() > 0)
            {
                config.inputDeviceId = input->id;
                for (int i = 0; i < input->numInputs(); ++i)
                    config.inputChannels.push_back (inputChannels[i]);
            }

            if (output && outputChannels.countNumberOfSetBits() > 0)
            {
                config.outputDeviceId = output->id;
                for (int i = 0; i < output->numOutputs(); ++i)
                    config.outputChannels.push_back (outputChannels[i]);
            }

            if (config.inputDeviceId.empty() && config.outputDeviceId.empty())
            {
                // Nothing to play or record: still open the output, so the engine has a clock
                if (output)
                    config.outputDeviceId = output->id;
                else if (input)
                    config.inputDeviceId = input->id;
            }

            std::string why;
            stream = backend->open (config, why);

            if (stream == nullptr)
            {
                error = toJuce (why.empty() ? std::string ("The device couldn't open") : why);
                return error;
            }

            alive = std::make_shared<bool> (true);
            stream->onDeviceChanged = [weak = std::weak_ptr<bool> (alive), this]
            {
                onMessageThread (weak, [this] { restart(); });
            };

            return {};
        }

        void close() override
        {
            stop();
            alive.reset();
            stream.reset();
        }

        bool isOpen() override      { return stream != nullptr; }

        void start (juce::AudioIODeviceCallback* cb) override
        {
            if (stream == nullptr || cb == nullptr)
                return;

            if (callback == cb && stream->isRunning())
                return;

            stop();
            callback = cb;

            if (! stream->start (this))
            {
                error = toJuce (stream->lastError());
                callback = nullptr;
            }
        }

        void stop() override
        {
            if (stream != nullptr)
                stream->stop();      // calls audioStopped, which tells the callback

            callback = nullptr;
        }

        bool isPlaying() override               { return stream != nullptr && stream->isRunning(); }
        juce::String getLastError() override    { return error; }

        int getCurrentBufferSizeSamples() override  { return stream != nullptr ? stream->info().bufferSize : 0; }
        double getCurrentSampleRate() override      { return stream != nullptr ? stream->info().sampleRate : 0; }
        int getCurrentBitDepth() override           { return 32; }

        juce::BigInteger getActiveOutputChannels() const override
        {
            juce::BigInteger b;
            if (stream != nullptr)
                for (auto c : stream->info().outputChannels)
                    b.setBit (c);
            return b;
        }

        juce::BigInteger getActiveInputChannels() const override
        {
            juce::BigInteger b;
            if (stream != nullptr)
                for (auto c : stream->info().inputChannels)
                    b.setBit (c);
            return b;
        }

        int getOutputLatencyInSamples() override    { return stream != nullptr ? stream->info().outputLatency : 0; }
        int getInputLatencyInSamples() override     { return stream != nullptr ? stream->info().inputLatency : 0; }
        int getXRunCount() const noexcept override  { return stream != nullptr ? stream->xruns() : 0; }

        juce::AudioWorkgroup getWorkgroup() const override
        {
           #if JUCE_MAC
            if (stream != nullptr)
                return workgroupFor (stream->osWorkgroup());
           #endif
            return {};
        }

    private:
        static juce::StringArray names (const std::optional<io::AudioDeviceInfo>& info, bool inputs)
        {
            juce::StringArray list;
            if (info)
                for (auto& n : inputs ? info->inputChannelNames : info->outputChannelNames)
                    list.add (toJuce (n));
            return list;
        }

        /** The device changed under us (another app set its rate, or its channels changed):
            reopen at whatever it runs at now, and carry on with the same callback. */
        void restart()
        {
            if (stream == nullptr)
                return;

            auto* cb = callback;
            const bool wasPlaying = isPlaying();
            const auto ins = lastIns, outs = lastOuts;
            const auto size = lastBufferSize;

            if (open (ins, outs, 0.0, size).isNotEmpty())
            {
                if (cb != nullptr)
                    cb->audioDeviceError (error);
                return;
            }

            if (wasPlaying && cb != nullptr)
                start (cb);
        }

        void audioStarting (const io::AudioStreamInfo&) override
        {
            if (callback != nullptr)
                callback->audioDeviceAboutToStart (this);
        }

        void audioProcess (const float* const* ins, int numIns, float* const* outs, int numOuts, int numFrames, const io::AudioTime& time) override
        {
            const std::uint64_t ns = time.outputHostTime != 0 ? time.outputHostTime : time.inputHostTime;
            juce::AudioIODeviceCallbackContext context;
            context.hostTimeNs = ns != 0 ? &ns : nullptr;

            if (callback != nullptr)
                callback->audioDeviceIOCallbackWithContext (ins, numIns, outs, numOuts, numFrames, context);
        }

        void audioStopped() override
        {
            if (callback != nullptr)
                callback->audioDeviceStopped();
        }

        std::shared_ptr<io::AudioBackend> backend;
        std::optional<io::AudioDeviceInfo> input, output;
        std::unique_ptr<io::AudioStream> stream;
        std::shared_ptr<bool> alive;
        juce::AudioIODeviceCallback* callback = nullptr;
        juce::BigInteger lastIns, lastOuts;
        int lastBufferSize = 0;
        juce::String error;
    };

    //==============================================================================
    class OwnAudioIODeviceType final : public juce::AudioIODeviceType
    {
    public:
        explicit OwnAudioIODeviceType (std::shared_ptr<io::AudioBackend> b)
            : juce::AudioIODeviceType (toJuce (b->name())), backend (std::move (b))
        {
            backend->onDevicesChanged = [weak = std::weak_ptr<bool> (alive), this]
            {
                onMessageThread (weak, [this]
                {
                    scanForDevices();
                    callDeviceChangeListeners();
                });
            };
        }

        void scanForDevices() override
        {
            devices = backend->devices();
            inputNames.clear();
            outputNames.clear();
            inputIndex.clear();
            outputIndex.clear();

            for (size_t i = 0; i < devices.size(); ++i)
            {
                const auto name = toJuce (devices[i].name);

                if (devices[i].numInputs() > 0)
                {
                    inputIndex.push_back (i);
                    inputNames.add (name);
                }

                if (devices[i].numOutputs() > 0)
                {
                    outputIndex.push_back (i);
                    outputNames.add (name);
                }
            }

            inputNames.appendNumbersToDuplicates (false, false);
            outputNames.appendNumbersToDuplicates (false, false);
            scanned = true;
        }

        juce::StringArray getDeviceNames (bool wantInputNames) const override
        {
            return wantInputNames ? inputNames : outputNames;
        }

        int getDefaultDeviceIndex (bool forInput) const override
        {
            const auto& index = forInput ? inputIndex : outputIndex;

            for (size_t i = 0; i < index.size(); ++i)
                if (forInput ? devices[index[i]].isDefaultInput : devices[index[i]].isDefaultOutput)
                    return (int) i;

            return 0;
        }

        int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override
        {
            if (auto* d = dynamic_cast<OwnAudioIODevice*> (device))
                return (asInput ? inputNames : outputNames).indexOf (d->getName());

            return -1;
        }

        bool hasSeparateInputsAndOutputs() const override   { return true; }

        juce::AudioIODevice* createDevice (const juce::String& outputDeviceName, const juce::String& inputDeviceName) override
        {
            if (! scanned)
                scanForDevices();

            const auto find = [this] (const juce::String& name, bool asInput) -> std::optional<io::AudioDeviceInfo>
            {
                const auto& names = asInput ? inputNames : outputNames;
                const auto& index = asInput ? inputIndex : outputIndex;
                const auto i = names.indexOf (name);

                if (name.isEmpty() || i < 0)
                    return std::nullopt;

                return devices[index[(size_t) i]];
            };

            auto in = find (inputDeviceName, true);
            auto out = find (outputDeviceName, false);

            if (! in && ! out)
                return nullptr;

            return new OwnAudioIODevice (backend, out ? outputDeviceName : inputDeviceName, getTypeName(), std::move (in), std::move (out));
        }

    private:
        std::shared_ptr<io::AudioBackend> backend;
        std::shared_ptr<bool> alive = std::make_shared<bool> (true);
        std::vector<io::AudioDeviceInfo> devices;
        std::vector<size_t> inputIndex, outputIndex;
        juce::StringArray inputNames, outputNames;
        bool scanned = false;
    };

    //==============================================================================
    class MidiPorts final : public te::EngineBehaviour::MidiPortProvider
    {
    public:
        MidiPorts() : backend (io::MidiBackend::create())
        {
            if (backend != nullptr)
            {
                // Ports came or went: have every engine look again now, rather than at its next poll
                backend->onPortsChanged = []
                {
                    juce::MessageManager::callAsync ([]
                    {
                        for (auto* e : te::Engine::getEngines())
                            e->getDeviceManager().rescanMidiDeviceList();
                    });
                };
            }
        }

        juce::Array<juce::MidiDeviceInfo> getMidiInputs() override    { return convert (backend != nullptr ? backend->inputs() : std::vector<io::MidiPortInfo>()); }
        juce::Array<juce::MidiDeviceInfo> getMidiOutputs() override
        {
            auto list = convert (backend != nullptr ? backend->outputs() : std::vector<io::MidiPortInfo>());
            std::lock_guard<std::mutex> sl (testLock);

            for (auto& t : testOutputs)
                list.add ({ t.first, testPrefix + t.first });

            return list;
        }

        void setTestOutput (const juce::String& name, std::function<void (const std::uint8_t*, std::size_t)> fn)
        {
            std::lock_guard<std::mutex> sl (testLock);

            if (fn)
                testOutputs[name] = std::make_shared<std::function<void (const std::uint8_t*, std::size_t)>> (std::move (fn));
            else
                testOutputs.erase (name);
        }

        struct Input final : MidiPortProvider::Input
        {
            ~Input() override
            {
                if (port != nullptr)
                    port->stop();

                std::lock_guard<std::mutex> sl (state->lock);   // waits out a message in progress
                state->deliver = nullptr;
            }

            struct State
            {
                std::mutex lock;
                std::function<void (const juce::MidiMessage&)> deliver;
            };

            std::shared_ptr<State> state = std::make_shared<State>();
            std::unique_ptr<io::MidiInputPort> port;
        };

        std::unique_ptr<MidiPortProvider::Input> openMidiInput (const juce::String& identifier,
                                                                std::function<void (const juce::MidiMessage&)> onMessage) override
        {
            if (backend == nullptr)
                return {};

            auto in = std::make_unique<Input>();
            in->state->deliver = std::move (onMessage);

            std::string error;
            in->port = backend->openInput (identifier.toStdString(), [state = in->state] (const std::uint8_t* data, std::size_t size, std::uint64_t time)
            {
                std::lock_guard<std::mutex> sl (state->lock);

                if (state->deliver)
                    state->deliver (juce::MidiMessage (data, (int) size, toJuceSeconds (time)));
            }, error);

            if (in->port == nullptr)
            {
                DBG ("MIDI input: " + toJuce (error));
                return {};
            }

            in->port->start();
            return in;
        }

        struct Output final : MidiPortProvider::Output
        {
            void sendMessageNow (const juce::MidiMessage& m) override
            {
                if (m.isMetaEvent())
                    return;

                if (port != nullptr)
                    port->send (m.getRawData(), (std::size_t) m.getRawDataSize());
                else if (capture != nullptr && *capture)
                    (*capture) (m.getRawData(), (std::size_t) m.getRawDataSize());
            }

            std::unique_ptr<io::MidiOutputPort> port;
            std::shared_ptr<std::function<void (const std::uint8_t*, std::size_t)>> capture;
        };

        std::unique_ptr<MidiPortProvider::Output> openMidiOutput (const juce::String& identifier) override
        {
            if (identifier.startsWith (testPrefix))
            {
                std::lock_guard<std::mutex> sl (testLock);
                auto t = testOutputs.find (identifier.substring (testPrefix.length()));

                if (t == testOutputs.end())
                    return {};

                auto out = std::make_unique<Output>();
                out->capture = t->second;
                return out;
            }

            if (backend == nullptr)
                return {};

            std::string error;
            auto out = std::make_unique<Output>();
            out->port = backend->openOutput (identifier.toStdString(), error);

            if (out->port == nullptr)
            {
                DBG ("MIDI output: " + toJuce (error));
                return {};
            }

            return out;
        }

    private:
        static juce::Array<juce::MidiDeviceInfo> convert (const std::vector<io::MidiPortInfo>& ports)
        {
            juce::Array<juce::MidiDeviceInfo> list;
            for (auto& p : ports)
                list.add ({ toJuce (p.name), toJuce (p.id) });
            return list;
        }

        std::unique_ptr<io::MidiBackend> backend;

        const juce::String testPrefix { "elsewhere-test:" };
        std::mutex testLock;
        std::map<juce::String, std::shared_ptr<std::function<void (const std::uint8_t*, std::size_t)>>> testOutputs;
    };
}

void addAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types)
{
    for (auto& b : io::AudioBackend::createAll())
        types.add (new OwnAudioIODeviceType (std::shared_ptr<io::AudioBackend> (std::move (b))));
}

static MidiPorts& ports()
{
    // Never deleted: ports close with the engine's devices, and the system's MIDI client goes
    // with the process
    static auto* p = new MidiPorts();
    return *p;
}

void setTestOutput (const juce::String& name, std::function<void (const std::uint8_t*, std::size_t)> fn)
{
    ports().setTestOutput (name, std::move (fn));
}

te::EngineBehaviour::MidiPortProvider& midiPorts()
{
    return ports();
}

} // namespace elsewhere::DeviceLayer
