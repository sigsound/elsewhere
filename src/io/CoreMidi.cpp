// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

// The CoreMIDI backend. Uses the MIDI 1.0 packet-list API, which every macOS Elsewhere runs on has
// (the newer event-list API needs macOS 11).

#if defined (__APPLE__)

#include "Backends.h"
#include "HostTime.h"

#include <CoreMIDI/CoreMIDI.h>

#include <algorithm>
#include <cctype>
#include <atomic>
#include <cstring>
#include <mutex>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace elsewhere::io
{
namespace
{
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

    CFStringRef makeCFString (const std::string& s)
    {
        return CFStringCreateWithCString (kCFAllocatorDefault, s.c_str(), kCFStringEncodingUTF8);
    }

    std::string stringProperty (MIDIObjectRef obj, CFStringRef prop)
    {
        CFStringRef s = nullptr;

        if (MIDIObjectGetStringProperty (obj, prop, &s) != noErr || s == nullptr)
            return {};

        auto result = toString (s);
        CFRelease (s);
        return result;
    }

    struct NameAndId
    {
        std::string name, id;
        bool empty() const { return name.empty() && id.empty(); }
    };

    NameAndId objectInfo (MIDIObjectRef obj)
    {
        NameAndId r;
        r.name = stringProperty (obj, kMIDIPropertyName);

        SInt32 uid = 0;
        if (MIDIObjectGetIntegerProperty (obj, kMIDIPropertyUniqueID, &uid) == noErr)
            r.id = std::to_string (uid);

        return r;
    }

    MIDIEntityRef entityOf (MIDIEndpointRef ep)
    {
        MIDIEntityRef e = 0;
        MIDIEndpointGetEntity (ep, &e);
        return e;
    }

    MIDIDeviceRef deviceOf (MIDIEntityRef entity)
    {
        MIDIDeviceRef d = 0;
        if (entity != 0)
            MIDIEntityGetDevice (entity, &d);
        return d;
    }

    // Port names and IDs follow the convention JUCE's CoreMIDI code uses, so ports Elsewhere
    // saved before (track inputs, control surface ports) are still recognised.
    NameAndId endpointInfo (MIDIEndpointRef endpoint, bool isExternal)
    {
        const auto entity = entityOf (endpoint);
        auto result = objectInfo (endpoint);

        if (entity == 0)
            return result;      // virtual

        if (result.empty())
            result = objectInfo (entity);

        const auto device = deviceOf (entity);
        if (device == 0)
            return result;

        const auto dev = objectInfo (device);
        if (dev.empty())
            return result;

        if (isExternal && MIDIDeviceGetNumberOfEntities (device) < 2)
        {
            result.name = dev.name;
            return result;
        }

        auto startsWithIgnoringCase = [] (const std::string& s, const std::string& prefix)
        {
            return s.size() >= prefix.size()
                && std::equal (prefix.begin(), prefix.end(), s.begin(), [] (char a, char b) { return std::tolower ((unsigned char) a) == std::tolower ((unsigned char) b); });
        };

        if (! startsWithIgnoringCase (result.name, dev.name))
        {
            auto name = dev.name + " " + result.name;
            while (! name.empty() && name.back() == ' ')
                name.pop_back();

            return { name, dev.id + " " + result.id };
        }

        return result;
    }

    NameAndId connectedEndpointInfo (MIDIEndpointRef endpoint)
    {
        NameAndId result;
        CFDataRef connections = nullptr;
        MIDIObjectGetDataProperty (endpoint, kMIDIPropertyConnectionUniqueID, &connections);

        if (connections != nullptr)
        {
            const auto count = (int) CFDataGetLength (connections) / (int) sizeof (MIDIUniqueID);
            auto* ids = reinterpret_cast<const SInt32*> (CFDataGetBytePtr (connections));

            for (int i = 0; i < count; ++i)
            {
                const auto id = (MIDIUniqueID) CFSwapInt32BigToHost ((UInt32) ids[i]);
                MIDIObjectRef obj = 0;
                MIDIObjectType type {};

                if (MIDIObjectFindByUniqueID (id, &obj, &type) == noErr)
                {
                    const auto info = (type == kMIDIObjectType_ExternalSource || type == kMIDIObjectType_ExternalDestination)
                                          ? endpointInfo ((MIDIEndpointRef) obj, true)
                                          : objectInfo (obj);

                    if (! info.empty())
                    {
                        result.name += (result.name.empty() ? "" : ", ") + info.name;
                        result.id += (result.id.empty() ? "" : ", ") + info.id;
                    }
                }
            }

            CFRelease (connections);
        }

        if (result.empty())
            return endpointInfo (endpoint, false);

        return result;
    }

    MidiPortInfo portInfo (MIDIEndpointRef ep)
    {
        const auto info = connectedEndpointInfo (ep);
        MidiPortInfo p;
        p.id = info.id;
        p.name = info.name;

        const auto entity = entityOf (ep);
        p.isVirtual = (entity == 0);

        if (auto device = deviceOf (entity))
            p.isNetwork = stringProperty (device, kMIDIPropertyDriverOwner).find ("AppleMIDIRTP") != std::string::npos;

        return p;
    }

    template <typename GetCount, typename Get>
    std::vector<std::pair<MidiPortInfo, MIDIEndpointRef>> listEndpoints (GetCount getCount, Get get)
    {
        std::vector<std::pair<MidiPortInfo, MIDIEndpointRef>> list;
        const auto n = getCount();

        for (ItemCount i = 0; i < n; ++i)
        {
            const auto ep = get (i);
            if (ep == 0)
                continue;

            SInt32 offline = 0;
            if (MIDIObjectGetIntegerProperty (ep, kMIDIPropertyOffline, &offline) == noErr && offline != 0)
                continue;

            auto info = portInfo (ep);
            if (! info.id.empty())
                list.emplace_back (std::move (info), ep);
        }

        return list;
    }

    auto listSources()        { return listEndpoints (MIDIGetNumberOfSources, MIDIGetSource); }
    auto listDestinations()   { return listEndpoints (MIDIGetNumberOfDestinations, MIDIGetDestination); }

    //==============================================================================
    /** Reads packets into complete messages. */
    struct PacketReader
    {
        explicit PacketReader (MidiReceiver r) : receiver (std::move (r)) {}

        void read (const MIDIPacketList* list)
        {
            if (! active.load (std::memory_order_acquire))
                return;

            const MIDIPacket* packet = &list->packet[0];

            for (UInt32 i = 0; i < list->numPackets; ++i)
            {
                const auto time = packet->timeStamp != 0 ? HostTime::ticksToNanos (packet->timeStamp) : HostTime::now();

                parser.push (packet->data, packet->length, [&] (const std::uint8_t* d, std::size_t n)
                {
                    receiver (d, n, time);
                });

                packet = MIDIPacketNext (packet);
            }
        }

        MidiReceiver receiver;
        MidiStreamParser parser;
        std::atomic<bool> active { false };
    };

    class CoreMidiInput final : public MidiInputPort
    {
    public:
        CoreMidiInput (MidiPortInfo i, MidiReceiver r) : details (std::move (i)), reader (std::move (r)) {}

        ~CoreMidiInput() override
        {
            stop();

            if (port != 0)       MIDIPortDispose (port);
            if (ownEndpoint != 0) MIDIEndpointDispose (ownEndpoint);
        }

        void start() override
        {
            reader.active = true;

            if (port != 0 && ! connected)
                connected = MIDIPortConnectSource (port, source, nullptr) == noErr;
        }

        void stop() override
        {
            reader.active = false;

            if (port != 0 && connected)
            {
                MIDIPortDisconnectSource (port, source);
                connected = false;
            }
        }

        const MidiPortInfo& info() const override   { return details; }

        static void readProc (const MIDIPacketList* list, void* readProcRefCon, void*)
        {
            static_cast<PacketReader*> (readProcRefCon)->read (list);
        }

        MidiPortInfo details;
        PacketReader reader;
        MIDIPortRef port = 0;
        MIDIEndpointRef source = 0, ownEndpoint = 0;
        bool connected = false;
    };

    class CoreMidiOutput final : public MidiOutputPort
    {
    public:
        explicit CoreMidiOutput (MidiPortInfo i) : details (std::move (i)) {}

        ~CoreMidiOutput() override
        {
            if (port != 0)        MIDIPortDispose (port);
            if (ownEndpoint != 0) MIDIEndpointDispose (ownEndpoint);
        }

        bool send (const std::uint8_t* data, std::size_t size) override
        {
            if (size == 0)
                return true;

            std::lock_guard<std::mutex> sl (lock);
            bool ok = true;

            // A packet carries up to 65535 bytes: long SysEx goes in several
            for (std::size_t done = 0; done < size;)
            {
                const auto chunk = std::min<std::size_t> (size - done, 65535);
                buffer.resize (chunk + 256);
                auto* list = reinterpret_cast<MIDIPacketList*> (buffer.data());
                auto* packet = MIDIPacketListInit (list);
                packet = MIDIPacketListAdd (list, buffer.size(), packet, 0, chunk, data + done);

                if (packet == nullptr)
                    return false;

                ok = (ownEndpoint != 0 ? MIDIReceived (ownEndpoint, list) : MIDISend (port, destination, list)) == noErr && ok;
                done += chunk;
            }

            return ok;
        }

        const MidiPortInfo& info() const override   { return details; }

        MidiPortInfo details;
        MIDIPortRef port = 0;
        MIDIEndpointRef destination = 0, ownEndpoint = 0;
        std::mutex lock;
        std::vector<std::uint8_t> buffer;
    };

    //==============================================================================
    class CoreMidiBackend final : public MidiBackend
    {
    public:
        CoreMidiBackend()
        {
            auto name = makeCFString ("Elsewhere");
            MIDIClientCreate (name, notify, this, &client);
            CFRelease (name);
        }

        ~CoreMidiBackend() override
        {
            if (client != 0)
                MIDIClientDispose (client);
        }

        std::string name() const override   { return "CoreMIDI"; }

        std::vector<MidiPortInfo> inputs() override
        {
            std::vector<MidiPortInfo> list;
            for (auto& [info, ep] : listSources())
                list.push_back (info);
            return list;
        }

        std::vector<MidiPortInfo> outputs() override
        {
            std::vector<MidiPortInfo> list;
            for (auto& [info, ep] : listDestinations())
                list.push_back (info);
            return list;
        }

        std::unique_ptr<MidiInputPort> openInput (const std::string& id, MidiReceiver receiver, std::string& error) override
        {
            if (client == 0) { error = "CoreMIDI isn't available"; return {}; }

            for (auto& [info, ep] : listSources())
            {
                if (info.id != id)
                    continue;

                auto in = std::make_unique<CoreMidiInput> (info, std::move (receiver));
                auto portName = makeCFString ("Elsewhere in");
                const auto err = MIDIInputPortCreate (client, portName, CoreMidiInput::readProc, &in->reader, &in->port);
                CFRelease (portName);

                if (err != noErr)
                {
                    error = "Couldn't open " + info.name;
                    return {};
                }

                in->source = ep;
                return in;
            }

            error = "The MIDI input isn't connected";
            return {};
        }

        std::unique_ptr<MidiOutputPort> openOutput (const std::string& id, std::string& error) override
        {
            if (client == 0) { error = "CoreMIDI isn't available"; return {}; }

            for (auto& [info, ep] : listDestinations())
            {
                if (info.id != id)
                    continue;

                auto out = std::make_unique<CoreMidiOutput> (info);
                auto portName = makeCFString ("Elsewhere out");
                const auto err = MIDIOutputPortCreate (client, portName, &out->port);
                CFRelease (portName);

                if (err != noErr)
                {
                    error = "Couldn't open " + info.name;
                    return {};
                }

                out->destination = ep;
                return out;
            }

            error = "The MIDI output isn't connected";
            return {};
        }

        bool supportsVirtualPorts() const override  { return true; }

        std::unique_ptr<MidiInputPort> createVirtualInput (const std::string& portName, MidiReceiver receiver, std::string& error) override
        {
            if (client == 0) { error = "CoreMIDI isn't available"; return {}; }

            MidiPortInfo info;
            info.name = portName;
            info.isVirtual = true;

            auto in = std::make_unique<CoreMidiInput> (info, std::move (receiver));
            auto name = makeCFString (portName);
            const auto err = MIDIDestinationCreate (client, name, CoreMidiInput::readProc, &in->reader, &in->ownEndpoint);
            CFRelease (name);

            if (err != noErr)
            {
                error = "Couldn't create the MIDI port " + portName;
                return {};
            }

            SInt32 uid = 0;
            MIDIObjectGetIntegerProperty (in->ownEndpoint, kMIDIPropertyUniqueID, &uid);
            in->details.id = std::to_string (uid);
            return in;
        }

        std::unique_ptr<MidiOutputPort> createVirtualOutput (const std::string& portName, std::string& error) override
        {
            if (client == 0) { error = "CoreMIDI isn't available"; return {}; }

            MidiPortInfo info;
            info.name = portName;
            info.isVirtual = true;

            auto out = std::make_unique<CoreMidiOutput> (info);
            auto name = makeCFString (portName);
            const auto err = MIDISourceCreate (client, name, &out->ownEndpoint);
            CFRelease (name);

            if (err != noErr)
            {
                error = "Couldn't create the MIDI port " + portName;
                return {};
            }

            SInt32 uid = 0;
            MIDIObjectGetIntegerProperty (out->ownEndpoint, kMIDIPropertyUniqueID, &uid);
            out->details.id = std::to_string (uid);
            return out;
        }

    private:
        static void notify (const MIDINotification* n, void* refCon)
        {
            auto& self = *static_cast<CoreMidiBackend*> (refCon);

            if (n != nullptr && n->messageID == kMIDIMsgSetupChanged && self.onPortsChanged)
                self.onPortsChanged();
        }

        MIDIClientRef client = 0;
    };
}

std::unique_ptr<MidiBackend> createCoreMidiBackend()
{
    return std::make_unique<CoreMidiBackend>();
}

} // namespace elsewhere::io

#pragma clang diagnostic pop

#endif
