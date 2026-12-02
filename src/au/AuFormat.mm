// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AuFormat.h"
#include "AuPlugin.h"

namespace elsewhere::au
{
namespace
{
    bool isHostedType (OSType type)
    {
        switch (type)
        {
            case kAudioUnitType_MusicDevice:
            case kAudioUnitType_MusicEffect:
            case kAudioUnitType_Effect:
            case kAudioUnitType_Generator:
            case kAudioUnitType_Panner:
            case kAudioUnitType_Mixer:
            case kAudioUnitType_MIDIProcessor:
                return true;

            default:
                return false;
        }
    }

    const char* categoryFor (OSType type)
    {
        switch (type)
        {
            case kAudioUnitType_Effect:
            case kAudioUnitType_MusicEffect:    return "Effect";
            case kAudioUnitType_MusicDevice:    return "Synth";
            case kAudioUnitType_Generator:      return "Generator";
            case kAudioUnitType_Panner:         return "Panner";
            case kAudioUnitType_Mixer:          return "Mixer";
            case kAudioUnitType_MIDIProcessor:  return "MidiEffects";
            default:                            return "";
        }
    }

    class AuFormat final : public host::Format
    {
    public:
        std::string getName() const override                   { return "AudioUnit"; }
        bool isFileBased() const override                       { return false; }
        std::vector<std::string> defaultSearchPaths() const override    { return {}; }

        /** The system's Audio Units (folders don't come into it). */
        std::vector<std::string> findPlugins (const std::vector<std::string>&, bool) const override
        {
            std::vector<std::string> found;
            AudioComponent component = nullptr;

            for (;;)
            {
                AudioComponentDescription any {};
                component = AudioComponentFindNext (component, &any);

                if (component == nullptr)
                    break;

                AudioComponentDescription desc {};

                if (AudioComponentGetDescription (component, &desc) == noErr && isHostedType (desc.componentType))
                    found.push_back (identifierFor (desc));
            }

            return found;
        }

        bool mightBePlugin (const std::string& identifier) const override
        {
            ComponentId id;
            return parseIdentifier (identifier, id) && findComponent (id) != nullptr;
        }

        bool exists (const std::string& identifier) const override
        {
            return mightBePlugin (identifier);
        }

        std::string nameFromIdentifier (const std::string& identifier) const override
        {
            ComponentId id;

            if (parseIdentifier (identifier, id))
            {
                if (auto component = findComponent (id))
                {
                    CFStringRef cfName = nullptr;

                    if (AudioComponentCopyName (component, &cfName) == noErr && cfName != nullptr)
                    {
                        char text[512] = {};
                        CFStringGetCString (cfName, text, sizeof (text), kCFStringEncodingUTF8);
                        CFRelease (cfName);

                        std::string name (text);

                        if (auto colon = name.find (':'); colon != std::string::npos)
                            name = name.substr (colon + 1);

                        auto start = name.find_first_not_of (' ');

                        if (start != std::string::npos)
                            return name.substr (start);
                    }
                }
            }

            return identifier;
        }

        std::vector<host::Description> scan (const std::string& identifier, std::string& error) override
        {
            ComponentId id;

            if (! parseIdentifier (identifier, id))
            {
                error = "it isn't an Audio Unit";
                return {};
            }

            auto plugin = Plugin::create (id, error);

            if (plugin == nullptr)
                return {};

            AudioComponentDescription desc {};
            desc.componentType = id.type;
            desc.componentSubType = id.subtype;
            desc.componentManufacturer = id.manufacturer;

            host::Description d;
            d.format = getName();
            d.identifier = identifierFor (desc);
            d.name = d.descriptiveName = plugin->getName();
            d.vendor = plugin->getManufacturer();
            d.version = plugin->getVersion();
            d.category = categoryFor (id.type);
            d.uniqueId = d.deprecatedUid = uniqueIdFor (id);
            d.numInputs = (int) plugin->getTotalInputChannels();
            d.numOutputs = (int) plugin->getTotalOutputChannels();
            d.isInstrument = plugin->isInstrument();
            return { d };
        }

        std::unique_ptr<host::Plugin> create (const host::Description& desc, std::string& error) override
        {
            ComponentId id;

            if (! parseIdentifier (desc.identifier, id))
            {
                error = "it isn't an Audio Unit";
                return {};
            }

            return Plugin::create (id, error);
        }
    };
}

std::unique_ptr<host::Format> createFormat()
{
    return std::make_unique<AuFormat>();
}

} // namespace elsewhere::au
