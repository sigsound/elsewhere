// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

// Windows MIDI through WinMM, which every Windows version has. Windows MIDI Services (the new
// MIDI 2.0 stack) can follow as a second backend once it ships in Windows by default.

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
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#if defined (_MSC_VER)
 #pragma comment (lib, "winmm.lib")
#endif

#ifndef DRV_QUERYDEVICEINTERFACE
 #define DRV_QUERYDEVICEINTERFACE     (DRV_RESERVED + 12)
 #define DRV_QUERYDEVICEINTERFACESIZE (DRV_RESERVED + 13)
#endif

namespace elsewhere::io
{
namespace
{
    std::string toUtf8 (const wchar_t* w)
    {
        if (w == nullptr || *w == 0)
            return {};

        const int n = WideCharToMultiByte (CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        std::string s ((size_t) std::max (n - 1, 0), '\0');
        WideCharToMultiByte (CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
        return s;
    }

    // Port IDs are each port's device interface path (falling back to its name), with "-2", "-3"
    // after repeats: the same convention JUCE uses on Windows, so saved routings carry over.
    template <bool isInput>
    std::vector<MidiPortInfo> listPorts()
    {
        std::vector<MidiPortInfo> ports;
        const UINT count = isInput ? midiInGetNumDevs() : midiOutGetNumDevs();

        for (UINT i = 0; i < count; ++i)
        {
            std::wstring name;

            if constexpr (isInput)
            {
                MIDIINCAPSW caps {};
                if (midiInGetDevCapsW (i, &caps, sizeof (caps)) != MMSYSERR_NOERROR)
                    continue;
                name = caps.szPname;
            }
            else
            {
                MIDIOUTCAPSW caps {};
                if (midiOutGetDevCapsW (i, &caps, sizeof (caps)) != MMSYSERR_NOERROR)
                    continue;
                name = caps.szPname;
            }

            ULONG size = 0;
            WCHAR iface[512] {};
            std::string id;

            const auto message = [&] (UINT msg, DWORD_PTR a, DWORD_PTR b)
            {
                if constexpr (isInput) return midiInMessage ((HMIDIIN) (UINT_PTR) i, msg, a, b);
                else                   return midiOutMessage ((HMIDIOUT) (UINT_PTR) i, msg, a, b);
            };

            if (message (DRV_QUERYDEVICEINTERFACESIZE, (DWORD_PTR) &size, 0) == MMSYSERR_NOERROR
                && size > 0 && size < sizeof (iface)
                && message (DRV_QUERYDEVICEINTERFACE, (DWORD_PTR) iface, sizeof (iface)) == MMSYSERR_NOERROR)
                id = toUtf8 (iface);

            MidiPortInfo p;
            p.name = toUtf8 (name.c_str());
            p.id = id.empty() ? p.name : id;
            ports.push_back (std::move (p));
        }

        for (auto field : { &MidiPortInfo::id, &MidiPortInfo::name })
        {
            std::map<std::string, int> seen;
            for (auto& p : ports)
                if (const auto n = ++seen[p.*field]; n > 1)
                    p.*field += "-" + std::to_string (n);
        }

        return ports;
    }

    template <bool isInput>
    int indexOf (const std::string& id)
    {
        auto ports = listPorts<isInput>();
        for (size_t i = 0; i < ports.size(); ++i)
            if (ports[i].id == id)
                return (int) i;
        return -1;
    }

    //==============================================================================
    class WinMidiInput final : public MidiInputPort
    {
    public:
        WinMidiInput (MidiPortInfo i, MidiReceiver r) : details (std::move (i)), receiver (std::move (r)) {}

        ~WinMidiInput() override
        {
            stop();

            if (handle != nullptr)
            {
                midiInReset (handle);

                for (auto& h : headers)
                    midiInUnprepareHeader (handle, &h.header, sizeof (MIDIHDR));

                midiInClose (handle);
            }
        }

        bool open (UINT index, std::string& error)
        {
            if (midiInOpen (&handle, index, (DWORD_PTR) &WinMidiInput::callback, (DWORD_PTR) this, CALLBACK_FUNCTION) != MMSYSERR_NOERROR)
            {
                handle = nullptr;
                error = "Couldn't open " + details.name + " (another app may be using it)";
                return false;
            }

            for (auto& h : headers)
            {
                h.header.lpData = h.data.data();
                h.header.dwBufferLength = (DWORD) h.data.size();
                midiInPrepareHeader (handle, &h.header, sizeof (MIDIHDR));
                midiInAddBuffer (handle, &h.header, sizeof (MIDIHDR));
            }

            return true;
        }

        void start() override
        {
            if (handle != nullptr && ! started)
            {
                startTime = HostTime::now();
                started = midiInStart (handle) == MMSYSERR_NOERROR;
            }
        }

        void stop() override
        {
            if (handle != nullptr && started)
            {
                midiInStop (handle);
                started = false;
            }
        }

        const MidiPortInfo& info() const override   { return details; }

    private:
        static void CALLBACK callback (HMIDIIN, UINT msg, DWORD_PTR instance, DWORD_PTR p1, DWORD_PTR p2)
        {
            auto& self = *reinterpret_cast<WinMidiInput*> (instance);

            if (msg == MIM_DATA)
            {
                const std::uint8_t bytes[3] = { (std::uint8_t) (p1 & 0xff), (std::uint8_t) ((p1 >> 8) & 0xff), (std::uint8_t) ((p1 >> 16) & 0xff) };
                const auto size = bytes[0] >= 0xf8 ? 1 : 1 + MidiStreamParser::dataBytesFor (bytes[0]);

                if (bytes[0] >= 0x80)
                    self.receiver (bytes, (std::size_t) size, self.timeOf ((DWORD) p2));
            }
            else if (msg == MIM_LONGDATA)
            {
                auto* hdr = reinterpret_cast<MIDIHDR*> (p1);

                if (hdr->dwBytesRecorded > 0 && self.started)
                {
                    const auto time = self.timeOf ((DWORD) p2);
                    self.sysex.push (reinterpret_cast<const std::uint8_t*> (hdr->lpData), hdr->dwBytesRecorded,
                                     [&] (const std::uint8_t* d, std::size_t n) { self.receiver (d, n, time); });
                }

                if (self.started)
                    midiInAddBuffer (self.handle, hdr, sizeof (MIDIHDR));   // back in the queue for the next one
            }
        }

        /** WinMM stamps milliseconds since midiInStart. */
        std::uint64_t timeOf (DWORD ms) const
        {
            const auto t = startTime + (std::uint64_t) ms * 1000000ull;
            return std::min (t, HostTime::now());
        }

        struct Header
        {
            MIDIHDR header {};
            std::array<char, 4096> data {};
        };

        MidiPortInfo details;
        MidiReceiver receiver;
        MidiStreamParser sysex;
        HMIDIIN handle = nullptr;
        std::array<Header, 4> headers;
        std::uint64_t startTime = 0;
        std::atomic<bool> started { false };
    };

    class WinMidiOutput final : public MidiOutputPort
    {
    public:
        explicit WinMidiOutput (MidiPortInfo i) : details (std::move (i)) {}

        ~WinMidiOutput() override
        {
            if (handle != nullptr)
            {
                midiOutReset (handle);
                midiOutClose (handle);
            }
        }

        bool open (UINT index, std::string& error)
        {
            if (midiOutOpen (&handle, index, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
            {
                handle = nullptr;
                error = "Couldn't open " + details.name + " (another app may be using it)";
                return false;
            }

            return true;
        }

        bool send (const std::uint8_t* data, std::size_t size) override
        {
            std::lock_guard<std::mutex> sl (lock);
            bool ok = true;

            parser.push (data, size, [&] (const std::uint8_t* m, std::size_t n)
            {
                if (m[0] == 0xf0)
                {
                    ok = sendLong (m, n) && ok;
                    return;
                }

                DWORD packed = 0;
                for (std::size_t i = 0; i < std::min<std::size_t> (n, 3); ++i)
                    packed |= (DWORD) m[i] << (8 * i);

                ok = midiOutShortMsg (handle, packed) == MMSYSERR_NOERROR && ok;
            });

            return ok;
        }

        const MidiPortInfo& info() const override   { return details; }

    private:
        bool sendLong (const std::uint8_t* m, std::size_t n)
        {
            std::vector<char> copy (m, m + n);
            MIDIHDR h {};
            h.lpData = copy.data();
            h.dwBufferLength = (DWORD) n;
            h.dwBytesRecorded = (DWORD) n;

            if (midiOutPrepareHeader (handle, &h, sizeof (h)) != MMSYSERR_NOERROR)
                return false;

            bool ok = midiOutLongMsg (handle, &h, sizeof (h)) == MMSYSERR_NOERROR;

            // Wait for the driver to finish with it (a second at most)
            for (int i = 0; ok && (h.dwFlags & MHDR_DONE) == 0 && i < 1000; ++i)
                Sleep (1);

            midiOutUnprepareHeader (handle, &h, sizeof (h));
            return ok;
        }

        MidiPortInfo details;
        HMIDIOUT handle = nullptr;
        std::mutex lock;
        MidiStreamParser parser;
    };

    //==============================================================================
    class WinMidiBackend final : public MidiBackend
    {
    public:
        // WinMM doesn't say when ports come and go, so a thread looks every two seconds
        WinMidiBackend() : watcher ([this] { watch(); }) {}

        ~WinMidiBackend() override
        {
            {
                std::lock_guard<std::mutex> sl (watchLock);
                quit = true;
            }

            wake.notify_all();
            watcher.join();
        }

        std::string name() const override   { return "Windows MIDI"; }

        std::vector<MidiPortInfo> inputs() override     { return listPorts<true>(); }
        std::vector<MidiPortInfo> outputs() override    { return listPorts<false>(); }

        std::unique_ptr<MidiInputPort> openInput (const std::string& id, MidiReceiver receiver, std::string& error) override
        {
            const auto index = indexOf<true> (id);
            if (index < 0) { error = "The MIDI input isn't connected"; return {}; }

            auto in = std::make_unique<WinMidiInput> (listPorts<true>()[(size_t) index], std::move (receiver));
            if (! in->open ((UINT) index, error))
                return {};
            return in;
        }

        std::unique_ptr<MidiOutputPort> openOutput (const std::string& id, std::string& error) override
        {
            const auto index = indexOf<false> (id);
            if (index < 0) { error = "The MIDI output isn't connected"; return {}; }

            auto out = std::make_unique<WinMidiOutput> (listPorts<false>()[(size_t) index]);
            if (! out->open ((UINT) index, error))
                return {};
            return out;
        }

    private:
        void watch()
        {
            auto snapshot = [] { return std::make_pair (midiInGetNumDevs(), midiOutGetNumDevs()); };
            auto last = snapshot();
            std::unique_lock<std::mutex> sl (watchLock);

            while (! wake.wait_for (sl, std::chrono::seconds (2), [this] { return quit; }))
            {
                const auto now = snapshot();

                if (now != last)
                {
                    last = now;
                    if (onPortsChanged)
                        onPortsChanged();
                }
            }
        }

        std::mutex watchLock;
        std::condition_variable wake;
        bool quit = false;
        std::thread watcher;
    };
}

std::unique_ptr<MidiBackend> createWinMidiBackend()
{
    return std::make_unique<WinMidiBackend>();
}

} // namespace elsewhere::io

#endif
