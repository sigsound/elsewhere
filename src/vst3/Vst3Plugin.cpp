// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Vst3Plugin.h"
#include "Vst3Format.h"
#include "Vst3Host.h"

#include <pluginterfaces/gui/iplugviewcontentscalesupport.h>
#include <pluginterfaces/vst/ivstmidicontrollers.h>
#include <pluginterfaces/vst/ivstunits.h>
#include <pluginterfaces/vst/vstspeaker.h>

#include <algorithm>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>

namespace elsewhere::vst3
{
using namespace Steinberg;
using namespace Steinberg::Vst;

namespace
{
    int64_t nowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds> (steady_clock::now().time_since_epoch()).count();
    }

    // No audio for this long and the main thread may stand in for the audio thread
    constexpr int64_t audioIdleMs = 150;

    const char* platformType()
    {
       #if defined (__APPLE__)
        return kPlatformTypeNSView;
       #elif defined (_WIN32)
        return kPlatformTypeHWND;
       #else
        return nullptr;     // embedded editors aren't supported here yet
       #endif
    }

    uint32_t channelsIn (SpeakerArrangement a)    { return (uint32_t) std::bitset<64> (a).count(); }

    SpeakerArrangement arrangementFor (uint32_t channels)
    {
        if (channels == 1)  return SpeakerArr::kMono;
        if (channels == 2)  return SpeakerArr::kStereo;
        return channels >= 64 ? ~(SpeakerArrangement) 0 : (((SpeakerArrangement) 1 << channels) - 1);
    }
}

//==============================================================================
/** A parameter's changes within one block. */
class ParamQueue final : public IParamValueQueue
{
public:
    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        if (sameId (iid, FUnknown_iid) || sameId (iid, IParamValueQueue_iid))
        {
            *obj = static_cast<IParamValueQueue*> (this);
            return kResultOk;
        }

        *obj = nullptr;
        return kNoInterface;
    }

    // Owned by its ParameterChanges
    uint32 PLUGIN_API addRef() override     { return 1; }
    uint32 PLUGIN_API release() override    { return 1; }

    ParamID PLUGIN_API getParameterId() override    { return id; }
    int32 PLUGIN_API getPointCount() override       { return count; }

    tresult PLUGIN_API getPoint (int32 index, int32& sampleOffset, ParamValue& value) override
    {
        if (index < 0 || index >= count)
            return kInvalidArgument;

        sampleOffset = points[(size_t) index].first;
        value = points[(size_t) index].second;
        return kResultOk;
    }

    tresult PLUGIN_API addPoint (int32 sampleOffset, ParamValue value, int32& index) override
    {
        // One point per offset, in time order
        for (int32 i = 0; i < count; ++i)
        {
            if (points[(size_t) i].first == sampleOffset)
            {
                points[(size_t) i].second = value;
                index = i;
                return kResultOk;
            }
        }

        if (count >= maxPoints)
            return kResultFalse;

        auto i = count++;

        while (i > 0 && points[(size_t) i - 1].first > sampleOffset)
        {
            points[(size_t) i] = points[(size_t) i - 1];
            --i;
        }

        points[(size_t) i] = { sampleOffset, value };
        index = i;
        return kResultOk;
    }

    static constexpr int32 maxPoints = 64;
    ParamID id = 0;
    int32 count = 0;
    int64_t paramIndex = -1;
    std::array<std::pair<int32, ParamValue>, maxPoints> points {};
};

/** Parameter changes for one block, in or out. Never allocates once prepared. */
class ParameterChanges final : public IParameterChanges
{
public:
    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        if (sameId (iid, FUnknown_iid) || sameId (iid, IParameterChanges_iid))
        {
            *obj = static_cast<IParameterChanges*> (this);
            addRef();
            return kResultOk;
        }

        *obj = nullptr;
        return kNoInterface;
    }

    ELSEWHERE_VST3_REFCOUNTED

    void prepare (const std::unordered_map<ParamID, size_t>& ids)
    {
        indexById = &ids;
        queues.assign (ids.size() + 32, {});
        slotOfIndex.assign (ids.size(), -1);
        used = 0;
    }

    void clear()
    {
        for (int32 i = 0; i < used; ++i)
            if (auto p = queues[(size_t) i].paramIndex; p >= 0)
                slotOfIndex[(size_t) p] = -1;

        used = 0;
    }

    int32 PLUGIN_API getParameterCount() override   { return used; }

    IParamValueQueue* PLUGIN_API getParameterData (int32 index) override
    {
        return index >= 0 && index < used ? &queues[(size_t) index] : nullptr;
    }

    IParamValueQueue* PLUGIN_API addParameterData (const ParamID& id, int32& index) override
    {
        int64_t paramIndex = -1;

        if (indexById != nullptr)
            if (auto it = indexById->find (id); it != indexById->end())
                paramIndex = (int64_t) it->second;

        if (paramIndex >= 0 && slotOfIndex[(size_t) paramIndex] >= 0)
        {
            index = slotOfIndex[(size_t) paramIndex];
            return &queues[(size_t) index];
        }

        if (paramIndex < 0)
        {
            for (int32 i = 0; i < used; ++i)
            {
                if (queues[(size_t) i].id == id)
                {
                    index = i;
                    return &queues[(size_t) i];
                }
            }
        }

        if ((size_t) used >= queues.size())
            return nullptr;

        index = used++;
        auto& q = queues[(size_t) index];
        q.id = id;
        q.count = 0;
        q.paramIndex = paramIndex;

        if (paramIndex >= 0)
            slotOfIndex[(size_t) paramIndex] = index;

        return &q;
    }

private:
    const std::unordered_map<ParamID, size_t>* indexById = nullptr;
    std::vector<ParamQueue> queues;
    std::vector<int32> slotOfIndex;
    int32 used = 0;
};

/** Note and controller events for one block, in or out. Never allocates once prepared. */
class EventList final : public IEventList
{
public:
    EventList()     { events.reserve (2048); }

    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        if (sameId (iid, FUnknown_iid) || sameId (iid, IEventList_iid))
        {
            *obj = static_cast<IEventList*> (this);
            addRef();
            return kResultOk;
        }

        *obj = nullptr;
        return kNoInterface;
    }

    ELSEWHERE_VST3_REFCOUNTED

    void clear()                                { events.clear(); }
    int32 PLUGIN_API getEventCount() override   { return (int32) events.size(); }

    tresult PLUGIN_API getEvent (int32 index, Event& e) override
    {
        if (index < 0 || (size_t) index >= events.size())
            return kInvalidArgument;

        e = events[(size_t) index];
        return kResultOk;
    }

    tresult PLUGIN_API addEvent (Event& e) override
    {
        if (events.size() >= events.capacity())
            return kResultFalse;    // never allocate on the audio thread

        events.push_back (e);
        return kResultOk;
    }

private:
    std::vector<Event> events;
};

//==============================================================================
/** What the plug-in's controller calls back into. */
class ComponentHandler final : public IComponentHandler, public IComponentHandler2
{
public:
    explicit ComponentHandler (Plugin& p) : owner (&p) {}
    void detach()       { owner = nullptr; }

    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        if (sameId (iid, FUnknown_iid) || sameId (iid, IComponentHandler_iid))
        {
            *obj = static_cast<IComponentHandler*> (this);
            addRef();
            return kResultOk;
        }

        if (sameId (iid, IComponentHandler2_iid))
        {
            *obj = static_cast<IComponentHandler2*> (this);
            addRef();
            return kResultOk;
        }

        *obj = nullptr;
        return kNoInterface;
    }

    ELSEWHERE_VST3_REFCOUNTED

    tresult PLUGIN_API beginEdit (ParamID id) override                      { if (owner) owner->controllerBeganEdit (id); return kResultOk; }
    tresult PLUGIN_API performEdit (ParamID id, ParamValue value) override  { if (owner) owner->controllerEdited (id, value); return kResultOk; }
    tresult PLUGIN_API endEdit (ParamID id) override                        { if (owner) owner->controllerEndedEdit (id); return kResultOk; }
    tresult PLUGIN_API restartComponent (int32 flags) override              { if (owner) owner->controllerRestart (flags); return kResultOk; }

    tresult PLUGIN_API setDirty (TBool) override                            { if (owner) owner->stateDirty = true; return kResultOk; }
    tresult PLUGIN_API requestOpenEditor (FIDString) override               { return kResultFalse; }
    tresult PLUGIN_API startGroupEdit() override                            { return kResultOk; }
    tresult PLUGIN_API finishGroupEdit() override                           { return kResultOk; }

private:
    Plugin* owner;
};

/** The window the plug-in's editor lives in, as the editor sees it. */
class PlugFrame final : public IPlugFrame
{
public:
    explicit PlugFrame (Plugin& p) : owner (&p) {}
    void detach()       { owner = nullptr; }

    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        if (sameId (iid, FUnknown_iid) || sameId (iid, IPlugFrame_iid))
        {
            *obj = static_cast<IPlugFrame*> (this);
            addRef();
            return kResultOk;
        }

        *obj = nullptr;
        return kNoInterface;
    }

    ELSEWHERE_VST3_REFCOUNTED

    tresult PLUGIN_API resizeView (IPlugView* view, ViewRect* newSize) override
    {
        return owner != nullptr && view != nullptr && newSize != nullptr && owner->viewResizeRequested (view, newSize)
                 ? kResultTrue : kResultFalse;
    }

private:
    Plugin* owner;
};

//==============================================================================
std::unique_ptr<Plugin> Plugin::create (std::shared_ptr<Module> module, const ClassInfo& info, std::string& error)
{
    if (module == nullptr)
    {
        error = "the plug-in file isn't loaded";
        return {};
    }

    std::unique_ptr<Plugin> p (new Plugin());
    p->module = std::move (module);
    p->info = info;

    if (! p->setUp (error))
        return {};

    return p;
}

bool Plugin::setUp (std::string& error)
{
    auto* factory = module->getFactory();
    void* obj = nullptr;

    if (factory->createInstance (reinterpret_cast<FIDString> (info.cid.data()), reinterpret_cast<FIDString> (IComponent_iid), &obj) != kResultOk
         || obj == nullptr)
    {
        error = "the plug-in couldn't be created";
        return false;
    }

    component = static_cast<IComponent*> (obj);

    if (component->initialize (hostContext()) != kResultOk)
    {
        error = "the plug-in failed to start";
        return false;
    }

    componentInitialised = true;

    // The controller: the component itself, or a separate object
    controller = queryAs<IEditController> (component, IEditController_iid);
    controllerIsComponent = controller != nullptr;

    if (controller == nullptr)
    {
        TUID controllerId {};

        if (component->getControllerClassId (controllerId) == kResultOk)
        {
            obj = nullptr;

            if (factory->createInstance (reinterpret_cast<FIDString> (controllerId), reinterpret_cast<FIDString> (IEditController_iid), &obj) == kResultOk
                 && obj != nullptr)
            {
                controller = static_cast<IEditController*> (obj);

                if (controller->initialize (hostContext()) == kResultOk)
                    controllerInitialised = true;
                else
                    releaseAndClear (controller);
            }
        }
    }

    processor = queryAs<IAudioProcessor> (component, IAudioProcessor_iid);

    if (processor == nullptr)
    {
        error = "it has no audio processor";
        return false;
    }

    if (processor->canProcessSampleSize (kSample32) != kResultTrue)
    {
        error = "it can't process 32-bit audio";
        return false;
    }

    // A separate controller and processor talk to each other directly
    if (controller != nullptr && ! controllerIsComponent)
    {
        componentConnection = queryAs<IConnectionPoint> (component, IConnectionPoint_iid);
        controllerConnection = queryAs<IConnectionPoint> (controller, IConnectionPoint_iid);

        if (componentConnection != nullptr && controllerConnection != nullptr)
        {
            componentConnection->connect (controllerConnection);
            controllerConnection->connect (componentConnection);
        }
    }

    handler = new ComponentHandler (*this);
    frame = new PlugFrame (*this);

    if (controller != nullptr)
    {
        controller->setComponentHandler (handler);

        // The controller starts from the processor's state
        syncController();
    }

    queryBuses();
    queryParams();
    queryMidiMapping();

    inChanges = new ParameterChanges();
    outChanges = new ParameterChanges();
    inChanges->prepare (indexById);
    outChanges->prepare (indexById);
    inEvents = new EventList();
    outEvents = new EventList();
    return true;
}

Plugin::~Plugin()
{
    editorDestroy();
    deactivate();

    if (controller != nullptr)
        controller->setComponentHandler (nullptr);

    if (componentConnection != nullptr && controllerConnection != nullptr)
    {
        componentConnection->disconnect (controllerConnection);
        controllerConnection->disconnect (componentConnection);
    }

    releaseAndClear (componentConnection);
    releaseAndClear (controllerConnection);
    releaseAndClear (processor);

    if (controller != nullptr && controllerInitialised)
        controller->terminate();

    releaseAndClear (controller);

    if (component != nullptr && componentInitialised)
        component->terminate();

    releaseAndClear (component);

    if (handler != nullptr)     { handler->detach(); handler->release(); }
    if (frame != nullptr)       { frame->detach(); frame->release(); }

    releaseAndClear (inChanges);
    releaseAndClear (outChanges);
    releaseAndClear (inEvents);
    releaseAndClear (outEvents);
}

//==============================================================================
void Plugin::queryBuses()
{
    audioInputs.clear();
    audioOutputs.clear();

    for (auto dir : { kInput, kOutput })
    {
        auto& buses = dir == kInput ? audioInputs : audioOutputs;
        auto count = component->getBusCount (kAudio, dir);

        for (int32 i = 0; i < count; ++i)
        {
            BusInfo bi {};

            if (component->getBusInfo (kAudio, dir, i, bi) != kResultOk)
                continue;

            Bus b;
            b.name = toUtf8 (bi.name, 128);
            b.isMain = bi.busType == kMain;
            b.arrangement = arrangementFor ((uint32_t) std::max (0, bi.channelCount));

            SpeakerArrangement current = 0;

            if (processor->getBusArrangement (dir, i, current) == kResultOk && current != 0)
                b.arrangement = current;

            b.channels = channelsIn (b.arrangement);
            buses.push_back (std::move (b));
        }
    }

    // Confirm the layout it starts with
    std::vector<SpeakerArrangement> ins, outs;

    for (auto& b : audioInputs)     ins.push_back (b.arrangement);
    for (auto& b : audioOutputs)    outs.push_back (b.arrangement);

    processor->setBusArrangements (ins.data(), (int32) ins.size(), outs.data(), (int32) outs.size());

    numEventInputs = component->getBusCount (kEvent, kInput);
    numEventOutputs = component->getBusCount (kEvent, kOutput);
}

void Plugin::queryParams()
{
    std::vector<host::Param> list;
    std::vector<int64_t> groups;

    if (controller != nullptr)
    {
        auto count = controller->getParameterCount();

        for (int32 i = 0; i < count; ++i)
        {
            ParameterInfo pi {};

            if (controller->getParameterInfo (i, pi) != kResultOk)
                continue;

            host::Param p;
            p.id = pi.id;
            p.name = toUtf8 (pi.title, 128);
            p.units = toUtf8 (pi.units, 128);
            p.min = 0.0;
            p.max = 1.0;
            p.defaultValue = std::clamp (std::isfinite (pi.defaultNormalizedValue) ? pi.defaultNormalizedValue : 0.0, 0.0, 1.0);
            p.steps = pi.stepCount > 0 ? (uint32_t) pi.stepCount + 1 : 0;
            p.automatable = (pi.flags & ParameterInfo::kCanAutomate) != 0;
            p.readOnly = (pi.flags & ParameterInfo::kIsReadOnly) != 0;
            p.hidden = (pi.flags & ParameterInfo::kIsHidden) != 0;
            p.bypass = (pi.flags & ParameterInfo::kIsBypass) != 0;
            list.push_back (std::move (p));
            groups.push_back (pi.unitId);
        }
    }

    // Kept in the order projects have always stored them: grouped by unit
    std::map<int64_t, int64_t> parentOfUnit;

    if (auto* units = queryAs<IUnitInfo> (controller, IUnitInfo_iid))
    {
        auto count = units->getUnitCount();

        for (int32 i = 0; i < count; ++i)
        {
            UnitInfo ui {};

            if (units->getUnitInfo (i, ui) == kResultOk)
                parentOfUnit[ui.id] = ui.parentUnitId;
        }

        units->release();
    }

    auto order = host::groupedOrder (groups, kRootUnitId, [&parentOfUnit] (int64_t unit) -> std::optional<int64_t>
    {
        if (auto it = parentOfUnit.find (unit); it != parentOfUnit.end())
            return it->second;

        return std::nullopt;
    });

    std::vector<host::Param> ordered;
    ordered.reserve (list.size());

    for (auto i : order)
        ordered.push_back (list[i]);

    indexById.clear();

    for (size_t i = 0; i < ordered.size(); ++i)
        indexById.emplace (ordered[i].id, i);

    auto n = ordered.size();
    setParams (std::move (ordered));
    pendingValues = std::make_unique<std::atomic<double>[]> (n);
    pendingForController = std::make_unique<std::atomic<double>[]> (n);
    pendingFlags = std::make_unique<std::atomic<bool>[]> (n);
    pendingControllerFlags = std::make_unique<std::atomic<bool>[]> (n);

    refreshParamValues (false);
}

void Plugin::queryMidiMapping()
{
    std::vector<std::array<int64, numMidiControllers>> map;

    if (auto* mapping = queryAs<IMidiMapping> (controller, IMidiMapping_iid))
    {
        map.resize (16);

        for (int16 channel = 0; channel < 16; ++channel)
        {
            map[(size_t) channel].fill (-1);

            for (int16 cc = 0; cc < numMidiControllers; ++cc)
            {
                ParamID id = 0;

                if (mapping->getMidiControllerAssignment (0, channel, (CtrlNumber) cc, id) == kResultTrue)
                    map[(size_t) channel][(size_t) cc] = (int64) id;
            }
        }

        mapping->release();
    }

    std::lock_guard<std::mutex> sl (processLock);
    midiMap = std::move (map);
}

void Plugin::syncController()
{
    if (controller == nullptr)
        return;

    auto* stream = new MemoryStream();

    if (component->getState (stream) == kResultOk)
    {
        stream->seek (0, IBStream::kIBSeekSet, nullptr);
        controller->setComponentState (stream);
    }

    stream->release();
}

void Plugin::refreshParamValues (bool notify)
{
    if (controller == nullptr)
        return;

    for (size_t i = 0; i < params.size(); ++i)
    {
        auto v = controller->getParamNormalized (params[i].id);

        if (! std::isfinite (v))
            continue;

        auto old = values[i].exchange (v);

        if (notify && listener != nullptr && (old < v || old > v))
            listener->paramChangedByPlugin (i, v);
    }
}

std::optional<size_t> Plugin::indexOf (ParamID id) const
{
    if (auto it = indexById.find (id); it != indexById.end())
        return it->second;

    return std::nullopt;
}

//==============================================================================
void Plugin::setParamValue (size_t index, double v)
{
    if (index >= params.size() || ! std::isfinite (v))
        return;

    v = std::clamp (v, 0.0, 1.0);
    storeValue (index, v);

    pendingValues[index].store (v, std::memory_order_relaxed);
    pendingFlags[index].store (true, std::memory_order_release);
    anyPending.store (true, std::memory_order_release);

    pendingForController[index].store (v, std::memory_order_relaxed);
    pendingControllerFlags[index].store (true, std::memory_order_release);
    anyPendingForController.store (true, std::memory_order_release);
}

std::string Plugin::paramValueToText (size_t index, double v) const
{
    if (index >= params.size())
        return {};

    if (controller != nullptr && host::isMainThread())
    {
        String128 text {};

        if (controller->getParamStringByValue (params[index].id, v, text) == kResultOk)
            return toUtf8 (text, 128);
    }

    char buffer[64];
    std::snprintf (buffer, sizeof (buffer), "%.3f", v);
    return buffer;
}

std::optional<double> Plugin::paramTextToValue (size_t index, const std::string& text) const
{
    if (index >= params.size())
        return std::nullopt;

    if (controller != nullptr && host::isMainThread())
    {
        auto u16 = toUtf16 (text);
        std::vector<TChar> buffer (u16.begin(), u16.end());
        buffer.push_back (0);
        ParamValue v = 0.0;

        if (controller->getParamValueByString (params[index].id, buffer.data(), v) == kResultOk && std::isfinite (v))
            return std::clamp (v, 0.0, 1.0);
    }

    char* end = nullptr;
    auto v = std::strtod (text.c_str(), &end);
    return end != text.c_str() && std::isfinite (v) ? std::optional<double> (std::clamp (v, 0.0, 1.0)) : std::nullopt;
}

//==============================================================================
void Plugin::controllerBeganEdit (ParamID id)
{
    auto index = indexOf (id);

    if (! index)
        return;

    if (host::isMainThread())
    {
        if (listener != nullptr)
            listener->paramGestureBegan (*index);
    }
    else
    {
        std::lock_guard<std::mutex> sl (deferredLock);
        deferred.push_back ({ ParamEvent::began, (uint32_t) *index, 0.0 });
    }
}

void Plugin::controllerEdited (ParamID id, double v)
{
    auto index = indexOf (id);

    if (! index || ! std::isfinite (v))
        return;

    v = std::clamp (v, 0.0, 1.0);
    storeValue (*index, v);

    // On to the processor (the controller has it already)
    pendingValues[*index].store (v, std::memory_order_relaxed);
    pendingFlags[*index].store (true, std::memory_order_release);
    anyPending.store (true, std::memory_order_release);

    if (host::isMainThread())
    {
        if (listener != nullptr)
            listener->paramChangedByPlugin (*index, v);
    }
    else
    {
        std::lock_guard<std::mutex> sl (deferredLock);
        deferred.push_back ({ ParamEvent::changed, (uint32_t) *index, v });
    }
}

void Plugin::controllerEndedEdit (ParamID id)
{
    auto index = indexOf (id);

    if (! index)
        return;

    if (host::isMainThread())
    {
        if (listener != nullptr)
            listener->paramGestureEnded (*index);
    }
    else
    {
        std::lock_guard<std::mutex> sl (deferredLock);
        deferred.push_back ({ ParamEvent::ended, (uint32_t) *index, 0.0 });
    }
}

void Plugin::controllerRestart (int32 flags)
{
    if ((flags & kReloadComponent) != 0)            restartRequested = true;
    if ((flags & kLatencyChanged) != 0)             latencyChangedFlag = true;
    if ((flags & kParamValuesChanged) != 0)         paramValuesChangedFlag = true;
    if ((flags & kParamTitlesChanged) != 0)         paramInfoChangedFlag = true;
    if ((flags & kMidiCCAssignmentChanged) != 0)    midiMapChangedFlag = true;
}

bool Plugin::viewResizeRequested (IPlugView* v, ViewRect* newSize)
{
    if (v != view)
        return false;

    auto w = (uint32_t) std::max (1, newSize->getWidth());
    auto h = (uint32_t) std::max (1, newSize->getHeight());

    if (! host::isMainThread())
    {
        pendingResizeW = w;
        pendingResizeH = h;
        return true;
    }

    if (listener == nullptr || ! listener->editorResizeRequested (w, h))
        return false;

    view->onSize (newSize);
    return true;
}

//==============================================================================
bool Plugin::activate (double newSampleRate, uint32_t maxFramesPerBlock)
{
    std::lock_guard<std::mutex> sl (processLock);

    if (active)
    {
        stopProcessingLocked();
        component->setActive (false);
        active = false;
    }

    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    maxFrames = std::max<uint32_t> (maxFramesPerBlock, 32);

    ProcessSetup setup { kRealtime, kSample32, (int32) maxFrames, sampleRate };
    processor->setupProcessing (setup);

    // The main buses and the first event buses are in use
    for (int32 i = 0; i < (int32) audioInputs.size(); ++i)     component->activateBus (kAudio, kInput, i, i == 0);
    for (int32 i = 0; i < (int32) audioOutputs.size(); ++i)    component->activateBus (kAudio, kOutput, i, i == 0);
    for (int32 i = 0; i < numEventInputs; ++i)                  component->activateBus (kEvent, kInput, i, i == 0);
    for (int32 i = 0; i < numEventOutputs; ++i)                 component->activateBus (kEvent, kOutput, i, i == 0);

    prepareBuffers();

    auto result = component->setActive (true);

    if (result != kResultOk && result != kNotImplemented)
        return false;

    active = true;
    continuousSamples = 0;
    restartRequested = false;
    latencyChangedFlag = true;
    return true;
}

void Plugin::deactivate()
{
    std::lock_guard<std::mutex> sl (processLock);

    if (! active)
        return;

    stopProcessingLocked();
    component->setActive (false);
    active = false;
}

void Plugin::prepareBuffers()
{
    auto prepare = [this] (const std::vector<Bus>& buses, std::vector<std::vector<float>>& scratch,
                           std::vector<std::vector<float*>>& pointers, std::vector<AudioBusBuffers>& buffers)
    {
        scratch.assign (buses.size(), {});
        pointers.assign (buses.size(), {});
        buffers.assign (buses.size(), {});

        for (size_t i = 0; i < buses.size(); ++i)
        {
            scratch[i].assign ((size_t) buses[i].channels * maxFrames, 0.0f);
            pointers[i].resize (buses[i].channels);

            for (uint32_t c = 0; c < buses[i].channels; ++c)
                pointers[i][c] = scratch[i].data() + (size_t) c * maxFrames;

            buffers[i].numChannels = (int32) buses[i].channels;
            buffers[i].silenceFlags = 0;
            buffers[i].channelBuffers32 = pointers[i].data();
        }
    };

    prepare (audioInputs, inputScratch, inputPointers, inputBuffers);
    prepare (audioOutputs, outputScratch, outputPointers, outputBuffers);
}

void Plugin::stopProcessingLocked()
{
    if (! processing)
        return;

    processor->setProcessing (false);
    processing = false;
}

bool Plugin::audioIsIdle() const
{
    return ! active || nowMs() - lastProcessMs.load() > audioIdleMs;
}

void Plugin::restartNow()
{
    std::lock_guard<std::mutex> sl (processLock);

    if (! active)
    {
        restartRequested = false;
        return;
    }

    if (processing)
    {
        if (! audioIsIdle())
            return;     // the audio thread stops processing at its next block; restart after that

        stopProcessingLocked();
    }

    component->setActive (false);
    ProcessSetup setup { kRealtime, kSample32, (int32) maxFrames, sampleRate };
    processor->setupProcessing (setup);
    component->setActive (true);
    continuousSamples = 0;
    restartRequested = false;
    latencyChangedFlag = true;
}

//==============================================================================
void Plugin::takePendingParams (int32 sampleOffset)
{
    if (! anyPending.exchange (false, std::memory_order_acq_rel))
        return;

    for (size_t i = 0; i < params.size(); ++i)
    {
        if (! pendingFlags[i].exchange (false, std::memory_order_acq_rel))
            continue;

        int32 queueIndex = 0, pointIndex = 0;
        auto* q = inChanges->addParameterData (params[i].id, queueIndex);

        if (q == nullptr || q->addPoint (sampleOffset, pendingValues[i].load (std::memory_order_relaxed), pointIndex) != kResultOk)
        {
            // Out of room: keep it for the next block
            pendingFlags[i] = true;
            anyPending = true;
        }
    }
}

void Plugin::addMidi (const host::MidiMessage& m, uint32_t sampleOffset)
{
    if (m.size == 0)
        return;

    auto status = (uint8_t) (m.bytes[0] & 0xf0);
    auto channel = (int16) (m.bytes[0] & 0x0f);

    if (numEventInputs > 0 && (status == 0x90 || status == 0x80 || status == 0xa0) && m.size >= 3)
    {
        Event e {};
        e.busIndex = 0;
        e.sampleOffset = (int32) sampleOffset;

        if (status == 0xa0)
        {
            e.type = Event::kPolyPressureEvent;
            e.polyPressure.channel = channel;
            e.polyPressure.pitch = (int16) (m.bytes[1] & 0x7f);
            e.polyPressure.pressure = m.bytes[2] / 127.0f;
            e.polyPressure.noteId = -1;
        }
        else if (status == 0x90 && m.bytes[2] > 0)
        {
            e.type = Event::kNoteOnEvent;
            e.noteOn.channel = channel;
            e.noteOn.pitch = (int16) (m.bytes[1] & 0x7f);
            e.noteOn.velocity = m.bytes[2] / 127.0f;
            e.noteOn.noteId = -1;
        }
        else
        {
            e.type = Event::kNoteOffEvent;
            e.noteOff.channel = channel;
            e.noteOff.pitch = (int16) (m.bytes[1] & 0x7f);
            e.noteOff.velocity = status == 0x80 ? m.bytes[2] / 127.0f : 0.0f;
            e.noteOff.noteId = -1;
        }

        inEvents->addEvent (e);
        return;
    }

    // Controllers, pitch bend and channel pressure reach VST3 plug-ins as the parameters they map them to
    int ctrl = -1;
    double value = 0.0;

    if (status == 0xb0 && m.size >= 3)          { ctrl = m.bytes[1] & 0x7f; value = (m.bytes[2] & 0x7f) / 127.0; }
    else if (status == 0xd0 && m.size >= 2)     { ctrl = kAfterTouch; value = (m.bytes[1] & 0x7f) / 127.0; }
    else if (status == 0xe0 && m.size >= 3)     { ctrl = kPitchBend; value = (((m.bytes[2] & 0x7f) << 7) | (m.bytes[1] & 0x7f)) / 16383.0; }

    if (ctrl < 0 || midiMap.empty())
        return;

    auto id = midiMap[(size_t) channel][(size_t) ctrl];

    if (id < 0)
        return;

    int32 queueIndex = 0, pointIndex = 0;

    if (auto* q = inChanges->addParameterData ((ParamID) id, queueIndex))
        q->addPoint ((int32) sampleOffset, value, pointIndex);

    if (auto index = indexOf ((ParamID) id))
    {
        storeValue (*index, value);
        fromPlugin.push ({ ParamEvent::changed, (uint32_t) *index, value });
        toController.push ({ (uint32_t) *index, value });
    }
}

void Plugin::readOutputs (uint32_t chunkStart, std::vector<host::MidiMessage>* midiOut)
{
    // Parameters the processor changed: the last value in the block
    for (int32 i = 0; i < outChanges->getParameterCount(); ++i)
    {
        auto* q = outChanges->getParameterData (i);
        auto count = q != nullptr ? q->getPointCount() : 0;

        if (count <= 0)
            continue;

        int32 offset = 0;
        ParamValue v = 0.0;

        if (q->getPoint (count - 1, offset, v) != kResultOk || ! std::isfinite (v))
            continue;

        if (auto index = indexOf (q->getParameterId()))
        {
            storeValue (*index, v);
            fromPlugin.push ({ ParamEvent::changed, (uint32_t) *index, v });
            toController.push ({ (uint32_t) *index, v });
        }
    }

    if (midiOut == nullptr)
        return;

    auto add = [midiOut, chunkStart] (int32 offset, uint8_t b0, uint8_t b1, uint8_t b2)
    {
        if (midiOut->size() >= midiOut->capacity())
            return;

        host::MidiMessage m;
        m.time = chunkStart + (uint32_t) std::max (0, offset);
        m.size = (b0 & 0xf0) == 0xc0 || (b0 & 0xf0) == 0xd0 ? 2 : 3;
        m.bytes[0] = b0; m.bytes[1] = b1; m.bytes[2] = b2;
        midiOut->push_back (m);
    };

    auto ch = [] (int c)                { return (uint8_t) (c >= 0 && c < 16 ? c : 0); };
    auto byte7 = [] (double v)          { return (uint8_t) std::clamp ((int) std::lround (v * 127.0), 0, 127); };

    for (int32 i = 0; i < outEvents->getEventCount(); ++i)
    {
        Event e {};

        if (outEvents->getEvent (i, e) != kResultOk)
            continue;

        switch (e.type)
        {
            case Event::kNoteOnEvent:
                add (e.sampleOffset, (uint8_t) (0x90 | ch (e.noteOn.channel)), (uint8_t) (e.noteOn.pitch & 0x7f),
                     (uint8_t) std::max<int> (1, byte7 (e.noteOn.velocity)));
                break;

            case Event::kNoteOffEvent:
                add (e.sampleOffset, (uint8_t) (0x80 | ch (e.noteOff.channel)), (uint8_t) (e.noteOff.pitch & 0x7f), byte7 (e.noteOff.velocity));
                break;

            case Event::kPolyPressureEvent:
                add (e.sampleOffset, (uint8_t) (0xa0 | ch (e.polyPressure.channel)), (uint8_t) (e.polyPressure.pitch & 0x7f),
                     byte7 (e.polyPressure.pressure));
                break;

            case Event::kLegacyMIDICCOutEvent:
            {
                auto& cc = e.midiCCOut;
                auto c = ch (cc.channel);

                if (cc.controlNumber < 128)                     add (e.sampleOffset, (uint8_t) (0xb0 | c), cc.controlNumber, (uint8_t) (cc.value & 0x7f));
                else if (cc.controlNumber == kAfterTouch)       add (e.sampleOffset, (uint8_t) (0xd0 | c), (uint8_t) (cc.value & 0x7f), 0);
                else if (cc.controlNumber == kPitchBend)        add (e.sampleOffset, (uint8_t) (0xe0 | c), (uint8_t) (cc.value & 0x7f), (uint8_t) (cc.value2 & 0x7f));
                else if (cc.controlNumber == kCtrlProgramChange) add (e.sampleOffset, (uint8_t) (0xc0 | c), (uint8_t) (cc.value & 0x7f), 0);
                else if (cc.controlNumber == kCtrlPolyPressure) add (e.sampleOffset, (uint8_t) (0xa0 | c), (uint8_t) (cc.value & 0x7f), (uint8_t) (cc.value2 & 0x7f));
                break;
            }

            default:
                break;
        }
    }
}

void Plugin::process (const float* const* inputs, uint32_t numInputs, float* const* outputs, uint32_t numOutputs,
                      uint32_t numFrames, const host::MidiMessage* midiIn, size_t numMidiIn,
                      std::vector<host::MidiMessage>& midiOut, const host::Transport& t)
{
    auto silence = [&]
    {
        for (uint32_t c = 0; c < numOutputs; ++c)
            std::fill (outputs[c], outputs[c] + numFrames, 0.0f);
    };

    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (! sl.owns_lock() || ! active)
    {
        silence();
        return;
    }

    lastProcessMs = nowMs();

    if (restartRequested)
    {
        stopProcessingLocked();
        silence();
        return;
    }

    if (! processing)
    {
        processor->setProcessing (true);
        processing = true;
    }

    ProcessContext ctx {};
    ctx.sampleRate = sampleRate;
    size_t midiIndex = 0;

    for (uint32_t start = 0; start < numFrames; start += maxFrames)
    {
        auto frames = std::min (maxFrames, numFrames - start);
        bool lastChunk = start + frames >= numFrames;

        // Where this chunk is in the song
        ctx.state = ProcessContext::kContTimeValid;
        ctx.continousTimeSamples = continuousSamples;
        ctx.projectTimeSamples = t.samples + start;

        if (t.valid)
        {
            ctx.state |= ProcessContext::kTempoValid | ProcessContext::kTimeSigValid
                           | ProcessContext::kProjectTimeMusicValid | ProcessContext::kBarPositionValid
                           | (t.playing ? ProcessContext::kPlaying : 0u)
                           | (t.recording ? ProcessContext::kRecording : 0u)
                           | (t.looping ? (ProcessContext::kCycleActive | ProcessContext::kCycleValid) : 0u);
            ctx.tempo = t.bpm;
            ctx.timeSigNumerator = t.timeSigNumerator;
            ctx.timeSigDenominator = t.timeSigDenominator;
            ctx.projectTimeMusic = t.beats + (t.playing ? start / sampleRate * t.bpm / 60.0 : 0.0);
            ctx.barPositionMusic = t.barStartBeats;
            ctx.cycleStartMusic = t.loopStartBeats;
            ctx.cycleEndMusic = t.loopEndBeats;
        }

        // Our own copy of the inputs, so the plug-in can write outputs over the same memory
        for (size_t bus = 0; bus < audioInputs.size(); ++bus)
        {
            for (uint32_t c = 0; c < audioInputs[bus].channels; ++c)
            {
                auto* dest = inputPointers[bus][c];

                if (bus == 0 && c < numInputs)
                    std::copy (inputs[c] + start, inputs[c] + start + frames, dest);
                else
                    std::fill (dest, dest + frames, 0.0f);
            }
        }

        // The main output writes straight into the host's buffer; other buses into our own
        for (size_t bus = 0; bus < audioOutputs.size(); ++bus)
        {
            for (uint32_t c = 0; c < audioOutputs[bus].channels; ++c)
                outputPointers[bus][c] = (bus == 0 && c < numOutputs) ? outputs[c] + start
                                                                       : outputScratch[bus].data() + (size_t) c * maxFrames;

            outputBuffers[bus].channelBuffers32 = outputPointers[bus].data();
            outputBuffers[bus].silenceFlags = 0;
        }

        for (auto& b : inputBuffers)
            b.silenceFlags = 0;

        inChanges->clear();
        outChanges->clear();
        inEvents->clear();
        outEvents->clear();

        if (start == 0)
            takePendingParams (0);

        // This chunk's MIDI (the last chunk takes any stragglers timed past the block)
        auto end = start + frames;

        while (midiIndex < numMidiIn && (midiIn[midiIndex].time < end || lastChunk))
        {
            auto& m = midiIn[midiIndex++];
            auto offset = (uint32_t) std::min<int64_t> (std::max<int64_t> ((int64_t) m.time - start, 0), frames - 1);
            addMidi (m, offset);
        }

        ProcessData data;
        data.processMode = kRealtime;
        data.symbolicSampleSize = kSample32;
        data.numSamples = (int32) frames;
        data.numInputs = (int32) inputBuffers.size();
        data.numOutputs = (int32) outputBuffers.size();
        data.inputs = inputBuffers.empty() ? nullptr : inputBuffers.data();
        data.outputs = outputBuffers.empty() ? nullptr : outputBuffers.data();
        data.inputParameterChanges = inChanges;
        data.outputParameterChanges = outChanges;
        data.inputEvents = numEventInputs > 0 ? inEvents : nullptr;
        data.outputEvents = numEventOutputs > 0 ? outEvents : nullptr;
        data.processContext = &ctx;

        if (processor->process (data) != kResultOk && ! audioOutputs.empty())
            for (uint32_t c = 0; c < std::min (numOutputs, audioOutputs[0].channels); ++c)
                std::fill (outputPointers[0][c], outputPointers[0][c] + frames, 0.0f);

        readOutputs (start, &midiOut);
        continuousSamples += frames;
    }

    // Host channels the plug-in has no output for
    for (uint32_t c = getMainOutputChannels(); c < numOutputs; ++c)
        std::fill (outputs[c], outputs[c] + numFrames, 0.0f);

    blocksProcessed.fetch_add (1, std::memory_order_release);
}

void Plugin::flushToProcessor()
{
    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (! sl.owns_lock() || ! active)
        return;

    // No audio is running: hand the changes over in a block with no samples
    inChanges->clear();
    outChanges->clear();
    takePendingParams (0);

    ProcessData data;
    data.processMode = kRealtime;
    data.symbolicSampleSize = kSample32;
    data.numSamples = 0;
    data.inputParameterChanges = inChanges;
    data.outputParameterChanges = outChanges;
    processor->process (data);

    readOutputs (0, nullptr);
}

void Plugin::reset()
{
    // VST3 has no reset of its own: switching the processor off and on again clears voices and tails
    std::unique_lock<std::mutex> sl (processLock, std::try_to_lock);

    if (! sl.owns_lock() || ! active)
        return;

    stopProcessingLocked();
    component->setActive (false);
    component->setActive (true);
}

//==============================================================================
void Plugin::idle()
{
    if (component == nullptr)
        return;

    if (restartRequested)
        restartNow();

    if (anyPending && audioIsIdle())
        flushToProcessor();

    if (controller != nullptr)
    {
        // The host's changes, for the controller
        if (anyPendingForController.exchange (false, std::memory_order_acq_rel))
            for (size_t i = 0; i < params.size(); ++i)
                if (pendingControllerFlags[i].exchange (false, std::memory_order_acq_rel))
                    controller->setParamNormalized (params[i].id, pendingForController[i].load (std::memory_order_relaxed));

        // And the processor's
        ControllerUpdate u;

        while (toController.pop (u))
            if (u.index < params.size())
                controller->setParamNormalized (params[u.index].id, u.value);
    }

    deliverParamEvents();

    std::vector<ParamEvent> late;
    {
        std::lock_guard<std::mutex> sl (deferredLock);
        late.swap (deferred);
    }

    for (auto& e : late)
    {
        if (listener == nullptr || e.index >= params.size())
            continue;

        switch (e.type)
        {
            case ParamEvent::changed:   listener->paramChangedByPlugin (e.index, e.value); break;
            case ParamEvent::began:     listener->paramGestureBegan (e.index); break;
            case ParamEvent::ended:     listener->paramGestureEnded (e.index); break;
        }
    }

    if (paramValuesChangedFlag.exchange (false))
        refreshParamValues (true);

    // A plug-in that's playing may take a state it's loaded only as it plays its next block, and
    // not say so: the controller's given the processor's state again once it has (and once any
    // change made since has reached the processor, so it isn't put back)
    if (refreshAfterLoad && ! anyPending && blocksProcessed.load (std::memory_order_acquire) > blocksAtLoad)
    {
        refreshAfterLoad = false;
        syncController();
        refreshParamValues (true);
    }

    if (paramInfoChangedFlag.exchange (false) && controller != nullptr)
    {
        // Names can change; the list itself stays as the host first saw it
        auto count = controller->getParameterCount();

        for (int32 i = 0; i < count; ++i)
        {
            ParameterInfo pi {};

            if (controller->getParameterInfo (i, pi) == kResultOk)
            {
                if (auto index = indexOf (pi.id))
                {
                    params[*index].name = toUtf8 (pi.title, 128);
                    params[*index].units = toUtf8 (pi.units, 128);
                }
            }
        }

        if (listener != nullptr)
            listener->paramInfoChanged();
    }

    if (midiMapChangedFlag.exchange (false))
        queryMidiMapping();

    if (latencyChangedFlag.exchange (false) && listener != nullptr)
        listener->latencyChanged (getLatency());

    if (stateDirty.exchange (false) && listener != nullptr)
        listener->stateChanged();

    if (auto w = pendingResizeW.exchange (0), h = pendingResizeH.exchange (0); w > 0 && h > 0 && view != nullptr)
    {
        if (listener != nullptr && listener->editorResizeRequested (w, h))
        {
            ViewRect r (0, 0, (int32) w, (int32) h);
            view->onSize (&r);
        }
    }
}

//==============================================================================
bool Plugin::saveState (std::vector<uint8_t>& out)
{
    out.clear();

    // Host changes still waiting for audio should be in the saved state
    if (anyPending && audioIsIdle())
        flushToProcessor();

    State state;
    auto* stream = new MemoryStream();

    if (component->getState (stream) == kResultOk)
        state.component = stream->data;

    stream->release();

    if (controller != nullptr)
    {
        stream = new MemoryStream();

        if (controller->getState (stream) == kResultOk)
            state.controller = stream->data;

        stream->release();
    }

    if (! state.component && ! state.controller)
        return false;

    out = encodeState (state);
    return true;
}

bool Plugin::loadState (const void* data, size_t size)
{
    auto state = decodeState (data, size);

    if (! state)
        return false;

    if (state->component)
    {
        auto* stream = new MemoryStream (*state->component);
        component->setState (stream);

        if (controller != nullptr)
        {
            stream->seek (0, IBStream::kIBSeekSet, nullptr);
            controller->setComponentState (stream);
        }

        stream->release();
    }

    if (state->controller && controller != nullptr)
    {
        auto* stream = new MemoryStream (*state->controller);
        controller->setState (stream);
        stream->release();
    }

    // The values the state brought, and nothing older still waiting to go to the processor or the controller
    anyPending = false;
    anyPendingForController = false;

    for (size_t i = 0; i < params.size(); ++i)
        pendingFlags[i] = pendingControllerFlags[i] = false;

    refreshParamValues (true);
    blocksAtLoad = blocksProcessed.load (std::memory_order_acquire);
    refreshAfterLoad = true;
    return true;
}

uint32_t Plugin::getLatency() const
{
    return active ? processor->getLatencySamples() : 0;
}

uint32_t Plugin::getTail() const
{
    return active ? processor->getTailSamples() : 0;
}

//==============================================================================
bool Plugin::hasEditor() const
{
    if (controller == nullptr || platformType() == nullptr)
        return false;

    if (view != nullptr)
        return true;

    if (! hasView)
    {
        auto* v = controller->createView (ViewType::kEditor);
        hasView = v != nullptr && v->isPlatformTypeSupported (platformType()) == kResultTrue;

        if (v != nullptr)
            v->release();
    }

    return *hasView;
}

bool Plugin::editorCreate ([[maybe_unused]] double scale)
{
    if (view != nullptr)
        return true;

    if (controller == nullptr || platformType() == nullptr)
        return false;

    view = controller->createView (ViewType::kEditor);

    if (view == nullptr)
        return false;

    if (view->isPlatformTypeSupported (platformType()) != kResultTrue)
    {
        releaseAndClear (view);
        return false;
    }

    view->setFrame (frame);

   #if defined (_WIN32)
    // Windows editors work in physical pixels
    if (auto* scaling = queryAs<IPlugViewContentScaleSupport> (view, IPlugViewContentScaleSupport_iid))
    {
        scaling->setContentScaleFactor ((IPlugViewContentScaleSupport::ScaleFactor) scale);
        scaling->release();
    }
   #endif

    return true;
}

bool Plugin::editorAttach (void* nativeParent)
{
    return view != nullptr && nativeParent != nullptr && view->attached (nativeParent, platformType()) == kResultOk;
}

bool Plugin::editorGetSize (uint32_t& width, uint32_t& height) const
{
    ViewRect r {};

    if (view == nullptr || view->getSize (&r) != kResultOk || r.getWidth() <= 0 || r.getHeight() <= 0)
        return false;

    width = (uint32_t) r.getWidth();
    height = (uint32_t) r.getHeight();
    return true;
}

bool Plugin::editorCanResize() const
{
    return view != nullptr && view->canResize() == kResultTrue;
}

bool Plugin::editorSetSize (uint32_t& width, uint32_t& height)
{
    if (! editorCanResize())
        return false;

    ViewRect r (0, 0, (int32) width, (int32) height);

    if (view->checkSizeConstraint (&r) == kResultTrue)
    {
        width = (uint32_t) std::max (1, r.getWidth());
        height = (uint32_t) std::max (1, r.getHeight());
    }

    return view->onSize (&r) == kResultOk;
}

void Plugin::editorDestroy()
{
    if (view == nullptr)
        return;

    view->removed();
    view->setFrame (nullptr);
    releaseAndClear (view);
}

} // namespace elsewhere::vst3
