// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

// The WASAPI backend (Windows Audio, shared mode). Each endpoint is input-only or output-only, so
// a stream drives one render client and/or one capture client from a single real-time thread:
// captured audio waits in a FIFO and reaches the callback with the matching output buffer.
//
// ASIO isn't here: Steinberg's SDK is available under GPLv3 or Steinberg's own proprietary
// licence, and neither fits how Elsewhere is licensed and sold, so it waits for a decision.

#if defined (_WIN32)

#include "Backends.h"
#include "HostTime.h"

#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <mmreg.h>
#include <ksmedia.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

#if defined (_MSC_VER)
 #pragma comment (lib, "ole32.lib")
 #pragma comment (lib, "avrt.lib")
#endif

namespace elsewhere::io
{
namespace
{
    template <typename T>
    struct ComPtr
    {
        T* p = nullptr;

        ComPtr() = default;
        ComPtr (const ComPtr& o) : p (o.p)              { if (p) p->AddRef(); }
        ComPtr& operator= (const ComPtr& o)             { if (o.p) o.p->AddRef(); reset(); p = o.p; return *this; }
        ~ComPtr()                                       { reset(); }

        void reset()                                    { if (p) { p->Release(); p = nullptr; } }
        T** put()                                       { reset(); return &p; }
        T* operator->() const                           { return p; }
        explicit operator bool() const                  { return p != nullptr; }
    };

    /** COM for the calling thread, for as long as this lives. */
    struct ComScope
    {
        ComScope()  { const auto hr = CoInitializeEx (nullptr, COINIT_MULTITHREADED); owns = SUCCEEDED (hr); }
        ~ComScope() { if (owns) CoUninitialize(); }
        bool owns = false;
    };

    std::string toUtf8 (const wchar_t* w)
    {
        if (w == nullptr)
            return {};

        const int n = WideCharToMultiByte (CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1)
            return {};

        std::string s ((size_t) n - 1, '\0');
        WideCharToMultiByte (CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
        return s;
    }

    std::wstring toWide (const std::string& s)
    {
        const int n = MultiByteToWideChar (CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        if (n <= 1)
            return {};

        std::wstring w ((size_t) n - 1, L'\0');
        MultiByteToWideChar (CP_UTF8, 0, s.c_str(), -1, w.data(), n);
        return w;
    }

    ComPtr<IMMDeviceEnumerator> makeEnumerator()
    {
        ComPtr<IMMDeviceEnumerator> e;
        CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof (IMMDeviceEnumerator), (void**) e.put());
        return e;
    }

    std::string deviceId (IMMDevice* d)
    {
        LPWSTR id = nullptr;
        if (FAILED (d->GetId (&id)) || id == nullptr)
            return {};

        auto s = toUtf8 (id);
        CoTaskMemFree (id);
        return s;
    }

    std::string friendlyName (IMMDevice* d)
    {
        ComPtr<IPropertyStore> props;
        if (FAILED (d->OpenPropertyStore (STGM_READ, props.put())))
            return {};

        PROPVARIANT v;
        PropVariantInit (&v);
        std::string name;

        if (SUCCEEDED (props->GetValue (PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
            name = toUtf8 (v.pwszVal);

        PropVariantClear (&v);
        return name;
    }

    std::string defaultId (IMMDeviceEnumerator* e, EDataFlow flow)
    {
        ComPtr<IMMDevice> d;
        if (FAILED (e->GetDefaultAudioEndpoint (flow, eConsole, d.put())))
            return {};
        return deviceId (d.p);
    }

    /** The shared-mode format: its channel count and rate. */
    bool mixFormat (IMMDevice* d, int& channels, double& rate, REFERENCE_TIME& defaultPeriod, REFERENCE_TIME& minPeriod)
    {
        ComPtr<IAudioClient> client;
        if (FAILED (d->Activate (__uuidof (IAudioClient), CLSCTX_ALL, nullptr, (void**) client.put())))
            return false;

        WAVEFORMATEX* fmt = nullptr;
        if (FAILED (client->GetMixFormat (&fmt)) || fmt == nullptr)
            return false;

        channels = fmt->nChannels;
        rate = fmt->nSamplesPerSec;
        CoTaskMemFree (fmt);

        defaultPeriod = minPeriod = 100000;  // 10 ms
        client->GetDevicePeriod (&defaultPeriod, &minPeriod);
        return true;
    }

    ComPtr<IMMDevice> findDevice (IMMDeviceEnumerator* e, const std::string& id)
    {
        ComPtr<IMMDevice> d;
        if (! id.empty())
            e->GetDevice (toWide (id).c_str(), d.put());
        return d;
    }

    WAVEFORMATEXTENSIBLE floatFormat (int channels, double rate)
    {
        WAVEFORMATEXTENSIBLE f {};
        f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        f.Format.nChannels = (WORD) channels;
        f.Format.nSamplesPerSec = (DWORD) rate;
        f.Format.wBitsPerSample = 32;
        f.Format.nBlockAlign = (WORD) (channels * 4);
        f.Format.nAvgBytesPerSec = f.Format.nSamplesPerSec * f.Format.nBlockAlign;
        f.Format.cbSize = sizeof (WAVEFORMATEXTENSIBLE) - sizeof (WAVEFORMATEX);
        f.Samples.wValidBitsPerSample = 32;
        f.dwChannelMask = 0;
        f.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        return f;
    }

    //==============================================================================
    class WasapiStream final : public AudioStream
    {
    public:
        ~WasapiStream() override
        {
            stop();
            if (renderEvent)  CloseHandle (renderEvent);
            if (captureEvent) CloseHandle (captureEvent);
        }

        bool open (IMMDeviceEnumerator* e, const AudioStreamConfig& config, std::string& openError)
        {
            auto inDev = findDevice (e, config.inputDeviceId);
            auto outDev = findDevice (e, config.outputDeviceId);

            if (! config.inputDeviceId.empty() && ! inDev)   { openError = "The input device isn't connected"; return false; }
            if (! config.outputDeviceId.empty() && ! outDev) { openError = "The output device isn't connected"; return false; }
            if (! inDev && ! outDev)                          { openError = "No device chosen"; return false; }

            int outChans = 0, inChans = 0;
            double outRate = 0, inRate = 0;
            REFERENCE_TIME period = 0, minPeriod = 0;

            if (outDev && ! mixFormat (outDev.p, outChans, outRate, period, minPeriod)) { openError = "Couldn't read the output's format"; return false; }
            if (inDev && ! mixFormat (inDev.p, inChans, inRate, period, minPeriod))     { openError = "Couldn't read the input's format"; return false; }

            details.sampleRate = config.sampleRate > 0 ? config.sampleRate : (outDev ? outRate : inRate);
            details.bufferSize = config.bufferSize > 0 ? config.bufferSize : (int) (details.sampleRate * (double) period / 1.0e7);
            details.bufferSize = std::clamp (details.bufferSize, 16, 8192);

            const auto pick = [] (const std::vector<bool>& wanted, int available)
            {
                std::vector<int> chans;
                for (int i = 0; i < available; ++i)
                    if (wanted.empty() || (i < (int) wanted.size() && wanted[(size_t) i]))
                        chans.push_back (i);
                return chans;
            };

            details.inputChannels = pick (config.inputChannels, inChans);
            details.outputChannels = pick (config.outputChannels, outChans);
            numDeviceIns = inChans;
            numDeviceOuts = outChans;

            // Twice the block, at least the engine's period, so a block always fits
            const auto duration = std::max<REFERENCE_TIME> ((REFERENCE_TIME) (2.0e7 * details.bufferSize / details.sampleRate), 2 * period);
            const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

            if (outDev)
            {
                auto fmt = floatFormat (outChans, details.sampleRate);

                if (FAILED (outDev->Activate (__uuidof (IAudioClient), CLSCTX_ALL, nullptr, (void**) renderClient.put()))
                    || FAILED (renderClient->Initialize (AUDCLNT_SHAREMODE_SHARED, flags, duration, 0, &fmt.Format, nullptr)))
                {
                    openError = "The output device couldn't open at " + std::to_string ((int) details.sampleRate) + " Hz";
                    return false;
                }

                renderEvent = CreateEventW (nullptr, FALSE, FALSE, nullptr);
                renderClient->SetEventHandle (renderEvent);
                renderClient->GetBufferSize (&renderFrames);
                renderClient->GetService (__uuidof (IAudioRenderClient), (void**) render.put());

                REFERENCE_TIME latency = 0;
                renderClient->GetStreamLatency (&latency);
                details.outputLatency = (int) (latency * details.sampleRate / 1.0e7) + details.bufferSize;
            }

            if (inDev)
            {
                auto fmt = floatFormat (inChans, details.sampleRate);

                if (FAILED (inDev->Activate (__uuidof (IAudioClient), CLSCTX_ALL, nullptr, (void**) captureClient.put()))
                    || FAILED (captureClient->Initialize (AUDCLNT_SHAREMODE_SHARED, flags, duration, 0, &fmt.Format, nullptr)))
                {
                    openError = "The input device couldn't open at " + std::to_string ((int) details.sampleRate) + " Hz";
                    return false;
                }

                captureEvent = CreateEventW (nullptr, FALSE, FALSE, nullptr);
                captureClient->SetEventHandle (captureEvent);
                captureClient->GetService (__uuidof (IAudioCaptureClient), (void**) capture.put());

                REFERENCE_TIME latency = 0;
                captureClient->GetStreamLatency (&latency);
                details.inputLatency = (int) (latency * details.sampleRate / 1.0e7) + details.bufferSize * (outDev ? 2 : 1);
            }

            const auto block = (size_t) details.bufferSize;
            fifoCapacity = std::max<size_t> (block * 8, 16384);
            fifo.assign (fifoCapacity * (size_t) std::max (inChans, 1), 0.0f);
            inScratch.assign ((size_t) details.numInputs() * block, 0.0f);
            outScratch.assign ((size_t) details.numOutputs() * block, 0.0f);
            inPtrs.resize ((size_t) details.numInputs());
            outPtrs.resize ((size_t) details.numOutputs());
            for (size_t i = 0; i < inPtrs.size(); ++i)  inPtrs[i] = inScratch.data() + i * block;
            for (size_t i = 0; i < outPtrs.size(); ++i) outPtrs[i] = outScratch.data() + i * block;
            return true;
        }

        bool start (AudioCallback* cb) override
        {
            stop();
            callback = cb;
            position = 0;
            fifoRead = fifoWrite = 0;

            if (cb != nullptr)
                cb->audioStarting (details);

            if (renderClient)
            {
                // Start from silence, so the device has something to play
                BYTE* data = nullptr;
                if (SUCCEEDED (render->GetBuffer (renderFrames, &data)))
                    render->ReleaseBuffer (renderFrames, AUDCLNT_BUFFERFLAGS_SILENT);
            }

            if ((renderClient && FAILED (renderClient->Start())) || (captureClient && FAILED (captureClient->Start())))
            {
                error = "The device didn't start";
                if (renderClient)  renderClient->Stop();
                if (captureClient) captureClient->Stop();
                return false;
            }

            quit = false;
            running = true;
            thread = std::thread ([this] { run(); });
            return true;
        }

        void stop() override
        {
            if (! running)
                return;

            quit = true;
            if (renderEvent)  SetEvent (renderEvent);
            if (captureEvent) SetEvent (captureEvent);

            if (thread.joinable())
                thread.join();

            if (renderClient)  { renderClient->Stop();  renderClient->Reset(); }
            if (captureClient) { captureClient->Stop(); captureClient->Reset(); }

            running = false;

            if (callback != nullptr)
                callback->audioStopped();

            callback = nullptr;
        }

        bool isRunning() const override                 { return running; }
        const AudioStreamInfo& info() const override    { return details; }
        const std::string& lastError() const override   { return error; }
        int xruns() const override                      { return glitches.load(); }

    private:
        void run()
        {
            ComScope com;
            DWORD taskIndex = 0;
            HANDLE task = AvSetMmThreadCharacteristicsW (L"Pro Audio", &taskIndex);

            HANDLE waitOn = renderClient ? renderEvent : captureEvent;

            while (! quit.load())
            {
                if (WaitForSingleObject (waitOn, 1000) != WAIT_OBJECT_0 || quit.load())
                    continue;

                if (captureClient && ! drainCapture())
                    break;

                if (renderClient)
                {
                    if (! renderBlocks())
                        break;
                }
                else
                {
                    while (fifoWrite - fifoRead >= (std::uint64_t) details.bufferSize)
                        processBlock (nullptr);
                }
            }

            if (task != nullptr)
                AvRevertMmThreadCharacteristics (task);
        }

        /** Moves whatever the input has captured into the FIFO. False if the device went away. */
        bool drainCapture()
        {
            for (;;)
            {
                UINT32 packet = 0;
                HRESULT hr = capture->GetNextPacketSize (&packet);
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED) { deviceLost(); return false; }
                if (FAILED (hr) || packet == 0) return true;

                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = capture->GetBuffer (&data, &frames, &flags, nullptr, nullptr);
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED) { deviceLost(); return false; }
                if (FAILED (hr)) return true;

                if ((flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0)
                    glitches.fetch_add (1);

                const auto* samples = reinterpret_cast<const float*> (data);
                const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || samples == nullptr;

                for (UINT32 f = 0; f < frames; ++f)
                {
                    if (fifoWrite - fifoRead >= fifoCapacity)
                    {
                        ++fifoRead;                 // full: drop the oldest
                        glitches.fetch_add (1);
                    }

                    auto* slot = fifo.data() + (size_t) (fifoWrite % fifoCapacity) * (size_t) numDeviceIns;
                    for (int ch = 0; ch < numDeviceIns; ++ch)
                        slot[ch] = silent ? 0.0f : samples[(size_t) f * (size_t) numDeviceIns + (size_t) ch];
                    ++fifoWrite;
                }

                capture->ReleaseBuffer (frames);
            }
        }

        bool renderBlocks()
        {
            for (;;)
            {
                UINT32 padding = 0;
                const HRESULT hr = renderClient->GetCurrentPadding (&padding);
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED) { deviceLost(); return false; }
                if (FAILED (hr)) return true;

                if (renderFrames - padding < (UINT32) details.bufferSize)
                    return true;

                BYTE* data = nullptr;
                if (FAILED (render->GetBuffer ((UINT32) details.bufferSize, &data)))
                    return true;

                processBlock (reinterpret_cast<float*> (data));
                render->ReleaseBuffer ((UINT32) details.bufferSize, 0);
            }
        }

        void processBlock (float* interleavedOut)
        {
            const auto n = details.bufferSize;

            // Input, from the FIFO (silence until it has a block)
            const bool haveInput = fifoWrite - fifoRead >= (std::uint64_t) n;
            if (captureClient && ! haveInput && primed)
                glitches.fetch_add (1);

            primed = primed || haveInput;

            for (size_t i = 0; i < inPtrs.size(); ++i)
            {
                const int ch = details.inputChannels[i];
                for (int f = 0; f < n; ++f)
                    inPtrs[i][f] = haveInput ? fifo[(size_t) ((fifoRead + (std::uint64_t) f) % fifoCapacity) * (size_t) numDeviceIns + (size_t) ch] : 0.0f;
            }

            if (haveInput)
                fifoRead += (std::uint64_t) n;

            for (auto* p : outPtrs)
                std::fill (p, p + n, 0.0f);

            AudioTime time;
            time.samplePosition = position;
            time.outputHostTime = interleavedOut != nullptr ? HostTime::now() + (std::uint64_t) (details.outputLatency * 1.0e9 / details.sampleRate) : 0;

            if (callback != nullptr)
                callback->audioProcess (inPtrs.data(), (int) inPtrs.size(), outPtrs.data(), (int) outPtrs.size(), n, time);

            position += (std::uint64_t) n;

            if (interleavedOut != nullptr)
            {
                std::fill (interleavedOut, interleavedOut + (size_t) n * (size_t) numDeviceOuts, 0.0f);

                for (size_t i = 0; i < outPtrs.size(); ++i)
                {
                    const int ch = details.outputChannels[i];
                    for (int f = 0; f < n; ++f)
                        interleavedOut[(size_t) f * (size_t) numDeviceOuts + (size_t) ch] = outPtrs[i][f];
                }
            }
        }

        void deviceLost()
        {
            if (onDeviceChanged)
                onDeviceChanged();
        }

        AudioStreamInfo details;
        ComPtr<IAudioClient> renderClient, captureClient;
        ComPtr<IAudioRenderClient> render;
        ComPtr<IAudioCaptureClient> capture;
        HANDLE renderEvent = nullptr, captureEvent = nullptr;
        UINT32 renderFrames = 0;
        int numDeviceIns = 0, numDeviceOuts = 0;

        std::vector<float> fifo, inScratch, outScratch;
        std::vector<float*> inPtrs, outPtrs;
        std::size_t fifoCapacity = 0;
        std::uint64_t fifoRead = 0, fifoWrite = 0, position = 0;
        bool primed = false;

        AudioCallback* callback = nullptr;
        std::thread thread;
        std::atomic<bool> quit { false }, running { false };
        std::atomic<int> glitches { 0 };
        std::string error;
    };

    //==============================================================================
    class Notifications final : public IMMNotificationClient
    {
    public:
        explicit Notifications (std::function<void()> fn) : changed (std::move (fn)) {}

        ULONG STDMETHODCALLTYPE AddRef() override   { return (ULONG) ++refs; }
        ULONG STDMETHODCALLTYPE Release() override  { const auto r = --refs; if (r == 0) delete this; return (ULONG) r; }

        HRESULT STDMETHODCALLTYPE QueryInterface (REFIID iid, void** out) override
        {
            if (iid == __uuidof (IUnknown) || iid == __uuidof (IMMNotificationClient))
            {
                *out = static_cast<IMMNotificationClient*> (this);
                AddRef();
                return S_OK;
            }

            *out = nullptr;
            return E_NOINTERFACE;
        }

        HRESULT STDMETHODCALLTYPE OnDeviceStateChanged (LPCWSTR, DWORD) override                 { notify(); return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceAdded (LPCWSTR) override                               { notify(); return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceRemoved (LPCWSTR) override                             { notify(); return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged (EDataFlow, ERole role, LPCWSTR) override { if (role == eConsole) notify(); return S_OK; }
        HRESULT STDMETHODCALLTYPE OnPropertyValueChanged (LPCWSTR, const PROPERTYKEY) override   { return S_OK; }

        void detach()   { std::lock_guard<std::mutex> sl (lock); changed = nullptr; }

    private:
        void notify()   { std::lock_guard<std::mutex> sl (lock); if (changed) changed(); }

        std::atomic<long> refs { 1 };
        std::mutex lock;
        std::function<void()> changed;
    };

    class WasapiBackend final : public AudioBackend
    {
    public:
        WasapiBackend()
        {
            enumerator = makeEnumerator();

            if (enumerator)
            {
                notifications = new Notifications ([this] { if (onDevicesChanged) onDevicesChanged(); });
                enumerator->RegisterEndpointNotificationCallback (notifications);
            }
        }

        ~WasapiBackend() override
        {
            if (notifications != nullptr)
            {
                notifications->detach();
                if (enumerator)
                    enumerator->UnregisterEndpointNotificationCallback (notifications);
                notifications->Release();
            }
        }

        std::string name() const override   { return "Windows Audio"; }

        std::vector<AudioDeviceInfo> devices() override
        {
            ComScope scope;
            std::vector<AudioDeviceInfo> list;

            if (! enumerator)
                return list;

            for (auto flow : { eRender, eCapture })
            {
                const auto defaultDevice = defaultId (enumerator.p, flow);
                ComPtr<IMMDeviceCollection> collection;

                if (FAILED (enumerator->EnumAudioEndpoints (flow, DEVICE_STATE_ACTIVE, collection.put())))
                    continue;

                UINT count = 0;
                collection->GetCount (&count);

                for (UINT i = 0; i < count; ++i)
                {
                    ComPtr<IMMDevice> d;
                    if (FAILED (collection->Item (i, d.put())))
                        continue;

                    int channels = 0;
                    double rate = 0;
                    REFERENCE_TIME period = 0, minPeriod = 0;

                    if (! mixFormat (d.p, channels, rate, period, minPeriod) || channels <= 0)
                        continue;

                    AudioDeviceInfo info;
                    info.id = deviceId (d.p);
                    info.name = friendlyName (d.p);

                    for (int c = 1; c <= channels; ++c)
                        (flow == eRender ? info.outputChannelNames : info.inputChannelNames)
                            .push_back ((flow == eRender ? "Output channel " : "Input channel ") + std::to_string (c));

                    // Shared mode converts from any common rate to the device's own
                    info.sampleRates = { 44100.0, 48000.0, 88200.0, 96000.0 };
                    if (std::find (info.sampleRates.begin(), info.sampleRates.end(), rate) == info.sampleRates.end())
                        info.sampleRates.push_back (rate);
                    std::sort (info.sampleRates.begin(), info.sampleRates.end());

                    const int minFrames = std::max (16, (int) (rate * (double) minPeriod / 1.0e7));
                    info.bufferSizes = standardBufferSizes (minFrames, 4096);
                    info.currentSampleRate = rate;
                    info.currentBufferSize = (int) (rate * (double) period / 1.0e7);
                    info.isDefaultOutput = flow == eRender && info.id == defaultDevice;
                    info.isDefaultInput = flow == eCapture && info.id == defaultDevice;
                    list.push_back (std::move (info));
                }
            }

            return list;
        }

        std::unique_ptr<AudioStream> open (const AudioStreamConfig& config, std::string& error) override
        {
            ComScope scope;
            auto s = std::make_unique<WasapiStream>();

            if (! enumerator || ! s->open (enumerator.p, config, error))
                return {};

            return s;
        }

    private:
        ComScope com;
        ComPtr<IMMDeviceEnumerator> enumerator;
        Notifications* notifications = nullptr;
    };
}

std::unique_ptr<AudioBackend> createWasapiBackend()
{
    return std::make_unique<WasapiBackend>();
}

} // namespace elsewhere::io

#endif
