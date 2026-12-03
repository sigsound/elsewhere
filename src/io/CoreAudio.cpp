// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

// The CoreAudio backend: devices through the HAL (AudioObject / AudioDevice APIs), audio through
// an IOProc on the device's own real-time thread.

#if defined (__APPLE__)

#include "Backends.h"
#include "HostTime.h"

#include <CoreAudio/CoreAudio.h>
#include <os/workgroup.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <cstring>
#include <mutex>
#include <thread>

namespace elsewhere::io
{
namespace
{
    constexpr AudioObjectPropertyElement mainElement = 0;   // kAudioObjectPropertyElementMain (10.15 SDKs call it Master)

    AudioObjectPropertyAddress address (AudioObjectPropertySelector sel,
                                        AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal,
                                        AudioObjectPropertyElement element = mainElement)
    {
        return { sel, scope, element };
    }

    template <typename T>
    bool getProperty (AudioObjectID obj, AudioObjectPropertyAddress a, T& value)
    {
        UInt32 size = sizeof (T);
        return AudioObjectHasProperty (obj, &a)
            && AudioObjectGetPropertyData (obj, &a, 0, nullptr, &size, &value) == noErr;
    }

    template <typename T>
    std::vector<T> getPropertyArray (AudioObjectID obj, AudioObjectPropertyAddress a)
    {
        UInt32 size = 0;

        if (! AudioObjectHasProperty (obj, &a) || AudioObjectGetPropertyDataSize (obj, &a, 0, nullptr, &size) != noErr || size == 0)
            return {};

        std::vector<T> values (size / sizeof (T));

        if (AudioObjectGetPropertyData (obj, &a, 0, nullptr, &size, values.data()) != noErr)
            return {};

        values.resize (size / sizeof (T));
        return values;
    }

    std::string toString (CFStringRef s)
    {
        if (s == nullptr)
            return {};

        if (auto* p = CFStringGetCStringPtr (s, kCFStringEncodingUTF8))
            return p;

        const auto length = CFStringGetMaximumSizeForEncoding (CFStringGetLength (s), kCFStringEncodingUTF8) + 1;
        std::string out ((size_t) length, '\0');

        if (! CFStringGetCString (s, out.data(), length, kCFStringEncodingUTF8))
            return {};

        out.resize (std::strlen (out.c_str()));
        return out;
    }

    std::string stringProperty (AudioObjectID obj, AudioObjectPropertyAddress a)
    {
        CFStringRef s = nullptr;

        if (! getProperty (obj, a, s) || s == nullptr)
            return {};

        auto result = toString (s);
        CFRelease (s);
        return result;
    }

    /** How the device lays out its channels in one direction: the IOProc's AudioBufferList has
        one buffer per stream, each interleaving its own channels. */
    std::vector<UInt32> bufferLayout (AudioDeviceID device, bool input)
    {
        const auto a = address (kAudioDevicePropertyStreamConfiguration, input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput);
        UInt32 size = 0;

        if (AudioObjectGetPropertyDataSize (device, &a, 0, nullptr, &size) != noErr || size == 0)
            return {};

        std::vector<std::uint8_t> storage (size);
        auto* list = reinterpret_cast<AudioBufferList*> (storage.data());

        if (AudioObjectGetPropertyData (device, &a, 0, nullptr, &size, list) != noErr)
            return {};

        std::vector<UInt32> layout;
        for (UInt32 i = 0; i < list->mNumberBuffers; ++i)
            layout.push_back (list->mBuffers[i].mNumberChannels);

        return layout;
    }

    int countChannels (const std::vector<UInt32>& layout)
    {
        int n = 0;
        for (auto c : layout) n += (int) c;
        return n;
    }

    std::vector<std::string> channelNames (AudioDeviceID device, bool input, int numChannels)
    {
        std::vector<std::string> names;

        for (int i = 0; i < numChannels; ++i)
        {
            auto name = stringProperty (device, address (kAudioObjectPropertyElementName,
                                                         input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput,
                                                         (AudioObjectPropertyElement) (i + 1)));
            if (name.empty())
                name = (input ? "Input " : "Output ") + std::to_string (i + 1);

            names.push_back (name);
        }

        return names;
    }

    std::vector<AudioDeviceID> allDevices()
    {
        return getPropertyArray<AudioDeviceID> (kAudioObjectSystemObject, address (kAudioHardwarePropertyDevices));
    }

    AudioDeviceID findDevice (const std::string& uid)
    {
        if (uid.empty())
            return kAudioObjectUnknown;

        for (auto d : allDevices())
            if (stringProperty (d, address (kAudioDevicePropertyDeviceUID)) == uid)
                return d;

        return kAudioObjectUnknown;
    }

    double nominalRate (AudioDeviceID d)
    {
        Float64 r = 0;
        getProperty (d, address (kAudioDevicePropertyNominalSampleRate), r);
        return r;
    }

    int bufferFrames (AudioDeviceID d)
    {
        UInt32 n = 0;
        getProperty (d, address (kAudioDevicePropertyBufferFrameSize), n);
        return (int) n;
    }

    std::pair<int, int> bufferRange (AudioDeviceID d)
    {
        AudioValueRange r {};
        if (! getProperty (d, address (kAudioDevicePropertyBufferFrameSizeRange), r))
            return { 0, 0 };
        return { (int) r.mMinimum, (int) r.mMaximum };
    }

    int latencyFrames (AudioDeviceID d, bool input)
    {
        const auto scope = input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput;
        UInt32 latency = 0, safety = 0, streamLatency = 0;
        getProperty (d, address (kAudioDevicePropertyLatency, scope), latency);
        getProperty (d, address (kAudioDevicePropertySafetyOffset, scope), safety);

        auto streams = getPropertyArray<AudioStreamID> (d, address (kAudioDevicePropertyStreams, scope));
        if (! streams.empty())
            getProperty (streams.front(), address (kAudioStreamPropertyLatency), streamLatency);

        return (int) (latency + safety + streamLatency);
    }

    bool setPropertyWait (AudioDeviceID d, AudioObjectPropertySelector sel, double target, std::function<double()> current)
    {
        if (std::abs (current() - target) < 0.5)
            return true;

        auto a = address (sel);
        OSStatus err = noErr;

        if (sel == kAudioDevicePropertyNominalSampleRate)
        {
            Float64 v = target;
            err = AudioObjectSetPropertyData (d, &a, 0, nullptr, sizeof (v), &v);
        }
        else
        {
            UInt32 v = (UInt32) target;
            err = AudioObjectSetPropertyData (d, &a, 0, nullptr, sizeof (v), &v);
        }

        if (err != noErr)
            return false;

        // The HAL applies these asynchronously; give it up to two seconds
        for (int i = 0; i < 200; ++i)
        {
            if (std::abs (current() - target) < 0.5)
                return true;

            std::this_thread::sleep_for (std::chrono::milliseconds (10));
        }

        return false;
    }

    //==============================================================================
    class CoreAudioStream final : public AudioStream
    {
    public:
        CoreAudioStream (AudioDeviceID d, bool useInput, bool useOutput) : device (d), wantIn (useInput), wantOut (useOutput) {}

        ~CoreAudioStream() override
        {
            stop();
            removeListeners();

            if (procID != nullptr)
                AudioDeviceDestroyIOProcID (device, procID);

            if (workgroup != nullptr)
                os_release (workgroup);
        }

        bool open (const AudioStreamConfig& config, std::string& openError)
        {
            if (config.sampleRate > 0 && ! setPropertyWait (device, kAudioDevicePropertyNominalSampleRate, config.sampleRate, [this] { return nominalRate (device); }))
            {
                openError = "The device couldn't change to " + std::to_string ((int) config.sampleRate) + " Hz";
                return false;
            }

            const auto [minBuf, maxBuf] = bufferRange (device);

            if (config.bufferSize > 0)
            {
                const auto size = std::clamp (config.bufferSize, std::max (minBuf, 1), std::max (maxBuf, config.bufferSize));
                setPropertyWait (device, kAudioDevicePropertyBufferFrameSize, size, [this] { return (double) bufferFrames (device); });
            }

            details.sampleRate = nominalRate (device);
            details.bufferSize = bufferFrames (device);

            inLayout = wantIn ? bufferLayout (device, true) : std::vector<UInt32>();
            outLayout = wantOut ? bufferLayout (device, false) : std::vector<UInt32>();

            const auto pick = [] (const std::vector<bool>& wanted, int available)
            {
                std::vector<int> chans;
                for (int i = 0; i < available; ++i)
                    if (wanted.empty() || (i < (int) wanted.size() && wanted[(size_t) i]))
                        chans.push_back (i);
                return chans;
            };

            details.inputChannels = pick (config.inputChannels, countChannels (inLayout));
            details.outputChannels = pick (config.outputChannels, countChannels (outLayout));

            if (wantIn && details.inputChannels.empty() && ! wantOut)
            {
                openError = "The device has no inputs";
                return false;
            }

            if (wantOut && details.outputChannels.empty() && ! wantIn)
            {
                openError = "The device has no outputs";
                return false;
            }

            details.inputLatency = wantIn ? latencyFrames (device, true) + details.bufferSize : 0;
            details.outputLatency = wantOut ? latencyFrames (device, false) + details.bufferSize : 0;

            // Room for the biggest buffer the device can run (it can change while running)
            maxFrames = std::max ({ details.bufferSize, maxBuf, 4096 });
            maxFrames = std::min (maxFrames, 16384);
            scratchIn.assign ((size_t) details.numInputs() * (size_t) maxFrames, 0.0f);
            scratchOut.assign ((size_t) details.numOutputs() * (size_t) maxFrames, 0.0f);
            inPtrs.resize ((size_t) details.numInputs());
            outPtrs.resize ((size_t) details.numOutputs());
            for (size_t i = 0; i < inPtrs.size(); ++i)  inPtrs[i] = scratchIn.data() + i * (size_t) maxFrames;
            for (size_t i = 0; i < outPtrs.size(); ++i) outPtrs[i] = scratchOut.data() + i * (size_t) maxFrames;

            mapChannels (inLayout, details.inputChannels, inMap);
            mapChannels (outLayout, details.outputChannels, outMap);

            if (AudioDeviceCreateIOProcID (device, ioProc, this, &procID) != noErr || procID == nullptr)
            {
                openError = "Couldn't attach to the device";
                return false;
            }

            if (__builtin_available (macOS 11.0, *))
            {
                os_workgroup_t wg = nullptr;
                if (getProperty (device, address (kAudioDevicePropertyIOThreadOSWorkgroup), wg))
                    workgroup = wg;
            }

            addListeners();
            return true;
        }

        bool start (AudioCallback* cb) override
        {
            stop();

            {
                std::lock_guard<std::mutex> sl (callbackLock);
                callback = cb;
                position = 0;
            }

            if (cb != nullptr)
                cb->audioStarting (details);

            if (AudioDeviceStart (device, procID) != noErr)
            {
                error = "The device didn't start";
                std::lock_guard<std::mutex> sl (callbackLock);
                callback = nullptr;
                return false;
            }

            running = true;
            return true;
        }

        void stop() override
        {
            if (! running)
                return;

            AudioDeviceStop (device, procID);
            running = false;

            AudioCallback* old = nullptr;
            {
                std::lock_guard<std::mutex> sl (callbackLock);   // waits out a buffer in progress
                old = callback;
                callback = nullptr;
            }

            if (old != nullptr)
                old->audioStopped();
        }

        bool isRunning() const override                 { return running; }
        const AudioStreamInfo& info() const override    { return details; }
        const std::string& lastError() const override   { return error; }
        int xruns() const override                      { return overloads.load(); }
        void* osWorkgroup() const override              { return workgroup; }

    private:
        struct ChannelSlot { UInt32 buffer, offset, stride; };

        static void mapChannels (const std::vector<UInt32>& layout, const std::vector<int>& chans, std::vector<ChannelSlot>& map)
        {
            map.clear();

            for (auto ch : chans)
            {
                int remaining = ch;

                for (UInt32 b = 0; b < layout.size(); ++b)
                {
                    if (remaining < (int) layout[b])
                    {
                        map.push_back ({ b, (UInt32) remaining, layout[b] });
                        break;
                    }

                    remaining -= (int) layout[b];
                }
            }
        }

        static OSStatus ioProc (AudioObjectID, const AudioTimeStamp*, const AudioBufferList* inData, const AudioTimeStamp* inTime,
                                AudioBufferList* outData, const AudioTimeStamp* outTime, void* context)
        {
            static_cast<CoreAudioStream*> (context)->process (inData, inTime, outData, outTime);
            return noErr;
        }

        void process (const AudioBufferList* inData, const AudioTimeStamp* inTime, AudioBufferList* outData, const AudioTimeStamp* outTime)
        {
            int numFrames = 0;

            if (outData != nullptr && outData->mNumberBuffers > 0 && outData->mBuffers[0].mNumberChannels > 0)
                numFrames = (int) (outData->mBuffers[0].mDataByteSize / (sizeof (float) * outData->mBuffers[0].mNumberChannels));
            else if (inData != nullptr && inData->mNumberBuffers > 0 && inData->mBuffers[0].mNumberChannels > 0)
                numFrames = (int) (inData->mBuffers[0].mDataByteSize / (sizeof (float) * inData->mBuffers[0].mNumberChannels));

            if (outData != nullptr)
                for (UInt32 b = 0; b < outData->mNumberBuffers; ++b)
                    if (outData->mBuffers[b].mData != nullptr)
                        std::memset (outData->mBuffers[b].mData, 0, outData->mBuffers[b].mDataByteSize);

            if (numFrames <= 0 || ! callbackLock.try_lock())
                return;

            std::lock_guard<std::mutex> sl (callbackLock, std::adopt_lock);

            if (callback == nullptr)
                return;

            AudioTime time;
            if (inTime != nullptr && (inTime->mFlags & kAudioTimeStampHostTimeValid) != 0)   time.inputHostTime = HostTime::ticksToNanos (inTime->mHostTime);
            if (outTime != nullptr && (outTime->mFlags & kAudioTimeStampHostTimeValid) != 0) time.outputHostTime = HostTime::ticksToNanos (outTime->mHostTime);

            // In chunks, in case the device hands over more than it said it would
            for (int done = 0; done < numFrames;)
            {
                const int n = std::min (numFrames - done, maxFrames);

                for (size_t i = 0; i < inMap.size(); ++i)
                {
                    auto& slot = inMap[i];
                    float* dest = inPtrs[i];

                    if (inData != nullptr && slot.buffer < inData->mNumberBuffers && inData->mBuffers[slot.buffer].mData != nullptr)
                    {
                        auto* src = static_cast<const float*> (inData->mBuffers[slot.buffer].mData) + slot.offset + (size_t) done * slot.stride;
                        for (int f = 0; f < n; ++f)
                            dest[f] = src[(size_t) f * slot.stride];
                    }
                    else
                    {
                        std::fill (dest, dest + n, 0.0f);
                    }
                }

                for (auto* p : outPtrs)
                    std::fill (p, p + n, 0.0f);

                time.samplePosition = position;
                callback->audioProcess (inPtrs.data(), (int) inPtrs.size(), outPtrs.data(), (int) outPtrs.size(), n, time);
                position += (std::uint64_t) n;

                for (size_t i = 0; i < outMap.size(); ++i)
                {
                    auto& slot = outMap[i];

                    if (outData != nullptr && slot.buffer < outData->mNumberBuffers && outData->mBuffers[slot.buffer].mData != nullptr)
                    {
                        auto* dst = static_cast<float*> (outData->mBuffers[slot.buffer].mData) + slot.offset + (size_t) done * slot.stride;
                        const float* src = outPtrs[i];
                        for (int f = 0; f < n; ++f)
                            dst[(size_t) f * slot.stride] = src[f];
                    }
                }

                done += n;

                const auto step = (std::uint64_t) ((double) n * 1.0e9 / std::max (details.sampleRate, 1.0));
                if (time.inputHostTime != 0)  time.inputHostTime += step;
                if (time.outputHostTime != 0) time.outputHostTime += step;
            }
        }

        //==============================================================================
        static constexpr AudioObjectPropertySelector watched[] = {
            kAudioDevicePropertyDeviceIsAlive, kAudioDevicePropertyNominalSampleRate, kAudioDevicePropertyBufferFrameSize,
            kAudioDevicePropertyStreamConfiguration, kAudioDeviceProcessorOverload
        };

        void addListeners()
        {
            for (auto sel : watched)
                for (AudioObjectPropertyScope scope : { (AudioObjectPropertyScope) kAudioObjectPropertyScopeGlobal, (AudioObjectPropertyScope) kAudioDevicePropertyScopeInput, (AudioObjectPropertyScope) kAudioDevicePropertyScopeOutput })
                {
                    if (sel != kAudioDevicePropertyStreamConfiguration && scope != kAudioObjectPropertyScopeGlobal)
                        continue;

                    auto a = address (sel, scope);
                    if (AudioObjectHasProperty (device, &a) && AudioObjectAddPropertyListener (device, &a, listener, this) == noErr)
                        listening.push_back (a);
                }
        }

        void removeListeners()
        {
            for (auto& a : listening)
                AudioObjectRemovePropertyListener (device, &a, listener, this);

            listening.clear();
        }

        static OSStatus listener (AudioObjectID, UInt32 count, const AudioObjectPropertyAddress* addresses, void* context)
        {
            auto& self = *static_cast<CoreAudioStream*> (context);
            bool changed = false;

            for (UInt32 i = 0; i < count; ++i)
            {
                if (addresses[i].mSelector == kAudioDeviceProcessorOverload)
                    self.overloads.fetch_add (1);
                else if (addresses[i].mSelector == kAudioDevicePropertyNominalSampleRate)
                    changed = changed || std::abs (nominalRate (self.device) - self.details.sampleRate) > 0.5;
                else if (addresses[i].mSelector == kAudioDevicePropertyBufferFrameSize)
                    changed = changed || bufferFrames (self.device) != self.details.bufferSize;
                else
                    changed = true;
            }

            if (changed && self.onDeviceChanged)
                self.onDeviceChanged();

            return noErr;
        }

        AudioDeviceID device;
        bool wantIn, wantOut;
        AudioDeviceIOProcID procID = nullptr;
        AudioStreamInfo details;
        std::vector<UInt32> inLayout, outLayout;
        std::vector<ChannelSlot> inMap, outMap;
        std::vector<float> scratchIn, scratchOut;
        std::vector<float*> inPtrs, outPtrs;
        int maxFrames = 4096;
        std::uint64_t position = 0;

        std::mutex callbackLock;
        AudioCallback* callback = nullptr;
        std::atomic<bool> running { false };
        std::atomic<int> overloads { 0 };
        std::vector<AudioObjectPropertyAddress> listening;
        os_workgroup_t workgroup = nullptr;
        std::string error;
    };

    //==============================================================================
    class CoreAudioBackend final : public AudioBackend
    {
    public:
        CoreAudioBackend()
        {
            // Have the HAL send its notifications on its own thread, not the main run loop
            CFRunLoopRef none = nullptr;
            auto rl = address (kAudioHardwarePropertyRunLoop);
            AudioObjectSetPropertyData (kAudioObjectSystemObject, &rl, 0, nullptr, sizeof (none), &none);

            for (auto sel : systemWatched)
            {
                auto a = address (sel);
                AudioObjectAddPropertyListener (kAudioObjectSystemObject, &a, listener, this);
            }
        }

        ~CoreAudioBackend() override
        {
            for (auto sel : systemWatched)
            {
                auto a = address (sel);
                AudioObjectRemovePropertyListener (kAudioObjectSystemObject, &a, listener, this);
            }
        }

        std::string name() const override   { return "CoreAudio"; }

        std::vector<AudioDeviceInfo> devices() override
        {
            AudioDeviceID defaultIn = kAudioObjectUnknown, defaultOut = kAudioObjectUnknown;
            getProperty (kAudioObjectSystemObject, address (kAudioHardwarePropertyDefaultInputDevice), defaultIn);
            getProperty (kAudioObjectSystemObject, address (kAudioHardwarePropertyDefaultOutputDevice), defaultOut);

            std::vector<AudioDeviceInfo> list;

            for (auto d : allDevices())
            {
                AudioDeviceInfo info;
                info.id = stringProperty (d, address (kAudioDevicePropertyDeviceUID));
                info.name = stringProperty (d, address (kAudioDevicePropertyDeviceNameCFString));

                if (info.id.empty())
                    continue;

                if (info.name.empty())
                    info.name = info.id;

                info.inputChannelNames = channelNames (d, true, countChannels (bufferLayout (d, true)));
                info.outputChannelNames = channelNames (d, false, countChannels (bufferLayout (d, false)));

                if (info.inputChannelNames.empty() && info.outputChannelNames.empty())
                    continue;

                std::vector<std::pair<double, double>> ranges;
                for (auto& r : getPropertyArray<AudioValueRange> (d, address (kAudioDevicePropertyAvailableNominalSampleRates)))
                    ranges.emplace_back (r.mMinimum, r.mMaximum);

                info.sampleRates = standardSampleRates (ranges);
                const auto [minBuf, maxBuf] = bufferRange (d);
                info.bufferSizes = standardBufferSizes (minBuf, std::min (maxBuf, 4096));
                info.currentSampleRate = nominalRate (d);
                info.currentBufferSize = bufferFrames (d);
                info.isDefaultInput = (d == defaultIn);
                info.isDefaultOutput = (d == defaultOut);

                if (info.sampleRates.empty() && info.currentSampleRate > 0)
                    info.sampleRates.push_back (info.currentSampleRate);

                list.push_back (std::move (info));
            }

            return list;
        }

        std::unique_ptr<AudioStream> open (const AudioStreamConfig& config, std::string& error) override
        {
            const auto inID = findDevice (config.inputDeviceId);
            const auto outID = findDevice (config.outputDeviceId);

            if (! config.inputDeviceId.empty() && inID == kAudioObjectUnknown)
            {
                error = "The input device isn't connected";
                return {};
            }

            if (! config.outputDeviceId.empty() && outID == kAudioObjectUnknown)
            {
                error = "The output device isn't connected";
                return {};
            }

            if (inID == kAudioObjectUnknown && outID == kAudioObjectUnknown)
            {
                error = "No device chosen";
                return {};
            }

            if (inID == outID)
            {
                auto s = std::make_unique<CoreAudioStream> (outID, true, true);
                if (! s->open (config, error))
                    return {};
                return s;
            }

            std::unique_ptr<CoreAudioStream> in, out;

            if (outID != kAudioObjectUnknown)
            {
                out = std::make_unique<CoreAudioStream> (outID, false, true);
                if (! out->open (config, error))
                    return {};
            }

            if (inID != kAudioObjectUnknown)
            {
                auto inConfig = config;
                if (out != nullptr)
                    inConfig.sampleRate = out->info().sampleRate;   // the two must run together

                in = std::make_unique<CoreAudioStream> (inID, true, false);
                if (! in->open (inConfig, error))
                    return {};

                if (out != nullptr && std::abs (in->info().sampleRate - out->info().sampleRate) > 0.5)
                {
                    error = "The input and output devices can't run at the same sample rate";
                    return {};
                }
            }

            return makeDuplexStream (std::move (in), std::move (out));
        }

    private:
        static constexpr AudioObjectPropertySelector systemWatched[] = {
            kAudioHardwarePropertyDevices, kAudioHardwarePropertyDefaultInputDevice, kAudioHardwarePropertyDefaultOutputDevice
        };

        static OSStatus listener (AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* context)
        {
            auto& self = *static_cast<CoreAudioBackend*> (context);
            if (self.onDevicesChanged)
                self.onDevicesChanged();
            return noErr;
        }
    };
}

std::unique_ptr<AudioBackend> createCoreAudioBackend()
{
    return std::make_unique<CoreAudioBackend>();
}

} // namespace elsewhere::io

#endif
