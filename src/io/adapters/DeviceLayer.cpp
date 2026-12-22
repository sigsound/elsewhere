// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "DeviceLayer.h"
#include "../AudioIo.h"
#include "../HostTime.h"
#include "../MidiIo.h"
#include "../PretendAudio.h"
#include "../../engine/LiveCallback.h"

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
    //==============================================================================
    /** One of JUCE's audio callbacks (JUCE's device manager, with Tracktion inside it; a
        preview; a monitor) as a guest of a device's engine callback (engine/LiveCallback.h). */
    struct JuceGuest final : engine::LiveCallback::Guest
    {
        explicit JuceGuest (juce::AudioIODeviceCallback* c = nullptr) : callback (c) {}

        void starting (const engine::LiveCallback::Setup&) override
        {
            if (device != nullptr && callback != nullptr)
                callback->audioDeviceAboutToStart (device);
        }

        void process (const float* const* ins, int numIns, float* const* outs, int numOuts, int n, std::uint64_t ns) override
        {
            juce::AudioIODeviceCallbackContext context;
            context.hostTimeNs = ns != 0 ? &ns : nullptr;

            if (callback != nullptr)
                callback->audioDeviceIOCallbackWithContext (ins, numIns, outs, numOuts, n, context);
        }

        void stopped() override
        {
            if (callback != nullptr)
                callback->audioDeviceStopped();
        }

        juce::AudioIODeviceCallback* callback;
        juce::AudioIODevice* device = nullptr;      // the one it plays through
    };

    /** What plays the song in place of JUCE's device manager, if anything (set at launch). */
    DeviceLayer::SongGuestMaker& songGuestMaker()
    {
        static DeviceLayer::SongGuestMaker maker;
        return maker;
    }

    /** The other JUCE callbacks the app has added beside the song, for each device manager
        (main thread). */
    using Guests = std::map<juce::AudioIODeviceCallback*, std::unique_ptr<JuceGuest>>;

    std::map<juce::AudioDeviceManager*, Guests>& otherCallbacks()
    {
        static std::map<juce::AudioDeviceManager*, Guests> all;
        return all;
    }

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
            songGuest.callback = cb;
            songGuest.device = this;
            auto* engineGuest = songGuestMaker() != nullptr ? songGuestMaker() (*this, cb) : nullptr;
            live.setMain (engineGuest != nullptr ? engineGuest : &songGuest);

            // The callbacks added beside the song to the device manager that runs this device
            for (auto& [manager, guests] : otherCallbacks())
                if (manager->getCurrentAudioDevice() == this)
                    for (auto& [_, guest] : guests)
                    {
                        guest->device = this;
                        live.add (*guest);
                    }

            if (! stream->start (this))
            {
                error = toJuce (stream->lastError());
                callback = nullptr;
                live.setMain (nullptr);
            }
        }

        /** The song guest the maker gives now, in place of the one it plays through (main
            thread): one that's playing goes on, from the next block played by the new one. */
        void useSongGuest()
        {
            if (callback == nullptr || songGuestMaker() == nullptr)
                return;

            if (auto* engineGuest = songGuestMaker() (*this, callback))
                live.setMain (engineGuest);
        }

        void stop() override
        {
            if (stream != nullptr)
                stream->stop();      // calls audioStopped, which tells the callback

            callback = nullptr;
            live.setMain (nullptr);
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

        // The device's blocks go to the engine's callback, which plays JUCE's device manager
        // (the song's playing) and the app's other callbacks
        void audioStarting (const io::AudioStreamInfo& info) override
        {
            live.starting ({ info.sampleRate, info.bufferSize, info.numInputs(), info.numOutputs() });
        }

        void audioProcess (const float* const* ins, int numIns, float* const* outs, int numOuts, int numFrames, const io::AudioTime& time) override
        {
            const std::uint64_t ns = time.outputHostTime != 0 ? time.outputHostTime : time.inputHostTime;
            live.process (ins, numIns, outs, numOuts, numFrames, ns);
        }

        void audioStopped() override
        {
            live.stopped();
        }

        std::shared_ptr<io::AudioBackend> backend;
        std::optional<io::AudioDeviceInfo> input, output;
        std::unique_ptr<io::AudioStream> stream;
        std::shared_ptr<bool> alive;
        juce::AudioIODeviceCallback* callback = nullptr;
        JuceGuest songGuest;
        juce::BigInteger lastIns, lastOuts;

    public:
        /** The engine's callback from this device: everything that plays through it. */
        engine::LiveCallback live;

    private:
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
    class MidiPorts;
    MidiPorts& ports();

    class MidiPorts final : public te::EngineBehaviour::MidiPortProvider
    {
    public:
        MidiPorts() : backend (io::MidiBackend::create())
        {
            if (backend != nullptr)
            {
                // Ports came or went: have every engine look again now, rather than at its next poll
                backend->onPortsChanged = [] { portsChanged(); };
            }
        }

        /** Has every engine look at the ports again, and tells whoever's listening. */
        static void portsChanged()
        {
            juce::MessageManager::callAsync ([]
            {
                for (auto* e : te::Engine::getEngines())
                    e->getDeviceManager().rescanMidiDeviceList();

                ports().tellListeners();
            });
        }

        juce::Array<juce::MidiDeviceInfo> getMidiInputs() override
        {
            auto list = convert (backend != nullptr ? backend->inputs() : std::vector<io::MidiPortInfo>(), takenInputs);
            std::lock_guard<std::mutex> sl (testLock);

            for (auto& t : testInputs)
                if (! isTaken (takenInputs, t.first))
                    list.add ({ t.first, testPrefix + t.first });

            return list;
        }

        juce::Array<juce::MidiDeviceInfo> getMidiOutputs() override
        {
            auto list = convert (backend != nullptr ? backend->outputs() : std::vector<io::MidiPortInfo>(), takenOutputs);
            std::lock_guard<std::mutex> sl (testLock);

            for (auto& t : testOutputs)
                if (! isTaken (takenOutputs, t.first))
                    list.add ({ t.first, testPrefix + t.first });

            return list;
        }

        juce::StringArray inputNames()
        {
            juce::StringArray names;

            if (backend != nullptr)
                for (auto& p : backend->inputs())
                    names.addIfNotAlreadyThere (toJuce (p.name));

            std::lock_guard<std::mutex> sl (testLock);

            for (auto& t : testInputs)
                names.addIfNotAlreadyThere (t.first);

            return names;
        }

        juce::StringArray outputNames()
        {
            juce::StringArray names;

            if (backend != nullptr)
                for (auto& p : backend->outputs())
                    names.addIfNotAlreadyThere (toJuce (p.name));

            std::lock_guard<std::mutex> sl (testLock);

            for (auto& t : testOutputs)
                names.addIfNotAlreadyThere (t.first);

            return names;
        }

        //==============================================================================
        using Receiver = std::function<void (const std::uint8_t*, std::size_t)>;

        /** Something that hears an input, and lets go of it, waiting out a message in progress. */
        struct Hearing
        {
            std::mutex lock;
            Receiver receive;

            void deliver (const std::uint8_t* data, std::size_t size)
            {
                std::lock_guard<std::mutex> sl (lock);

                if (receive)
                    receive (data, size);
            }

            void stop()
            {
                std::lock_guard<std::mutex> sl (lock);
                receive = nullptr;
            }
        };

        void setTestInput (const juce::String& name, bool exists)
        {
            {
                std::lock_guard<std::mutex> sl (testLock);

                if (exists)
                    testInputs[name];
                else
                    testInputs.erase (name);
            }

            portsChanged();
        }

        void sendToTestInput (const juce::String& name, const std::uint8_t* data, std::size_t size)
        {
            std::vector<std::shared_ptr<Hearing>> hearing;

            {
                std::lock_guard<std::mutex> sl (testLock);
                auto t = testInputs.find (name);

                if (t == testInputs.end())
                    return;

                for (auto& w : t->second)
                    if (auto h = w.lock())
                        hearing.push_back (h);
            }

            for (auto& h : hearing)
                h->deliver (data, size);
        }

        std::shared_ptr<Hearing> hearTestInput (const juce::String& name, Receiver r)
        {
            std::lock_guard<std::mutex> sl (testLock);
            auto t = testInputs.find (name);

            if (t == testInputs.end())
                return {};

            auto h = std::make_shared<Hearing>();
            h->receive = std::move (r);
            auto& list = t->second;
            list.erase (std::remove_if (list.begin(), list.end(), [] (auto& w) { return w.expired(); }), list.end());
            list.push_back (h);
            return h;
        }

        //==============================================================================
        struct OwnInput final : OwnMidiInput
        {
            ~OwnInput() override
            {
                if (port != nullptr)
                    port->stop();

                hearing->stop();
                ports().release (ports().takenInputs, name);
            }

            juce::String name;
            std::shared_ptr<Hearing> hearing;
            std::unique_ptr<io::MidiInputPort> port;
        };

        struct OwnOutput final : OwnMidiOutput
        {
            ~OwnOutput() override
            {
                ports().release (ports().takenOutputs, name);
            }

            void send (const std::uint8_t* data, std::size_t size) override
            {
                if (port != nullptr)
                    port->send (data, size);
                else if (capture != nullptr && *capture)
                    (*capture) (data, size);
            }

            juce::String name;
            std::unique_ptr<io::MidiOutputPort> port;
            std::shared_ptr<std::function<void (const std::uint8_t*, std::size_t)>> capture;
        };

        std::unique_ptr<OwnMidiInput> openOwnInput (const juce::String& name, Receiver receive)
        {
            auto in = std::make_unique<OwnInput>();
            in->name = name;

            if (auto h = hearTestInput (name, receive))
            {
                in->hearing = h;
            }
            else
            {
                if (backend == nullptr)
                    return {};

                in->hearing = std::make_shared<Hearing>();
                in->hearing->receive = std::move (receive);
                std::string error;

                for (auto& p : backend->inputs())
                {
                    if (toJuce (p.name) == name)
                    {
                        in->port = backend->openInput (p.id, [h = in->hearing] (const std::uint8_t* data, std::size_t size, std::uint64_t)
                        {
                            h->deliver (data, size);
                        }, error);

                        break;
                    }
                }

                if (in->port == nullptr)
                    return {};

                in->port->start();
            }

            take (takenInputs, name);
            return in;
        }

        std::unique_ptr<OwnMidiOutput> openOwnOutput (const juce::String& name)
        {
            auto out = std::make_unique<OwnOutput>();
            out->name = name;

            {
                std::lock_guard<std::mutex> sl (testLock);

                if (auto t = testOutputs.find (name); t != testOutputs.end())
                    out->capture = t->second;
            }

            if (out->capture == nullptr)
            {
                if (backend == nullptr)
                    return {};

                std::string error;

                for (auto& p : backend->outputs())
                {
                    if (toJuce (p.name) == name)
                    {
                        out->port = backend->openOutput (p.id, error);
                        break;
                    }
                }

                if (out->port == nullptr)
                    return {};
            }

            take (takenOutputs, name);
            return out;
        }

        //==============================================================================
        int addListener (std::function<void()> fn)
        {
            JUCE_ASSERT_MESSAGE_THREAD
            listeners.push_back ({ ++lastListener, std::move (fn) });
            return lastListener;
        }

        void removeListener (int id)
        {
            JUCE_ASSERT_MESSAGE_THREAD
            listeners.erase (std::remove_if (listeners.begin(), listeners.end(), [id] (auto& l) { return l.first == id; }), listeners.end());
        }

        void tellListeners()
        {
            auto copy = listeners;

            for (auto& l : copy)
                l.second();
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

                if (test != nullptr)
                    test->stop();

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
            std::shared_ptr<Hearing> test;
        };

        std::unique_ptr<MidiPortProvider::Input> openMidiInput (const juce::String& identifier,
                                                                std::function<void (const juce::MidiMessage&)> onMessage) override
        {
            auto in = std::make_unique<Input>();
            in->state->deliver = std::move (onMessage);

            if (identifier.startsWith (testPrefix))
            {
                in->test = hearTestInput (identifier.substring (testPrefix.length()), [state = in->state] (const std::uint8_t* data, std::size_t size)
                {
                    std::lock_guard<std::mutex> sl (state->lock);

                    if (state->deliver)
                        state->deliver (juce::MidiMessage (data, (int) size, juce::Time::getMillisecondCounterHiRes() * 0.001));
                });

                return in->test != nullptr ? std::move (in) : nullptr;
            }

            if (backend == nullptr)
                return {};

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
        // Ports the app has opened for itself, by name (as many times as they're open), kept
        // out of the engine's lists
        using Taken = std::map<juce::String, int>;

        juce::Array<juce::MidiDeviceInfo> convert (const std::vector<io::MidiPortInfo>& list, const Taken& taken)
        {
            juce::Array<juce::MidiDeviceInfo> out;

            for (auto& p : list)
                if (! isTaken (taken, toJuce (p.name)))
                    out.add ({ toJuce (p.name), toJuce (p.id) });

            return out;
        }

        bool isTaken (const Taken& taken, const juce::String& name)
        {
            std::lock_guard<std::mutex> sl (takenLock);
            auto t = taken.find (name);
            return t != taken.end() && t->second > 0;
        }

        void take (Taken& taken, const juce::String& name)
        {
            {
                std::lock_guard<std::mutex> sl (takenLock);
                ++taken[name];
            }

            portsChanged();
        }

        void release (Taken& taken, const juce::String& name)
        {
            {
                std::lock_guard<std::mutex> sl (takenLock);

                if (--taken[name] <= 0)
                    taken.erase (name);
            }

            portsChanged();
        }

        std::unique_ptr<io::MidiBackend> backend;

        const juce::String testPrefix { "elsewhere-test:" };
        std::mutex testLock, takenLock;
        std::map<juce::String, std::shared_ptr<std::function<void (const std::uint8_t*, std::size_t)>>> testOutputs;
        std::map<juce::String, std::vector<std::weak_ptr<Hearing>>> testInputs;
        Taken takenInputs, takenOutputs;
        std::vector<std::pair<int, std::function<void()>>> listeners;
        int lastListener = 0;
    };

    MidiPorts& ports()
    {
        // Never deleted: ports close with the engine's devices, and the system's MIDI client goes
        // with the process
        static auto* p = new MidiPorts();
        return *p;
    }
}

void addAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types)
{
    for (auto& b : io::AudioBackend::createAll())
        types.add (new OwnAudioIODeviceType (std::shared_ptr<io::AudioBackend> (std::move (b))));
}

void addPretendAudioDeviceType (juce::OwnedArray<juce::AudioIODeviceType>& types)
{
    types.add (new OwnAudioIODeviceType (std::shared_ptr<io::AudioBackend> (io::createPretendBackend())));
}

void addAudioCallback (juce::AudioDeviceManager& manager, juce::AudioIODeviceCallback* cb)
{
    if (cb == nullptr)
        return;

    if (! isOwn())
    {
        manager.addAudioCallback (cb);
        return;
    }

    auto& guests = otherCallbacks()[&manager];

    if (guests.find (cb) != guests.end())
        return;

    auto& guest = *(guests[cb] = std::make_unique<JuceGuest> (cb));

    if (auto* device = dynamic_cast<OwnAudioIODevice*> (manager.getCurrentAudioDevice()))
    {
        guest.device = device;
        device->live.add (guest);
    }
}

void removeAudioCallback (juce::AudioDeviceManager& manager, juce::AudioIODeviceCallback* cb)
{
    if (! isOwn())
    {
        manager.removeAudioCallback (cb);
        return;
    }

    auto& guests = otherCallbacks()[&manager];

    if (auto it = guests.find (cb); it != guests.end())
    {
        if (auto* device = dynamic_cast<OwnAudioIODevice*> (manager.getCurrentAudioDevice()))
            device->live.remove (*it->second);

        guests.erase (it);
    }
}

void setSongGuestMaker (SongGuestMaker maker)
{
    songGuestMaker() = std::move (maker);
}

DeviceLayer::SongGuestMaker getSongGuestMaker()
{
    return songGuestMaker();
}

void useSongGuest (juce::AudioDeviceManager& manager)
{
    if (auto* device = dynamic_cast<OwnAudioIODevice*> (manager.getCurrentAudioDevice()))
        device->useSongGuest();
}

double getLoad (juce::AudioDeviceManager& manager)
{
    if (auto* device = dynamic_cast<OwnAudioIODevice*> (manager.getCurrentAudioDevice()))
        return device->live.getLoad();

    return manager.getCpuUsage();
}


void setTestOutput (const juce::String& name, std::function<void (const std::uint8_t*, std::size_t)> fn)
{
    ports().setTestOutput (name, std::move (fn));
    MidiPorts::portsChanged();
}

void setTestInput (const juce::String& name, bool exists)       { ports().setTestInput (name, exists); }

void sendToTestInput (const juce::String& name, const std::uint8_t* data, std::size_t size)
{
    ports().sendToTestInput (name, data, size);
}

juce::StringArray getMidiInputNames()                           { return ports().inputNames(); }
juce::StringArray getMidiOutputNames()                          { return ports().outputNames(); }

std::unique_ptr<OwnMidiInput> openOwnMidiInput (const juce::String& name, std::function<void (const std::uint8_t*, std::size_t)> fn)
{
    return ports().openOwnInput (name, std::move (fn));
}

std::unique_ptr<OwnMidiOutput> openOwnMidiOutput (const juce::String& name)
{
    return ports().openOwnOutput (name);
}

int addPortsListener (std::function<void()> fn)                 { return ports().addListener (std::move (fn)); }
void removePortsListener (int id)                               { ports().removeListener (id); }

te::EngineBehaviour::MidiPortProvider& midiPorts()
{
    return ports();
}

} // namespace elsewhere::DeviceLayer
