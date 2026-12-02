// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace elsewhere::io
{
//==============================================================================
/** A MIDI port as the system lists it. */
struct MidiPortInfo
{
    /** Stable across launches and reconnections: CoreMIDI's unique ID, Windows' device
        interface path. */
    std::string id;
    std::string name;

    /** A port another app made (rather than hardware), and a network session port. Apps
        such as Somewhere reach Elsewhere through these. */
    bool isVirtual = false, isNetwork = false;
};

/** Called with one complete MIDI 1.0 message (a whole SysEx included) and the HostTime, in
    nanoseconds, it arrived at. Runs on the system's MIDI thread: hand it on quickly. */
using MidiReceiver = std::function<void (const std::uint8_t* data, std::size_t size, std::uint64_t hostTime)>;

//==============================================================================
class MidiInputPort
{
public:
    virtual ~MidiInputPort() = default;

    /** Messages flow to the receiver between start and stop. */
    virtual void start() = 0;
    virtual void stop() = 0;

    virtual const MidiPortInfo& info() const = 0;
};

class MidiOutputPort
{
public:
    virtual ~MidiOutputPort() = default;

    /** Sends one or more complete messages now. Any thread; not real-time safe on every
        platform (WinMM can block briefly). */
    virtual bool send (const std::uint8_t* data, std::size_t size) = 0;

    virtual const MidiPortInfo& info() const = 0;
};

//==============================================================================
/** The system's MIDI. */
class MidiBackend
{
public:
    virtual ~MidiBackend() = default;

    /** CoreMIDI on a Mac, Windows MIDI (WinMM) on Windows. Null where there's none. */
    static std::unique_ptr<MidiBackend> create();

    virtual std::string name() const = 0;

    virtual std::vector<MidiPortInfo> inputs() = 0;
    virtual std::vector<MidiPortInfo> outputs() = 0;

    virtual std::unique_ptr<MidiInputPort> openInput (const std::string& id, MidiReceiver, std::string& error) = 0;
    virtual std::unique_ptr<MidiOutputPort> openOutput (const std::string& id, std::string& error) = 0;

    /** Ports this app publishes for other apps to connect to (a Mac only). */
    virtual bool supportsVirtualPorts() const   { return false; }
    virtual std::unique_ptr<MidiInputPort> createVirtualInput (const std::string& name, MidiReceiver, std::string& error);
    virtual std::unique_ptr<MidiOutputPort> createVirtualOutput (const std::string& name, std::string& error);

    /** Called (on any thread) when ports come and go. */
    std::function<void()> onPortsChanged;
};

//==============================================================================
/**
    Turns a raw MIDI byte stream (as CoreMIDI packets and serial-style drivers deliver it) into
    complete messages: running status, real-time bytes in the middle of other messages and
    SysEx split across packets are all handled.
*/
class MidiStreamParser
{
public:
    explicit MidiStreamParser (std::size_t maxSysExBytes = 1 << 20) : maxSysEx (maxSysExBytes) { sysex.reserve (256); }

    template <typename Fn>  // Fn (const uint8_t*, size_t)
    void push (const std::uint8_t* data, std::size_t size, Fn&& deliver)
    {
        for (std::size_t i = 0; i < size; ++i)
        {
            const auto b = data[i];

            if (b >= 0xf8)                      // real time: passes straight through
            {
                deliver (&b, 1);
                continue;
            }

            if (inSysEx)
            {
                if (b == 0xf7)
                {
                    sysex.push_back (b);
                    deliver (sysex.data(), sysex.size());
                    sysex.clear();
                    inSysEx = false;
                    continue;
                }

                if (b < 0x80)
                {
                    if (sysex.size() < maxSysEx)
                        sysex.push_back (b);
                    continue;
                }

                // A status byte ends an unterminated SysEx: drop it and carry on with this one
                sysex.clear();
                inSysEx = false;
            }

            if (b == 0xf7)                      // an end of SysEx with no start: ignore
                continue;

            if (b == 0xf0)
            {
                inSysEx = true;
                sysex.clear();
                sysex.push_back (b);
                status = 0;
                continue;
            }

            if (b >= 0x80)
            {
                status = b;
                count = 0;
                needed = dataBytesFor (b);

                if (b >= 0xf0)                  // system common: no running status after it
                {
                    if (needed == 0)
                    {
                        deliver (&b, 1);
                        status = 0;
                    }
                }

                if (needed == 0 && b < 0xf0)
                    status = 0;

                continue;
            }

            if (status == 0)                    // data with no status: ignore
                continue;

            bytes[1 + count++] = b;

            if (count == needed)
            {
                bytes[0] = status;
                deliver (bytes, (std::size_t) needed + 1);
                count = 0;

                if (status >= 0xf0)
                    status = 0;
            }
        }
    }

    void reset() noexcept   { status = 0; count = 0; inSysEx = false; sysex.clear(); }

    /** How many data bytes follow a status byte. */
    static int dataBytesFor (std::uint8_t status) noexcept
    {
        switch (status & 0xf0)
        {
            case 0x80: case 0x90: case 0xa0: case 0xb0: case 0xe0:  return 2;
            case 0xc0: case 0xd0:                                   return 1;
            default: break;
        }

        switch (status)
        {
            case 0xf1: case 0xf3:   return 1;
            case 0xf2:              return 2;
            default:                return 0;
        }
    }

private:
    std::uint8_t status = 0, bytes[3] {};
    int count = 0, needed = 0;
    bool inSysEx = false;
    std::vector<std::uint8_t> sysex;
    std::size_t maxSysEx;
};

} // namespace elsewhere::io
