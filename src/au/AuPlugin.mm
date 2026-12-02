// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AuPlugin.h"

#import <AppKit/AppKit.h>
#import <AudioUnit/AUCocoaUIView.h>
#import <CoreAudioKit/CoreAudioKit.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <mach/mach_time.h>

namespace elsewhere::au
{
namespace
{
    int64_t nowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds> (steady_clock::now().time_since_epoch()).count();
    }

    // No audio for this long and the main thread may stand in for the audio thread
    constexpr int64_t audioIdleMs = 150;

    // How long to wait for a unit that loads out of process, or for its view
    constexpr double asyncTimeoutSeconds = 10.0;

    std::string toUtf8 (CFStringRef s)
    {
        if (s == nullptr)
            return {};

        if (auto* direct = CFStringGetCStringPtr (s, kCFStringEncodingUTF8))
            return direct;

        auto length = CFStringGetLength (s);
        auto max = CFStringGetMaximumSizeForEncoding (length, kCFStringEncodingUTF8) + 1;
        std::string out ((size_t) max, '\0');

        if (! CFStringGetCString (s, out.data(), max, kCFStringEncodingUTF8))
            return {};

        out.resize (std::strlen (out.c_str()));
        return out;
    }

    std::string trim (const std::string& s)
    {
        auto start = s.find_first_not_of (" \t\r\n");

        if (start == std::string::npos)
            return {};

        return s.substr (start, s.find_last_not_of (" \t\r\n") - start + 1);
    }

    // A four-character code, each byte as one character (bytes above 127 as Latin-1 in UTF-8)
    std::string fourCharCode (OSType t)
    {
        std::string s;

        for (int shift = 24; shift >= 0; shift -= 8)
        {
            auto c = (unsigned char) ((t >> shift) & 0xff);

            if (c < 0x80)
            {
                s += (char) c;
            }
            else
            {
                s += (char) (0xc0 | (c >> 6));
                s += (char) (0x80 | (c & 0x3f));
            }
        }

        return s;
    }

    OSType parseFourCharCode (std::string s)
    {
        // Back to code points (each one byte)
        std::vector<unsigned char> chars;

        for (size_t i = 0; i < s.size(); ++i)
        {
            auto c = (unsigned char) s[i];

            if (c >= 0xc0 && i + 1 < s.size())
            {
                chars.push_back ((unsigned char) (((c & 0x1f) << 6) | ((unsigned char) s[i + 1] & 0x3f)));
                ++i;
            }
            else
            {
                chars.push_back (c);
            }
        }

        // Trimmed only when that leaves four (codes can start with spaces)
        size_t first = 0, last = chars.size();
        while (first < last && chars[first] <= ' ')        ++first;
        while (last > first && chars[last - 1] <= ' ')     --last;

        if (last - first >= 4)
            chars = std::vector<unsigned char> (chars.begin() + (long) first, chars.begin() + (long) last);

        while (chars.size() < 4)
            chars.push_back (' ');

        return ((OSType) chars[0] << 24) | ((OSType) chars[1] << 16) | ((OSType) chars[2] << 8) | (OSType) chars[3];
    }

    template <typename T>
    bool getProperty (AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, T& value)
    {
        UInt32 size = sizeof (T);
        return AudioUnitGetProperty (unit, id, scope, element, &value, &size) == noErr;
    }

    template <typename T>
    bool setProperty (AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const T& value)
    {
        return AudioUnitSetProperty (unit, id, scope, element, &value, sizeof (T)) == noErr;
    }

    UInt32 elementCount (AudioUnit unit, AudioUnitScope scope)
    {
        UInt32 count = 0;
        return getProperty (unit, kAudioUnitProperty_ElementCount, scope, 0, count) ? count : 0;
    }

    AudioStreamBasicDescription floatFormat (double sampleRate, UInt32 channels)
    {
        AudioStreamBasicDescription f {};
        f.mSampleRate = sampleRate;
        f.mFormatID = kAudioFormatLinearPCM;
        f.mFormatFlags = (AudioFormatFlags) kAudioFormatFlagsNativeFloatPacked | (AudioFormatFlags) kAudioFormatFlagIsNonInterleaved;
        f.mBitsPerChannel = 32;
        f.mChannelsPerFrame = channels;
        f.mFramesPerPacket = 1;
        f.mBytesPerFrame = 4;
        f.mBytesPerPacket = 4;
        return f;
    }

    bool isV3Unit (AudioComponent component)
    {
        AudioComponentDescription desc {};
        return AudioComponentGetDescription (component, &desc) == noErr
                && (desc.componentFlags & kAudioComponentFlag_IsV3AudioUnit) != 0;
    }

    /** Runs the main run loop until done() or the time is up. */
    template <typename Done>
    bool waitFor (Done&& done)
    {
        auto end = CFAbsoluteTimeGetCurrent() + asyncTimeoutSeconds;

        while (! done())
        {
            if (CFAbsoluteTimeGetCurrent() > end)
                return false;

            CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.01, true);
        }

        return true;
    }

    //==============================================================================
    // Callbacks from the unit

    OSStatus renderInputCallback (void* refCon, AudioUnitRenderActionFlags* flags, const AudioTimeStamp*,
                                  UInt32, UInt32 frames, AudioBufferList* data)
    {
        return static_cast<Plugin*> (refCon)->renderInput (flags, frames, data);
    }

    OSStatus midiOutputCallback (void* userData, const AudioTimeStamp*, UInt32, const MIDIPacketList* packets)
    {
        static_cast<Plugin*> (userData)->midiFromUnit (packets);
        return noErr;
    }

    OSStatus beatAndTempoCallback (void* user, Float64* beat, Float64* tempo)
    {
        static_cast<Plugin*> (user)->beatAndTempo (beat, tempo);
        return noErr;
    }

    OSStatus musicalTimeCallback (void* user, UInt32* toNextBeat, Float32* numerator, UInt32* denominator, Float64* downbeat)
    {
        static_cast<Plugin*> (user)->musicalTime (toNextBeat, numerator, denominator, downbeat);
        return noErr;
    }

    OSStatus transportStateCallback2 (void* user, Boolean* playing, Boolean* recording, Boolean* changed, Float64* sample,
                                      Boolean* cycling, Float64* cycleStart, Float64* cycleEnd)
    {
        static_cast<Plugin*> (user)->transportState (playing, recording, changed, sample, cycling, cycleStart, cycleEnd);
        return noErr;
    }

    OSStatus transportStateCallback (void* user, Boolean* playing, Boolean* changed, Float64* sample,
                                     Boolean* cycling, Float64* cycleStart, Float64* cycleEnd)
    {
        static_cast<Plugin*> (user)->transportState (playing, nullptr, changed, sample, cycling, cycleStart, cycleEnd);
        return noErr;
    }

    void eventListenerCallback (void* refCon, void*, const AudioUnitEvent* event, UInt64, AudioUnitParameterValue value)
    {
        if (event != nullptr)
            static_cast<Plugin*> (refCon)->unitEvent (*event, value);
    }
}

//==============================================================================
std::string identifierFor (const AudioComponentDescription& desc)
{
    std::string s = "AudioUnit:";

    switch (desc.componentType)
    {
        case kAudioUnitType_MusicDevice:    s += "Synths/"; break;
        case kAudioUnitType_MusicEffect:
        case kAudioUnitType_Effect:         s += "Effects/"; break;
        case kAudioUnitType_Generator:      s += "Generators/"; break;
        case kAudioUnitType_Panner:         s += "Panners/"; break;
        case kAudioUnitType_Mixer:          s += "Mixers/"; break;
        case kAudioUnitType_MIDIProcessor:  s += "MidiEffects/"; break;
        default: break;
    }

    return s + fourCharCode (desc.componentType) + "," + fourCharCode (desc.componentSubType) + ","
             + fourCharCode (desc.componentManufacturer);
}

bool parseIdentifier (const std::string& identifier, ComponentId& id)
{
    static const std::string prefix = "audiounit:";

    if (identifier.size() < prefix.size())
        return false;

    for (size_t i = 0; i < prefix.size(); ++i)
        if (std::tolower ((unsigned char) identifier[i]) != prefix[i])
            return false;

    auto lastColon = identifier.rfind (':');
    auto lastSlash = identifier.rfind ('/');
    auto start = std::max (lastColon == std::string::npos ? 0 : lastColon + 1,
                           lastSlash == std::string::npos ? 0 : lastSlash + 1);

    std::vector<std::string> tokens;
    std::string token;

    for (auto c : identifier.substr (start) + ",")
    {
        if (c == ',')
        {
            if (! token.empty())
                tokens.push_back (token);

            token.clear();
        }
        else
        {
            token += c;
        }
    }

    if (tokens.size() != 3)
        return false;

    id.type = parseFourCharCode (tokens[0]);
    id.subtype = parseFourCharCode (tokens[1]);
    id.manufacturer = parseFourCharCode (tokens[2]);
    return true;
}

int32_t uniqueIdFor (const ComponentId& id)
{
    return (int32_t) id.type ^ (int32_t) id.subtype ^ (int32_t) id.manufacturer;
}

AudioComponent findComponent (const ComponentId& id)
{
    AudioComponentDescription desc {};
    desc.componentType = id.type;
    desc.componentSubType = id.subtype;
    desc.componentManufacturer = id.manufacturer;
    return AudioComponentFindNext (nullptr, &desc);
}

//==============================================================================
std::unique_ptr<Plugin> Plugin::create (const ComponentId& id, std::string& error)
{
    std::unique_ptr<Plugin> p (new Plugin());
    p->id = id;
    p->component = findComponent (id);

    if (p->component == nullptr)
    {
        error = "it isn't installed";
        return {};
    }

    p->isV3 = isV3Unit (p->component);

    if (p->isV3)
    {
        // App extension units load in their own process, and say when they're ready
        struct Result
        {
            std::mutex lock;
            bool done = false, abandoned = false;
            AudioComponentInstance unit = nullptr;
            OSStatus status = noErr;
        };

        auto result = std::make_shared<Result>();

        AudioComponentInstantiate (p->component, kAudioComponentInstantiation_LoadOutOfProcess,
                                   ^(AudioComponentInstance instance, OSStatus status)
                                   {
                                       std::lock_guard<std::mutex> sl (result->lock);

                                       if (result->abandoned)
                                       {
                                           // It turned up too late to be wanted
                                           if (instance != nullptr)
                                               AudioComponentInstanceDispose (instance);

                                           return;
                                       }

                                       result->unit = instance;
                                       result->status = status;
                                       result->done = true;
                                   });

        waitFor ([&] { std::lock_guard<std::mutex> sl (result->lock); return result->done; });

        std::lock_guard<std::mutex> sl (result->lock);

        if (! result->done)
        {
            result->abandoned = true;
            error = "it took too long to load";
            return {};
        }

        if (result->status != noErr || result->unit == nullptr)
        {
            error = "it couldn't be loaded (error " + std::to_string ((int) result->status) + ")";
            return {};
        }

        p->unit = result->unit;
    }
    else
    {
        auto status = AudioComponentInstanceNew (p->component, &p->unit);

        if (status != noErr || p->unit == nullptr)
        {
            p->unit = nullptr;
            error = "it couldn't be loaded (error " + std::to_string ((int) status) + ")";
            return {};
        }
    }

    if (! p->setUp (error))
        return {};

    return p;
}

bool Plugin::setUp (std::string& error)
{
    CFStringRef cfName = nullptr;

    if (AudioComponentCopyName (component, &cfName) == noErr && cfName != nullptr)
    {
        name = toUtf8 (cfName);
        CFRelease (cfName);
    }

    // "Maker: Name"
    if (auto colon = name.find (':'); colon != std::string::npos)
    {
        manufacturer = trim (name.substr (0, colon));
        name = trim (name.substr (colon + 1));
    }

    if (name.empty())
        name = "<Unknown>";

    if (manufacturer.empty())
        manufacturer = fourCharCode (id.manufacturer);

    UInt32 v = 0;

    if (AudioComponentGetVersion (component, &v) == noErr)
        version = std::to_string (v >> 16) + "." + std::to_string ((v >> 8) & 0xff) + "." + std::to_string (v & 0xff);

    queryChannels();

    if (outputChannels == 0 && inputChannels == 0 && ! isMidiEffect())
    {
        error = "it has no audio inputs or outputs";
        return false;
    }

    // Audio in comes from us
    if (numInputElements > 0)
    {
        AURenderCallbackStruct input { renderInputCallback, this };
        setProperty (unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, input);
    }

    // The song's tempo and position
    HostCallbackInfo callbacks {};
    callbacks.hostUserData = this;
    callbacks.beatAndTempoProc = beatAndTempoCallback;
    callbacks.musicalTimeLocationProc = musicalTimeCallback;
    callbacks.transportStateProc = transportStateCallback;
    callbacks.transportStateProc2 = transportStateCallback2;
    setProperty (unit, kAudioUnitProperty_HostCallbacks, kAudioUnitScope_Global, 0, callbacks);

    // Notes out, from units that make them
    UInt32 size = 0;
    Boolean writable = false;

    if (AudioUnitGetPropertyInfo (unit, kAudioUnitProperty_MIDIOutputCallbackInfo, kAudioUnitScope_Global, 0, &size, &writable) == noErr
         && size != 0)
    {
        CFArrayRef names = nullptr;

        if (getProperty (unit, kAudioUnitProperty_MIDIOutputCallbackInfo, kAudioUnitScope_Global, 0, names) && names != nullptr)
        {
            if (CFArrayGetCount (names) > 0)
            {
                AUMIDIOutputCallbackStruct out { midiOutputCallback, this };
                midiOutput = setProperty (unit, kAudioUnitProperty_MIDIOutputCallback, kAudioUnitScope_Global, 0, out);
            }

            CFRelease (names);
        }
    }

    queryParams();
    listenForEvents();
    return true;
}

Plugin::~Plugin()
{
    editorDestroy();
    deactivate();

    if (eventListener != nullptr)
        AUListenerDispose (eventListener);

    if (unit != nullptr)
        AudioComponentInstanceDispose (unit);
}

bool Plugin::acceptsMidi() const
{
    return id.type == kAudioUnitType_MusicDevice || id.type == kAudioUnitType_MusicEffect
            || id.type == kAudioUnitType_MIDIProcessor;
}

void Plugin::queryChannels()
{
    numInputElements = elementCount (unit, kAudioUnitScope_Input);
    numOutputElements = elementCount (unit, kAudioUnitScope_Output);

    auto channelsOf = [this] (AudioUnitScope scope, UInt32 elements) -> uint32_t
    {
        AudioStreamBasicDescription f {};

        if (elements > 0 && getProperty (unit, kAudioUnitProperty_StreamFormat, scope, 0, f))
            return f.mChannelsPerFrame;

        return 0;
    };

    inputChannels = channelsOf (kAudioUnitScope_Input, numInputElements);
    outputChannels = channelsOf (kAudioUnitScope_Output, numOutputElements);

    auto totalOf = [this] (AudioUnitScope scope, UInt32 elements)
    {
        uint32_t total = 0;

        for (UInt32 e = 0; e < elements; ++e)
        {
            AudioStreamBasicDescription f {};

            if (getProperty (unit, kAudioUnitProperty_StreamFormat, scope, e, f))
                total += f.mChannelsPerFrame;
        }

        return total;
    };

    totalInputChannels = totalOf (kAudioUnitScope_Input, numInputElements);
    totalOutputChannels = totalOf (kAudioUnitScope_Output, numOutputElements);
}

void Plugin::queryParams()
{
    std::vector<host::Param> list;
    std::vector<int64_t> groups;
    std::vector<std::vector<std::string>> strings;
    std::vector<bool> haveStrings;
    constexpr int64_t noGroup = -1;

    UInt32 size = 0;

    if (AudioUnitGetPropertyInfo (unit, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &size, nullptr) == noErr
         && size > 0)
    {
        std::vector<AudioUnitParameterID> ids (size / sizeof (AudioUnitParameterID));
        AudioUnitGetProperty (unit, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, ids.data(), &size);
        ids.resize (size / sizeof (AudioUnitParameterID));

        for (auto paramId : ids)
        {
            AudioUnitParameterInfo info {};
            UInt32 infoSize = sizeof (info);

            if (AudioUnitGetProperty (unit, kAudioUnitProperty_ParameterInfo, kAudioUnitScope_Global, paramId, &info, &infoSize) != noErr)
                continue;

            host::Param p;
            p.id = paramId;

            if ((info.flags & kAudioUnitParameterFlag_HasCFNameString) != 0 && info.cfNameString != nullptr)
                p.name = toUtf8 (info.cfNameString);
            else
                p.name = std::string (info.name, strnlen (info.name, sizeof (info.name)));

            switch ((int) info.unit)
            {
                case kAudioUnitParameterUnit_CustomUnit:    p.units = toUtf8 (info.unitName); break;
                case kAudioUnitParameterUnit_Percent:       p.units = "%"; break;
                case kAudioUnitParameterUnit_Seconds:       p.units = "s"; break;
                case kAudioUnitParameterUnit_Hertz:         p.units = "Hz"; break;
                case kAudioUnitParameterUnit_Decibels:      p.units = "dB"; break;
                case kAudioUnitParameterUnit_Milliseconds:  p.units = "ms"; break;
                default: break;
            }

            p.min = info.minValue;
            p.max = info.maxValue > info.minValue ? info.maxValue : info.minValue + 1.0;
            p.defaultValue = std::clamp ((double) info.defaultValue, p.min, p.max);

            auto discrete = info.unit == kAudioUnitParameterUnit_Indexed || info.unit == kAudioUnitParameterUnit_Boolean;

            if (discrete)
                p.steps = (uint32_t) std::max (2.0, std::floor (p.max - p.min + 1.0));

            p.automatable = (info.flags & kAudioUnitParameterFlag_NonRealTime) == 0;

            // Names for an indexed parameter's steps
            std::vector<std::string> names;

            if (discrete)
            {
                CFArrayRef array = nullptr;
                UInt32 arraySize = sizeof (array);

                if (AudioUnitGetProperty (unit, kAudioUnitProperty_ParameterValueStrings, kAudioUnitScope_Global, paramId,
                                          &array, &arraySize) == noErr && array != nullptr)
                {
                    for (CFIndex i = 0; i < CFArrayGetCount (array); ++i)
                    {
                        auto item = (CFTypeRef) CFArrayGetValueAtIndex (array, i);
                        names.push_back (item != nullptr && CFGetTypeID (item) == CFStringGetTypeID() ? toUtf8 ((CFStringRef) item) : std::string());
                    }

                    CFRelease (array);
                }
            }

            if ((info.flags & kAudioUnitParameterFlag_CFNameRelease) != 0)
            {
                if ((info.flags & kAudioUnitParameterFlag_HasCFNameString) != 0 && info.cfNameString != nullptr)
                    CFRelease (info.cfNameString);

                if (info.unit == kAudioUnitParameterUnit_CustomUnit && info.unitName != nullptr)
                    CFRelease (info.unitName);
            }

            groups.push_back ((info.flags & kAudioUnitParameterFlag_HasClump) != 0 ? (int64_t) info.clumpID : noGroup);
            strings.push_back (std::move (names));
            haveStrings.push_back ((info.flags & kAudioUnitParameterFlag_ValuesHaveStrings) != 0);
            list.push_back (std::move (p));
        }
    }

    // Each clump's parameters together, where its first one is
    auto order = host::groupedOrder (groups, noGroup, [=] (int64_t) -> std::optional<int64_t> { return noGroup; });

    std::vector<host::Param> ordered;
    valueStrings.clear();
    hasStrings.clear();
    indexById.clear();

    for (auto i : order)
    {
        indexById[list[i].id] = ordered.size();
        ordered.push_back (list[i]);
        valueStrings.push_back (std::move (strings[i]));
        hasStrings.push_back (haveStrings[i]);
    }

    auto count = ordered.size();
    setParams (std::move (ordered));

    pendingValues.reset (new std::atomic<double>[count]);
    pendingFlags.reset (new std::atomic<bool>[count]);
    notifyFlags.reset (new std::atomic<bool>[count]);

    for (size_t i = 0; i < count; ++i)
    {
        pendingValues[i] = 0.0;
        pendingFlags[i] = false;
        notifyFlags[i] = false;
    }

    refreshParamValues (false);
}

void Plugin::listenForEvents()
{
    if (eventListener != nullptr)
    {
        AUListenerDispose (eventListener);
        eventListener = nullptr;
    }

    if (AUEventListenerCreate (eventListenerCallback, this, CFRunLoopGetMain(), kCFRunLoopDefaultMode, 0, 0, &eventListener) != noErr)
    {
        eventListener = nullptr;
        return;
    }

    auto add = [this] (AudioUnitEventType type, AudioUnitParameterID paramId)
    {
        AudioUnitEvent e {};
        e.mEventType = type;
        e.mArgument.mParameter.mAudioUnit = unit;
        e.mArgument.mParameter.mParameterID = paramId;
        e.mArgument.mParameter.mScope = kAudioUnitScope_Global;
        e.mArgument.mParameter.mElement = 0;
        AUEventListenerAddEventType (eventListener, nullptr, &e);
    };

    for (auto& p : params)
    {
        add (kAudioUnitEvent_ParameterValueChange, p.id);
        add (kAudioUnitEvent_BeginParameterChangeGesture, p.id);
        add (kAudioUnitEvent_EndParameterChangeGesture, p.id);
    }

    for (auto property : { kAudioUnitProperty_Latency, kAudioUnitProperty_ParameterList, kAudioUnitProperty_ParameterInfo,
                           kAudioUnitProperty_PresentPreset })
    {
        AudioUnitEvent e {};
        e.mEventType = kAudioUnitEvent_PropertyChange;
        e.mArgument.mProperty.mAudioUnit = unit;
        e.mArgument.mProperty.mPropertyID = property;
        e.mArgument.mProperty.mScope = kAudioUnitScope_Global;
        e.mArgument.mProperty.mElement = 0;
        AUEventListenerAddEventType (eventListener, nullptr, &e);
    }
}

void Plugin::refreshParamValues (bool notify)
{
    for (size_t i = 0; i < params.size(); ++i)
    {
        AudioUnitParameterValue v = 0;

        if (AudioUnitGetParameter (unit, params[i].id, kAudioUnitScope_Global, 0, &v) != noErr || ! std::isfinite (v))
            continue;

        auto old = values[i].exchange (v);

        if (notify && listener != nullptr && (old < v || old > v))
            listener->paramChangedByPlugin (i, v);
    }
}

std::optional<size_t> Plugin::indexOf (AudioUnitParameterID paramId) const
{
    if (auto it = indexById.find (paramId); it != indexById.end())
        return it->second;

    return std::nullopt;
}

void Plugin::unitEvent (const AudioUnitEvent& e, AudioUnitParameterValue value)
{
    if (e.mEventType == kAudioUnitEvent_PropertyChange)
    {
        switch (e.mArgument.mProperty.mPropertyID)
        {
            case kAudioUnitProperty_Latency:
                latencyChangedFlag = true;
                break;

            case kAudioUnitProperty_ParameterList:
            case kAudioUnitProperty_ParameterInfo:
                paramListChangedFlag = true;
                break;

            case kAudioUnitProperty_PresentPreset:
                refreshParamValues (true);

                if (listener != nullptr)
                    listener->stateChanged();

                break;

            default:
                break;
        }

        return;
    }

    auto index = indexOf (e.mArgument.mParameter.mParameterID);

    if (! index || listener == nullptr)
        return;

    switch ((int) e.mEventType)
    {
        case kAudioUnitEvent_ParameterValueChange:
        {
            if (! std::isfinite (value))
                return;

            // Our own changes come back too
            auto old = values[*index].load();
            auto tolerance = 1.0e-6 * std::max (1.0, params[*index].max - params[*index].min);

            if (std::abs (old - value) <= tolerance)
                return;

            storeValue (*index, value);
            listener->paramChangedByPlugin (*index, value);
            break;
        }

        case kAudioUnitEvent_BeginParameterChangeGesture:   listener->paramGestureBegan (*index); break;
        case kAudioUnitEvent_EndParameterChangeGesture:     listener->paramGestureEnded (*index); break;
        default: break;
    }
}

void Plugin::setParamValue (size_t index, double v)
{
    if (index >= params.size() || ! std::isfinite (v))
        return;

    v = std::clamp (v, params[index].min, params[index].max);
    storeValue (index, v);

    pendingValues[index].store (v, std::memory_order_relaxed);
    pendingFlags[index].store (true, std::memory_order_release);
    anyPending.store (true, std::memory_order_release);

    notifyFlags[index].store (true, std::memory_order_release);
    anyNotify.store (true, std::memory_order_release);
}

void Plugin::applyPendingParams()
{
    if (! anyPending.exchange (false, std::memory_order_acq_rel))
        return;

    for (size_t i = 0; i < params.size(); ++i)
        if (pendingFlags[i].exchange (false, std::memory_order_acq_rel))
            AudioUnitSetParameter (unit, params[i].id, kAudioUnitScope_Global, 0,
                                   (AudioUnitParameterValue) pendingValues[i].load (std::memory_order_relaxed), 0);
}

std::string Plugin::paramValueToText (size_t index, double v) const
{
    if (index >= params.size())
        return {};

    auto& p = params[index];
    auto& names = valueStrings[index];

    if (! names.empty())
    {
        auto step = (long) std::lround (v - p.min);

        if (step >= 0 && step < (long) names.size())
            return names[(size_t) step];
    }

    if (hasStrings[index] && host::isMainThread())
    {
        AudioUnitParameterValue value = (AudioUnitParameterValue) v;
        AudioUnitParameterStringFromValue s {};
        s.inParamID = p.id;
        s.inValue = &value;
        UInt32 size = sizeof (s);

        if (AudioUnitGetProperty (unit, kAudioUnitProperty_ParameterStringFromValue, kAudioUnitScope_Global, 0, &s, &size) == noErr
             && s.outString != nullptr)
        {
            auto text = toUtf8 (s.outString);
            CFRelease (s.outString);
            return text;
        }
    }

    char text[64];
    std::snprintf (text, sizeof (text), p.isStepped() ? "%.0f" : "%.2f", v);
    return text;
}

std::optional<double> Plugin::paramTextToValue (size_t index, const std::string& text) const
{
    if (index >= params.size())
        return std::nullopt;

    auto& p = params[index];
    auto& names = valueStrings[index];

    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == text)
            return p.min + (double) i;

    if (hasStrings[index])
    {
        auto cf = CFStringCreateWithCString (kCFAllocatorDefault, text.c_str(), kCFStringEncodingUTF8);

        if (cf != nullptr)
        {
            AudioUnitParameterValueFromString s {};
            s.inParamID = p.id;
            s.inString = cf;
            UInt32 size = sizeof (s);
            auto ok = AudioUnitGetProperty (unit, kAudioUnitProperty_ParameterValueFromString, kAudioUnitScope_Global, 0, &s, &size) == noErr;
            CFRelease (cf);

            if (ok && std::isfinite (s.outValue))
                return std::clamp ((double) s.outValue, p.min, p.max);
        }
    }

    char* end = nullptr;
    auto v = std::strtod (text.c_str(), &end);

    if (end == text.c_str() || ! std::isfinite (v))
        return std::nullopt;

    return std::clamp (v, p.min, p.max);
}

//==============================================================================
bool Plugin::activate (double newSampleRate, uint32_t maxFramesPerBlock)
{
    std::lock_guard<std::mutex> sl (processLock);

    if (active)
    {
        AudioUnitUninitialize (unit);
        active = false;
    }

    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    maxFrames = std::max<uint32_t> (maxFramesPerBlock, 32);

    // Float, one buffer per channel, at our rate, on every bus (the main ones with the counts we use)
    auto setFormats = [this] (AudioUnitScope scope, UInt32 elements, uint32_t mainChannels)
    {
        for (UInt32 e = 0; e < elements; ++e)
        {
            AudioStreamBasicDescription current {};
            getProperty (unit, kAudioUnitProperty_StreamFormat, scope, e, current);
            auto channels = e == 0 ? mainChannels : current.mChannelsPerFrame;

            if (channels > 0)
            {
                auto f = floatFormat (sampleRate, channels);
                setProperty (unit, kAudioUnitProperty_StreamFormat, scope, e, f);
            }

            Float64 rate = sampleRate;
            setProperty (unit, kAudioUnitProperty_SampleRate, scope, e, rate);
        }
    };

    setFormats (kAudioUnitScope_Input, numInputElements, inputChannels);
    setFormats (kAudioUnitScope_Output, numOutputElements, outputChannels);

    UInt32 frames = maxFrames;
    setProperty (unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, frames);

    auto status = AudioUnitInitialize (unit);

    if (status != noErr)
        return false;

    inputScratch.assign (inputChannels, std::vector<float> (maxFrames, 0.0f));
    outputScratch.assign (outputChannels, std::vector<float> (maxFrames, 0.0f));

    outputListStorage.assign (offsetof (AudioBufferList, mBuffers) + sizeof (AudioBuffer) * std::max<uint32_t> (outputChannels, 1), 0);
    outputList = reinterpret_cast<AudioBufferList*> (outputListStorage.data());

    sampleTime = 0;
    wasPlaying = false;
    active = true;
    latencyChangedFlag = true;
    return true;
}

void Plugin::deactivate()
{
    std::lock_guard<std::mutex> sl (processLock);

    if (! active)
        return;

    AudioUnitUninitialize (unit);
    active = false;
}

bool Plugin::audioIsIdle() const
{
    return ! active || nowMs() - lastProcessMs.load() > audioIdleMs;
}

OSStatus Plugin::renderInput (AudioUnitRenderActionFlags*, UInt32 frames, AudioBufferList* data)
{
    if (data == nullptr)
        return noErr;

    for (UInt32 b = 0; b < data->mNumberBuffers; ++b)
    {
        auto& buffer = data->mBuffers[b];
        auto bytes = std::min<UInt32> (frames * sizeof (float), buffer.mDataByteSize > 0 ? buffer.mDataByteSize : frames * sizeof (float));

        // Units may leave the buffer to us
        if (buffer.mData == nullptr)
        {
            if (b < inputScratch.size())
                buffer.mData = inputScratch[b].data();
            else
                continue;
        }

        if (b < inputScratch.size() && buffer.mData != inputScratch[b].data())
            std::memcpy (buffer.mData, inputScratch[b].data(), bytes);
        else if (b >= inputScratch.size())
            std::memset (buffer.mData, 0, bytes);

        buffer.mDataByteSize = bytes;
    }

    return noErr;
}

void Plugin::midiFromUnit (const MIDIPacketList* packets)
{
    if (packets == nullptr || currentMidiOut == nullptr)
        return;

    auto* packet = &packets->packet[0];

    for (UInt32 i = 0; i < packets->numPackets; ++i)
    {
        auto offset = (uint32_t) std::min<MIDITimeStamp> (packet->timeStamp, currentChunkFrames > 0 ? currentChunkFrames - 1 : 0);

        for (UInt16 b = 0; b < packet->length;)
        {
            auto status = packet->data[b];

            if (status < 0x80)          { ++b; continue; }                      // a stray data byte
            if (status == 0xf0)                                                 // system exclusive: not passed on
            {
                while (b < packet->length && packet->data[b] != 0xf7)
                    ++b;

                ++b;
                continue;
            }

            uint8_t length = 1;

            switch (status & 0xf0)
            {
                case 0xc0: case 0xd0:   length = 2; break;
                case 0xf0:              length = (status == 0xf1 || status == 0xf3) ? 2 : (status == 0xf2 ? 3 : 1); break;
                default:                length = 3; break;
            }

            if (b + length > packet->length)
                break;

            host::MidiMessage m;
            m.time = currentChunkStart + offset;
            m.size = length;

            for (uint8_t k = 0; k < length; ++k)
                m.bytes[k] = packet->data[b + k];

            currentMidiOut->push_back (m);

            b += length;
        }

        packet = MIDIPacketNext (packet);
    }
}

void Plugin::beatAndTempo (Float64* beat, Float64* tempo) const
{
    if (beat != nullptr)    *beat = transport.beats;
    if (tempo != nullptr)   *tempo = transport.bpm;
}

void Plugin::musicalTime (UInt32* samplesToNextBeat, Float32* numerator, UInt32* denominator, Float64* measureDownbeat) const
{
    if (samplesToNextBeat != nullptr)
    {
        auto beatsLeft = std::ceil (transport.beats) - transport.beats;
        *samplesToNextBeat = transport.bpm > 0.0 ? (UInt32) std::lround (beatsLeft * 60.0 / transport.bpm * sampleRate) : 0;
    }

    if (numerator != nullptr)           *numerator = (Float32) transport.timeSigNumerator;
    if (denominator != nullptr)         *denominator = transport.timeSigDenominator;
    if (measureDownbeat != nullptr)     *measureDownbeat = transport.barStartBeats;
}

void Plugin::transportState (Boolean* playing, Boolean* recording, Boolean* changed, Float64* sample,
                             Boolean* cycling, Float64* cycleStart, Float64* cycleEnd)
{
    if (playing != nullptr)     *playing = transport.playing;
    if (recording != nullptr)   *recording = transport.recording;
    if (changed != nullptr)     *changed = transport.playing != wasPlaying;
    if (sample != nullptr)      *sample = (Float64) transport.samples;
    if (cycling != nullptr)     *cycling = transport.looping;
    if (cycleStart != nullptr)  *cycleStart = transport.loopStartBeats;
    if (cycleEnd != nullptr)    *cycleEnd = transport.loopEndBeats;
}

void Plugin::process (const float* const* inputs, uint32_t numInputs, float* const* outputs, uint32_t numOutputs,
                      uint32_t numFrames, const host::MidiMessage* midiIn, size_t numMidiIn,
                      std::vector<host::MidiMessage>& midiOut, const host::Transport& t)
{
    lastProcessMs = nowMs();

    auto silence = [&] (uint32_t from)
    {
        for (uint32_t c = 0; c < numOutputs; ++c)
            if (outputs[c] != nullptr)
                std::fill (outputs[c] + from, outputs[c] + numFrames, 0.0f);
    };

    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (! sl.owns_lock() || ! active)
    {
        silence (0);
        return;
    }

    applyPendingParams();

    currentMidiOut = &midiOut;
    size_t nextMidi = 0;

    for (uint32_t start = 0; start < numFrames; start += maxFrames)
    {
        auto frames = std::min (maxFrames, numFrames - start);

        // Where the song is at the start of this part of the block
        transport = t;

        if (t.valid && start > 0)
        {
            auto seconds = (double) start / sampleRate;
            transport.seconds += seconds;
            transport.beats += seconds * t.bpm / 60.0;
            transport.samples += start;
        }

        // Notes and controllers, at their times
        if (acceptsMidi())
        {
            for (; nextMidi < numMidiIn && midiIn[nextMidi].time < start + frames; ++nextMidi)
            {
                auto& m = midiIn[nextMidi];

                if (m.size == 0)
                    continue;

                auto offset = m.time > start ? m.time - start : 0;
                MusicDeviceMIDIEvent (unit, m.bytes[0], m.size > 1 ? m.bytes[1] : 0, m.size > 2 ? m.bytes[2] : 0, offset);
            }
        }

        // Our own copy of the input, as the output may be the same memory
        for (uint32_t c = 0; c < inputChannels; ++c)
        {
            auto* dest = inputScratch[c].data();

            if (c < numInputs && inputs[c] != nullptr)
                std::memcpy (dest, inputs[c] + start, frames * sizeof (float));
            else
                std::fill (dest, dest + frames, 0.0f);
        }

        outputList->mNumberBuffers = outputChannels;

        for (uint32_t c = 0; c < outputChannels; ++c)
        {
            auto& b = outputList->mBuffers[c];
            b.mNumberChannels = 1;
            b.mDataByteSize = frames * sizeof (float);
            b.mData = c < numOutputs && outputs[c] != nullptr ? outputs[c] + start : outputScratch[c].data();
        }

        AudioTimeStamp ts {};
        ts.mSampleTime = sampleTime;
        ts.mHostTime = mach_absolute_time();
        ts.mFlags = kAudioTimeStampSampleTimeValid | kAudioTimeStampHostTimeValid;

        currentChunkStart = start;
        currentChunkFrames = frames;

        AudioUnitRenderActionFlags flags = 0;
        auto status = outputChannels > 0 ? AudioUnitRender (unit, &flags, &ts, 0, frames, outputList) : noErr;

        if (status != noErr)
        {
            for (uint32_t c = 0; c < numOutputs; ++c)
                if (outputs[c] != nullptr)
                    std::fill (outputs[c] + start, outputs[c] + start + frames, 0.0f);
        }
        else
        {
            // Units may hand back buffers of their own
            for (uint32_t c = 0; c < std::min (outputChannels, numOutputs); ++c)
                if (outputs[c] != nullptr && outputList->mBuffers[c].mData != nullptr
                     && outputList->mBuffers[c].mData != outputs[c] + start)
                    std::memcpy (outputs[c] + start, outputList->mBuffers[c].mData, frames * sizeof (float));
        }

        // Channels the unit doesn't have
        for (uint32_t c = outputChannels; c < numOutputs; ++c)
            if (outputs[c] != nullptr)
                std::fill (outputs[c] + start, outputs[c] + start + frames, 0.0f);

        sampleTime += frames;
        wasPlaying = t.playing;
    }

    currentMidiOut = nullptr;
    blocksProcessed.fetch_add (1, std::memory_order_release);
}

void Plugin::reset()
{
    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (sl.owns_lock() && active)
        AudioUnitReset (unit, kAudioUnitScope_Global, 0);
}

void Plugin::idle()
{
    if (unit == nullptr)
        return;

    // No audio running: the main thread hands the host's changes over itself
    if (anyPending && audioIsIdle())
    {
        std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

        if (sl.owns_lock())
            applyPendingParams();
    }

    // Let the unit's view (and anything else listening) know of the host's changes
    if (anyNotify.exchange (false, std::memory_order_acq_rel))
    {
        for (size_t i = 0; i < params.size(); ++i)
        {
            if (notifyFlags[i].exchange (false, std::memory_order_acq_rel))
            {
                AudioUnitParameter p { unit, params[i].id, kAudioUnitScope_Global, 0 };
                AUParameterListenerNotify (eventListener, nullptr, &p);
            }
        }
    }

    deliverParamEvents();

    if (refreshAfterLoad && blocksProcessed.load (std::memory_order_acquire) > blocksAtLoad)
    {
        refreshAfterLoad = false;
        refreshParamValues (true);
    }

    if (paramListChangedFlag.exchange (false))
    {
        // Names and units can change; the list itself stays as the host first saw it
        for (size_t i = 0; i < params.size(); ++i)
        {
            AudioUnitParameterInfo info {};
            UInt32 size = sizeof (info);

            if (AudioUnitGetProperty (unit, kAudioUnitProperty_ParameterInfo, kAudioUnitScope_Global, params[i].id, &info, &size) != noErr)
                continue;

            if ((info.flags & kAudioUnitParameterFlag_HasCFNameString) != 0 && info.cfNameString != nullptr)
                params[i].name = toUtf8 (info.cfNameString);
            else
                params[i].name = std::string (info.name, strnlen (info.name, sizeof (info.name)));

            if ((info.flags & kAudioUnitParameterFlag_CFNameRelease) != 0)
            {
                if ((info.flags & kAudioUnitParameterFlag_HasCFNameString) != 0 && info.cfNameString != nullptr)
                    CFRelease (info.cfNameString);

                if (info.unit == kAudioUnitParameterUnit_CustomUnit && info.unitName != nullptr)
                    CFRelease (info.unitName);
            }
        }

        if (listener != nullptr)
            listener->paramInfoChanged();
    }

    if (latencyChangedFlag.exchange (false) && listener != nullptr)
        listener->latencyChanged (getLatency());
}

//==============================================================================
bool Plugin::saveState (std::vector<uint8_t>& out)
{
    // Anything the host set that hasn't reached the unit yet
    if (anyPending && audioIsIdle())
    {
        std::lock_guard<std::mutex> sl (processLock);
        applyPendingParams();
    }

    CFPropertyListRef list = nullptr;

    if (! getProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, list) || list == nullptr)
        return false;

    auto data = CFPropertyListCreateData (kCFAllocatorDefault, list, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
    CFRelease (list);

    if (data == nullptr)
        return false;

    auto* bytes = CFDataGetBytePtr (data);
    out.assign (bytes, bytes + CFDataGetLength (data));
    CFRelease (data);
    return true;
}

bool Plugin::loadState (const void* bytes, size_t size)
{
    if (bytes == nullptr || size == 0)
        return false;

    auto data = CFDataCreateWithBytesNoCopy (kCFAllocatorDefault, (const UInt8*) bytes, (CFIndex) size, kCFAllocatorNull);

    if (data == nullptr)
        return false;

    CFPropertyListFormat format = kCFPropertyListBinaryFormat_v1_0;
    auto list = CFPropertyListCreateWithData (kCFAllocatorDefault, data, kCFPropertyListImmutable, &format, nullptr);
    CFRelease (data);

    if (list == nullptr)
        return false;

    auto ok = AudioUnitSetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &list, sizeof (list)) == noErr;
    CFRelease (list);

    // The values the state brought, and nothing older still waiting to go to the unit
    anyPending = false;

    for (size_t i = 0; i < params.size(); ++i)
        pendingFlags[i] = false;

    refreshParamValues (true);
    blocksAtLoad = blocksProcessed.load (std::memory_order_acquire);
    refreshAfterLoad = true;

    // And its view
    AudioUnitParameter all { unit, kAUParameterListener_AnyParameter, kAudioUnitScope_Global, 0 };
    AUParameterListenerNotify (eventListener, nullptr, &all);
    return ok;
}

uint32_t Plugin::getLatency() const
{
    Float64 seconds = 0;
    getProperty (unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, seconds);
    return seconds > 0 && std::isfinite (seconds) ? (uint32_t) std::lround (seconds * sampleRate) : 0;
}

uint32_t Plugin::getTail() const
{
    Float64 seconds = 0;
    getProperty (unit, kAudioUnitProperty_TailTime, kAudioUnitScope_Global, 0, seconds);

    if (! (seconds > 0))
        return 0;

    auto samples = seconds * sampleRate;
    return std::isfinite (samples) && samples < (double) UINT32_MAX ? (uint32_t) std::lround (samples) : UINT32_MAX;
}

//==============================================================================
bool Plugin::editorCreate (double)
{
    if (view != nullptr)
        return true;

    NSView* v = nil;

    // A view controller, from units that offer one
    UInt32 size = 0;
    Boolean writable = false;

    if (AudioUnitGetPropertyInfo (unit, kAudioUnitProperty_RequestViewController, kAudioUnitScope_Global, 0, &size, &writable) == noErr
         && size == sizeof (AUViewControllerBase* (^)(void)) && writable)
    {
        struct Result
        {
            std::mutex lock;
            bool done = false, abandoned = false;
            AUViewControllerBase* controller = nil;
        };

        auto result = std::make_shared<Result>();

        void (^block)(AUViewControllerBase*) = ^(AUViewControllerBase* controller)
        {
            std::lock_guard<std::mutex> sl (result->lock);

            if (! result->abandoned)
                result->controller = [controller retain];

            result->done = true;
        };

        if (AudioUnitSetProperty (unit, kAudioUnitProperty_RequestViewController, kAudioUnitScope_Global, 0, &block, sizeof (block)) == noErr)
            waitFor ([&] { std::lock_guard<std::mutex> sl (result->lock); return result->done; });

        std::lock_guard<std::mutex> sl (result->lock);
        result->abandoned = true;

        if (result->controller != nil)
        {
            viewController = result->controller;
            v = [[result->controller view] retain];
            viewResizable = true;
        }
    }

    // A Cocoa view from the unit's bundle
    if (v == nil)
    {
        UInt32 dataSize = 0;

        if (AudioUnitGetPropertyInfo (unit, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, &dataSize, &writable) == noErr
             && dataSize >= sizeof (AudioUnitCocoaViewInfo))
        {
            std::vector<uint8_t> storage (dataSize);
            auto* info = reinterpret_cast<AudioUnitCocoaViewInfo*> (storage.data());

            if (AudioUnitGetProperty (unit, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, info, &dataSize) == noErr)
            {
                auto numClasses = (dataSize - sizeof (CFURLRef)) / sizeof (CFStringRef);
                NSBundle* bundle = info->mCocoaAUViewBundleLocation != nullptr
                                     ? [NSBundle bundleWithURL: (NSURL*) info->mCocoaAUViewBundleLocation] : nil;

                if (bundle != nil && numClasses > 0 && info->mCocoaAUViewClass[0] != nullptr)
                {
                    Class factoryClass = [bundle classNamed: (NSString*) info->mCocoaAUViewClass[0]];

                    if (factoryClass != nil && [factoryClass conformsToProtocol: @protocol (AUCocoaUIBase)]
                         && [factoryClass instancesRespondToSelector: @selector (uiViewForAudioUnit:withSize:)])
                    {
                        NSObject<AUCocoaUIBase>* factory = [[factoryClass alloc] init];
                        v = [[factory uiViewForAudioUnit: unit withSize: NSZeroSize] retain];
                        [factory release];
                    }
                }

                if (info->mCocoaAUViewBundleLocation != nullptr)
                    CFRelease (info->mCocoaAUViewBundleLocation);

                for (size_t i = 0; i < numClasses; ++i)
                    if (info->mCocoaAUViewClass[i] != nullptr)
                        CFRelease (info->mCocoaAUViewClass[i]);
            }
        }
    }

    // The system's view of the parameters
    if (v == nil)
    {
        auto* generic = [[AUGenericView alloc] initWithAudioUnit: unit
                                                    displayFlags: AUViewTitleDisplayFlag | AUViewPropertiesDisplayFlag | AUViewParametersDisplayFlag];
        [generic setShowsExpertParameters: YES];
        v = generic;
        viewResizable = true;
    }

    if (v == nil)
        return false;

    // A view with no size of its own (some view controllers) gets one
    auto frame = [v frame];

    if (frame.size.width < 1 || frame.size.height < 1)
    {
        NSSize preferred = NSMakeSize (400, 300);

        if (viewController != nullptr)
        {
            auto ps = [(NSViewController*) viewController preferredContentSize];

            if (ps.width >= 1 && ps.height >= 1)
                preferred = ps;
        }

        [v setFrameSize: preferred];
    }

    view = v;
    return true;
}

bool Plugin::editorAttach (void* nativeParent)
{
    if (view == nullptr || nativeParent == nullptr)
        return false;

    auto* v = (NSView*) view;
    [(NSView*) nativeParent addSubview: v];
    [v setFrameOrigin: NSMakePoint (0, 0)];

    // The unit resizing its own view
    [v setPostsFrameChangedNotifications: YES];

    auto* observer = [[NSNotificationCenter defaultCenter] addObserverForName: NSViewFrameDidChangeNotification
                                                                       object: v
                                                                        queue: nil
                                                                   usingBlock: ^(NSNotification*)
                                                                   {
                                                                       if (settingSize || view == nullptr)
                                                                           return;

                                                                       auto size = [(NSView*) view frame].size;
                                                                       viewResized ((uint32_t) std::lround (size.width),
                                                                                    (uint32_t) std::lround (size.height));
                                                                   }];
    viewObserver = [observer retain];
    return true;
}

void Plugin::viewResized (uint32_t width, uint32_t height)
{
    if (listener != nullptr && width > 0 && height > 0)
        listener->editorResizeRequested (width, height);
}

bool Plugin::editorGetSize (uint32_t& width, uint32_t& height) const
{
    if (view == nullptr)
        return false;

    auto size = [(NSView*) view frame].size;
    width = (uint32_t) std::lround (size.width);
    height = (uint32_t) std::lround (size.height);
    return width > 0 && height > 0;
}

bool Plugin::editorCanResize() const
{
    return view != nullptr && viewResizable;
}

bool Plugin::editorSetSize (uint32_t& width, uint32_t& height)
{
    if (view == nullptr)
        return false;

    settingSize = true;
    [(NSView*) view setFrameSize: NSMakeSize (width, height)];
    settingSize = false;

    return editorGetSize (width, height);
}

void Plugin::editorDestroy()
{
    if (viewObserver != nullptr)
    {
        [[NSNotificationCenter defaultCenter] removeObserver: (NSObject*) viewObserver];
        [(NSObject*) viewObserver release];
        viewObserver = nullptr;
    }

    if (view != nullptr)
    {
        [(NSView*) view removeFromSuperview];
        [(NSView*) view release];
        view = nullptr;
    }

    if (viewController != nullptr)
    {
        [(NSViewController*) viewController release];
        viewController = nullptr;
    }

    viewResizable = false;
}

} // namespace elsewhere::au
