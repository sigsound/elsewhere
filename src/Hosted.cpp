// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Hosted.h"
#include "engine/adapters/HostedPlugin.h"
#include "host/HostPlugin.h"

namespace elsewhere::hosted
{
namespace
{
    te::ExternalPlugin* tracktionType (te::Plugin& p)   { return dynamic_cast<te::ExternalPlugin*> (&p); }
    HostedPlugin* ownType (te::Plugin& p)               { return dynamic_cast<HostedPlugin*> (&p); }

    //==============================================================================
    /** A plug-in's editor through Tracktion's type (JUCE's plug-in wrapper). */
    struct TracktionTypeEditor : public te::Plugin::EditorComponent
    {
        explicit TracktionTypeEditor (te::ExternalPlugin& p) : plugin (p)
        {
            JUCE_AUTORELEASEPOOL
            {
                if (auto pi = plugin.getAudioPluginInstance())
                {
                    editor.reset (pi->createEditorAndMakeActive());

                    if (editor == nullptr)
                        editor = std::make_unique<juce::GenericAudioProcessorEditor> (*pi);

                    addAndMakeVisible (*editor);
                }
            }

            resizeToFitEditor();
        }

        ~TracktionTypeEditor() override
        {
            if (editor != nullptr)
                if (auto pi = plugin.getAudioPluginInstance())
                    pi->editorBeingDeleted (editor.get());
        }

        bool allowWindowResizing() override { return false; }

        juce::ComponentBoundsConstrainer* getBoundsConstrainer() override
        {
            return editor != nullptr ? editor->getConstrainer() : nullptr;
        }

        void resized() override
        {
            if (editor != nullptr)
                editor->setBounds (getLocalBounds());
        }

        void childBoundsChanged (juce::Component* c) override
        {
            if (c == editor.get())
            {
                plugin.edit.pluginChanged (plugin);
                resizeToFitEditor();
            }
        }

        void resizeToFitEditor()
        {
            setSize (juce::jmax (8, editor != nullptr ? editor->getWidth() : 0),
                     juce::jmax (8, editor != nullptr ? editor->getHeight() : 0));
        }

        te::ExternalPlugin& plugin;
        std::unique_ptr<juce::AudioProcessorEditor> editor;
    };
}

//==============================================================================
bool isHosted (te::Plugin& p)
{
    return tracktionType (p) != nullptr || ownType (p) != nullptr;
}

bool isLoaded (te::Plugin& p)
{
    if (auto* t = tracktionType (p))
        return t->getAudioPluginInstance() != nullptr;

    if (auto* o = ownType (p))
        return o->getHostedPlugin() != nullptr;

    return false;
}

juce::String loadErrorOf (te::Plugin& p)
{
    if (auto* t = tracktionType (p))
        return t->getLoadError();

    if (auto* o = ownType (p))
        return o->getLoadError();

    return {};
}

const juce::PluginDescription* descriptionOf (te::Plugin& p)
{
    if (auto* t = tracktionType (p))
        return &t->desc;

    if (auto* o = ownType (p))
        return &o->getDescription();

    return nullptr;
}

juce::MemoryBlock stateOf (te::Plugin& p)
{
    juce::MemoryBlock mb;

    if (auto* t = tracktionType (p); t != nullptr && t->getAudioPluginInstance() != nullptr)
        t->getAudioPluginInstance()->getStateInformation (mb);

    if (auto* o = ownType (p); o != nullptr && o->getHostedPlugin() != nullptr)
    {
        std::vector<uint8_t> bytes;

        if (o->getHostedPlugin()->saveState (bytes))
            mb.append (bytes.data(), bytes.size());
    }

    return mb;
}

std::optional<std::pair<float, juce::String>> pluginValueOf (te::Plugin& p, const juce::String& controlName)
{
    if (auto* t = tracktionType (p); t != nullptr && t->getAudioPluginInstance() != nullptr)
        for (auto* ip : t->getAudioPluginInstance()->getParameters())
            if (ip->getName (128) == controlName)
                return std::pair { ip->getValue(), ip->getCurrentValueAsText() };

    if (auto* o = ownType (p); o != nullptr && o->getHostedPlugin() != nullptr)
    {
        auto* plugin = o->getHostedPlugin();

        for (size_t i = 0; i < o->getNumControls(); ++i)
            if (auto& c = o->getTracktionControl (i); c.getParameterName() == controlName)
                if (auto index = o->getHostedIndexOf (c); index >= 0 && (size_t) index < plugin->getNumParams())
                {
                    const auto& param = plugin->getParam ((size_t) index);
                    const auto value = plugin->getParamValue ((size_t) index);
                    return std::pair { (float) param.toNormalised (value),
                                       juce::String (plugin->paramValueToText ((size_t) index, value)) };
                }
    }

    return {};
}

std::unique_ptr<te::Plugin::EditorComponent> createEditor (te::Plugin& p)
{
    if (auto* t = tracktionType (p); t != nullptr && t->getAudioPluginInstance() != nullptr)
        return std::make_unique<TracktionTypeEditor> (*t);

    if (auto* o = ownType (p))
        return o->createHostedEditor();

    return {};
}

juce::String typeInUse()
{
    return HostedPlugin::isOn() ? "Elsewhere" : "Tracktion";
}

} // namespace elsewhere::hosted
