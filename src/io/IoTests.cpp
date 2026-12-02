// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "IoTests.h"
#include "AudioIo.h"
#include "HostTime.h"
#include "MidiIo.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined (__APPLE__)
 #include <CoreAudio/CoreAudio.h>
 #include <CoreFoundation/CoreFoundation.h>
#endif

namespace elsewhere::io::IoTests
{
namespace
{
    struct Checks
    {
        std::ostream& log;
        int failures = 0;

        void check (const std::string& what, bool ok, const std::string& detail = {})
        {
            log << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << (detail.empty() ? "" : "  (" + detail + ")") << std::endl;
            if (! ok) ++failures;
        }

        void note (const std::string& s)    { log << "NOTE " << s << std::endl; }
    };

    /** Waits up to `ms` for `done`, letting the main run loop deliver system notifications. */
    template <typename Fn>
    bool waitFor (Fn&& done, int ms)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds (ms);

        while (! done())
        {
            if (std::chrono::steady_clock::now() > until)
                return false;

           #if defined (__APPLE__)
            CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.01, true);
           #else
            std::this_thread::sleep_for (std::chrono::milliseconds (10));
           #endif
        }

        return true;
    }

    void sleepMs (int ms)   { waitFor ([] { return false; }, ms); }

    //==============================================================================
    void parserTests (Checks& c)
    {
        std::vector<std::vector<std::uint8_t>> got;
        MidiStreamParser p;
        auto collect = [&] (const std::uint8_t* d, std::size_t n) { got.emplace_back (d, d + n); };

        const std::uint8_t running[] = { 0x90, 60, 100, 62, 90, 0x80, 60, 0 };
        p.push (running, sizeof (running), collect);
        c.check ("parser: running status", got.size() == 3 && got[1] == std::vector<std::uint8_t> { 0x90, 62, 90 } && got[2][0] == 0x80);

        got.clear();
        const std::uint8_t realtime[] = { 0x90, 64, 0xf8, 127 };
        p.push (realtime, sizeof (realtime), collect);
        c.check ("parser: clock inside a note", got.size() == 2 && got[0] == std::vector<std::uint8_t> { 0xf8 } && got[1] == std::vector<std::uint8_t> { 0x90, 64, 127 });

        got.clear();
        std::vector<std::uint8_t> sysex { 0xf0 };
        for (int i = 0; i < 1000; ++i) sysex.push_back ((std::uint8_t) (i & 0x7f));
        sysex.push_back (0xf7);
        p.push (sysex.data(), 300, collect);
        const bool nothingYet = got.empty();
        p.push (sysex.data() + 300, sysex.size() - 300, collect);
        c.check ("parser: SysEx across packets", nothingYet && got.size() == 1 && got[0] == sysex);

        got.clear();
        const std::uint8_t cut[] = { 0xf0, 1, 2, 0x90, 1, 2, 0xc0, 5 };
        p.push (cut, sizeof (cut), collect);
        c.check ("parser: unterminated SysEx dropped, the rest kept", got.size() == 2 && got[0][0] == 0x90 && got[1] == std::vector<std::uint8_t> { 0xc0, 5 });

        got.clear();
        p.reset();
        const std::uint8_t stray[] = { 1, 2, 0xf7, 0xf6, 0xf2, 1, 2 };
        p.push (stray, sizeof (stray), collect);
        c.check ("parser: stray data ignored, system common kept", got.size() == 2 && got[0] == std::vector<std::uint8_t> { 0xf6 } && got[1].size() == 3);
    }

    //==============================================================================
    /** A stream the test drives by hand. */
    struct FakeStream : AudioStream
    {
        FakeStream (int ins, int outs, int block)
        {
            details.sampleRate = 48000;
            details.bufferSize = block;
            for (int i = 0; i < ins; ++i)  details.inputChannels.push_back (i);
            for (int i = 0; i < outs; ++i) details.outputChannels.push_back (i);
        }

        bool start (AudioCallback* c) override  { cb = c; return true; }
        void stop() override                    { cb = nullptr; }
        bool isRunning() const override         { return cb != nullptr; }
        const AudioStreamInfo& info() const override    { return details; }
        const std::string& lastError() const override   { return error; }
        int xruns() const override              { return 0; }

        void tick (float value)
        {
            const auto n = details.bufferSize;
            std::vector<std::vector<float>> ins ((size_t) details.numInputs(), std::vector<float> ((size_t) n, value));
            std::vector<std::vector<float>> outs ((size_t) details.numOutputs(), std::vector<float> ((size_t) n, 0.0f));
            std::vector<const float*> inP;
            std::vector<float*> outP;
            for (auto& v : ins)  inP.push_back (v.data());
            for (auto& v : outs) outP.push_back (v.data());

            if (cb != nullptr)
                cb->audioProcess (inP.data(), (int) inP.size(), outP.data(), (int) outP.size(), n, {});

            lastOut = outs.empty() ? 0.0f : outs[0][(size_t) n - 1];
        }

        AudioStreamInfo details;
        AudioCallback* cb = nullptr;
        std::string error;
        float lastOut = 0;
    };

    void duplexTests (Checks& c)
    {
        auto* in = new FakeStream (2, 0, 64);
        auto* out = new FakeStream (0, 2, 64);
        auto duplex = makeDuplexStream (std::unique_ptr<AudioStream> (in), std::unique_ptr<AudioStream> (out));

        struct Thru : AudioCallback
        {
            void audioStarting (const AudioStreamInfo& i) override  { started = i.numInputs() == 2 && i.numOutputs() == 2; }
            void audioStopped() override { stopped = true; }
            void audioProcess (const float* const* ins, int numIns, float* const* outs, int numOuts, int n, const AudioTime&) override
            {
                for (int ch = 0; ch < std::min (numIns, numOuts); ++ch)
                    std::memcpy (outs[ch], ins[ch], sizeof (float) * (size_t) n);
            }
            bool started = false, stopped = false;
        } thru;

        c.check ("duplex: starts with both sides' channels", duplex->start (&thru) && thru.started);

        // The input runs a block ahead; the output then gets its audio
        in->tick (0.5f);
        out->tick (0);
        const auto beforePrimed = out->lastOut;
        in->tick (0.5f);
        out->tick (0);
        in->tick (0.25f);
        out->tick (0);
        c.check ("duplex: input reaches the output callback", beforePrimed == 0.0f && out->lastOut == 0.5f, "got " + std::to_string (out->lastOut));

        // The input stalls: the output carries on (silence) and counts it
        for (int i = 0; i < 4; ++i) out->tick (0);
        c.check ("duplex: an input that falls behind is counted, not fatal", duplex->xruns() >= 1 && out->lastOut == 0.0f);

        duplex->stop();
        c.check ("duplex: stops", thru.stopped && ! duplex->isRunning());
    }

    void sizeTests (Checks& c)
    {
        auto sizes = standardBufferSizes (14, 4096);
        c.check ("buffer sizes in range", ! sizes.empty() && sizes.front() == 16 && sizes.back() == 4096);
        auto rates = standardSampleRates ({ { 44100, 48000 }, { 96000, 96000 }, { 12345, 12345 } });
        c.check ("sample rates from ranges", rates == std::vector<double> { 12345, 44100, 48000, 96000 });
    }

    //==============================================================================
    struct TimingCallback : AudioCallback
    {
        void audioStarting (const AudioStreamInfo& i) override   { info = i; started = true; }
        void audioStopped() override                             { stopped = true; }

        void audioProcess (const float* const*, int numIns, float* const* outs, int numOuts, int n, const AudioTime& t) override
        {
            const auto now = HostTime::now();

            if (count < (int) wall.size())
            {
                wall[(size_t) count] = now;
                outTimes[(size_t) count] = t.outputHostTime;
                sizes[(size_t) count] = n;
            }

            for (int ch = 0; ch < numOuts; ++ch)
                for (int i = 0; i < n; ++i)
                    if (outs[ch][i] != 0.0f) dirty = true;   // outputs arrive cleared

            insSeen = numIns;
            frames += (std::uint64_t) n;
            ++count;
        }

        AudioStreamInfo info;
        std::atomic<bool> started { false }, stopped { false };
        std::atomic<int> count { 0 }, insSeen { 0 };
        std::atomic<std::uint64_t> frames { 0 };
        bool dirty = false;
        std::vector<std::uint64_t> wall = std::vector<std::uint64_t> (4096), outTimes = std::vector<std::uint64_t> (4096);
        std::vector<int> sizes = std::vector<int> (4096);
    };

    void runFor (Checks& c, AudioBackend& backend, const AudioDeviceInfo& device, double rate, int block, bool withInput, const AudioDeviceInfo* inputDevice = nullptr)
    {
        AudioStreamConfig config;
        config.outputDeviceId = device.id;
        config.sampleRate = rate;
        config.bufferSize = block;
        if (withInput)
            config.inputDeviceId = inputDevice != nullptr ? inputDevice->id : device.id;

        const auto label = "'" + device.name + "' " + std::to_string ((int) rate) + "/" + std::to_string (block) + (withInput ? " duplex" : "");
        std::string error;
        auto stream = backend.open (config, error);
        c.check ("open " + label, stream != nullptr, error);
        if (stream == nullptr)
            return;

        const auto& info = stream->info();
        c.check ("runs at the rate asked for " + label, std::abs (info.sampleRate - rate) < 0.5, std::to_string (info.sampleRate));
        c.check ("reports latency " + label, info.outputLatency >= info.bufferSize,
                 "out " + std::to_string (info.outputLatency) + ", in " + std::to_string (info.inputLatency) + " samples");

        TimingCallback cb;
        c.check ("starts " + label, stream->start (&cb) && cb.started);
        sleepMs (1500);
        const auto stoppedAt = HostTime::now();
        stream->stop();

        const int n = std::min (cb.count.load(), (int) cb.wall.size());
        c.check ("callbacks arrive " + label, n > 10, std::to_string (n) + " callbacks");
        c.check ("stopped cleanly " + label, cb.stopped && ! stream->isRunning());

        if (n <= 10)
            return;

        // From the first buffer: a device that's just changed rate takes a moment to get going
        const double seconds = (double) (stoppedAt - cb.wall[0]) * 1.0e-9;
        const double expected = info.sampleRate * seconds;
        const double ratio = (double) (cb.frames.load() - (std::uint64_t) cb.sizes[0]) / expected;
        c.check ("render callback keeps time " + label, ratio > 0.9 && ratio < 1.05, "frames/expected = " + std::to_string (ratio));

        bool sameSize = true;
        for (int i = 0; i < n; ++i)
            sameSize = sameSize && cb.sizes[(size_t) i] == info.bufferSize;
        c.check ("every buffer is the size asked for " + label, sameSize, "asked " + std::to_string (info.bufferSize) + ", first " + std::to_string (cb.sizes[0]));

        // Late callbacks: the worst gap between two (after the first few, while the device settles)
        const double period = info.bufferSize / info.sampleRate;
        double worst = 0, sum = 0;
        for (int i = 5; i < n; ++i)
        {
            const double gap = (double) (cb.wall[(size_t) i] - cb.wall[(size_t) i - 1]) * 1.0e-9;
            worst = std::max (worst, gap);
            sum += gap;
        }
        const double mean = sum / std::max (1, n - 5);
        c.check ("callback period matches the buffer " + label, std::abs (mean - period) / period < 0.1,
                 "mean " + std::to_string (mean * 1000) + " ms, buffer " + std::to_string (period * 1000) + " ms, worst " + std::to_string (worst * 1000) + " ms");

        bool monotonic = true, haveTimes = false;
        for (int i = 1; i < n; ++i)
            if (cb.outTimes[(size_t) i] != 0)
            {
                haveTimes = true;
                monotonic = monotonic && cb.outTimes[(size_t) i] > cb.outTimes[(size_t) i - 1];
            }
        c.check ("output times move forward " + label, ! haveTimes || monotonic, haveTimes ? "" : "this backend gives none");
        c.check ("outputs arrive cleared " + label, ! cb.dirty);

        if (withInput)
            c.check ("input channels reach the callback " + label, cb.insSeen.load() == info.numInputs() && info.numInputs() > 0,
                     std::to_string (cb.insSeen.load()) + " inputs");

        c.note ("xruns " + label + ": " + std::to_string (stream->xruns()));
    }

    void audioTests (Checks& c)
    {
        auto backends = AudioBackend::createAll();
        c.check ("this system has an audio backend", ! backends.empty());

        for (auto& backend : backends)
        {
            auto devices = backend->devices();
            c.check (backend->name() + " lists devices", ! devices.empty(), std::to_string (devices.size()) + " devices");

            const AudioDeviceInfo* out = nullptr;
            const AudioDeviceInfo* in = nullptr;

            for (auto& d : devices)
            {
                c.note (backend->name() + ": " + d.name + "  in " + std::to_string (d.numInputs()) + ", out " + std::to_string (d.numOutputs())
                        + ", " + std::to_string ((int) d.currentSampleRate) + " Hz / " + std::to_string (d.currentBufferSize)
                        + (d.isDefaultOutput ? "  [default out]" : "") + (d.isDefaultInput ? "  [default in]" : ""));

                if (d.isDefaultOutput) out = &d;
                if (d.isDefaultInput)  in = &d;
            }

            bool idsUnique = true;
            for (size_t i = 0; i < devices.size(); ++i)
                for (size_t j = i + 1; j < devices.size(); ++j)
                    idsUnique = idsUnique && devices[i].id != devices[j].id;
            c.check (backend->name() + ": device IDs are unique", idsUnique);

            if (out == nullptr)
                for (auto& d : devices)
                    if (d.numOutputs() > 0) { out = &d; break; }

            if (out == nullptr)
            {
                c.note ("no output device: skipping open/close and timing");
                continue;
            }

            c.check ("the output offers rates and buffer sizes", ! out->sampleRates.empty() && ! out->bufferSizes.empty());

            const double original = out->currentSampleRate;
            const double rate = std::find (out->sampleRates.begin(), out->sampleRates.end(), 48000.0) != out->sampleRates.end() ? 48000.0 : out->sampleRates.back();
            runFor (c, *backend, *out, rate, 256, false);

            // Open and close again, at another rate and size
            const double other = std::find (out->sampleRates.begin(), out->sampleRates.end(), 44100.0) != out->sampleRates.end() ? 44100.0 : rate;
            runFor (c, *backend, *out, other, 128, false);

            for (int i = 0; i < 5; ++i)
            {
                std::string error;
                AudioStreamConfig config;
                config.outputDeviceId = out->id;
                config.bufferSize = 512;
                auto s = backend->open (config, error);
                TimingCallback cb;
                const bool ok = s != nullptr && s->start (&cb);
                if (s) s->stop();
                if (! ok) { c.check ("opens and closes repeatedly", false, error); break; }
                if (i == 4) c.check ("opens and closes repeatedly", true);
            }

            // Input and output together: one device, or two (which the duplex FIFO joins)
            if (in != nullptr)
                runFor (c, *backend, *out, rate, 256, true, in);

            // Put the device back the way we found it
            AudioStreamConfig restore;
            restore.outputDeviceId = out->id;
            restore.sampleRate = original;
            std::string error;
            backend->open (restore, error);
        }
    }

    //==============================================================================
   #if defined (__APPLE__)
    /** A private aggregate device on top of the default output: makes a device appear and
        disappear, as plugging an interface in and out does. */
    struct TemporaryDevice
    {
        explicit TemporaryDevice (const std::string& subDeviceUid)
        {
            auto str = [] (const char* s) { return CFStringCreateWithCString (nullptr, s, kCFStringEncodingUTF8); };
            auto uid = str (uidText), name = str ("Elsewhere Test Device"), sub = str (subDeviceUid.c_str());
            int isPrivate = 1;
            auto privateNum = CFNumberCreate (nullptr, kCFNumberIntType, &isPrivate);

            const void* subKeys[] = { CFSTR (kAudioSubDeviceUIDKey) };
            const void* subValues[] = { sub };
            auto subDict = CFDictionaryCreate (nullptr, subKeys, subValues, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            const void* subs[] = { subDict };
            auto subList = CFArrayCreate (nullptr, subs, 1, &kCFTypeArrayCallBacks);

            const void* keys[] = { CFSTR (kAudioAggregateDeviceUIDKey), CFSTR (kAudioAggregateDeviceNameKey),
                                   CFSTR (kAudioAggregateDeviceIsPrivateKey), CFSTR (kAudioAggregateDeviceSubDeviceListKey) };
            const void* values[] = { uid, name, privateNum, subList };
            auto desc = CFDictionaryCreate (nullptr, keys, values, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

            if (AudioHardwareCreateAggregateDevice (desc, &device) != noErr)
                device = kAudioObjectUnknown;

            for (CFTypeRef r : { (CFTypeRef) desc, (CFTypeRef) subList, (CFTypeRef) subDict, (CFTypeRef) privateNum, (CFTypeRef) sub, (CFTypeRef) name, (CFTypeRef) uid })
                CFRelease (r);
        }

        ~TemporaryDevice()      { remove(); }

        void remove()
        {
            if (device != kAudioObjectUnknown)
                AudioHardwareDestroyAggregateDevice (device);
            device = kAudioObjectUnknown;
        }

        static constexpr const char* uidText = "com.fuzzllc.elsewhere.io-test";
        AudioObjectID device = kAudioObjectUnknown;
    };

    void hotPlugTests (Checks& c)
    {
        auto backends = AudioBackend::createAll();
        if (backends.empty())
            return;

        auto& backend = *backends.front();
        std::string outUid;
        for (auto& d : backend.devices())
            if (d.isDefaultOutput)
                outUid = d.id;

        if (outUid.empty())
        {
            c.note ("no default output: skipping hot-plug");
            return;
        }

        std::atomic<int> changes { 0 };
        backend.onDevicesChanged = [&changes] { ++changes; };

        auto listed = [&backend]
        {
            for (auto& d : backend.devices())
                if (d.id == TemporaryDevice::uidText)
                    return true;
            return false;
        };

        auto temp = std::make_unique<TemporaryDevice> (outUid);
        if (temp->device == kAudioObjectUnknown)
        {
            c.note ("couldn't make a temporary device: skipping hot-plug");
            return;
        }

        c.check ("hot-plug: a new device is announced", waitFor ([&] { return changes.load() > 0; }, 3000));
        c.check ("hot-plug: and listed", waitFor (listed, 3000));

        // Open it, then pull it out from under the running stream
        AudioStreamConfig config;
        config.outputDeviceId = TemporaryDevice::uidText;
        config.bufferSize = 256;
        std::string error;
        auto stream = backend.open (config, error);
        c.check ("hot-plug: the new device opens", stream != nullptr, error);

        std::atomic<bool> lost { false };
        TimingCallback cb;
        if (stream != nullptr)
        {
            stream->onDeviceChanged = [&lost] { lost = true; };
            stream->start (&cb);
            waitFor ([&] { return cb.count.load() > 5; }, 2000);
        }

        changes = 0;
        temp->remove();

        c.check ("hot-plug: removing it is announced", waitFor ([&] { return changes.load() > 0; }, 3000));
        c.check ("hot-plug: and it's gone from the list", waitFor ([&] { return ! listed(); }, 3000));

        if (stream != nullptr)
        {
            c.check ("hot-plug: the open stream hears it's gone", waitFor ([&] { return lost.load(); }, 3000));
            stream->stop();
            stream.reset();
        }

        backend.onDevicesChanged = nullptr;
    }
   #endif

    //==============================================================================
    void midiTests (Checks& c)
    {
        auto midi = MidiBackend::create();
        c.check ("this system has MIDI", midi != nullptr);
        if (midi == nullptr)
            return;

        for (auto& p : midi->inputs())
            c.note ("MIDI in: " + p.name + "  [" + p.id + "]" + (p.isVirtual ? " virtual" : "") + (p.isNetwork ? " network" : ""));
        for (auto& p : midi->outputs())
            c.note ("MIDI out: " + p.name + "  [" + p.id + "]" + (p.isVirtual ? " virtual" : "") + (p.isNetwork ? " network" : ""));

        if (! midi->supportsVirtualPorts())
        {
            c.note ("no virtual ports here: skipping the MIDI loopback");
            return;
        }

        std::atomic<int> changes { 0 };
        midi->onPortsChanged = [&changes] { ++changes; };

        struct Received
        {
            std::mutex lock;
            std::vector<std::pair<std::vector<std::uint8_t>, std::uint64_t>> messages;

            void add (const std::uint8_t* d, std::size_t n, std::uint64_t t)
            {
                std::lock_guard<std::mutex> sl (lock);
                messages.emplace_back (std::vector<std::uint8_t> (d, d + n), t);
            }

            size_t size()   { std::lock_guard<std::mutex> sl (lock); return messages.size(); }
        };

        // A port Elsewhere publishes, read back through the ordinary input list (as another app
        // would see it): a hot-plug, timestamped input and SysEx in one
        std::string error;
        auto published = midi->createVirtualOutput ("Elsewhere Loopback", error);
        c.check ("MIDI: publishes a port", published != nullptr, error);
        if (published == nullptr)
            return;

        c.check ("MIDI: a new port is announced", waitFor ([&] { return changes.load() > 0; }, 3000));

        std::string id;
        waitFor ([&]
        {
            for (auto& p : midi->inputs())
                if (p.name == "Elsewhere Loopback")
                    id = p.id;
            return ! id.empty();
        }, 3000);
        c.check ("MIDI: the port is listed as an input", ! id.empty());
        c.check ("MIDI: with the ID it was given", id == published->info().id, id + " vs " + published->info().id);

        Received received;
        auto input = midi->openInput (id, [&received] (const std::uint8_t* d, std::size_t n, std::uint64_t t) { received.add (d, n, t); }, error);
        c.check ("MIDI: opens the input", input != nullptr, error);
        if (input == nullptr)
            return;

        input->start();

        const std::uint8_t note[] = { 0x90, 60, 100, 0x80, 60, 0 };
        std::vector<std::uint8_t> sysex { 0xf0, 0x7d };
        for (int i = 0; i < 2000; ++i) sysex.push_back ((std::uint8_t) (i % 128));
        sysex.push_back (0xf7);

        const auto sent = HostTime::now();
        published->send (note, sizeof (note));
        published->send (sysex.data(), sysex.size());

        c.check ("MIDI loopback: messages arrive", waitFor ([&] { return received.size() >= 3; }, 2000), std::to_string (received.size()) + " messages");

        {
            std::lock_guard<std::mutex> sl (received.lock);
            auto& m = received.messages;

            c.check ("MIDI loopback: note on and off intact", m.size() >= 2 && m[0].first == std::vector<std::uint8_t> { 0x90, 60, 100 }
                                                                && m[1].first == std::vector<std::uint8_t> { 0x80, 60, 0 });
            c.check ("MIDI loopback: SysEx intact", m.size() >= 3 && m[2].first == sysex, m.size() >= 3 ? std::to_string (m[2].first.size()) + " bytes" : "");

            if (! m.empty())
            {
                const auto latency = (double) ((std::int64_t) m[0].second - (std::int64_t) sent) * 1.0e-6;
                c.check ("MIDI loopback: timestamped when sent", latency >= -1.0 && latency < 20.0, std::to_string (latency) + " ms");
            }
        }

        // The other way: a port Elsewhere listens on, sent to through the output list
        Received toUs;
        auto listening = midi->createVirtualInput ("Elsewhere Loopback In", [&toUs] (const std::uint8_t* d, std::size_t n, std::uint64_t t) { toUs.add (d, n, t); }, error);
        c.check ("MIDI: publishes an input port", listening != nullptr, error);

        if (listening != nullptr)
        {
            listening->start();
            std::string outId;
            waitFor ([&]
            {
                for (auto& p : midi->outputs())
                    if (p.name == "Elsewhere Loopback In")
                        outId = p.id;
                return ! outId.empty();
            }, 3000);

            auto output = midi->openOutput (outId, error);
            c.check ("MIDI: opens the output", output != nullptr, error);

            if (output != nullptr)
            {
                const std::uint8_t cc[] = { 0xb3, 7, 99 };
                output->send (cc, sizeof (cc));
                c.check ("MIDI loopback: output reaches the port", waitFor ([&] { return toUs.size() >= 1; }, 2000)
                                                                    && toUs.messages[0].first == std::vector<std::uint8_t> { 0xb3, 7, 99 });
            }
        }

        input.reset();
        changes = 0;
        published.reset();
        c.check ("MIDI: removing a port is announced", waitFor ([&] { return changes.load() > 0; }, 3000));
        midi->onPortsChanged = nullptr;
    }
}

int run (std::ostream& log)
{
    Checks c { log };
    parserTests (c);
    sizeTests (c);
    duplexTests (c);
    audioTests (c);
   #if defined (__APPLE__)
    hotPlugTests (c);
   #endif
    midiTests (c);
    log << "IO TESTS: " << c.failures << " failures" << std::endl;
    return c.failures;
}

} // namespace elsewhere::io::IoTests
