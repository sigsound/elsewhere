// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostedPlugin.h"
#include "EditSelection.h"
#include "OwnEngine.h"
#include "../TempoMap.h"
#include "../../HostedFormat.h"
#include "../../PluginWindows.h"
#include "../../KnownPlugins.h"
#include "../../host/HostFormat.h"

namespace elsewhere
{
namespace hs = engine::hosted;

namespace
{
    std::optional<bool>& testOverride()
    {
        static std::optional<bool> o;
        return o;
    }

    juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }

    /** The plug-in list, as the hosts describe plug-ins, in its order. */
    std::vector<host::Description> knownPlugins (te::Engine&)
    {
        return KnownPlugins::get().descriptions();
    }

    HostedPluginFormat* ownFormatFor (te::Engine& engine, const juce::String& name)
    {
        for (auto* f : engine.getPluginManager().pluginFormatManager.getFormats())
            if (f->getName() == name)
                return dynamic_cast<HostedPluginFormat*> (f);

        return nullptr;
    }

    hs::SavedPlugin savedIn (const juce::ValueTree& state)
    {
        hs::SavedPlugin s;
        s.name = state[te::IDs::name].toString().toStdString();
        s.manufacturer = state[te::IDs::manufacturer].toString().toStdString();
        s.identifier = state[te::IDs::filename].toString().toStdString();
        s.uniqueId = hs::fromHex (state[te::IDs::uniqueId].toString().toStdString());
        s.deprecatedUid = hs::fromHex (state[te::IDs::uid].toString().toStdString());
        return s;
    }

    /** The bus layout as projects keep it (Tracktion's LAYOUT tree, written as binary). */
    juce::MemoryBlock layoutProperty (uint32_t ins, uint32_t outs)
    {
        auto buses = [] (const juce::Identifier& type, uint32_t channels)
        {
            juce::ValueTree v (type);

            if (channels > 0)
                v.addChild (te::createValueTree (te::IDs::BUS,
                                                 te::IDs::index, 0,
                                                 te::IDs::layout, channelSetForHosted (channels).getSpeakerArrangementAsString()), -1, nullptr);

            return v;
        };

        juce::MemoryBlock mb;

        if (ins == 0 && outs == 0)
            return mb;

        juce::ValueTree v (te::IDs::LAYOUT);

        if (ins > 0)     v.addChild (buses (te::IDs::INPUTS, ins), -1, nullptr);
        if (outs > 0)    v.addChild (buses (te::IDs::OUTPUTS, outs), -1, nullptr);

        juce::MemoryOutputStream os (mb, false);
        v.writeToStream (os);
        return mb;
    }
}

//==============================================================================
/** One of the plug-in's controls, as Tracktion's automation and views see it (0 to 1). */
class HostedPlugin::Control : public te::AutomatableParameter
{
public:
    Control (HostedPlugin& o, const hs::Control& c)
        : te::AutomatableParameter (str (c.id), str (c.name), o, { 0.0f, 1.0f }),
          owner (o), index (c.index), shownName (str (c.name))
    {
    }

    ~Control() override
    {
        notifyListenersOfDeletion();
    }

    size_t getIndex() const noexcept        { return index; }

    /** The plug-in's own value for it, 0 to 1. */
    float pluginValue() const
    {
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams())
            return (float) p->getParam (index).toNormalised (p->getParamValue (index));

        return getCurrentValue();
    }

    void parameterChanged (float v, bool byAutomation) override
    {
        // As Tracktion's: the plug-in's told now, only when it has something else. Where the
        // engine's moving it, the engine's value follows as it plays (process()), as on Tracktion's
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams() && pluginValue() != v)
        {
            if (! byAutomation)
                owner.edit.pluginChanged (owner);

            p->setParamValue (index, p->getParam (index).fromNormalised (v));
        }
    }

    juce::String getParameterName() const override             { return shownName; }
    juce::String getParameterShortName (int length) const override   { return name().substring (0, length); }

    juce::String getLabel() override
    {
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams())
            return str (p->getParam (index).units);

        return {};
    }

    std::optional<float> getDefaultValue() const override
    {
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams())
            return (float) p->getParam (index).toNormalised (p->getParam (index).defaultValue);

        return {};
    }

    juce::String valueToString (float v) override
    {
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams())
            return str (p->paramValueToText (index, p->getParam (index).fromNormalised (v))).substring (0, 16);

        return juce::String (v, 2);
    }

    float stringToValue (const juce::String& text) override
    {
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams())
        {
            if (auto v = p->paramTextToValue (index, text.toStdString()))
                return (float) p->getParam (index).toNormalised (*v);

            return pluginValue();
        }

        return te::dbStringToDb (text);
    }

    juce::String getCurrentValueAsString() override
    {
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams())
            return str (p->paramValueToText (index, p->getParamValue (index))).substring (0, 1024);

        return {};
    }

private:
    HostedPlugin& owner;
    const size_t index;
    const juce::String shownName;

    juce::String name() const
    {
        if (auto* p = owner.getHostedPlugin(); p != nullptr && index < p->getNumParams())
            return str (p->getParam (index).name);

        return {};
    }
};

//==============================================================================
bool HostedPlugin::isOn()
{
    if (! engine::isOwn() || ! PluginFormats::ownHosts())
        return false;

    if (testOverride())
        return *testOverride();

    // Tracktion's type, kept as the fallback until the song is the engine's
    static const bool tracktions = juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--tracktion-hosted-type")
                                     || juce::SystemStats::getEnvironmentVariable ("ELSEWHERE_TRACKTION_HOSTED_TYPE", {}).isNotEmpty();
    return ! tracktions;
}

void HostedPlugin::setOnForTests (std::optional<bool> on)     { testOverride() = on; }

bool HostedPlugin::shouldMake (te::Engine& engine, const juce::ValueTree& state)
{
    if (! isOn() || state[te::IDs::type].toString() != xmlTypeName)
        return false;

    // A plug-in in a format one of Elsewhere's own hosts plays (or one that's missing)
    const auto known = knownPlugins (engine);

    if (auto i = hs::findMatching (savedIn (state), known))
        return ownFormatFor (engine, str (known[*i].format)) != nullptr;

    return true;
}

//==============================================================================
HostedPlugin::HostedPlugin (te::PluginCreationInfo info)
    : ProcessorPlugin (info, *this)
{
    auto um = getUndoManager();

    dryGain = new te::PluginWetDryAutomatableParam ("dry level", TRANS("Dry Level"), *this);
    wetGain = new te::PluginWetDryAutomatableParam ("wet level", TRANS("Wet Level"), *this);

    dryValue.referTo (state, te::IDs::dry, um);
    wetValue.referTo (state, te::IDs::wet, um, 1.0f);

    dryGain->attachToCurrentValue (dryValue);
    wetGain->attachToCurrentValue (wetValue);

    saved = savedIn (state);
    desc.name = str (saved.name);
    desc.manufacturerName = str (saved.manufacturer);
    desc.fileOrIdentifier = str (saved.identifier);
    desc.uniqueId = saved.uniqueId;
    desc.deprecatedUid = saved.deprecatedUid;
    setEnabled (state.getProperty (te::IDs::enabled, true));

    initialiseFully();
}

HostedPlugin::~HostedPlugin()
{
    notifyListenersOfDeletion();
    PluginWindows::close (*this);           // its editor goes before the plug-in (as it's told above)
    stopTimer();

    for (auto& e : engineParams)
        e->follow (nullptr);

    dryGain->detachFromCurrentValue();
    wetGain->detachFromCurrentValue();

    if (auto* p = plugin.exchange (nullptr))
    {
        p->setListener (nullptr);

        if (active)
            p->deactivate();
    }

    owned.reset();
}

//==============================================================================
void HostedPlugin::initialiseFully()
{
    // Its controls: the dry and wet levels first (made now, the plug-in's when it's made)
    if (controls.empty())
    {
        addControl (*dryGain, -1);
        addControl (*wetGain, -1);
        addAutomatableParameter (dryGain);
        addAutomatableParameter (wetGain);
    }

    if (processing && ! triedLoading && edit.shouldLoadPlugins())
        load();
}

void HostedPlugin::processingChanged()
{
    te::Plugin::processingChanged();
    initialiseFully();
}

void HostedPlugin::load()
{
    triedLoading = true;

    const auto known = knownPlugins (edit.engine);
    const auto found = hs::findMatching (saved, known);

    if (! found)
    {
        loadError = TRANS("Couldn't find this plug-in on your system");
        return;
    }

    const auto& d = known[*found];
    auto* format = ownFormatFor (edit.engine, str (d.format));
    desc = fromHostDescription (d, format != nullptr && format->getHostFormat().isFileBased());

    if (format == nullptr)
    {
        loadError = TRANS("Couldn't load") + " " + desc.name + ": " + TRANS("not a format Elsewhere hosts");
        return;
    }

    std::string error;
    owned = format->getHostFormat().create (d, error);

    if (owned == nullptr)
    {
        loadError = TRANS("Couldn't load") + " " + desc.name + " (" + desc.pluginFormatName + "): " + str (error);
        return;
    }

    desc.numInputChannels = (int) owned->getMainInputChannels();
    desc.numOutputChannels = (int) owned->getMainOutputChannels();
    owned->setListener (this);

    // As Tracktion does: the saved state first, then the controls, each set where the plug-in
    // has it, then the values set on them while automation or modulators move them
    plugin.store (owned.get());
    restoreState (state);

    std::vector<host::Param> params;

    for (size_t i = 0; i < owned->getNumParams(); ++i)
        params.push_back (owned->getParam (i));

    for (auto& c : hs::controlsOf (params))
    {
        juce::ReferenceCountedObjectPtr<Control> control (new Control (*this, c));
        hostedControls.push_back (control);
        addAutomatableParameter (*control);
        addControl (*control, (int) c.index);
        control->setParameter (control->pluginValue(), juce::sendNotification);
    }

    restoreChangedParametersFromState();

    if (sampleRate > 0.0)
        prepare ({ sampleRate, blockSize });

    startTimer (10);
    changed();
}

void HostedPlugin::addControl (te::AutomatableParameter& p, int index)
{
    const auto& r = p.valueRange;
    auto e = std::make_unique<engine::Parameter> (p.paramID.toStdString(), p.getParameterName().toStdString(),
                                                  p.getDefaultValue().value_or (0.0f), engine::Parameter::Range { r.start, r.end, r.interval, r.skew, r.symmetricSkew });
    e->follow (&currentValueOf (p));
    listParameter (*e);
    controls.push_back ({ &p, e.get(), index });
    engineParams.push_back (std::move (e));
}

int HostedPlugin::getHostedIndexOf (const te::AutomatableParameter& p) const
{
    for (auto& c : controls)
        if (c.tracktion == &p)
            return c.index;

    return -1;
}

HostedPlugin::Control* HostedPlugin::controlFor (size_t index) const
{
    for (auto& c : hostedControls)
        if (c->getIndex() == index)
            return c.get();

    return nullptr;
}

//==============================================================================
juce::String HostedPlugin::getIdentifierString()
{
    return desc.pluginFormatName + "-" + desc.name + "-" + str (hs::toHex (hs::stringHash (desc.fileOrIdentifier.toStdString())))
             + "-" + str (hs::toHex (desc.deprecatedUid));
}

juce::String HostedPlugin::getSelectableDescription()
{
    if (desc.pluginFormatName.isNotEmpty())
        return getName() + " (" + desc.pluginFormatName + " " + TRANS("Plugin") + ")";

    return getName();
}

bool HostedPlugin::takesMidiInput()
{
    auto* p = getHostedPlugin();
    return p != nullptr && p->acceptsMidi();
}

bool HostedPlugin::isMissing()
{
    return ! isDisabled() && getHostedPlugin() == nullptr;
}

bool HostedPlugin::isDisabled()
{
    return edit.engine.getEngineBehaviour().isPluginDisabled (getIdentifierString());
}

double HostedPlugin::getLatencySeconds()
{
    return sampleRate > 0.0 ? latency.load() / sampleRate : 0.0;
}

double HostedPlugin::getTailLength() const
{
    if (auto* p = getHostedPlugin())
    {
        const auto tail = p->getTail();
        return tail == std::numeric_limits<uint32_t>::max() ? 3600.0 : tail / (sampleRate > 0.0 ? sampleRate : 44100.0);
    }

    return 0.0;
}

int HostedPlugin::getNumOutputChannelsGivenInputs (int)
{
    if (auto* p = getHostedPlugin())
        return std::max (1, (int) p->getMainOutputChannels());

    return 1;
}

te::Plugin::BusLayout HostedPlugin::getBusses() const
{
    BusLayout layout;

    if (auto* p = getHostedPlugin())
    {
        if (auto n = p->getMainInputChannels())
            layout.inputs.push_back (te::ChannelConfiguration::canonical ((int) n));

        if (auto n = p->getMainOutputChannels())
            layout.outputs.push_back (te::ChannelConfiguration::canonical ((int) n));
    }
    else
    {
        layout.inputs.push_back (te::ChannelConfiguration::stereo());
        layout.outputs.push_back (te::ChannelConfiguration::stereo());
    }

    return layout;
}

void HostedPlugin::getChannelNames (juce::StringArray* ins, juce::StringArray* outs)
{
    auto* p = getHostedPlugin();

    if (p == nullptr)
        return;

    auto names = [] (juce::StringArray* list, uint32_t n)
    {
        if (list == nullptr)
            return;

        const auto set = channelSetForHosted (n);

        for (int i = 0; i < (int) n; ++i)
        {
            auto name = juce::AudioChannelSet::getChannelTypeName (set.getTypeOfChannel (i));
            list->add (name.isNotEmpty() ? name : TRANS("Unnamed"));
        }
    };

    names (ins, p->getMainInputChannels());
    names (outs, p->getMainOutputChannels());
}

void HostedPlugin::setEnabled (bool shouldEnable)
{
    const bool was = isEnabled();
    te::Plugin::setEnabled (shouldEnable);

    if (was != isEnabled())
    {
        ProcessorPlugin::reset();

        // What shows the selected devices shows its new state
        engine::EditSelection::forEach (edit, [this] (engine::EditSelection& sel)
        {
            if (sel.isSelected (this))
                sel.sendChangeMessage();
        });
    }
}

//==============================================================================
void HostedPlugin::flushPluginStateToValueTree()
{
    te::Plugin::flushPluginStateToValueTree();

    auto* um = getUndoManager();

    if (desc.fileOrIdentifier.isNotEmpty())
    {
        state.setProperty ("manufacturer", desc.manufacturerName, um);
        state.setProperty (te::IDs::name, desc.name, um);
        itemID.writeID (state, um);
        state.setProperty (te::IDs::uid, str (hs::toHex (desc.deprecatedUid)), um);
        state.setProperty (te::IDs::filename, desc.fileOrIdentifier, um);
    }

    if (auto* p = getHostedPlugin())
    {
        state.setProperty (te::IDs::programNum, 0, um);

        std::vector<uint8_t> chunk;

        if (! p->saveState (chunk))
            chunk.clear();

        saveChangedParametersToState();

        if (! chunk.empty())
            state.setProperty (te::IDs::state, str (hs::toBase64 (chunk)), um);
        else
            state.removeProperty (te::IDs::state, um);

        auto layout = layoutProperty (p->getMainInputChannels(), p->getMainOutputChannels());

        if (layout.getSize() > 0)
            state.setProperty (te::IDs::layout, layout, um);
        else
            state.removeProperty (te::IDs::layout, um);
    }
}

void HostedPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    restoreState (v);
}

void HostedPlugin::restoreState (const juce::ValueTree& v)
{
    juce::String text;

    if (v.hasProperty (te::IDs::state))
    {
        text = v.getProperty (te::IDs::state).toString();
    }
    else if (auto vstData = v.getChildWithName (te::IDs::VSTDATA); vstData.isValid())
    {
        text = vstData.getProperty (te::IDs::DATA).toString();

        if (text.isEmpty())
            text = vstData.getProperty (te::IDs::__TEXT).toString();
    }

    auto* p = getHostedPlugin();

    if (p == nullptr || text.isEmpty())
        return;

    std::vector<uint8_t> chunk;
    hs::fromBase64 (text.toStdString(), chunk);

    if (! chunk.empty())
        p->loadState (chunk.data(), chunk.size());
}

//==============================================================================
void HostedPlugin::prepare (const engine::ProcessSpec& spec)
{
    device.prepare (spec.sampleRate, spec.maxBlockSize);

    if (auto* p = getHostedPlugin())
    {
        // Activated once, then again only for a new rate or block size, as Tracktion does
        if (! active || spec.sampleRate != sampleRate || spec.maxBlockSize != blockSize)
        {
            p->activate (spec.sampleRate, (uint32_t) std::max (spec.maxBlockSize, 32));
            active = true;
        }

        latency.store (p->getLatency());
    }

    sampleRate = spec.sampleRate;
    blockSize = spec.maxBlockSize;
}

void HostedPlugin::reset()
{
    if (auto* p = getHostedPlugin(); p != nullptr && active)
        p->reset();
}

void HostedPlugin::initialise (const te::PluginInitialisationInfo& info)
{
    tracktionPosition.emplace (te::createPosition (edit.tempoSequence));
    prepare ({ info.sampleRate, info.blockSizeSamples, info.startTime.inSeconds() });
}

void HostedPlugin::applyToBuffer (const te::PluginRenderContext& rc)
{
    if (rc.destBuffer == nullptr && rc.bufferForMidiMessages == nullptr)
        return;

    auto* buffer = rc.destBuffer;
    auto* midi = rc.bufferForMidiMessages;
    std::vector<float*> channels;

    if (buffer != nullptr)
        for (int c = 0; c < buffer->getNumChannels(); ++c)
            channels.push_back (buffer->getWritePointer (c, rc.bufferStartSample));

    tracktionMidi.clear();

    if (midi != nullptr)
    {
        for (auto& m : *midi)
            tracktionMidi.add (m.getRawData(), (size_t) m.getRawDataSize(), m.getTimeStamp() - rc.midiBufferOffset, (uint32_t) m.mpeSourceID);

        tracktionMidi.allNotesOff = midi->isAllNotesOff;
    }

    engine::ProcessContext ctx;
    ctx.audio = { channels.empty() ? nullptr : channels.data(), (int) channels.size(), rc.bufferNumSamples };
    ctx.midi = &tracktionMidi;
    ctx.numSamples = rc.bufferNumSamples;
    ctx.startSeconds = rc.editTime.getStart().inSeconds();
    ctx.endSeconds = rc.editTime.getEnd().inSeconds();
    ctx.playing = rc.isPlaying;
    ctx.rendering = rc.isRendering;

    if (tracktionPosition)
    {
        tracktionPosition->set (rc.editTime.getStart());
        ctx.musical = { true, tracktionPosition->getTempo(), tracktionPosition->getBeats().inBeats() };
    }

    process (ctx);

    if (midi != nullptr)
    {
        midi->clear();

        for (auto m : tracktionMidi)
            midi->addMidiMessage (juce::MidiMessage (m.data, (int) m.size, m.time + rc.midiBufferOffset), (te::MPESourceID) m.source);

        midi->isAllNotesOff = tracktionMidi.allNotesOff;
    }
}

void HostedPlugin::process (engine::ProcessContext& ctx)
{
    auto* p = getHostedPlugin();

    if (p == nullptr || ! active)
        return;

    if (! isEnabled())
    {
        panicNeeded.store (false);
        return;
    }

    // Its controls: the plug-in told of each that's moved since it was last told (by the
    // engine, or by Tracktion), and only when it has something else, as Tracktion tells it
    for (auto& c : controls)
    {
        if (c.index < 0)
            continue;

        // One the engine's moving is checked every block (the plug-in may have kept something
        // a little different, through its own units); others when they've changed
        const auto v = c.engine->get();
        if (v == c.lastGiven && ! c.engine->isAutomated())
            continue;

        c.lastGiven = v;
        const auto index = (size_t) c.index;

        if (index < p->getNumParams() && (float) p->getParam (index).toNormalised (p->getParamValue (index)) != v)
            p->setParamValue (index, p->getParam (index).fromNormalised (v));
    }

    auto transport = engine::HostedDevice::transportFor (ctx, sampleRate);

    if (ctx.tempo == nullptr && ctx.musical.valid)
    {
        // Played by Tracktion, which gives the tempo and beat alone
        transport.valid = true;
        transport.playing = ctx.playing;
        transport.bpm = ctx.musical.bpm;
        transport.beats = ctx.musical.beats;
        transport.seconds = ctx.startSeconds;
        transport.samples = engine::toSamples (ctx.startSeconds, sampleRate);
    }

    // A panic waits for a block with MIDI, as it does on Tracktion's
    const auto panic = ctx.midi != nullptr && panicNeeded.exchange (false);

    device.play (*p, ctx, transport, controls[0].engine->get(), controls[1].engine->get(), panic, (uint32_t) midiSourceID);
}

void HostedPlugin::flushToSilence()
{
    // What was left sounding cleared, before a render. (Tracktion also played its own hosted
    // plug-ins silence until they were quiet, but only those whose controls it moved itself:
    // a plug-in left making sound from silence by its controls' settings would play on for
    // up to 20 seconds and start the render somewhere else.)
    reset();
}

//==============================================================================
bool HostedPlugin::anyModifiers()
{
    for (auto* p : getAutomatableParameters())
        if (! te::getModifiersOfType<te::Modifier> (*p).isEmpty())
            return true;

    return false;
}

void HostedPlugin::refreshControlValues()
{
    for (auto& c : hostedControls)
        c->setParameter (c->pluginValue(), juce::sendNotification);
}

void HostedPlugin::paramChangedByPlugin (size_t index, double)
{
    // As Tracktion's: not while the song's loading, nor onto a control modulators are moving
    if (edit.isLoading())
        return;

    if (auto* c = controlFor (index); c != nullptr && ! c->hasActiveModifierAssignments())
        c->setParameter (c->pluginValue(), juce::sendNotification);

    edit.pluginChanged (*this);
}

void HostedPlugin::paramGestureBegan (size_t index)
{
    if (auto* c = controlFor (index))
        c->parameterChangeGestureBegin();
}

void HostedPlugin::paramGestureEnded (size_t index)
{
    if (auto* c = controlFor (index))
    {
        c->parameterChangeGestureEnd();
        edit.pluginChanged (*this);
    }
}

void HostedPlugin::pluginChangedItself()
{
    if (edit.isLoading())
        return;

    // Its values given again, unless modifiers are on any (they'd lose where they're set from)
    if (! anyModifiers())
        refreshControlValues();

    changed();
    edit.pluginChanged (*this);
}

void HostedPlugin::latencyChanged (uint32_t samples)
{
    if (edit.isLoading() || samples == latency.load())
        return;

    latency.store (samples);
    edit.restartPlayback();
    edit.getTransport().triggerClearDevicesOnStop();
}

//==============================================================================
/** The plug-in's own editor in the plug-in window: the plug-in's size, which the window takes. */
class HostedPlugin::Editor final : public te::Plugin::EditorComponent
{
public:
    Editor (HostedPlugin& o, std::unique_ptr<HostedEditorView> v) : owner (o), view (std::move (v))
    {
        owner.openEditor = this;
        addAndMakeVisible (*view);
        setSize (view->getWidth(), view->getHeight());
    }

    ~Editor() override
    {
        if (owner.openEditor == this)
            owner.openEditor = nullptr;
    }

    bool allowWindowResizing() override                         { return view->canResize(); }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override { return nullptr; }
    bool resizeFromPlugin (uint32_t w, uint32_t h)              { return view->resizeFromPlugin (w, h); }

    void resized() override                                     { view->setBounds (getLocalBounds()); }

    void childBoundsChanged (juce::Component* c) override
    {
        // The plug-in resized itself: kept with the project, and the window follows
        if (c == view.get() && view->getBounds() != getLocalBounds())
        {
            owner.edit.pluginChanged (owner);
            setSize (view->getWidth(), view->getHeight());
        }
    }

private:
    HostedPlugin& owner;
    std::unique_ptr<HostedEditorView> view;
};

std::unique_ptr<te::Plugin::EditorComponent> HostedPlugin::createHostedEditor()
{
    auto* p = getHostedPlugin();

    if (p == nullptr || ! p->hasEditor())
        return {};

    if (auto view = HostedEditorView::create (*p))
        return std::make_unique<Editor> (*this, std::move (view));

    return {};
}

bool HostedPlugin::editorResizeRequested (uint32_t width, uint32_t height)
{
    return openEditor != nullptr && openEditor->resizeFromPlugin (width, height);
}

void HostedPlugin::timerCallback()
{
    if (auto* p = getHostedPlugin())
        p->idle();
}

} // namespace elsewhere
