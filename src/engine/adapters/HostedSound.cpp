// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostedSound.h"
#include "../TempoMap.h"
#include "../../HostedFormat.h"
#include "../../KnownPlugins.h"
#include "../../host/HostFormat.h"

namespace elsewhere
{
namespace hs = engine::hosted;

namespace
{
    std::atomic<int> soundsMade { 0 };

    juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }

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
hs::SavedPlugin HostedSound::savedIn (const juce::ValueTree& state)
{
    hs::SavedPlugin s;
    s.name = state[te::IDs::name].toString().toStdString();
    s.manufacturer = state[te::IDs::manufacturer].toString().toStdString();
    s.identifier = state[te::IDs::filename].toString().toStdString();
    s.uniqueId = hs::fromHex (state[te::IDs::uniqueId].toString().toStdString());
    s.deprecatedUid = hs::fromHex (state[te::IDs::uid].toString().toStdString());
    return s;
}

HostedPluginFormat* HostedSound::formatNamed (te::Engine& engine, const juce::String& name)
{
    for (auto* f : engine.getPluginManager().pluginFormatManager.getFormats())
        if (f->getName() == name)
            return dynamic_cast<HostedPluginFormat*> (f);

    return nullptr;
}

int HostedSound::getNumMade() noexcept      { return soundsMade.load(); }

//==============================================================================
HostedSound::HostedSound (const juce::ValueTree& state)
    : saved (savedIn (state))
{
    desc.name = str (saved.name);
    desc.manufacturerName = str (saved.manufacturer);
    desc.fileOrIdentifier = str (saved.identifier);
    desc.uniqueId = saved.uniqueId;
    desc.deprecatedUid = saved.deprecatedUid;
    ++soundsMade;
}

HostedSound::~HostedSound()
{
    stopTimer();

    if (auto* p = plugin.exchange (nullptr); p != nullptr && active)
        p->deactivate();

    owned.reset();
}

bool HostedSound::load (te::Engine& engine)
{
    if (tried)
        return getHostedPlugin() != nullptr;

    tried = true;

    const auto known = KnownPlugins::get().descriptions();
    const auto found = hs::findMatching (saved, known);

    if (! found)
    {
        loadError = TRANS("Couldn't find this plug-in on your system");
        return false;
    }

    const auto& d = known[*found];
    auto* format = formatNamed (engine, str (d.format));
    desc = fromHostDescription (d, format != nullptr && format->getHostFormat().isFileBased());

    if (format == nullptr)
    {
        loadError = TRANS("Couldn't load") + " " + desc.name + ": " + TRANS("not a format Elsewhere hosts");
        return false;
    }

    std::string error;
    owned = format->getHostFormat().create (d, error);

    if (owned == nullptr)
    {
        loadError = TRANS("Couldn't load") + " " + desc.name + " (" + desc.pluginFormatName + "): " + str (error);
        return false;
    }

    desc.numInputChannels = (int) owned->getMainInputChannels();
    desc.numOutputChannels = (int) owned->getMainOutputChannels();
    plugin.store (owned.get());
    startTimer (10);
    return true;
}

void HostedSound::restoreState (const juce::ValueTree& v)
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

void HostedSound::saveState (juce::ValueTree& state, juce::UndoManager* um, const std::function<void()>& between) const
{
    auto* p = getHostedPlugin();

    if (p == nullptr)
        return;

    state.setProperty (te::IDs::programNum, 0, um);

    std::vector<uint8_t> chunk;

    if (! p->saveState (chunk))
        chunk.clear();

    if (between)
        between();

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

engine::Parameter& HostedSound::addControl (const std::string& id, const std::string& name, float defaultValue,
                                            engine::Parameter::Range range, int index)
{
    auto e = std::make_unique<engine::Parameter> (id, name, defaultValue, range);
    listParameter (*e);
    controls.push_back ({ e.get(), index });
    engineParams.push_back (std::move (e));
    return *engineParams.back();
}

double HostedSound::getTailSeconds() const
{
    if (auto* p = getHostedPlugin())
    {
        const auto tail = p->getTail();
        return tail == std::numeric_limits<uint32_t>::max() ? 3600.0 : tail / (sampleRate > 0.0 ? sampleRate : 44100.0);
    }

    return 0.0;
}

//==============================================================================
void HostedSound::prepare (const engine::ProcessSpec& spec)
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

void HostedSound::prepareAgain()
{
    if (sampleRate > 0.0)
        prepare ({ sampleRate, blockSize });
}

void HostedSound::reset()
{
    if (auto* p = getHostedPlugin(); p != nullptr && active)
        p->reset();
}

void HostedSound::process (engine::ProcessContext& ctx)
{
    auto* p = getHostedPlugin();

    if (p == nullptr || ! active)
        return;

    if (isEnabled && ! isEnabled())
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

void HostedSound::timerCallback()
{
    if (auto* p = getHostedPlugin())
        p->idle();
}

} // namespace elsewhere
