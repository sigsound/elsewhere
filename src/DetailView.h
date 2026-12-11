// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "engine/adapters/Launching.h"

#include "ArrangementView.h"
#include "AudioEditor.h"
#include "Presets.h"
#include "PluginWindows.h"
#include "devices/DeviceBase.h"
#include "Modulators.h"
#include "MidiLanes.h"
#include "PianoRollLayers.h"
#include "Routing.h"
#include "drums/DrumSectionEditor.h"
#include "engine/adapters/TransientsOf.h"
#include "engine/adapters/Waveform.h"
#include "engine/adapters/FileInfo.h"

namespace elsewhere
{
//==============================================================================
/** One device in the chain: title bar with on/off, name and editor button (and the key it
    listens to, for devices with a sidechain), plus knobs. */
class DevicePanel : public juce::Component, private juce::ValueTree::Listener
{
public:
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<A11y::Handler> (*this, juce::AccessibilityRole::group,
            A11y::Handler::Info { [this] { return plugin != nullptr ? plugin->getName() : juce::String(); },
                                  [this] { return plugin != nullptr && ! plugin->isEnabled() ? juce::String ("off") : juce::String(); }, {}, {} });
    }

    DevicePanel (te::Plugin& p) : plugin (&p)
    {
        power.setClickingTogglesState (true);
        power.setToggleState (p.isEnabled(), juce::dontSendNotification);
        power.setColour (juce::TextButton::buttonOnColourId, Colours::accent);
        power.onClick = [this] { engine::edits::setDeviceEnabled (*plugin, power.getToggleState()); repaint(); };
        power.setTitle ("Device On");
        addAndMakeVisible (power);

        // Screen readers see a group named after the device (its name is painted), holding its controls
        setFocusContainerType (juce::Component::FocusContainerType::focusContainer);

        editButton.onClick = [this] { PluginWindows::show (*plugin); };
        editButton.setTitle ("Open Plug-in Window");
        editButton.setTooltip ("Open plugin window");
        addAndMakeVisible (editButton);

        menuButton.onClick = [this] { showMenu(); };
        menuButton.setTitle ("Device Menu");
        addAndMakeVisible (menuButton);

        // Match level: the device's output follows the loudness of its input, so turning it on and
        // off compares its sound, not its volume. Instruments make their own sound, so they don't get it.
        if (! p.isSynth())
        {
            matchButton.setToggleState (p.isGainMatched(), juce::dontSendNotification);
            matchButton.onClick = [this] { setGainMatched (! plugin->isGainMatched()); };
            matchButton.setTooltip ("Match level: keep this device's output as loud as its input, "
                                    "so turning it on and off compares the sound, not the volume");
            addAndMakeVisible (matchButton);
        }

        plugin->state.addListener (this);

        // A key input: which track this device listens to
        if (Routing::canSidechain (p))
        {
            keyButton.onClick = [this] { showKeyMenu(); };
            keyButton.setTitle ("Sidechain");
            keyButton.setTooltip ("Sidechain: let another track's sound drive this device");
            addAndMakeVisible (keyButton);
            updateKey();
        }

        // Elsewhere's own devices bring their full panel into the chain
        if (auto device = deviceOf<ElsewhereDevice> (&p))
        {
            deviceView = device->createDeviceView();
            deviceWidth = device->getDeviceViewWidth();
            addAndMakeVisible (*deviceView);
            return;
        }

        auto isExternal = hosted::isHosted (p);
        int count = 0;

        for (auto param : p.getAutomatableParameters())
        {
            if (++count > (isExternal ? 8 : 16))
                break;

            auto* k = knobs.add (new ParameterSlider (*param, juce::Slider::RotaryHorizontalVerticalDrag));
            addAndMakeVisible (k);

            auto* l = labels.add (new juce::Label ({}, param->getParameterName()));
            l->setFont (juce::FontOptions (10.0f));
            l->setJustificationType (juce::Justification::centred);
            l->setColour (juce::Label::textColourId, Colours::textDim);
            l->setMinimumHorizontalScale (0.6f);
            addAndMakeVisible (l);
        }
    }

    ~DevicePanel() override     { plugin->state.removeListener (this); }

    std::function<void()> onChanged;

    int getIdealWidth() const
    {
        if (deviceView != nullptr)
            return deviceWidth + 16;

        auto cols = juce::jmax (2, (knobs.size() + 1) / 2);
        return juce::jmax (150, cols * knobW + 12);
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::panel);
        g.fillRoundedRectangle (r, 3.0f);

        auto title = r.removeFromTop (22.0f);
        g.setColour (plugin->isEnabled() ? Colours::panelLight : Colours::panelDark);
        g.fillRoundedRectangle (title, 3.0f);

        g.setColour (plugin->isEnabled() ? Colours::text : Colours::textDim);
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (plugin->getName(), title.toNearestInt().withTrimmedLeft (26).withTrimmedRight (52 + (keyButton.isVisible() ? keyButton.getWidth() + 4 : 0)
                                                                                                   + (matchButton.isVisible() ? matchButton.getWidth() + 4 : 0)),
                    juce::Justification::centredLeft, true);

        if (knobs.isEmpty() && deviceView == nullptr)
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (11.0f));
            g.drawFittedText ("Click the window button to open this plugin's editor",
                              getLocalBounds().withTrimmedTop (22).reduced (8), juce::Justification::centred, 3);
        }

        g.setColour (Colours::outline);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 3.0f, 1.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto title = r.removeFromTop (22).reduced (3);
        power.setBounds (title.removeFromLeft (16));
        menuButton.setBounds (title.removeFromRight (20));
        title.removeFromRight (2);
        editButton.setBounds (title.removeFromRight (24));

        if (matchButton.isVisible())
        {
            title.removeFromRight (4);
            matchButton.setBounds (title.removeFromRight (juce::jmin (44, title.getWidth() / 3)));
        }

        if (keyButton.isVisible())
        {
            title.removeFromRight (4);
            auto w = juce::jlimit (34, 120, keyButton.getBestWidthForHeight (title.getHeight()));
            keyButton.setBounds (title.removeFromRight (juce::jmin (w, title.getWidth() / 2)));
        }

        r.reduce (6, 4);

        if (deviceView != nullptr)
        {
            deviceView->setBounds (r.reduced (2, 2));
            return;
        }

        auto rowH = r.getHeight() / 2;

        for (int i = 0; i < knobs.size(); ++i)
        {
            auto col = i / 2, row = i % 2;
            auto cell = juce::Rectangle<int> (r.getX() + col * knobW, r.getY() + row * rowH, knobW, rowH);
            labels[i]->setBounds (cell.removeFromBottom (14));
            knobs[i]->setBounds (cell.reduced (4, 0));
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            showMenu();
        else
            onTitle = e.y < titleH;
    }

    // Drag a device by its title bar to move it along the chain
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! onTitle || (! dragging && e.getDistanceFromDragStart() < 6))
            return;

        dragging = true;
        if (onDrag) onDrag (*this, e);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragging && onDrop)
            onDrop (*this);

        onTitle = dragging = false;
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (e.y < titleH ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
    }

    std::function<void (DevicePanel&, const juce::MouseEvent&)> onDrag;
    std::function<void (DevicePanel&)> onDrop;
    te::Plugin& getPlugin()     { return *plugin; }

private:
    static constexpr int knobW = 58, titleH = 22;
    bool onTitle = false, dragging = false;
    te::Plugin::Ptr plugin;
    SmallToggle keyButton { "key", Colours::text };
    SmallToggle matchButton { "match", Colours::text, "Match Level" };
    juce::TextButton power, editButton { juce::String::fromUTF8 ("\xe2\xa7\x89") }, menuButton { juce::String::fromUTF8 ("\xe2\x8b\xaf") };
    juce::OwnedArray<ParameterSlider> knobs;
    juce::OwnedArray<juce::Label> labels;
    std::unique_ptr<juce::Component> deviceView;
    int deviceWidth = 0;

    void updateKey()
    {
        auto source = Routing::getSidechainSource (*plugin);
        auto missing = Routing::hasMissingSidechain (*plugin);
        keyButton.setButtonText (source != nullptr ? juce::String::fromUTF8 ("key \xc2\xb7 ") + source->getName()
                                 : missing ? juce::String ("key missing") : juce::String ("key"));
        keyButton.setToggleState (source != nullptr || missing, juce::dontSendNotification);
        keyButton.setTooltip (source != nullptr ? plugin->getName() + " listens to " + source->getName()
                                                : "Sidechain: let another track's sound drive this device");
        resized();
        repaint();
    }

    void showKeyMenu()
    {
        juce::PopupMenu m;
        te::Plugin::Ptr p = plugin;
        auto current = Routing::getSidechainSource (*p);

        m.addItem ("None", true, current == nullptr && ! Routing::hasMissingSidechain (*p), [p] { Routing::setSidechain (*p, nullptr); });
        m.addSectionHeader ("Listen to");

        for (auto t : te::getAudioTracks (p->edit))
        {
            if (t == p->getOwnerTrack())
                continue;

            // A track that already hears this one would make a loop
            juce::PopupMenu::Item item (t->getName());
            item.setEnabled (Routing::canSidechainFrom (*p, *t));
            item.setTicked (t == current);
            item.setAction ([p, ref = te::AudioTrack::Ptr (t)] { Routing::setSidechain (*p, ref.get()); });
            m.addItem (std::move (item));
        }

        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&keyButton));
    }

    void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id) override
    {
        if (v == plugin->state && id == te::IDs::sidechainSourceID)
            updateKey();

        if (v == plugin->state && id == juce::Identifier ("gainMatch"))
            matchButton.setToggleState (plugin->isGainMatched(), juce::dontSendNotification);
    }

    void setGainMatched (bool b)
    {
        plugin->edit.getUndoManager().beginNewTransaction (b ? "Match Level" : "Stop Matching Level");
        plugin->setGainMatched (b);
    }

    void showMenu()
    {
        juce::PopupMenu m;
        auto p = plugin;
        auto* list = p->getOwnerList();

        m.addItem ("Open Editor", [p] { PluginWindows::show (*p); });

        if (! p->isSynth())
            m.addItem ("Match Level", true, p->isGainMatched(), [this] { setGainMatched (! plugin->isGainMatched()); });

        m.addSeparator();

        m.addItem ("Save Preset...", [p]
        {
            auto* aw = Theme::newAlertWindow ("Save Preset", "Name this " + p->getName() + " preset:");
            Theme::addTextField (*aw, "name", "My " + p->getName());
            aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
            aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            aw->enterModalState (true, juce::ModalCallbackFunction::create ([p, aw] (int r)
            {
                if (r == 1 && aw->getTextEditorContents ("name").trim().isNotEmpty())
                    Library::savePreset (*p, aw->getTextEditorContents ("name").trim());
            }), true);
        });

        juce::PopupMenu presets;
        for (auto f : Library::getPresets (*p))
            presets.addItem (f.getFileNameWithoutExtension(), [p, f, this]
            {
                if (Library::loadPreset (*p, f) && onChanged)
                    onChanged();
            });
        if (presets.getNumItems() == 0)
            presets.addItem ("No presets saved yet", false, false, [] {});
        m.addSubMenu ("Load Preset", presets);
        m.addItem ("Show Presets in " + fileManagerName(), [p]
        {
            auto folder = Library::getPresetFolder (*p);
            folder.createDirectory();
            folder.revealToUser();
        });
        m.addSeparator();

        if (list != nullptr)
        {
            auto index = list->indexOf (p.get());
            m.addItem ("Move Left", index > 0, false, [p, list, index, this]
            {
                engine::edits::removeDevice (*p);
                engine::edits::insertDevice (*list, p, index - 1, nullptr);
                if (onChanged) onChanged();
            });
            m.addItem ("Move Right", true, false, [p, list, index, this]
            {
                engine::edits::removeDevice (*p);
                engine::edits::insertDevice (*list, p, index + 1, nullptr);
                if (onChanged) onChanged();
            });
        }

        m.addSeparator();
        m.addItem ("Delete", [p] { engine::edits::deleteDevice (*p); });
        m.showMenuAsync ({});
    }
};

//==============================================================================
/** The device chain for the focused track. */
class DeviceChainView : public juce::Component,
                        private juce::ChangeListener,
                        private juce::ValueTree::Listener,
                        private juce::AsyncUpdater
{
public:
    DeviceChainView (EditViewState& evs) : viewState (evs)
    {
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (false, true);
        viewport.setScrollBarThickness (8);

        addButton.onClick = [this]
        {
            if (auto t = viewState.focusedTrack.get())
                PluginMenu::showForTrack (*t, -1, &addButton, [] (te::Plugin& p)
                {
                    // Elsewhere devices show inline in the chain; plug-ins open their window
                    if (deviceOf<ElsewhereDevice> (&p) == nullptr)
                        PluginWindows::show (p);
                });
        };
        content.addAndMakeVisible (addButton);

        viewState.addChangeListener (this);
        rebuild();
    }

    ~DeviceChainView() override
    {
        viewState.removeChangeListener (this);
        watch (nullptr);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panelDark);

        if (watchedTrack == nullptr)
        {
            g.setColour (Colours::textDim);
            g.drawText ("Select a track to see its devices", getLocalBounds(), juce::Justification::centred);
        }
        else if (panels.isEmpty() && lfoPanels.isEmpty())
        {
            g.setColour (Colours::textDim);
            g.drawText ("Drop an instrument or effect here: click + to add a device (built-in, VST3 or AU)",
                        getLocalBounds().withTrimmedLeft (60), juce::Justification::centred);
        }
    }

    void resized() override
    {
        viewport.setBounds (getLocalBounds());
        layout();
    }

private:
    EditViewState& viewState;
    juce::Viewport viewport;
    juce::Component content;
    juce::OwnedArray<DevicePanel> panels;
    juce::OwnedArray<LfoPanel> lfoPanels;
    juce::TextButton addButton { "+" };
    te::Track::Ptr watchedTrack;
    juce::ValueTree watchedPlugins;    // where its devices live: the track itself, or the edit's master list for the master track

    void watch (te::Track* t)
    {
        if (watchedTrack != nullptr)
            watchedTrack->state.removeListener (this);
        watchedPlugins.removeListener (this);

        watchedTrack = t;
        watchedPlugins = t != nullptr ? t->pluginList.state : juce::ValueTree();

        if (watchedTrack != nullptr)
            watchedTrack->state.addListener (this);
        if (watchedPlugins != (watchedTrack != nullptr ? watchedTrack->state : juce::ValueTree()))
            watchedPlugins.addListener (this);
    }

    void rebuild()
    {
        panels.clear();
        lfoPanels.clear();
        auto t = viewState.focusedTrack.get();

        if (watchedTrack.get() != t)
            watch (t);

        if (t != nullptr)
        {
            for (auto p : EngineHelpers::getUserPlugins (*t))
            {
                auto* panel = panels.add (new DevicePanel (*p));
                panel->onChanged = [this] { triggerAsyncUpdate(); };
                panel->onDrag = [this] (DevicePanel& dragged, const juce::MouseEvent& e) { dragOver (dragged, e); };
                panel->onDrop = [this] (DevicePanel& dragged) { drop (dragged); };
                content.addAndMakeVisible (panel);
            }

            // Modulators come after the devices they move
            if (auto ml = t->getModifierList())
                for (auto lfo : te::getModifiersOfType<te::LFOModifier> (*ml))
                    content.addAndMakeVisible (lfoPanels.add (new LfoPanel (*t, *lfo)));
        }

        addButton.setVisible (t != nullptr);
        layout();
        repaint();
    }

    void layout()
    {
        auto h = viewport.getMaximumVisibleHeight();
        int x = 8;

        for (auto* p : panels)
        {
            p->setBounds (x, 6, p->getIdealWidth(), h - 12);
            x += p->getIdealWidth() + 6;
        }

        for (auto* p : lfoPanels)
        {
            p->setBounds (x, 6, LfoPanel::idealWidth, h - 12);
            x += LfoPanel::idealWidth + 6;
        }

        addButton.setBounds (x, 6, 40, h - 12);
        content.setSize (juce::jmax (viewport.getMaximumVisibleWidth(), x + 60), h);
    }

    void handleAsyncUpdate() override { rebuild(); }

    //==============================================================================
    // Dragging a device along the chain
    struct DropMarker : public juce::Component
    {
        DropMarker()    { setInterceptsMouseClicks (false, false); }
        void paint (juce::Graphics& g) override     { g.setColour (Colours::accent); g.fillRoundedRectangle (getLocalBounds().toFloat(), 1.5f); }
    };

    DropMarker dropMarker;
    int dropSlot = -1;      // the gap the dragged device would go into: 0 is before the first

    void dragOver (DevicePanel& dragged, const juce::MouseEvent& e)
    {
        const int x = e.getEventRelativeTo (&content).x;
        dropSlot = panels.size();

        for (int i = 0; i < panels.size(); ++i)
            if (x < panels[i]->getBounds().getCentreX())
            {
                dropSlot = i;
                break;
            }

        const int at = dropSlot < panels.size() ? panels[dropSlot]->getX() - 5 : panels.getLast()->getRight() + 1;
        content.addAndMakeVisible (dropMarker);
        dropMarker.setBounds (at, 6, 4, content.getHeight() - 12);
        dropMarker.toFront (false);
        dragged.setAlpha (0.55f);

        // Near either end of what's showing, bring more of the chain into view
        const auto inView = e.getEventRelativeTo (&viewport);
        viewport.autoScroll (inView.x, viewport.getHeight() / 2, 40, 14);
    }

    void drop (DevicePanel& dragged)
    {
        dragged.setAlpha (1.0f);
        content.removeChildComponent (&dropMarker);
        const int from = panels.indexOf (&dragged), slot = dropSlot;
        dropSlot = -1;

        // (the gaps either side of a device are where it already is)
        if (from < 0 || slot < 0 || slot == from || slot == from + 1)
            return;

        te::Plugin::Ptr p = &dragged.getPlugin();
        auto* list = p->getOwnerList();
        if (list == nullptr)
            return;

        // Where that gap is in the track's own list, which also holds its fader and meter
        int index = slot < panels.size() ? list->indexOf (&panels[slot]->getPlugin())
                                         : list->indexOf (&panels.getLast()->getPlugin()) + 1;
        if (list->indexOf (p.get()) < index)
            --index;    // taking it out first moves everything after it down one

        p->edit.getUndoManager().beginNewTransaction ("Move Device");
        engine::edits::removeDevice (*p);
        engine::edits::insertDevice (*list, p, index, nullptr);
        triggerAsyncUpdate();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (viewState.focusedTrack.get() != watchedTrack.get())
            triggerAsyncUpdate();
    }

    static bool isPluginTree (const juce::ValueTree& v) { return v.hasType (te::IDs::PLUGIN); }
    static bool isModifierTree (const juce::ValueTree& v) { return te::ModifierList::isModifier (v.getType()) || v.hasType (te::IDs::MODIFIERS); }

    void valueTreeChildAdded (juce::ValueTree& p, juce::ValueTree& c) override
    {
        if ((isPluginTree (c) && p == watchedPlugins) || isModifierTree (c)) triggerAsyncUpdate();
    }

    void valueTreeChildRemoved (juce::ValueTree& p, juce::ValueTree& c, int) override
    {
        if ((isPluginTree (c) && p == watchedPlugins) || isModifierTree (c)) triggerAsyncUpdate();
    }

    void valueTreeChildOrderChanged (juce::ValueTree& p, int, int) override
    {
        if (p == watchedPlugins) triggerAsyncUpdate();
    }
};

//==============================================================================
/** Piano-roll editor for a MIDI clip, the target, and any others opened with it.

    Clips selected together in the arrangement open together: all their notes can be selected,
    moved, resized and deleted, each drawn in its own track's colour, and new notes go into the
    target (the clip selected first). With other tracks shown, the notes of every other MIDI clip
    on the timeline sit faintly behind; clicking one edits its clip instead, and Shift-clicking
    one opens its clip alongside. Everything is lined up in song time (see PianoRollLayers). */
class PianoRoll : public juce::Component, private juce::ValueTree::Listener, private juce::Timer
{
public:
    static constexpr int keyboardW = 56;

    PianoRoll (EditViewState& evs, te::MidiClip& c) : viewState (evs), clip (&c)
    {
        clip->state.addListener (this);
        int lowest = 128, highest = -1;

        for (auto n : clip->getSequence().getNotes())
            if (auto v = valuesOf (*n))
            {
                lowest = juce::jmin (lowest, v->pitch);
                highest = juce::jmax (highest, v->pitch);
            }

        auto centreNote = highest >= 0 ? (lowest + highest) / 2 : 60;
        scrollY = juce::jmax (0.0f, (float) (127 - centreNote) * keyH - 120.0f);
        setWantsKeyboardFocus (true);
        startTimerHz (30);

        MidiLanes::Host host;
        host.beatToX = [this] (double b) { return beatToX (b); };
        host.xToBeat = [this] (float x) { return xToBeat (x); };
        host.snap = [this] (double b) { return snap (b, false); };
        host.getGrid = [this] { return getGrid(); };
        host.getSelection = [this]
        {
            // The lane edits the target clip, so it only sees the target's notes
            auto notes = clip->getSequence().getNotes();
            juce::Array<te::MidiNote*> sel;
            for (auto n : selectedNotes)
                if (notes.contains (n))
                    sel.add (n);
            return sel;
        };
        host.getColour = [this] { return getClipColour (*clip); };
        host.wheel = [this] (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
        {
            // Scrolling over the lane moves through time; up and down belongs to the notes
            if (e.mods.isCommandDown() || e.mods.isAltDown() || e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
                mouseWheelMove (e.getEventRelativeTo (this), w);
        };
        host.keyboardW = keyboardW;

        lane = std::make_unique<MidiLanes::Lane> (c, std::move (host));
        lane->onOpenChanged = [this] { resized(); };
        addAndMakeVisible (*lane);
    }

    ~PianoRoll() override
    {
        if (viewState.localPointer.where == EditViewState::Pointer::Where::pianoRoll && viewState.localPointer.clip == clip->itemID)
            viewState.localPointer = {};

        clip->state.removeListener (this);
        for (auto& o : others)
            o->state.removeListener (this);
    }

    te::MidiClip& getClip() { return *clip; }
    MidiLanes::Lane& getLane() { return *lane; }
    void setSelectedNotes (juce::Array<te::MidiNote*> notes) { selectedNotes = std::move (notes); repaint(); }
    const juce::Array<te::MidiNote*>& getSelectedNotes() const { return selectedNotes; }

    /** The clips edited alongside the target. The target itself is ignored if it's in the list. */
    void setOtherEditedClips (const juce::Array<te::MidiClip*>& clips)
    {
        juce::Array<te::MidiClip::Ptr> next;
        for (auto c : clips)
            if (c != nullptr && c != clip.get())
                next.addIfNotAlreadyThere (c);

        if (next == others)
            return;

        for (auto& o : others)
            o->state.removeListener (this);

        others = std::move (next);

        for (auto& o : others)
            o->state.addListener (this);

        pruneSelection();
        repaint();
    }

    /** The target first, then the clips edited with it. */
    juce::Array<te::MidiClip*> getEditedClips() const
    {
        juce::Array<te::MidiClip*> result { clip.get() };
        for (auto& o : others)
            result.add (o.get());
        return result;
    }

    /** Asked to edit another clip: its ghost note was clicked (with Shift, to add it to the clips open). */
    std::function<void (te::MidiClip&, bool add)> onOpenClip;

    /** Where the view is, in song beats, so a piano roll for another clip can open at the same place. */
    struct View { double pixelsPerBeat, songBeat; float scrollY; };
    View getView() const          { return { pixelsPerBeat, scrollBeat + songOrigin(), scrollY }; }

    void setView (View v)
    {
        pixelsPerBeat = juce::jlimit (8.0, 600.0, v.pixelsPerBeat);
        scrollBeat = juce::jmax (0.0, v.songBeat - songOrigin());
        scrollY = juce::jlimit (0.0f, juce::jmax (0.0f, 128.0f * keyH - (float) getNotesHeight()), v.scrollY);
        repaint();
    }

    /** The other tracks' notes in view, as drawn. */
    std::vector<PianoRollLayers::Ghost> getVisibleGhosts() const
    {
        if (! viewState.showOtherTrackNotes)
            return {};

        return PianoRollLayers::getGhosts (*clip, getEditedClips(), viewState.hiddenNoteTracks,
                                           xToBeat ((float) keyboardW), xToBeat ((float) getWidth()));
    }

    void resized() override
    {
        lane->setBounds (getLocalBounds().removeFromBottom (lane->isOpen() ? MidiLanes::Lane::openHeight : MidiLanes::Lane::closedHeight));
        scrollY = juce::jlimit (0.0f, juce::jmax (0.0f, 128.0f * keyH - (float) getNotesHeight()), scrollY);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds();
        auto keys = r.removeFromLeft (keyboardW);
        g.fillAll (Colours::background);

        // Rows
        for (int n = 0; n < 128; ++n)
        {
            auto y = noteToY (n);
            if (y > (float) getHeight() || y + keyH < 0.0f) continue;
            bool black = juce::MidiMessage::isMidiNoteBlack (n);
            g.setColour (black ? Colours::panelDark : Theme::lift (Colours::background, 0.03f));
            g.fillRect (juce::Rectangle<float> ((float) r.getX(), y, (float) r.getWidth(), keyH));

            if (n % 12 == 0)
            {
                g.setColour (Colours::gridBar);
                g.drawHorizontalLine (juce::roundToInt (y + keyH), (float) r.getX(), (float) r.getRight());
            }
        }

        // Clip region
        auto [regionStart, regionEnd] = getRegion();
        g.setColour (Colours::accent.withAlpha (0.05f));
        g.fillRect (juce::Rectangle<float> (beatToX (regionStart), 0.0f, beatToX (regionEnd) - beatToX (regionStart), (float) getHeight()));

        // Grid
        auto beatsPerBar = viewState.getBeatsPerBar();
        auto grid = getGrid();
        for (double b = std::floor (scrollBeat / grid) * grid; beatToX (b) < (float) getWidth(); b += grid)
        {
            bool isBar = std::abs (std::fmod (b, beatsPerBar)) < 1e-6;
            bool isBeat = std::abs (std::fmod (b, 1.0)) < 1e-6;
            g.setColour (isBar ? Theme::lift (Colours::gridBar, 0.2f) : isBeat ? Colours::gridBar : Colours::gridLine);
            g.drawVerticalLine (juce::roundToInt (beatToX (b)), 0.0f, (float) getHeight());
        }

        // Region edges
        g.setColour (Colours::accent.withAlpha (0.6f));
        g.drawVerticalLine (juce::roundToInt (beatToX (regionStart)), 0.0f, (float) getHeight());
        g.drawVerticalLine (juce::roundToInt (beatToX (regionEnd)), 0.0f, (float) getHeight());

        // Other tracks' notes, faint and behind
        for (auto& gh : getVisibleGhosts())
        {
            auto nr = getBounds (gh.start, gh.length, gh.pitch);
            auto colour = getClipColour (*gh.clip);
            g.setColour (colour.withAlpha (0.2f));
            g.fillRect (nr);
            g.setColour (colour.withAlpha (0.4f));
            g.drawRect (nr, 1.0f);
        }

        // The clips opened with this one: their edges in their colour, then their notes
        for (auto& o : others)
        {
            auto shift = shiftOf (*o);
            auto colour = getClipColour (*o);
            const auto b = beatsOf (*o);
            auto s = b.start - b.contentStart + shift;
            auto e = b.end - b.contentStart + shift;
            g.setColour (colour.withAlpha (0.5f));
            g.drawVerticalLine (juce::roundToInt (beatToX (s)), 0.0f, (float) getHeight());
            g.drawVerticalLine (juce::roundToInt (beatToX (e)), 0.0f, (float) getHeight());
        }

        for (auto c : { false, true })
            for (auto ec : getEditedClips())
            {
                if ((ec == clip.get()) != c)
                    continue;   // the target's notes go on top

                auto colour = getClipColour (*ec);
                auto shift = shiftOf (*ec);

                for (auto n : ec->getSequence().getNotes())
                {
                    const auto v = valuesOf (*n);
                    if (! v) continue;
                    auto nr = getBounds (v->start + shift, v->length, v->pitch);
                    if (nr.getRight() < (float) keyboardW || nr.getX() > (float) getWidth()) continue;
                    bool sel = selectedNotes.contains (n);
                    auto velAlpha = 0.45f + 0.55f * (float) v->velocity / 127.0f;
                    g.setColour ((sel ? colour.brighter (0.5f) : colour).withAlpha (velAlpha));
                    g.fillRect (nr);
                    g.setColour (sel ? Colours::text : Colours::panelDark);
                    g.drawRect (nr, 1.0f);
                }
            }

        // Playhead inside the clip
        if (auto pos = getPlayheadBeat())
        {
            g.setColour (Colours::playhead.withAlpha (0.8f));
            g.drawVerticalLine (juce::roundToInt (beatToX (*pos)), 0.0f, (float) getHeight());
        }

        // Keyboard
        g.reduceClipRegion (keys);
        for (int n = 0; n < 128; ++n)
        {
            auto y = noteToY (n);
            if (y > (float) getHeight() || y + keyH < 0.0f) continue;
            bool black = juce::MidiMessage::isMidiNoteBlack (n);
            auto keyR = juce::Rectangle<float> (0.0f, y, (float) keyboardW, keyH);
            g.setColour (black ? juce::Colour (0xff202124) : juce::Colour (0xffd9d9d9));
            g.fillRect (black ? keyR.withWidth (keyboardW * 0.65f) : keyR);
            g.setColour (Colours::outline);
            g.drawRect (keyR, 0.5f);

            if (n % 12 == 0)
            {
                g.setColour (juce::Colours::black);
                g.setFont (juce::FontOptions (9.5f));
                g.drawText (juce::MidiMessage::getMidiNoteName (n, true, true, 3), keyR.toNearestInt().withTrimmedRight (3),
                            juce::Justification::centredRight);
            }
        }
    }

    //==============================================================================
    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();

        if (e.x < keyboardW)
        {
            previewNote (yToNote ((float) e.y));
            return;
        }

        auto* um = &clip->edit.getUndoManager();

        if (auto hit = getNoteAt (e.position))
        {
            um->beginNewTransaction ("Edit notes");
            auto* n = hit->note;

            if (e.mods.isShiftDown())
            {
                if (selectedNotes.contains (n)) selectedNotes.removeFirstMatchingValue (n);
                else selectedNotes.add (n);
            }
            else if (! selectedNotes.contains (n))
            {
                selectedNotes = { n };
            }

            dragMode = getDragModeAt (*n, shiftOf (*hit->clip), e.position);
            captureDragStart();
            if (auto v = valuesOf (*n))
                previewNote (v->pitch, hit->clip);
        }
        else if (auto ghost = getGhostAt (e.position))
        {
            // Another track's note: edit its clip instead (or with this one, with Shift)
            if (onOpenClip)
                onOpenClip (*ghost->clip, e.mods.isShiftDown());
        }
        else
        {
            // Draw a new note, one grid step long
            um->beginNewTransaction ("Edit notes");
            auto beat = snap (xToBeat ((float) e.x), true);
            auto noteNum = yToNote ((float) e.y);
            auto len = lastNoteLength > 0.0 ? lastNoteLength : getGrid();

            if (auto newNote = engine::edits::addNote (*clip, { noteNum, beat, len, 100, 0 }))
            {
                selectedNotes = { newNote };
                dragMode = DragMode::resize;
                captureDragStart();
                previewNote (noteNum);
            }
        }

        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragMode == DragMode::none)
            return;

        auto deltaBeats = e.getDistanceFromDragStartX() / pixelsPerBeat;
        auto deltaNotes = -juce::roundToInt ((float) e.getDistanceFromDragStartY() / keyH);
        auto bypass = e.mods.isCommandDown();

        for (int i = 0; i < selectedNotes.size() && i < (int) dragStarts.size(); ++i)
        {
            auto* n = selectedNotes[i];
            auto& start = dragStarts[(size_t) i];
            auto* owner = ownerOf (n);
            const auto now = valuesOf (*n);

            if (owner == nullptr || ! now)
                continue;

            if (dragMode == DragMode::move)
            {
                auto newStart = juce::jmax (0.0, snapDelta (start.start, deltaBeats, bypass));
                auto newNote = juce::jlimit (0, 127, start.note + deltaNotes);
                engine::edits::setNote (*owner, *n, newNote, newStart, start.length);

                if (newNote != now->pitch && i == 0)
                    previewNote (newNote, owner);
            }
            else if (dragMode == DragMode::resizeStart)
            {
                auto end = start.start + start.length;
                auto newStart = juce::jlimit (0.0, end - 1.0 / 64.0, snapDelta (start.start, deltaBeats, bypass));
                engine::edits::setNote (*owner, *n, now->pitch, newStart, end - newStart);
                lastNoteLength = end - newStart;
            }
            else
            {
                auto end = snapDelta (start.start + start.length, deltaBeats, bypass);
                auto newLen = juce::jmax (1.0 / 64.0, end - start.start);
                engine::edits::setNote (*owner, *n, now->pitch, start.start, newLen);
                lastNoteLength = newLen;
            }
        }

        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        dragMode = DragMode::none;
        stopPreview();
        mouseMove (e);
    }

    /** The pointer shows what a click will do: a note's ends resize it, its middle moves it, and
        another track's note can be opened. */
    void mouseMove (const juce::MouseEvent& e) override
    {
        auto mode = DragMode::none;
        auto overGhost = false;

        if (e.x >= keyboardW)
        {
            if (auto hit = getNoteAt (e.position))
                mode = getDragModeAt (*hit->note, shiftOf (*hit->clip), e.position);
            else
                overGhost = getGhostAt (e.position).has_value();
        }

        setMouseCursor (mode == DragMode::resize || mode == DragMode::resizeStart ? juce::MouseCursor::LeftRightResizeCursor
                        : overGhost ? juce::MouseCursor::PointingHandCursor
                                    : juce::MouseCursor::NormalCursor);
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (auto hit = getNoteAt (e.position))
        {
            selectedNotes.removeFirstMatchingValue (hit->note);
            clip->edit.getUndoManager().beginNewTransaction ("Delete note");
            engine::edits::removeNote (*hit->clip, *hit->note);
            repaint();
        }
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (e.mods.isCommandDown() || e.mods.isAltDown())
        {
            auto anchor = xToBeat ((float) e.x);
            pixelsPerBeat = juce::jlimit (8.0, 600.0, pixelsPerBeat * std::pow (1.15, (double) w.deltaY * 8.0));
            scrollBeat = juce::jmax (0.0, anchor - (e.x - keyboardW) / pixelsPerBeat);
        }
        else if (std::abs (w.deltaX) > std::abs (w.deltaY) || e.mods.isShiftDown())
        {
            auto d = std::abs (w.deltaX) > 0.0f ? w.deltaX : w.deltaY;
            scrollBeat = juce::jmax (0.0, scrollBeat - d * 300.0 / pixelsPerBeat);
        }
        else
        {
            scrollY = juce::jlimit (0.0f, juce::jmax (0.0f, 128.0f * keyH - (float) getNotesHeight()), scrollY - w.deltaY * 300.0f);
        }

        repaint();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        auto* um = &clip->edit.getUndoManager();

        if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey)
        {
            um->beginNewTransaction ("Delete notes");
            for (auto n : selectedNotes)
                if (auto owner = ownerOf (n))
                    engine::edits::removeNote (*owner, *n);
            selectedNotes.clear();
            repaint();
            return true;
        }

        if (k == juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0))
        {
            selectedNotes = getAllNotes();
            repaint();
            return true;
        }

        if (k == juce::KeyPress ('q'))
        {
            quantise();
            return true;
        }

        if (k == juce::KeyPress::upKey || k == juce::KeyPress::downKey)
        {
            auto delta = (k == juce::KeyPress::upKey ? 1 : -1) * (k.getModifiers().isShiftDown() ? 12 : 1);
            um->beginNewTransaction ("Transpose");
            for (auto n : selectedNotes)
                if (auto owner = ownerOf (n))
                    if (auto v = valuesOf (*n))
                        engine::edits::setNote (*owner, *n, v->pitch + delta, v->start, v->length);
            repaint();
            return true;
        }

        return false;
    }

    /** Quantises selected notes (or all notes if none are selected) to the grid. The grid is the
        target's, so the notes of clips opened with it land on the same lines. */
    void quantise()
    {
        clip->edit.getUndoManager().beginNewTransaction ("Quantise");
        auto notes = selectedNotes.isEmpty() ? getAllNotes() : selectedNotes;
        auto grid = getGrid();

        for (auto n : notes)
        {
            auto owner = ownerOf (n);
            if (owner == nullptr) continue;
            auto v = valuesOf (*n);
            if (! v) continue;
            auto shift = shiftOf (*owner);
            auto s = juce::jmax (0.0, std::round ((v->start + shift) / grid) * grid - shift);
            engine::edits::setNote (*owner, *n, v->pitch, s, v->length);
        }

        repaint();
    }

    void zoomToClip()
    {
        auto [s, e] = getRegion();
        auto width = juce::jmax (100, getWidth() - keyboardW - 20);
        pixelsPerBeat = juce::jlimit (8.0, 600.0, width / juce::jmax (1.0, e - s));
        scrollBeat = s;
        repaint();
    }

    double gridOverride = 0.25;

    /** Where a note is drawn, for the tests. */
    juce::Rectangle<float> getNoteBounds (te::MidiNote& n) const
    {
        auto owner = ownerOf (&n);
        return getNoteBounds (n, owner != nullptr ? shiftOf (*owner) : 0.0);
    }

private:
    enum class DragMode { none, move, resize, resizeStart };

    /** Each end of a note is a handle, a third of its width and 3 to 8 pixels wide. A note narrower
        than 9 pixels only has the right-hand one, so it can still be moved. */
    DragMode getDragModeAt (te::MidiNote& n, double shift, juce::Point<float> p) const
    {
        auto nr = getNoteBounds (n, shift);
        auto handle = juce::jlimit (3.0f, 8.0f, nr.getWidth() / 3.0f);

        if (p.x >= nr.getRight() - handle)                       return DragMode::resize;
        if (nr.getWidth() >= 9.0f && p.x < nr.getX() + handle)   return DragMode::resizeStart;
        return DragMode::move;
    }
    struct NoteStart { double start, length; int note; };
    struct Hit { te::MidiClip* clip; te::MidiNote* note; };

    EditViewState& viewState;
    te::MidiClip::Ptr clip;
    juce::Array<te::MidiClip::Ptr> others;
    double pixelsPerBeat = 60.0, scrollBeat = 0.0, lastNoteLength = 0.0;
    float scrollY = 0.0f;
    static constexpr float keyH = 12.0f;
    juce::Array<te::MidiNote*> selectedNotes;
    std::vector<NoteStart> dragStarts;
    DragMode dragMode = DragMode::none;
    int previewingNote = -1;
    te::MidiClip::Ptr previewingClip;
    std::unique_ptr<MidiLanes::Lane> lane;

    int getNotesHeight() const      { return lane != nullptr ? lane->getY() : getHeight(); }
    double getGrid() const          { return gridOverride > 0.0 ? gridOverride : 0.25; }
    float beatToX (double b) const  { return keyboardW + (float) ((b - scrollBeat) * pixelsPerBeat); }
    double xToBeat (float x) const  { return scrollBeat + (x - keyboardW) / pixelsPerBeat; }
    float noteToY (int n) const     { return (float) (127 - n) * keyH - scrollY; }
    int yToNote (float y) const     { return juce::jlimit (0, 127, 127 - (int) std::floor ((y + scrollY) / keyH)); }
    double shiftOf (te::MidiClip& c) const { return PianoRollLayers::beatShift (c, *clip); }
    double songOrigin() const       { return PianoRollLayers::isOnTimeline (*clip) ? beatsOf (*clip).contentStart : 0.0; }

    /** A note as the song has it. */
    struct NoteValues { double start = 0, length = 0; int pitch = 0, velocity = 0; };

    std::optional<NoteValues> valuesOf (const te::MidiNote& n) const
    {
        if (auto* node = engine::nodeOf (clip->edit, n.state))
        {
            const engine::song::Note note { *node };
            return NoteValues { note.startBeat(), note.lengthBeats(), note.pitch(), note.velocity() };
        }

        return std::nullopt;
    }

    /** A clip in beats, as the song has it. */
    engine::song::ClipBeats beatsOf (const te::Clip& c) const
    {
        if (auto* node = engine::nodeOf (c))
            return engine::song::beatsOf (*node, *engine::tempoOf (c.edit));

        return {};
    }

    double snap (double beat, bool floorIt) const
    {
        auto g = getGrid();
        return floorIt ? std::floor (beat / g) * g : std::round (beat / g) * g;
    }

    double snapDelta (double start, double delta, bool bypass) const
    {
        if (bypass) return start + delta;
        return start + std::round (delta / getGrid()) * getGrid();
    }

    std::pair<double, double> getRegion() const
    {
        const auto b = beatsOf (*clip);

        if (b.loopLength > 0.0)
            return { b.loopStart, b.loopStart + b.loopLength };

        return { b.offset, b.offset + (b.end - b.start) };
    }

    std::optional<double> getPlayheadBeat() const
    {
        Playback transport (clip->edit);

        if (clip->getClipSlot() != nullptr)
        {
            if (const auto status = engine::Launching::statusOf (*clip); status.running && status.played)
            {
                auto [s, e] = getRegion();
                auto len = e - s;
                if (len > 0.0)
                    return s + std::fmod (status.played->end - status.played->start, len);
            }

            return std::nullopt;
        }

        auto pos = transport.getPosition().inSeconds();
        auto* node = engine::nodeOf (*clip);

        if (node == nullptr)
            return std::nullopt;

        const engine::song::Clip c { *node };

        if (pos < c.startSeconds() || pos >= c.endSeconds())
            return std::nullopt;

        const auto b = beatsOf (*clip);
        auto beat = engine::tempoOf (clip->edit)->toBeats (pos) - b.contentStart;

        if (b.loopLength > 0.0)
        {
            auto [s, e] = getRegion();
            auto len = e - s;
            if (len > 0.0)
                beat = s + std::fmod (beat - s + len * 1000.0, len);
        }

        return beat;
    }

    juce::Rectangle<float> getBounds (double start, double length, int pitch) const
    {
        auto x1 = beatToX (start);
        auto x2 = beatToX (start + length);
        return { x1, noteToY (pitch) + 0.5f, juce::jmax (3.0f, x2 - x1), keyH - 1.0f };
    }

    juce::Rectangle<float> getNoteBounds (te::MidiNote& n, double shift) const
    {
        if (auto v = valuesOf (n))
            return getBounds (v->start + shift, v->length, v->pitch);

        return {};
    }

    /** The editable note under a point: the target's first, as they're drawn on top. */
    std::optional<Hit> getNoteAt (juce::Point<float> p) const
    {
        auto clips = getEditedClips();

        for (auto ec : clips)
        {
            auto shift = shiftOf (*ec);
            auto notes = ec->getSequence().getNotes();

            for (int i = notes.size(); --i >= 0;)
                if (getNoteBounds (*notes[i], shift).contains (p))
                    return Hit { ec, notes[i] };
        }

        return std::nullopt;
    }

    std::optional<PianoRollLayers::Ghost> getGhostAt (juce::Point<float> p) const
    {
        auto ghosts = getVisibleGhosts();

        for (auto it = ghosts.rbegin(); it != ghosts.rend(); ++it)
            if (getBounds (it->start, it->length, it->pitch).contains (p))
                return *it;

        return std::nullopt;
    }

    te::MidiClip* ownerOf (te::MidiNote* n) const
    {
        for (auto ec : getEditedClips())
            if (ec->getSequence().getNotes().contains (n))
                return ec;

        return nullptr;
    }

    juce::Array<te::MidiNote*> getAllNotes() const
    {
        juce::Array<te::MidiNote*> notes;
        for (auto ec : getEditedClips())
            notes.addArray (ec->getSequence().getNotes());
        return notes;
    }

    void pruneSelection()
    {
        auto notes = getAllNotes();
        selectedNotes.removeIf ([&notes] (te::MidiNote* n) { return ! notes.contains (n); });
    }

    void captureDragStart()
    {
        dragStarts.clear();

        for (auto n : selectedNotes)
        {
            const auto v = valuesOf (*n).value_or (NoteValues {});
            dragStarts.push_back ({ v.start, v.length, v.pitch });
        }
    }

    /** Plays a note on the track of the clip it belongs to (the target's by default). */
    void previewNote (int note, te::MidiClip* on = nullptr)
    {
        stopPreview();
        previewingClip = on != nullptr ? on : clip.get();

        if (auto at = dynamic_cast<te::AudioTrack*> (previewingClip->getTrack()))
        {
            at->injectLiveMidiMessage (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), {});
            previewingNote = note;
        }
    }

    void stopPreview()
    {
        if (previewingNote >= 0 && previewingClip != nullptr)
            if (auto at = dynamic_cast<te::AudioTrack*> (previewingClip->getTrack()))
                at->injectLiveMidiMessage (juce::MidiMessage::noteOff (1, previewingNote), {});

        previewingNote = -1;
    }

    void timerCallback() override
    {
        trackLocalPointer();

        bool others = false;
        for (auto& c : viewState.collaborators)
            others = others || (c.pointer.where == EditViewState::Pointer::Where::pianoRoll && c.pointer.clip == clip->itemID);

        if (Playback (clip->edit).isPlaying() || clip->getClipSlot() != nullptr || others || others != drewOthers
             || CollabPresence::hasLivePings (viewState))
            repaint();

        drewOthers = others;
    }

    //==============================================================================
    // Collaborators: their pointers and pings over this clip's notes. Positions travel as song
    // beats and fractional note numbers, so they land in the same spot at any scroll or zoom.
    bool drewOthers = false;

    float pitchToY (float p) const  { return (128.0f - p) * keyH - scrollY; }
    float yToPitch (float y) const  { return 128.0f - (y + scrollY) / keyH; }

    std::optional<juce::Point<float>> positionOf (const EditViewState::Pointer& p) const
    {
        if (p.where != EditViewState::Pointer::Where::pianoRoll || p.clip != clip->itemID)
            return {};

        return juce::Point<float> (beatToX (p.beat - songOrigin()), pitchToY (p.pitch));
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        g.reduceClipRegion (getLocalBounds().withTrimmedLeft (keyboardW).withBottom (getNotesHeight()));

        for (auto& ping : viewState.pings)
            if (ping.age() < 1.0f)
                if (auto p = positionOf (ping.at))
                    CollabPresence::drawPing (g, *p, ping);

        for (auto& c : viewState.collaborators)
            if (auto p = positionOf (c.pointer))
                CollabPresence::drawPointer (g, *p, c.colour, c.name);
    }

    void trackLocalPointer()
    {
        if (viewState.holdLocalPointer)
            return;

        auto& local = viewState.localPointer;
        auto mouse = getMouseXYRelative().toFloat();
        bool over = CollabPresence::mouseIsOver (*this)
                     && mouse.x >= (float) keyboardW && mouse.y >= 0.0f && mouse.y < (float) getNotesHeight();

        if (over)
        {
            local.where = EditViewState::Pointer::Where::pianoRoll;
            local.beat = xToBeat (mouse.x) + songOrigin();
            local.pitch = yToPitch (mouse.y);
            local.clip = clip->itemID;
            local.track = clip->getTrack() != nullptr ? clip->getTrack()->itemID : te::EditItemID();
            local.yInTrack = 0.0f;
        }
        else if (local.where == EditViewState::Pointer::Where::pianoRoll && local.clip == clip->itemID)
        {
            local = {};
        }
    }

    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override
    {
        // Notes might have been removed by undo: drop stale selection pointers
        pruneSelection();
        repaint();
    }

    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override       { repaint(); }
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override { repaint(); }
};

//==============================================================================
/** Waveform of an audio clip's source in warped time, with editable warp markers. */
class SampleEditor : public juce::Component, private juce::Timer
{
public:
    SampleEditor (te::AudioClipBase& c) : clip (&c)
    {
        // Always show the original recording, not the engine's warped/rendered copy
        thumbnail = std::make_unique<engine::Waveform> (c.edit.engine, te::AudioFile (c.edit.engine, c.getOriginalFile()), *this, &c.edit);
        startTimerHz (15);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);
        auto r = getLocalBounds().toFloat();
        auto markersArea = r.removeFromTop (16.0f);
        g.setColour (Colours::panel);
        g.fillRect (markersArea);

        auto colour = getClipColour (*clip).brighter (0.3f);
        auto& wtm = clip->getWarpTimeManager();
        bool warping = clip->getWarpTime();

        if (thumbnail->getTotalLength() <= 0.0)
        {
            g.setColour (Colours::textDim);
            g.drawText ("Loading waveform...", getLocalBounds(), juce::Justification::centred);
            return;
        }

        // Clip region (what actually plays) shaded behind the waveform
        auto offset = clip->getPosition().getOffset().inSeconds();
        auto len = clip->getPosition().getLength().inSeconds();
        g.setColour (Colours::accent.withAlpha (0.07f));
        g.fillRect (juce::Rectangle<float> (timeToX (offset), r.getY(), timeToX (offset + len) - timeToX (offset), r.getHeight()));

        g.setColour (colour);

        if (warping)
        {
            // Draw each segment between markers stretched to its warped position
            auto markers = getSortedMarkers();

            for (size_t i = 0; i + 1 < markers.size(); ++i)
            {
                auto x1 = timeToX (markers[i].warpTime.inSeconds());
                auto x2 = timeToX (markers[i + 1].warpTime.inSeconds());

                if (x2 - x1 < 1.0f)
                    continue;

                thumbnail->drawChannels (g, juce::Rectangle<float> (x1, r.getY(), x2 - x1, r.getHeight()).toNearestInt(),
                                         { markers[i].sourceTime, markers[i + 1].sourceTime }, 1.0f);
            }
        }
        else
        {
            thumbnail->drawChannels (g, r.toNearestInt(), { 0s, te::TimePosition::fromSeconds (thumbnail->getTotalLength()) }, 1.0f);
        }

        // Transients (helpful for placing markers)
        if (auto transients = engine::transientsOf (*clip))
        {
            g.setColour (Colours::textDim.withAlpha (0.35f));

            for (auto t : *transients)
            {
                auto x = timeToX (warping ? wtm.sourceTimeToWarpTime (t).inSeconds() : t.inSeconds());
                g.drawVerticalLine (juce::roundToInt (x), markersArea.getBottom(), markersArea.getBottom() + 6.0f);
            }
        }

        // Warp markers
        if (warping)
        {
            auto markers = wtm.getMarkers();

            for (int i = 0; i < markers.size(); ++i)
            {
                auto x = timeToX (markers[i]->warpTime.inSeconds());
                bool active = i == dragIndex;
                g.setColour (active ? Colours::text : Colours::mute);
                g.drawVerticalLine (juce::roundToInt (x), markersArea.getY(), (float) getHeight());

                juce::Path handle;
                handle.addTriangle (x - 5.0f, markersArea.getY(), x + 5.0f, markersArea.getY(), x, markersArea.getBottom());
                g.fillPath (handle);
            }
        }

        // Playhead
        if (auto pos = getPlayheadSourceTime())
        {
            g.setColour (Colours::playhead);
            g.drawVerticalLine (juce::roundToInt (timeToX (*pos)), 0.0f, (float) getHeight());
        }

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (11.0f));
        g.drawText (warping ? "Double-click to add a warp marker, drag handles to stretch, right-click a marker to delete it"
                            : "Turn on Warp Markers to stretch the audio in time",
                    getLocalBounds().removeFromBottom (18).reduced (6, 0), juce::Justification::centredLeft);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! clip->getWarpTime())
            return;

        auto& wtm = clip->getWarpTimeManager();
        dragIndex = findMarkerNear ((float) e.x);

        if (dragIndex >= 0 && e.mods.isPopupMenu())
        {
            clip->edit.getUndoManager().beginNewTransaction ("Delete warp marker");
            wtm.removeMarker (dragIndex);
            dragIndex = -1;
            repaint();
            return;
        }

        if (dragIndex >= 0)
            clip->edit.getUndoManager().beginNewTransaction ("Move warp marker");
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragIndex < 0)
            return;

        auto t = te::TimePosition::fromSeconds (juce::jmax (0.0, xToTime ((float) e.x)));
        dragIndex = findMarkerIndexAfterMove (clip->getWarpTimeManager().moveMarker (dragIndex, t));
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        dragIndex = -1;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! clip->getWarpTime() || findMarkerNear ((float) e.x) >= 0)
            return;

        auto& wtm = clip->getWarpTimeManager();
        auto warpT = te::TimePosition::fromSeconds (xToTime ((float) e.x));
        clip->edit.getUndoManager().beginNewTransaction ("Add warp marker");
        wtm.insertMarker (te::WarpMarker (wtm.warpTimeToSourceTime (warpT), warpT));
        repaint();
    }

private:
    te::AudioClipBase::Ptr clip;
    std::unique_ptr<engine::Waveform> thumbnail;
    int dragIndex = -1;

    double getDisplayLength() const
    {
        auto len = thumbnail->getTotalLength();

        if (clip->getWarpTime())
            len = juce::jmax (len, clip->getWarpTimeManager().getWarpEndMarkerTime().inSeconds());

        return juce::jmax (0.001, len);
    }

    float timeToX (double t) const   { return (float) (t / getDisplayLength()) * (float) getWidth(); }
    double xToTime (float x) const   { return (double) x / juce::jmax (1, getWidth()) * getDisplayLength(); }

    std::vector<te::WarpMarker> getSortedMarkers() const
    {
        std::vector<te::WarpMarker> result;

        for (auto m : clip->getWarpTimeManager().getMarkers())
            result.push_back (*m);

        std::sort (result.begin(), result.end(), [] (auto& a, auto& b) { return a.warpTime < b.warpTime; });
        return result;
    }

    int findMarkerNear (float x) const
    {
        auto markers = clip->getWarpTimeManager().getMarkers();

        for (int i = 0; i < markers.size(); ++i)
            if (std::abs (timeToX (markers[i]->warpTime.inSeconds()) - x) < 6.0f)
                return i;

        return -1;
    }

    int findMarkerIndexAfterMove (te::TimePosition newTime) const
    {
        auto markers = clip->getWarpTimeManager().getMarkers();

        for (int i = 0; i < markers.size(); ++i)
            if (markers[i]->warpTime == newTime)
                return i;

        return dragIndex;
    }

    std::optional<double> getPlayheadSourceTime() const
    {
        auto pos = Playback (clip->edit).getPosition();

        if (clip->getClipSlot() != nullptr || ! clip->getEditTimeRange().contains (pos))
            return std::nullopt;

        return (pos - clip->getPosition().getStart()).inSeconds() + clip->getPosition().getOffset().inSeconds();
    }

    void timerCallback() override
    {
        if (Playback (clip->edit).isPlaying() || thumbnail->isGeneratingProxy() || ! thumbnail->isFullyLoaded())
            repaint();
    }
};

//==============================================================================
/** Audio clip view: gain, transpose, warp settings, and the waveform: a selection editor
    normally, the warp marker editor with Warp Markers on (and for Session clips). */
class AudioClipPanel : public juce::Component, private juce::Timer
{
public:
    AudioClipPanel (te::AudioClipBase& c, EditViewState& evs) : clip (&c), editor (c), selectionEditor (evs, c)
    {
        auto setup = [this] (juce::Slider& s, juce::Label& l, const juce::String& name, double min, double max, double step, double value)
        {
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
            s.setRange (min, max, step);
            s.setValue (value, juce::dontSendNotification);
            l.setText (name, juce::dontSendNotification);
            l.setJustificationType (juce::Justification::centred);
            l.setColour (juce::Label::textColourId, Colours::textDim);
            l.setFont (juce::FontOptions (11.0f));
            addAndMakeVisible (s);
            addAndMakeVisible (l);
        };

        // As the song has it
        const auto* node = engine::nodeOf (*clip);
        static const engine::Node none ("AUDIOCLIP");
        const engine::song::AudioClip song { node != nullptr ? *node : none };
        const auto beats = node != nullptr ? engine::song::beatsOf (*node, *engine::tempoOf (clip->edit)) : engine::song::ClipBeats {};

        setup (gain, gainLabel, "Gain (dB)", -48.0, 24.0, 0.1, song.gainDb());
        gain.onValueChange = [this] { engine::edits::setClipGain (*clip, (float) gain.getValue()); };

        setup (pitch, pitchLabel, "Transpose", -24.0, 24.0, 1.0, song.pitchChange());
        pitch.onValueChange = [this] { engine::edits::setPitchChange (*clip, (float) pitch.getValue()); };

        auto toggle = [this] (juce::ToggleButton& b, const juce::String& text, bool state, std::function<void()> fn)
        {
            b.setButtonText (text);
            b.setToggleState (state, juce::dontSendNotification);
            b.onClick = std::move (fn);
            addAndMakeVisible (b);
        };

        toggle (warp, "Follow tempo", song.autoTempo(), [this] { engine::edits::setAutoTempo (*clip, warp.getToggleState()); editor.repaint(); });
        toggle (warpMarkers, "Warp markers", clip->getWarpTime(), [this]
        {
            clip->setWarpTime (warpMarkers.getToggleState());
            showEditor();
        });
        toggle (reverse, "Reverse", song.reversed(), [this] { engine::edits::setReversed (*clip, reverse.getToggleState()); });
        toggle (loop, "Loop", beats.loopLength > 0.0, [this]
        {
            if (loop.getToggleState())
            {
                // The loop's the part it plays now
                if (auto* n = engine::nodeOf (*clip))
                {
                    const auto b = engine::song::beatsOf (*n, *engine::tempoOf (clip->edit));
                    engine::edits::setLoopRangeBeats (*clip, { te::BeatPosition::fromBeats (b.offset), te::BeatDuration::fromBeats (b.end - b.start) });
                }
            }
            else
                engine::edits::disableLooping (*clip);
        });

        // The selection (or the whole clip, from the warp editor)
        normalize.onClick = [this]
        {
            if (selectionEditor.isVisible() && selectionEditor.hasSelection())
                selectionEditor.normalizeSelection();
            else
                Normalise::showForClips ({ clip.get() });
        };
        addAndMakeVisible (normalize);

        addChildComponent (editor);
        addChildComponent (selectionEditor);
        showEditor();
        startTimerHz (10);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panelDark);
        auto left = getLocalBounds().removeFromLeft (controlsW);
        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        const auto* node = engine::nodeOf (*clip);
        const auto name = node != nullptr ? node->get ("name") : std::string_view();
        g.drawText (juce::String::fromUTF8 (name.data(), (int) name.size()), left.removeFromTop (24).reduced (10, 0), juce::Justification::centredLeft, true);

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.5f));
        const auto file = clip->getOriginalFile();
        g.drawText (file.getFileName() + "  " + juce::String (engine::FileInfo::of (clip->edit.engine, file)->sampleRate / 1000.0, 1) + " kHz",
                    left.removeFromTop (14).reduced (10, 0), juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto left = r.removeFromLeft (controlsW).withTrimmedTop (42).reduced (8, 4);
        editor.setBounds (r.reduced (4));
        selectionEditor.setBounds (r.reduced (4));

        auto knobs = left.removeFromTop (juce::jmin (80, left.getHeight() / 2));
        auto col = knobs.removeFromLeft (knobs.getWidth() / 2);
        gainLabel.setBounds (col.removeFromTop (14));
        gain.setBounds (col);
        pitchLabel.setBounds (knobs.removeFromTop (14));
        pitch.setBounds (knobs);

        left.removeFromTop (4);
        auto rowH = juce::jlimit (16, 22, (left.getHeight() - 4) / 5);   // four toggles, a gap, Normalize
        for (auto* b : { &warp, &warpMarkers, &reverse, &loop })
            b->setBounds (left.removeFromTop (rowH));

        left.removeFromTop (4);
        normalize.setBounds (left.removeFromTop (rowH).withWidth (96));
    }

private:
    static constexpr int controlsW = 200;
    te::AudioClipBase::Ptr clip;
    SampleEditor editor;
    AudioSelectionEditor selectionEditor;
    juce::Slider gain, pitch;
    juce::Label gainLabel, pitchLabel;
    juce::ToggleButton warp, warpMarkers, reverse, loop;
    juce::TextButton normalize { "Normalize..." };

    void showEditor()
    {
        auto warpEditor = clip->getWarpTime() || clip->getClipSlot() != nullptr;
        editor.setVisible (warpEditor);
        selectionEditor.setVisible (! warpEditor);
        (warpEditor ? (juce::Component&) editor : selectionEditor).repaint();
    }

    void timerCallback() override
    {
        if (! gain.isMouseButtonDown() && std::abs (gain.getValue() - clip->getGainDB()) > 0.01)
            gain.setValue (clip->getGainDB(), juce::dontSendNotification);
    }
};

//==============================================================================
/** Bottom panel: shows either the clip editor or the device chain. */
class DetailView : public juce::Component, private juce::ChangeListener
{
public:
    DetailView (EditViewState& evs) : viewState (evs), devices (evs)
    {
        addAndMakeVisible (devices);

        for (auto* b : { &clipTab, &devicesTab, &commentsTab, &liveTab })
        {
            b->setClickingTogglesState (false);
            addAndMakeVisible (*b);
        }

        lookAndFeelChanged();

        clipTab.onClick = [this] { viewState.detailMode = EditViewState::DetailMode::clip; viewState.sendChangeMessage(); };
        devicesTab.onClick = [this] { viewState.detailMode = EditViewState::DetailMode::devices; viewState.sendChangeMessage(); };
        commentsTab.onClick = [this] { viewState.detailMode = EditViewState::DetailMode::comments; viewState.sendChangeMessage(); };
        liveTab.onClick = [this] { viewState.detailMode = EditViewState::DetailMode::live; viewState.sendChangeMessage(); };

        gridBox.addItemList ({ "1/32", "1/16", "1/8", "1/4", "1/2", "1 Bar" }, 1);
        gridBox.setSelectedId (2, juce::dontSendNotification);
        gridBox.onChange = [this] { updateGrid(); };
        addChildComponent (gridBox);

        quantiseButton.onClick = [this] { if (pianoRoll) pianoRoll->quantise(); };
        addChildComponent (quantiseButton);

        otherTracksButton.setClickingTogglesState (false);
        otherTracksButton.setTooltip ("Show other tracks' notes behind the clip you're editing, and choose which tracks");
        otherTracksButton.onClick = [this] { showOtherTracksMenu(); };
        addChildComponent (otherTracksButton);

        viewState.addChangeListener (this);
        viewState.selectionManager.addChangeListener (this);
        refresh();
    }

    ~DetailView() override
    {
        viewState.selectionManager.removeChangeListener (this);
        viewState.removeChangeListener (this);
    }

    void lookAndFeelChanged() override
    {
        for (auto* b : { &clipTab, &devicesTab, &commentsTab, &liveTab, &otherTracksButton })
        {
            b->setColour (juce::TextButton::buttonOnColourId, Theme::lift (Colours::panelLight, 0.2f));
            b->setColour (juce::TextButton::textColourOnId, Colours::text);
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panelDark);
        g.setColour (Colours::panel);
        g.fillRect (getLocalBounds().removeFromTop (tabH));
        g.setColour (Colours::outline);
        g.drawHorizontalLine (0, 0.0f, (float) getWidth());

        if (viewState.detailMode == EditViewState::DetailMode::clip && pianoRoll == nullptr && audioPanel == nullptr)
        {
            g.setColour (Colours::textDim);
            g.drawText ("Select a clip to edit it. Double-click an empty lane or session slot to create a MIDI clip.",
                        getLocalBounds().withTrimmedTop (tabH), juce::Justification::centred);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto tabs = r.removeFromTop (tabH).reduced (4, 3);
        clipTab.setBounds (tabs.removeFromLeft (70));
        tabs.removeFromLeft (2);
        devicesTab.setBounds (tabs.removeFromLeft (70));
        tabs.removeFromLeft (2);
        commentsTab.setBounds (tabs.removeFromLeft (84));
        tabs.removeFromLeft (2);
        liveTab.setBounds (tabs.removeFromLeft (60));

        quantiseButton.setBounds (tabs.removeFromRight (80));
        tabs.removeFromRight (4);
        gridBox.setBounds (tabs.removeFromRight (80));
        tabs.removeFromRight (4);
        otherTracksButton.setBounds (tabs.removeFromRight (96));

        devices.setBounds (r);
        if (commentsPanel) commentsPanel->setBounds (r);
        if (livePanel) livePanel->setBounds (r);
        if (pianoRoll)  pianoRoll->setBounds (r);
        if (audioPanel) audioPanel->setBounds (r);
        if (drumEditor) drumEditor->setBounds (r);
    }

    void setCommentsPanel (std::unique_ptr<juce::Component> panel)
    {
        commentsPanel = std::move (panel);
        addChildComponent (*commentsPanel);
        refresh();
        resized();
    }

    void setLivePanel (std::unique_ptr<juce::Component> panel)
    {
        livePanel = std::move (panel);
        addChildComponent (*livePanel);
        refresh();
        resized();
    }

    void focusPianoRoll()
    {
        if (pianoRoll && pianoRoll->isShowing())
            pianoRoll->grabKeyboardFocus();
    }

private:
    static constexpr int tabH = 26;
    EditViewState& viewState;
    DeviceChainView devices;
    std::unique_ptr<PianoRoll> pianoRoll;
    std::unique_ptr<AudioClipPanel> audioPanel;
    std::unique_ptr<DrumSectionEditor> drumEditor;
    juce::TextButton clipTab { "Clip" }, devicesTab { "Devices" }, commentsTab { "Comments" }, liveTab { "Live" }, quantiseButton { "Quantise" },
                     otherTracksButton { "Other Tracks" };
    std::unique_ptr<juce::Component> commentsPanel, livePanel;
    juce::ComboBox gridBox;
    te::SafeSelectable<te::Clip> shownClip;
    std::optional<PianoRoll::View> carriedView;   // where the next piano roll opens, when switching from a ghost note

    /** The MIDI clips selected along with the one being edited, which open in the piano roll with it. */
    juce::Array<te::MidiClip*> getOtherSelectedMidiClips (te::Clip& target) const
    {
        juce::Array<te::MidiClip*> result;

        for (auto c : viewState.selectionManager.getItemsOfType<te::Clip>())
            if (auto mc = dynamic_cast<te::MidiClip*> (c))
                if (mc != &target && ! DrumTrack::isSection (*mc))
                    result.add (mc);

        return result;
    }

    void openClipFromPianoRoll (te::MidiClip& c, bool add)
    {
        // Asked from inside the piano roll's mouse handling, which this may delete
        juce::MessageManager::callAsync ([sp = SafePointer<DetailView> (this), clipRef = te::MidiClip::Ptr (&c), add]
        {
            if (sp == nullptr) return;
            auto& sm = sp->viewState.selectionManager;

            if (add)
            {
                sm.select (clipRef.get(), true);
            }
            else
            {
                if (sp->pianoRoll)
                    sp->carriedView = sp->pianoRoll->getView();
                sm.selectOnly (clipRef.get());
            }

            sp->viewState.focusTrack (clipRef->getTrack());
        });
    }

    void showOtherTracksMenu()
    {
        juce::PopupMenu m;
        m.addItem ("Show Other Tracks' Notes", true, viewState.showOtherTrackNotes, [this]
        {
            viewState.showOtherTrackNotes = ! viewState.showOtherTrackNotes;
            refresh();
        });

        auto tracks = PianoRollLayers::getTracksWithMidi (viewState.edit);
        auto* editing = pianoRoll != nullptr ? pianoRoll->getClip().getTrack() : nullptr;

        if (! tracks.isEmpty())
        {
            m.addSeparator();
            m.addSectionHeader ("Tracks");
        }

        for (auto t : tracks)
        {
            auto id = t->itemID;
            auto shown = viewState.hiddenNoteTracks.count (id) == 0;
            m.addItem (t->getName() + (t == editing ? " (editing)" : ""), viewState.showOtherTrackNotes, shown, [this, id, shown]
            {
                if (shown) viewState.hiddenNoteTracks.insert (id);
                else       viewState.hiddenNoteTracks.erase (id);
                refresh();
            });
        }

        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (otherTracksButton));
    }

    void updateGrid()
    {
        static const double grids[] = { 0.125, 0.25, 0.5, 1.0, 2.0, 4.0 };
        if (pianoRoll)
            pianoRoll->gridOverride = grids[juce::jlimit (0, 5, gridBox.getSelectedId() - 1)];
        if (pianoRoll)
            pianoRoll->repaint();
    }

    void refresh()
    {
        auto isClipMode = viewState.detailMode == EditViewState::DetailMode::clip;
        auto isComments = viewState.detailMode == EditViewState::DetailMode::comments;
        clipTab.setToggleState (isClipMode, juce::dontSendNotification);
        devicesTab.setToggleState (viewState.detailMode == EditViewState::DetailMode::devices, juce::dontSendNotification);
        commentsTab.setToggleState (isComments, juce::dontSendNotification);

        if (commentsPanel)
            commentsPanel->setVisible (isComments);

        auto isLive = viewState.detailMode == EditViewState::DetailMode::live;
        liveTab.setToggleState (isLive, juce::dontSendNotification);

        if (livePanel)
            livePanel->setVisible (isLive);

        auto clip = viewState.getSelectedClip();

        if (clip == nullptr && shownClip.get() != nullptr)
            clip = shownClip.get();   // keep showing the last clip when a track gets selected

        // A drum section converted to MIDI (or the reverse) needs the other editor
        const bool wantsDrumEditor = clip != nullptr && DrumTrack::isSection (*clip);
        const bool editorKindChanged = clip != nullptr && dynamic_cast<te::MidiClip*> (clip) != nullptr
                                       && wantsDrumEditor != (drumEditor != nullptr);

        if (clip != shownClip.get() || editorKindChanged || (clip != nullptr && pianoRoll == nullptr && audioPanel == nullptr && drumEditor == nullptr))
        {
            pianoRoll.reset();
            audioPanel.reset();
            drumEditor.reset();
            shownClip = clip;

            if (auto sectionClip = dynamic_cast<te::MidiClip*> (clip); sectionClip != nullptr && wantsDrumEditor)
            {
                drumEditor = std::make_unique<DrumSectionEditor> (*sectionClip);
                drumEditor->onConverted = [this] { juce::MessageManager::callAsync ([sp = SafePointer<DetailView> (this)] { if (sp) sp->refresh(); }); };
                addChildComponent (*drumEditor);
            }
            else if (auto mc = dynamic_cast<te::MidiClip*> (clip))
            {
                pianoRoll = std::make_unique<PianoRoll> (viewState, *mc);
                addChildComponent (*pianoRoll);
                updateGrid();
            }
            else if (auto ac = dynamic_cast<te::AudioClipBase*> (clip))
            {
                audioPanel = std::make_unique<AudioClipPanel> (*ac, viewState);
                addChildComponent (*audioPanel);
            }

            resized();

            if (pianoRoll)
            {
                pianoRoll->onOpenClip = [this] (te::MidiClip& c, bool add) { openClipFromPianoRoll (c, add); };
                auto view = std::exchange (carriedView, std::nullopt);

                juce::MessageManager::callAsync ([sp = SafePointer<DetailView> (this), view]
                {
                    if (sp && sp->pianoRoll)
                    {
                        if (view) sp->pianoRoll->setView (*view);
                        else      sp->pianoRoll->zoomToClip();
                    }
                });
            }
        }

        carriedView.reset();

        if (pianoRoll)
        {
            pianoRoll->setOtherEditedClips (getOtherSelectedMidiClips (pianoRoll->getClip()));
            pianoRoll->repaint();
        }

        devices.setVisible (viewState.detailMode == EditViewState::DetailMode::devices);
        if (pianoRoll)  pianoRoll->setVisible (isClipMode);
        if (audioPanel) audioPanel->setVisible (isClipMode);
        if (drumEditor) drumEditor->setVisible (isClipMode);
        gridBox.setVisible (isClipMode && pianoRoll != nullptr);
        quantiseButton.setVisible (isClipMode && pianoRoll != nullptr);
        otherTracksButton.setVisible (isClipMode && pianoRoll != nullptr);
        otherTracksButton.setToggleState (viewState.showOtherTrackNotes, juce::dontSendNotification);
        repaint();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }
};

} // namespace elsewhere
