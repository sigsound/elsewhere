// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Widgets.h"
#include "engine/adapters/MackieSurface.h"

namespace elsewhere
{
//==============================================================================
/**
    Hardware control surfaces. Elsewhere speaks Mackie Control (MCU), which most fader
    surfaces understand: Mackie's own, Behringer X-Touch, iCON, PreSonus FaderPort and
    Softube Console 1 in MCU mode, and most other DAW controllers.

    The engine does the protocol: eight faders following the tracks shown (hidden tracks
    skipped), banking, pans, mute/solo/arm, transport keys, the jog wheel, and track names
    and the timecode on the surface's displays. This picks the ports and keeps it pointed at
    the open project.
*/
namespace ControlSurfaces
{
    /** Tracktion's surface (with Tracktion's engine or JUCE's devices), else null. */
    inline te::ExternalController* findMackie (te::Engine& engine)
    {
        if (engine::mackie::isOwn())
            return nullptr;

        for (auto c : engine.getExternalControllerManager().getControllers())
            if (c->getName() == engine::mackie::surfaceName)
                return c;

        return nullptr;
    }

    /** Whether there's a surface to set up. */
    inline bool exists (te::Engine& engine)
    {
        return engine::mackie::getSurface() != nullptr || findMackie (engine) != nullptr;
    }

    /** The mixer's channels: audio tracks and groups, not the master (it has its own fader),
        the engine's tempo and marker tracks or anything hidden. */
    inline bool isChannel (const te::Track& t)
    {
        return (t.isAudioTrack() || t.isFolderTrack()) && ! t.isMasterTrack() && ! EditViewState::isTrackHidden (t);
    }

    /** Tracktion's surfaces follow a selection of Tracktion's own: this keeps one the same as
        the engine's, both ways (until those surfaces go, with Tracktion). */
    class TracktionSelectionBridge  : private juce::ChangeListener
    {
    public:
        explicit TracktionSelectionBridge (engine::EditSelection& s)
            : ours (s), theirs (s.getEdit().engine)
        {
            theirs.select (ours.getSelectedObjects());
            ours.addChangeListener (this);
            theirs.addChangeListener (this);
        }

        ~TracktionSelectionBridge() override
        {
            theirs.removeChangeListener (this);
            ours.removeChangeListener (this);
        }

        te::SelectionManager& getTracktionSelection() noexcept  { return theirs; }
        engine::EditSelection& getSelection() noexcept          { return ours; }

    private:
        engine::EditSelection& ours;
        te::SelectionManager theirs;

        void changeListenerCallback (juce::ChangeBroadcaster* source) override
        {
            // (each side is changed only when it differs, so neither tells the other back)
            auto mine = ours.getSelectedObjects(), tracktions = theirs.getSelectedObjects();

            if (mine == tracktions)
                return;

            if (source == &ours)
                theirs.select (mine);
            else
                ours.select (tracktions);
        }
    };

    inline std::unique_ptr<TracktionSelectionBridge>& tracktionSelection()
    {
        static std::unique_ptr<TracktionSelectionBridge> bridge;
        return bridge;
    }

    /** Points the surfaces at a project, and at what's visible in it. */
    inline void attach (EditViewState& vs)
    {
        if (auto* s = engine::mackie::getSurface())
        {
            s->attach (vs.edit, &vs.selectionManager, isChannel);
            return;
        }

        tracktionSelection() = std::make_unique<TracktionSelectionBridge> (vs.selectionManager);
        auto& ecm = vs.edit.engine.getExternalControllerManager();
        ecm.isVisibleOnControlSurface = isChannel;
        ecm.setCurrentEdit (&vs.edit, &tracktionSelection()->getTracktionSelection());
    }

    inline void detach (EditViewState& vs)
    {
        if (auto* s = engine::mackie::getSurface())
        {
            if (s->getEdit() == &vs.edit)
                s->detach();

            return;
        }

        auto& ecm = vs.edit.engine.getExternalControllerManager();
        ecm.detachFromEdit (&vs.edit);

        if (auto& bridge = tracktionSelection(); bridge != nullptr && &bridge->getSelection() == &vs.selectionManager)
        {
            ecm.detachFromSelectionManager (&bridge->getTracktionSelection());
            bridge.reset();
        }
    }

    /** Whether the surfaces follow this project. */
    inline bool isAttached (te::Edit& edit)
    {
        if (auto* s = engine::mackie::getSurface())
            return s->getEdit() == &edit;

        return edit.engine.getExternalControllerManager().isAttachedToEdit (edit);
    }

    /** The track on one of the surface's channels (counting from the first, across banks). */
    inline te::Track* channelTrack (te::Engine& engine, int index)
    {
        if (auto* s = engine::mackie::getSurface())
            return s->getChannelTrack (index);

        return engine.getExternalControllerManager().getChannelTrack (index);
    }

    /** A port name as the engine stores it, or empty for none. */
    inline juce::String portOrNone (const juce::String& s)
    {
        return s == te::ExternalController::getNoDeviceSelectedMessage() ? juce::String() : s;
    }

    /** The ports to choose from, "none" first. */
    inline juce::StringArray inputPorts (te::Engine& engine)
    {
        if (engine::mackie::getSurface() != nullptr)
        {
            auto list = engine::mackie::EngineSurface::getInputPorts();
            list.insert (0, {});
            return list;
        }

        if (auto* c = findMackie (engine))
            return c->getMidiInputPorts();

        return {};
    }

    inline juce::StringArray outputPorts (te::Engine& engine)
    {
        if (engine::mackie::getSurface() != nullptr)
        {
            auto list = engine::mackie::EngineSurface::getOutputPorts();
            list.insert (0, {});
            return list;
        }

        if (auto* c = findMackie (engine))
            return c->getMidiOutputPorts();

        return {};
    }

    /** The ports chosen (empty for none). */
    inline juce::String inputPort (te::Engine& engine)
    {
        if (auto* s = engine::mackie::getSurface())
            return s->getInputPort();

        if (auto* c = findMackie (engine))
            return portOrNone (c->getMidiInputDevice (0));

        return {};
    }

    inline juce::String outputPort (te::Engine& engine)
    {
        if (auto* s = engine::mackie::getSurface())
            return s->getOutputPort();

        if (auto* c = findMackie (engine))
            return portOrNone (c->getBackChannelDevice (0));

        return {};
    }

    inline void setInputPort (te::Engine& engine, const juce::String& name)
    {
        if (auto* s = engine::mackie::getSurface())
            s->setInputPort (portOrNone (name));
        else if (auto* c = findMackie (engine))
            c->setMidiInputDevice (0, portOrNone (name));
    }

    inline void setOutputPort (te::Engine& engine, const juce::String& name)
    {
        if (auto* s = engine::mackie::getSurface())
            s->setOutputPort (portOrNone (name));
        else if (auto* c = findMackie (engine))
            c->setBackChannelDevice (0, portOrNone (name));
    }

    /** On once it has a port to listen to. */
    inline bool isOn (te::Engine& engine)
    {
        if (auto* s = engine::mackie::getSurface())
            return s->isOn();

        auto* c = findMackie (engine);
        return c != nullptr && c->isEnabled();
    }

    /** What's set up, or what's missing, for the settings window. */
    inline juce::String describe (te::Engine& engine)
    {
        auto in = inputPort (engine), out = outputPort (engine);

        if (in.isEmpty() && out.isEmpty())  return "Choose the surface's MIDI ports to use it";
        if (in.isEmpty())                   return "Choose the port the surface sends on";
        if (out.isEmpty())                  return "Choose the port back to the surface, for its motors, lights and displays";
        return "Faders, transport and track names on " + in;
    }

    /** As if the surface sent this (for tests). */
    inline void receive (te::Engine& engine, const juce::MidiMessage& m)
    {
        if (auto* s = engine::mackie::getSurface())
            s->receive (m.getRawData(), (std::size_t) m.getRawDataSize());
        else if (auto* c = findMackie (engine))
            c->getControlSurface().acceptMidiMessage (0, m);
    }
}

//==============================================================================
/** Options > Control Surfaces: the ports a Mackie Control surface is on. */
class ControlSurfaceSettings : public juce::Component, private juce::Timer
{
public:
    explicit ControlSurfaceSettings (te::Engine& e) : engine (e)
    {
        for (auto* lab : { &title, &state, &inLabel, &outLabel, &status })
        {
            lab->setColour (juce::Label::textColourId, Colours::text);
            addAndMakeVisible (lab);
        }

        title.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        title.setText ("Mackie Control", juce::dontSendNotification);
        state.setColour (juce::Label::textColourId, Colours::textDim);
        state.setFont (juce::FontOptions (11.0f));
        status.setJustificationType (juce::Justification::centredRight);
        status.setColour (juce::Label::textColourId, Colours::textDim);

        inLabel.setText ("From surface", juce::dontSendNotification);
        outLabel.setText ("To surface", juce::dontSendNotification);

        inBox.onChange = [this]
        {
            ControlSurfaces::setInputPort (engine, inBox.getSelectedId() <= 1 ? juce::String() : inBox.getText());
            refresh();
        };
        outBox.onChange = [this]
        {
            ControlSurfaces::setOutputPort (engine, outBox.getSelectedId() <= 1 ? juce::String() : outBox.getText());
            refresh();
        };
        addAndMakeVisible (inBox);
        addAndMakeVisible (outBox);

        setSize (440, 128);
        refresh();
        startTimerHz (4);
    }

    void paint (juce::Graphics& g) override     { g.fillAll (Colours::panel); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (16, 12);
        auto row = [&] (int h) { return r.removeFromTop (h); };
        auto control = [] (juce::Rectangle<int> line, int w) { return line.removeFromRight (w).withSizeKeepingCentre (w, 24); };

        auto line = row (28);
        status.setBounds (line.removeFromRight (100));
        title.setBounds (line);
        state.setBounds (row (16).withTrimmedLeft (4));
        line = row (30);
        inBox.setBounds (control (line, 260));
        inLabel.setBounds (line);
        line = row (30);
        outBox.setBounds (control (line, 260));
        outLabel.setBounds (line);
    }

private:
    te::Engine& engine;
    juce::Label title, state, inLabel, outLabel, status;
    juce::ComboBox inBox, outBox;

    static void fill (juce::ComboBox& box, const juce::StringArray& items, const juce::String& current)
    {
        box.clear (juce::dontSendNotification);

        for (int i = 0; i < items.size(); ++i)
            box.addItem (i == 0 ? juce::String ("None") : items[i], i + 1);

        box.setSelectedId (juce::jmax (0, current.isEmpty() ? 0 : items.indexOf (current)) + 1, juce::dontSendNotification);
    }

    void refresh()
    {
        const bool exists = ControlSurfaces::exists (engine);
        status.setText (ControlSurfaces::isOn (engine) ? "Enabled" : "Disabled", juce::dontSendNotification);
        state.setText (! exists ? juce::String ("Control surfaces aren't part of this build")
                                : ControlSurfaces::describe (engine), juce::dontSendNotification);

        if (exists && ! inBox.isPopupActive() && ! outBox.isPopupActive())
        {
            fill (inBox, ControlSurfaces::inputPorts (engine), ControlSurfaces::inputPort (engine));
            fill (outBox, ControlSurfaces::outputPorts (engine), ControlSurfaces::outputPort (engine));
        }

        for (auto* c : std::initializer_list<juce::Component*> { &inBox, &outBox, &inLabel, &outLabel })
            c->setEnabled (exists);
    }

    void timerCallback() override   { refresh(); }   // surfaces get plugged in and out
};

} // namespace elsewhere
