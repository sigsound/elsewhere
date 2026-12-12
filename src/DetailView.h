// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "engine/adapters/Launching.h"

#include "ArrangementView.h"
#include "AudioEditor.h"
#include "Presets.h"
#include "PluginWindows.h"
#include "engine/adapters/SongDevice.h"
#include "engine/adapters/SongMixer.h"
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
class DevicePanel : public juce::Component, private engine::OpenSong::Listener
{
public:
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<A11y::Handler> (*this, juce::AccessibilityRole::group,
            A11y::Handler::Info { [this] { return device.name(); },
                                  [this] { return ! device.isOn() ? juce::String ("off") : juce::String(); }, {}, {} });
    }

    /** The panel for one of the song's devices, by its id. */
    DevicePanel (engine::OpenSong& s, uint64_t id) : device (s, id), plugin (device.tracktion())
    {
        jassert (plugin != nullptr);
        auto& p = *plugin;
        name = device.name();
        power.setClickingTogglesState (true);
        power.setToggleState (device.isOn(), juce::dontSendNotification);
        power.setColour (juce::TextButton::buttonOnColourId, Colours::accent);
        power.onClick = [this] { device.setOn (power.getToggleState()); repaint(); };
        power.setTitle ("Device On");
        addAndMakeVisible (power);

        // Screen readers see a group named after the device (its name is painted), holding its controls
        setFocusContainerType (juce::Component::FocusContainerType::focusContainer);

        editButton.onClick = [this] { PluginWindows::show (device.getSong(), device.getId()); };
        editButton.setTitle ("Open Plug-in Window");
        editButton.setTooltip ("Open plugin window");
        addAndMakeVisible (editButton);

        menuButton.onClick = [this] { showMenu(); };
        menuButton.setTitle ("Device Menu");
        addAndMakeVisible (menuButton);

        // Match level: the device's output follows the loudness of its input, so turning it on and
        // off compares its sound, not its volume. Instruments make their own sound, so they don't get it.
        if (! device.isInstrument())
        {
            matchButton.setToggleState (device.matchesLevel(), juce::dontSendNotification);
            matchButton.onClick = [this] { device.setMatchesLevel (! device.matchesLevel()); };
            matchButton.setTooltip ("Match level: keep this device's output as loud as its input, "
                                    "so turning it on and off compares the sound, not the volume");
            addAndMakeVisible (matchButton);
        }

        device.getSong().addListener (this);

        // A key input: which track this device listens to
        if (SongMixer::canKey (device))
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

        for (auto& control : device.controls())
        {
            if (++count > (isExternal ? 8 : 16))
                break;

            auto* k = knobs.add (new ParameterSlider (control, juce::Slider::RotaryHorizontalVerticalDrag));
            addAndMakeVisible (k);

            auto* l = labels.add (new juce::Label ({}, control.name()));
            l->setFont (juce::FontOptions (10.0f));
            l->setJustificationType (juce::Justification::centred);
            l->setColour (juce::Label::textColourId, Colours::textDim);
            l->setMinimumHorizontalScale (0.6f);
            addAndMakeVisible (l);
        }
    }

    ~DevicePanel() override     { device.getSong().removeListener (this); }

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
        const bool on = device.isOn();
        g.setColour (on ? Colours::panelLight : Colours::panelDark);
        g.fillRoundedRectangle (title, 3.0f);

        g.setColour (on ? Colours::text : Colours::textDim);
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (name, title.toNearestInt().withTrimmedLeft (26).withTrimmedRight (52 + (keyButton.isVisible() ? keyButton.getWidth() + 4 : 0)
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
    uint64_t getDeviceId() const noexcept       { return device.getId(); }
    const SongDevice& getDevice() const noexcept    { return device; }

private:
    static constexpr int knobW = 58, titleH = 22;
    bool onTitle = false, dragging = false;
    SongDevice device;
    te::Plugin::Ptr plugin;     // the device playing, for its panel, presets and key (Tracktion's until 15h)
    juce::String name;
    SmallToggle keyButton { "key", Colours::text };
    SmallToggle matchButton { "match", Colours::text, "Match Level" };
    juce::TextButton power, editButton { juce::String::fromUTF8 ("\xe2\xa7\x89") }, menuButton { juce::String::fromUTF8 ("\xe2\x8b\xaf") };
    juce::OwnedArray<ParameterSlider> knobs;
    juce::OwnedArray<juce::Label> labels;
    std::unique_ptr<juce::Component> deviceView;
    int deviceWidth = 0;

    void updateKey()
    {
        auto& song = device.getSong();
        const auto key = SongMixer::keyOf (device);
        auto* source = key != 0 ? song.track (key) : nullptr;
        const auto missing = SongMixer::keyIsMissing (device);
        keyButton.setButtonText (source != nullptr ? juce::String::fromUTF8 ("key \xc2\xb7 ") + SongMixer::nameOf (*source)
                                 : missing ? juce::String ("key missing") : juce::String ("key"));
        keyButton.setToggleState (source != nullptr || missing, juce::dontSendNotification);
        keyButton.setTooltip (source != nullptr ? name + " listens to " + SongMixer::nameOf (*source)
                                                : "Sidechain: let another track's sound drive this device");
        resized();
        repaint();
    }

    void showKeyMenu()
    {
        juce::PopupMenu m;
        auto& song = device.getSong();
        const auto current = SongMixer::keyOf (device);
        auto* own = device.node() != nullptr ? engine::song::trackOfDevice (*device.node()) : nullptr;

        m.addItem ("None", true, current == 0, [d = device] { SongMixer::setKey (d, 0); });
        m.addSectionHeader ("Listen to");

        for (auto& t : engine::song::tracksOf (song.root()))
        {
            if (! t.node.hasType ("TRACK") || &t.node == own)
                continue;

            // A track that already hears this one would make a loop
            const auto id = t.id();
            juce::PopupMenu::Item item (SongMixer::nameOf (t.node));
            item.setEnabled (SongMixer::canKeyFrom (device, id));
            item.setTicked (id == current);
            item.setAction ([d = device, id] { SongMixer::setKey (d, id); });
            m.addItem (std::move (item));
        }

        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&keyButton));
    }

    // The device's key, level matching and on/off, changed from anywhere (an undo, a collaborator)
    void songChanged (const engine::Op& op) override
    {
        if (op.kind != engine::Op::Kind::set && op.kind != engine::Op::Kind::remove)
            return;

        auto* n = device.node();

        if (n == nullptr || op.path != n->path())
            return;

        if (op.name == "sidechainSourceID")
            updateKey();
        else if (op.name == "gainMatch")
            matchButton.setToggleState (device.matchesLevel(), juce::dontSendNotification);
        else if (op.name == "enabled")
        {
            power.setToggleState (device.isOn(), juce::dontSendNotification);
            repaint();
        }
    }

    void songReset() override {}

    void showMenu()
    {
        juce::PopupMenu m;
        auto p = plugin;

        m.addItem ("Open Editor", [d = device] { PluginWindows::show (d.getSong(), d.getId()); });

        if (! device.isInstrument())
            m.addItem ("Match Level", true, device.matchesLevel(), [d = device] { d.setMatchesLevel (! d.matchesLevel()); });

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

        if (const auto index = device.index(); index >= 0)
        {
            m.addItem ("Move Left", index > 0, false, [d = device, index, this]
            {
                d.moveTo (index - 1);
                if (onChanged) onChanged();
            });
            m.addItem ("Move Right", true, false, [d = device, index, this]
            {
                d.moveTo (index + 1);
                if (onChanged) onChanged();
            });
        }

        m.addSeparator();
        m.addItem ("Delete", [d = device]
        {
            if (auto* tp = d.tracktion())
            {
                d.getSong().newStep ("Delete Device");
                engine::edits::deleteDevice (*tp);
            }
        });
        m.showMenuAsync ({});
    }
};

//==============================================================================
/** The device chain for the focused track, as the song has it. */
class DeviceChainView : public juce::Component,
                        private juce::ChangeListener,
                        private engine::OpenSong::Listener,
                        private juce::AsyncUpdater
{
public:
    DeviceChainView (EditViewState& evs) : viewState (evs), song (evs.song())
    {
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (false, true);
        viewport.setScrollBarThickness (8);

        addButton.onClick = [this]
        {
            // (devices are made by Tracktion until 15h)
            if (auto* t = song.tracktionTrack (watchedTrack))
                PluginMenu::showForTrack (*t, -1, &addButton, [&s = song] (te::Plugin& p)
                {
                    // Elsewhere devices show inline in the chain; plug-ins open their window
                    if (deviceOf<ElsewhereDevice> (&p) == nullptr)
                        PluginWindows::show (s, p.itemID.getRawID());
                });
        };
        content.addAndMakeVisible (addButton);

        viewState.addChangeListener (this);
        song.addListener (this);
        rebuild();
    }

    ~DeviceChainView() override
    {
        song.removeListener (this);
        viewState.removeChangeListener (this);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panelDark);

        if (watchedTrack == 0)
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

    /** For tests: the devices it shows, in order, by id. */
    std::vector<uint64_t> getShownDevices() const
    {
        std::vector<uint64_t> ids;

        for (auto* p : panels)
            ids.push_back (p->getDeviceId());

        return ids;
    }

    /** Moves a device in the chain into the gap `slot` (0 is before the first), as dropping it there does. */
    void moveInto (uint64_t deviceId, int slot)
    {
        for (auto* p : panels)
            if (p->getDeviceId() == deviceId)
            {
                dropSlot = slot;
                drop (*p);
                return;
            }
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    juce::Viewport viewport;
    juce::Component content;
    juce::OwnedArray<DevicePanel> panels;
    juce::OwnedArray<LfoPanel> lfoPanels;
    juce::TextButton addButton { "+" };
    uint64_t watchedTrack = 0;
    std::vector<size_t> watchedList, watchedTrackPath;     // where its devices live (the master's are the song's master devices)

    const engine::Node* trackNode() const       { return watchedTrack != 0 ? song.track (watchedTrack) : nullptr; }

    void rebuild()
    {
        panels.clear();
        lfoPanels.clear();
        watchedTrack = viewState.focusedTrackId();
        watchedList.clear();
        watchedTrackPath.clear();

        if (auto* t = trackNode())
        {
            watchedTrackPath = t->path();
            watchedList = t->hasType ("MASTERTRACK") && song.root().firstChild ("MASTERPLUGINS") != nullptr
                            ? song.root().firstChild ("MASTERPLUGINS")->path() : t->path();

            for (auto* d : SongDevice::chainOf (song.root(), *t))
            {
                const auto id = (uint64_t) engine::Values::getInt (*d, "id", 0);

                if (SongDevice (song, id).tracktion() == nullptr)
                    continue;

                auto* panel = panels.add (new DevicePanel (song, id));
                panel->onChanged = [this] { triggerAsyncUpdate(); };
                panel->onDrag = [this] (DevicePanel& dragged, const juce::MouseEvent& e) { dragOver (dragged, e); };
                panel->onDrop = [this] (DevicePanel& dragged) { drop (dragged); };
                content.addAndMakeVisible (panel);
            }

            // Modulators come after the devices they move (Tracktion's until 15f-9c-5b-3)
            if (auto* tt = song.tracktionTrack (watchedTrack))
                if (auto ml = tt->getModifierList())
                    for (auto lfo : te::getModifiersOfType<te::LFOModifier> (*ml))
                        content.addAndMakeVisible (lfoPanels.add (new LfoPanel (song, lfo->itemID.getRawID())));
        }

        addButton.setVisible (watchedTrack != 0);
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

        // Where that gap is among the list's devices, which also hold its fader and meter
        int index = slot < panels.size() ? panels[slot]->getDevice().index()
                                         : panels.getLast()->getDevice().index() + 1;
        if (dragged.getDevice().index() < index)
            --index;    // taking it out first moves everything after it down one

        dragged.getDevice().moveTo (index);
        triggerAsyncUpdate();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (viewState.focusedTrackId() != watchedTrack)
            triggerAsyncUpdate();
    }

    static bool startsWith (const std::vector<size_t>& path, const std::vector<size_t>& prefix)
    {
        return ! prefix.empty() && path.size() >= prefix.size() && std::equal (prefix.begin(), prefix.end(), path.begin());
    }

    // Devices or modulators coming, going or moving on the watched track (an undo, a collaborator)
    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;

        if (op.kind == Kind::set || op.kind == Kind::remove)
        {
            if (op.name == "id")
                triggerAsyncUpdate();

            return;
        }

        if (watchedTrack == 0)
            return;

        // (a change to the list itself, or to the track's modulators; not one deep inside a device)
        if (op.path == watchedList || op.path == watchedTrackPath
             || (startsWith (op.path, watchedTrackPath) && op.path.size() <= watchedTrackPath.size() + 1))
            triggerAsyncUpdate();
    }

    void songReset() override   { triggerAsyncUpdate(); }
};

//==============================================================================
/** Piano-roll editor for a MIDI clip, the target, and any others opened with it.

    Clips selected together in the arrangement open together: all their notes can be selected,
    moved, resized and deleted, each drawn in its own track's colour, and new notes go into the
    target (the clip selected first). With other tracks shown, the notes of every other MIDI clip
    on the timeline sit faintly behind; clicking one edits its clip instead, and Shift-clicking
    one opens its clip alongside. Everything is lined up in song time (see PianoRollLayers). */
class PianoRoll : public juce::Component, private engine::OpenSong::Listener, private juce::Timer
{
public:
    using Node = engine::Node;
    static constexpr int keyboardW = 56;

    /** The piano roll for a MIDI clip of the song, by its id. */
    PianoRoll (EditViewState& evs, uint64_t clip) : viewState (evs), song (evs.song()), clipId (clip)
    {
        song.addListener (this);
        int lowest = 128, highest = -1;

        for (auto* n : notesOf (clipId))
        {
            const engine::song::Note v { *n };
            lowest = juce::jmin (lowest, v.pitch());
            highest = juce::jmax (highest, v.pitch());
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
            std::set<const Node*> sel;
            for (auto* n : selectedNotes)
                if (ownerOf (n) == clipId)
                    sel.insert (n);
            return sel;
        };
        host.getColour = [this] { return colourOf (clipId); };
        host.wheel = [this] (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
        {
            // Scrolling over the lane moves through time; up and down belongs to the notes
            if (e.mods.isCommandDown() || e.mods.isAltDown() || e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
                mouseWheelMove (e.getEventRelativeTo (this), w);
        };
        host.keyboardW = keyboardW;

        lane = std::make_unique<MidiLanes::Lane> (song, clipId, std::move (host));
        lane->onOpenChanged = [this] { resized(); };
        addAndMakeVisible (*lane);
    }

    ~PianoRoll() override
    {
        if (viewState.localPointer.where == EditViewState::Pointer::Where::pianoRoll && viewState.localPointer.clip == itemId())
            viewState.localPointer = {};

        song.removeListener (this);
    }

    uint64_t getClipId() const      { return clipId; }
    MidiLanes::Lane& getLane()      { return *lane; }

    /** The notes selected, the song's (good until the song next changes: the piano roll lets go
        of any that leave it). */
    void setSelectedNotes (std::vector<const Node*> notes) { selectedNotes = std::move (notes); pruneSelection(); repaint(); }
    const std::vector<const Node*>& getSelectedNotes() const { return selectedNotes; }

    /** The clips edited alongside the target, by id. The target itself is ignored if it's in the list. */
    void setOtherEditedClips (const std::vector<uint64_t>& clips)
    {
        std::vector<uint64_t> next;
        for (auto c : clips)
            if (c != clipId && std::find (next.begin(), next.end(), c) == next.end())
                next.push_back (c);

        if (next == others)
            return;

        others = std::move (next);
        pruneSelection();
        repaint();
    }

    /** The target first, then the clips edited with it (those still in the song). */
    std::vector<uint64_t> getEditedClips() const
    {
        std::vector<uint64_t> result;

        for (auto id : withOthers())
            if (auto* c = song.clip (id); c != nullptr && PianoRollLayers::isMidi (*c))
                result.push_back (id);

        return result;
    }

    /** Asked to edit another clip, by id: its ghost note was clicked (with Shift, to add it to the clips open). */
    std::function<void (uint64_t clip, bool add)> onOpenClip;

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
        auto* target = song.clip (clipId);

        if (! viewState.showOtherTrackNotes || target == nullptr)
            return {};

        return PianoRollLayers::getGhosts (song, *target, withOthers(), viewState.hiddenNoteTracks,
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

        auto* target = song.clip (clipId);

        if (target != nullptr)
        {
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
                auto colour = colourOf (gh.clip);
                g.setColour (colour.withAlpha (0.2f));
                g.fillRect (nr);
                g.setColour (colour.withAlpha (0.4f));
                g.drawRect (nr, 1.0f);
            }

            // The clips opened with this one: their edges in their colour, then their notes
            const auto tempo = song.tempo();

            for (auto id : getEditedClips())
            {
                if (id == clipId)
                    continue;

                auto& o = *song.clip (id);
                auto shift = shiftOf (o);
                auto colour = colourOf (id);
                const auto b = engine::song::beatsOf (o, *tempo);
                auto s = b.start - b.contentStart + shift;
                auto e = b.end - b.contentStart + shift;
                g.setColour (colour.withAlpha (0.5f));
                g.drawVerticalLine (juce::roundToInt (beatToX (s)), 0.0f, (float) getHeight());
                g.drawVerticalLine (juce::roundToInt (beatToX (e)), 0.0f, (float) getHeight());
            }

            for (auto c : { false, true })
                for (auto id : getEditedClips())
                {
                    if ((id == clipId) != c)
                        continue;   // the target's notes go on top

                    auto colour = colourOf (id);
                    auto shift = shiftOf (*song.clip (id));

                    for (auto* n : notesOf (id))
                    {
                        const engine::song::Note v { *n };
                        auto nr = getBounds (v.startBeat() + shift, v.lengthBeats(), v.pitch());
                        if (nr.getRight() < (float) keyboardW || nr.getX() > (float) getWidth()) continue;
                        bool sel = isSelected (n);
                        auto velAlpha = 0.45f + 0.55f * (float) v.velocity() / 127.0f;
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

        auto* seq = sequenceOf (clipId);

        if (seq == nullptr)
            return;

        if (auto hit = getNoteAt (e.position))
        {
            song.newStep ("Edit notes");
            auto* n = hit->note;

            if (e.mods.isShiftDown())
            {
                if (isSelected (n)) selectedNotes.erase (std::find (selectedNotes.begin(), selectedNotes.end(), n));
                else selectedNotes.push_back (n);
            }
            else if (! isSelected (n))
            {
                selectedNotes = { n };
            }

            dragMode = getDragModeAt (*n, shiftOf (*song.clip (hit->clip)), e.position);
            captureDragStart();
            previewNote (engine::song::Note { *n }.pitch(), hit->clip);
        }
        else if (auto ghost = getGhostAt (e.position))
        {
            // Another track's note: edit its clip instead (or with this one, with Shift)
            if (onOpenClip)
                onOpenClip (ghost->clip, e.mods.isShiftDown());
        }
        else
        {
            // Draw a new note, one grid step long
            song.newStep ("Edit notes");
            auto beat = snap (xToBeat ((float) e.x), true);
            auto noteNum = yToNote ((float) e.y);
            auto len = lastNoteLength > 0.0 ? lastNoteLength : getGrid();

            song.change ({}, [&] (engine::song::Writer& w) { engine::song::addNote (w, *seq, { noteNum, beat, len, 100, 0 }); });

            // It's the last of the sequence's notes
            if (auto notes = notesOf (clipId); ! notes.empty())
            {
                selectedNotes = { notes.back() };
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
        int previewed = -1;
        uint64_t previewedOn = 0;

        song.change ({}, [&] (engine::song::Writer& w)
        {
            for (size_t i = 0; i < selectedNotes.size() && i < dragStarts.size(); ++i)
            {
                auto* n = selectedNotes[i];
                auto& start = dragStarts[i];
                const auto owner = ownerOf (n);

                if (owner == 0)
                    continue;

                const engine::song::Note now { *n };

                if (dragMode == DragMode::move)
                {
                    auto newStart = juce::jmax (0.0, snapDelta (start.start, deltaBeats, bypass));
                    auto newNote = juce::jlimit (0, 127, start.note + deltaNotes);
                    const auto pitchBefore = now.pitch();
                    engine::song::setNote (w, *n, newNote, newStart, start.length);

                    if (newNote != pitchBefore && i == 0)
                        previewed = newNote, previewedOn = owner;
                }
                else if (dragMode == DragMode::resizeStart)
                {
                    auto end = start.start + start.length;
                    auto newStart = juce::jlimit (0.0, end - 1.0 / 64.0, snapDelta (start.start, deltaBeats, bypass));
                    engine::song::setNote (w, *n, now.pitch(), newStart, end - newStart);
                    lastNoteLength = end - newStart;
                }
                else
                {
                    auto end = snapDelta (start.start + start.length, deltaBeats, bypass);
                    auto newLen = juce::jmax (1.0 / 64.0, end - start.start);
                    engine::song::setNote (w, *n, now.pitch(), start.start, newLen);
                    lastNoteLength = newLen;
                }
            }
        });

        if (previewed >= 0)
            previewNote (previewed, previewedOn);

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
                mode = getDragModeAt (*hit->note, shiftOf (*song.clip (hit->clip)), e.position);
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
            auto* n = hit->note;
            song.change ("Delete note", [&] (engine::song::Writer& w) { engine::song::removeNote (w, *n); });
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
        if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey)
        {
            const auto notes = std::exchange (selectedNotes, {});
            song.change ("Delete notes", [&] (engine::song::Writer& w)
            {
                for (auto* n : notes)
                    engine::song::removeNote (w, *n);
            });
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

        // Up and down a semitone, or an octave with Shift (compared by key code: a KeyPress
        // compared with a key code alone never matches with a modifier held)
        const auto code = k.getKeyCode();
        const auto mods = k.getModifiers();

        if ((code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) && ! mods.isCommandDown() && ! mods.isAltDown() && ! mods.isCtrlDown())
        {
            auto delta = (code == juce::KeyPress::upKey ? 1 : -1) * (mods.isShiftDown() ? 12 : 1);
            song.change ("Transpose", [&] (engine::song::Writer& w)
            {
                for (auto* n : selectedNotes)
                {
                    const engine::song::Note v { *n };
                    engine::song::setNote (w, *n, v.pitch() + delta, v.startBeat(), v.lengthBeats());
                }
            });
            repaint();
            return true;
        }

        return false;
    }

    /** Quantises selected notes (or all notes if none are selected) to the grid. The grid is the
        target's, so the notes of clips opened with it land on the same lines. */
    void quantise()
    {
        auto notes = selectedNotes.empty() ? getAllNotes() : selectedNotes;
        auto grid = getGrid();

        song.change ("Quantise", [&] (engine::song::Writer& w)
        {
            for (auto* n : notes)
            {
                const auto owner = ownerOf (n);
                if (owner == 0) continue;
                const engine::song::Note v { *n };
                auto shift = shiftOf (*song.clip (owner));
                auto s = juce::jmax (0.0, std::round ((v.startBeat() + shift) / grid) * grid - shift);
                engine::song::setNote (w, *n, v.pitch(), s, v.lengthBeats());
            }
        });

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
    juce::Rectangle<float> getNoteBounds (const Node& n) const
    {
        const auto owner = ownerOf (&n);
        return getNoteBounds (n, owner != 0 ? shiftOf (*song.clip (owner)) : 0.0);
    }

    /** A clip's notes as the song has them (its current take's), in its order. */
    std::vector<const Node*> notesOf (uint64_t clip) const
    {
        std::vector<const Node*> notes;

        if (auto* seq = sequenceOf (clip))
            for (size_t i = 0; i < seq->numChildren(); ++i)
                if (seq->child (i).hasType ("NOTE"))
                    notes.push_back (&seq->child (i));

        return notes;
    }

private:
    enum class DragMode { none, move, resize, resizeStart };

    /** Each end of a note is a handle, a third of its width and 3 to 8 pixels wide. A note narrower
        than 9 pixels only has the right-hand one, so it can still be moved. */
    DragMode getDragModeAt (const Node& n, double shift, juce::Point<float> p) const
    {
        auto nr = getNoteBounds (n, shift);
        auto handle = juce::jlimit (3.0f, 8.0f, nr.getWidth() / 3.0f);

        if (p.x >= nr.getRight() - handle)                       return DragMode::resize;
        if (nr.getWidth() >= 9.0f && p.x < nr.getX() + handle)   return DragMode::resizeStart;
        return DragMode::move;
    }
    struct NoteStart { double start, length; int note; };
    struct Hit { uint64_t clip; const Node* note; };

    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t clipId;
    std::vector<uint64_t> others;
    double pixelsPerBeat = 60.0, scrollBeat = 0.0, lastNoteLength = 0.0;
    float scrollY = 0.0f;
    static constexpr float keyH = 12.0f;
    std::vector<const Node*> selectedNotes;
    std::vector<NoteStart> dragStarts;
    DragMode dragMode = DragMode::none;
    int previewingNote = -1;
    uint64_t previewingClip = 0;
    std::unique_ptr<MidiLanes::Lane> lane;

    te::EditItemID itemId() const   { return te::EditItemID::fromRawID (clipId); }
    std::vector<uint64_t> withOthers() const { auto all = others; all.insert (all.begin(), clipId); return all; }

    const Node* sequenceOf (uint64_t clip) const
    {
        auto* c = song.clip (clip);
        return c != nullptr && PianoRollLayers::isMidi (*c) ? MidiLanes::sequenceOf (*c) : nullptr;
    }

    juce::Colour colourOf (uint64_t clip) const
    {
        auto* c = song.clip (clip);
        auto* t = c != nullptr ? engine::OpenSong::trackOf (*c) : nullptr;
        return t != nullptr ? Theme::ofTrack (*t) : Colours::accent;
    }

    bool isSelected (const Node* n) const   { return std::find (selectedNotes.begin(), selectedNotes.end(), n) != selectedNotes.end(); }

    int getNotesHeight() const      { return lane != nullptr ? lane->getY() : getHeight(); }
    double getGrid() const          { return gridOverride > 0.0 ? gridOverride : 0.25; }
    float beatToX (double b) const  { return keyboardW + (float) ((b - scrollBeat) * pixelsPerBeat); }
    double xToBeat (float x) const  { return scrollBeat + (x - keyboardW) / pixelsPerBeat; }
    float noteToY (int n) const     { return (float) (127 - n) * keyH - scrollY; }
    int yToNote (float y) const     { return juce::jlimit (0, 127, 127 - (int) std::floor ((y + scrollY) / keyH)); }

    double shiftOf (const Node& c) const
    {
        auto* target = song.clip (clipId);
        return target != nullptr ? PianoRollLayers::beatShift (c, *target, *song.tempo()) : 0.0;
    }

    double songOrigin() const
    {
        auto* target = song.clip (clipId);
        return target != nullptr && PianoRollLayers::isOnTimeline (*target) ? beatsOf (*target).contentStart : 0.0;
    }

    /** A clip in beats, as the song has it. */
    engine::song::ClipBeats beatsOf (const Node& c) const   { return engine::song::beatsOf (c, *song.tempo()); }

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
        auto* target = song.clip (clipId);

        if (target == nullptr)
            return { 0.0, 4.0 };

        const auto b = beatsOf (*target);

        if (b.loopLength > 0.0)
            return { b.loopStart, b.loopStart + b.loopLength };

        return { b.offset, b.offset + (b.end - b.start) };
    }

    std::optional<double> getPlayheadBeat() const
    {
        auto* target = song.clip (clipId);

        if (target == nullptr)
            return std::nullopt;

        if (! PianoRollLayers::isOnTimeline (*target))
        {
            // A Session clip's place in its loop, as Tracktion's launcher has it (until 15f-9c-5)
            if (auto* c = song.tracktionClip (clipId))
                if (const auto status = engine::Launching::statusOf (*c); status.running && status.played)
                {
                    auto [s, e] = getRegion();
                    auto len = e - s;
                    if (len > 0.0)
                        return s + std::fmod (status.played->end - status.played->start, len);
                }

            return std::nullopt;
        }

        auto pos = Playback (song.tracktionEdit()).getPosition().inSeconds();
        const engine::song::Clip c { *target };

        if (pos < c.startSeconds() || pos >= c.endSeconds())
            return std::nullopt;

        const auto b = beatsOf (*target);
        auto beat = song.tempo()->toBeats (pos) - b.contentStart;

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

    juce::Rectangle<float> getNoteBounds (const Node& n, double shift) const
    {
        const engine::song::Note v { n };
        return getBounds (v.startBeat() + shift, v.lengthBeats(), v.pitch());
    }

    /** The editable note under a point: the target's first, as they're drawn on top, and in
        each clip the last drawn first. */
    std::optional<Hit> getNoteAt (juce::Point<float> p) const
    {
        for (auto id : getEditedClips())
        {
            auto shift = shiftOf (*song.clip (id));
            auto notes = notesOf (id);

            for (auto it = notes.rbegin(); it != notes.rend(); ++it)
                if (getNoteBounds (**it, shift).contains (p))
                    return Hit { id, *it };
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

    /** The edited clip a note's in (by id), or 0. Compares addresses only, so it's safe for a
        note that's gone. */
    uint64_t ownerOf (const Node* n) const
    {
        for (auto id : getEditedClips())
            if (auto* seq = sequenceOf (id))
                for (size_t i = 0; i < seq->numChildren(); ++i)
                    if (&seq->child (i) == n)
                        return id;

        return 0;
    }

    std::vector<const Node*> getAllNotes() const
    {
        std::vector<const Node*> notes;
        for (auto id : getEditedClips())
            for (auto* n : notesOf (id))
                notes.push_back (n);
        return notes;
    }

    /** Lets go of the notes that have left the edited clips (before anything reads them). */
    void pruneSelection()
    {
        selectedNotes.erase (std::remove_if (selectedNotes.begin(), selectedNotes.end(), [this] (const Node* n) { return ownerOf (n) == 0; }),
                             selectedNotes.end());
    }

    void captureDragStart()
    {
        dragStarts.clear();

        for (auto* n : selectedNotes)
        {
            const engine::song::Note v { *n };
            dragStarts.push_back ({ v.startBeat(), v.lengthBeats(), v.pitch() });
        }
    }

    /** Plays a note on the track of the clip it belongs to (the target's by default), through
        Tracktion's track until 15f-9c-5. */
    void previewNote (int note, uint64_t on = 0)
    {
        stopPreview();
        previewingClip = on != 0 ? on : clipId;

        if (auto* c = song.tracktionClip (previewingClip))
            if (auto at = dynamic_cast<te::AudioTrack*> (c->getTrack()))
            {
                at->injectLiveMidiMessage (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), {});
                previewingNote = note;
            }
    }

    void stopPreview()
    {
        if (previewingNote >= 0)
            if (auto* c = song.tracktionClip (previewingClip))
                if (auto at = dynamic_cast<te::AudioTrack*> (c->getTrack()))
                    at->injectLiveMidiMessage (juce::MidiMessage::noteOff (1, previewingNote), {});

        previewingNote = -1;
    }

    void timerCallback() override
    {
        trackLocalPointer();

        bool others = false;
        for (auto& c : viewState.collaborators)
            others = others || (c.pointer.where == EditViewState::Pointer::Where::pianoRoll && c.pointer.clip == itemId());

        auto* target = song.clip (clipId);

        if (Playback (song.tracktionEdit()).isPlaying() || (target != nullptr && ! PianoRollLayers::isOnTimeline (*target))
             || others || others != drewOthers || CollabPresence::hasLivePings (viewState))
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
        if (p.where != EditViewState::Pointer::Where::pianoRoll || p.clip != itemId())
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
            auto* target = song.clip (clipId);
            auto* track = target != nullptr ? engine::OpenSong::trackOf (*target) : nullptr;
            local.where = EditViewState::Pointer::Where::pianoRoll;
            local.beat = xToBeat (mouse.x) + songOrigin();
            local.pitch = yToPitch (mouse.y);
            local.clip = itemId();
            local.track = track != nullptr ? te::EditItemID::fromRawID (engine::OpenSong::idOf (*track)) : te::EditItemID();
            local.yInTrack = 0.0f;
        }
        else if (local.where == EditViewState::Pointer::Where::pianoRoll && local.clip == itemId())
        {
            local = {};
        }
    }

    //==============================================================================
    void songChanged (const engine::Op& op) override
    {
        // Notes taken out (by a delete, an undo, another clip's take...): let go of them at once,
        // before their addresses could be reused
        if (op.kind == engine::Op::Kind::erase && ! selectedNotes.empty())
            pruneSelection();

        repaint();
    }

    void songReset() override
    {
        selectedNotes.clear();
        dragStarts.clear();
        dragMode = DragMode::none;
        repaint();
    }
};

//==============================================================================
/** Waveform of an audio clip's source in warped time, with editable warp markers. Holds the
    clip by id: where it plays from and how long, and its warp markers, from the song, each
    edit a step to undo; its file's waveform and transients through Tracktion's clip, found by
    id, until 15h. */
class SampleEditor : public juce::Component, private juce::Timer
{
public:
    SampleEditor (EditViewState& evs, uint64_t clip) : song (evs.song()), clipId (clip)
    {
        startTimerHz (15);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);
        auto* node = song.clip (clipId);
        auto* clip = tracktionClip();

        if (node == nullptr || clip == nullptr || ! ensureThumbnail())
            return;

        auto r = getLocalBounds().toFloat();
        auto markersArea = r.removeFromTop (16.0f);
        g.setColour (Colours::panel);
        g.fillRect (markersArea);

        auto* track = engine::OpenSong::trackOf (*node);
        auto colour = (track != nullptr ? Theme::ofTrack (*track) : Colours::accent).brighter (0.3f);
        const bool warping = engine::song::warps (*node);
        const auto markers = engine::song::warpMarkersOf (*node);

        if (thumbnail->getTotalLength() <= 0.0)
        {
            g.setColour (Colours::textDim);
            g.drawText ("Loading waveform...", getLocalBounds(), juce::Justification::centred);
            return;
        }

        // Clip region (what actually plays) shaded behind the waveform
        const engine::song::Clip place { *node };
        auto offset = place.offsetSeconds();
        auto len = place.lengthSeconds();
        g.setColour (Colours::accent.withAlpha (0.07f));
        g.fillRect (juce::Rectangle<float> (timeToX (offset), r.getY(), timeToX (offset + len) - timeToX (offset), r.getHeight()));

        g.setColour (colour);

        if (warping)
        {
            // Draw each segment between markers stretched to its warped position
            for (size_t i = 0; i + 1 < markers.size(); ++i)
            {
                auto x1 = timeToX (markers[i].warped);
                auto x2 = timeToX (markers[i + 1].warped);

                if (x2 - x1 < 1.0f)
                    continue;

                thumbnail->drawChannels (g, juce::Rectangle<float> (x1, r.getY(), x2 - x1, r.getHeight()).toNearestInt(),
                                         { te::TimePosition::fromSeconds (markers[i].source), te::TimePosition::fromSeconds (markers[i + 1].source) }, 1.0f);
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
                auto x = timeToX (warping ? engine::song::warpedOf (markers, t.inSeconds()) : t.inSeconds());
                g.drawVerticalLine (juce::roundToInt (x), markersArea.getBottom(), markersArea.getBottom() + 6.0f);
            }
        }

        // Warp markers
        if (warping)
        {
            for (int i = 0; i < (int) markers.size(); ++i)
            {
                auto x = timeToX (markers[(size_t) i].warped);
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
        dragIndex = findMarkerNear ((float) e.x);

        if (dragIndex >= 0 && e.mods.isPopupMenu())
        {
            deleteMarker (dragIndex);
            dragIndex = -1;
            return;
        }

        if (dragIndex >= 0)
            song.newStep ("Move warp marker");
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragIndex >= 0)
            moveMarker (dragIndex, juce::jmax (0.0, xToTime ((float) e.x)));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        dragIndex = -1;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (findMarkerNear ((float) e.x) < 0)
            addMarker (xToTime ((float) e.x));
    }

    //==============================================================================
    /** What a double-click, a drag (as part of the step its mouse-down began) and a right-click
        do, at a warped time; nothing unless the clip warps. */
    void addMarker (double warped)
    {
        if (auto* node = warpingClip())
        {
            const auto source = engine::song::sourceOf (engine::song::warpMarkersOf (*node), warped);
            song.change ("Add warp marker", [&] (engine::song::Writer& w) { engine::song::insertWarpMarker (w, *node, { source, warped }); });
            repaint();
        }
    }

    void moveMarker (int index, double warped)
    {
        if (auto* node = warpingClip())
        {
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::moveWarpMarker (w, *node, index, warped); });
            repaint();
        }
    }

    void deleteMarker (int index)
    {
        if (auto* node = warpingClip())
        {
            song.change ("Delete warp marker", [&] (engine::song::Writer& w) { engine::song::removeWarpMarker (w, *node, index); });
            repaint();
        }
    }

    engine::OpenSong& getSong() const noexcept   { return song; }

    /** For tests: where its markers are drawn, "source>warped" each. */
    juce::String describeMarkers() const
    {
        juce::StringArray all;

        if (auto* node = song.clip (clipId); node != nullptr && engine::song::warps (*node))
            for (auto m : engine::song::warpMarkersOf (*node))
                all.add (juce::String (m.source, 4) + ">" + juce::String (m.warped, 4));

        return all.joinIntoString (" ");
    }

private:
    engine::OpenSong& song;
    const uint64_t clipId;
    std::unique_ptr<engine::Waveform> thumbnail;
    int dragIndex = -1;

    te::AudioClipBase* tracktionClip() const   { return dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clipId)); }

    /** Always shows the original recording, not the engine's warped or rendered copy. */
    bool ensureThumbnail()
    {
        if (thumbnail == nullptr)
            if (auto* c = tracktionClip())
                thumbnail = std::make_unique<engine::Waveform> (c->edit.engine, te::AudioFile (c->edit.engine, c->getOriginalFile()), *this, &c->edit);

        return thumbnail != nullptr;
    }

    double getDisplayLength() const
    {
        auto len = thumbnail != nullptr ? thumbnail->getTotalLength() : 0.0;

        if (auto* node = song.clip (clipId); node != nullptr && engine::song::warps (*node))
            len = juce::jmax (len, engine::song::warpEndOf (*node));

        return juce::jmax (0.001, len);
    }

    float timeToX (double t) const   { return (float) (t / getDisplayLength()) * (float) getWidth(); }
    double xToTime (float x) const   { return (double) x / juce::jmax (1, getWidth()) * getDisplayLength(); }

    /** The clip, if it warps (with its first markers, if it hasn't any yet). */
    const engine::Node* warpingClip()
    {
        auto* node = song.clip (clipId);

        if (node == nullptr || ! engine::song::warps (*node))
            return nullptr;

        if (engine::song::warpMarkersOf (*node).empty())
        {
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::ensureWarpMarkers (w, *node, fileSeconds()); });
            node = song.clip (clipId);
        }

        return node;
    }

    /** How long the clip's file is (read through Tracktion's clip, until 15h). */
    double fileSeconds() const
    {
        if (auto* c = tracktionClip())
            return te::AudioFile (c->edit.engine, c->getOriginalFile()).getLength();

        return 0.0;
    }

    int findMarkerNear (float x) const
    {
        if (auto* node = song.clip (clipId); node != nullptr && engine::song::warps (*node))
        {
            const auto markers = engine::song::warpMarkersOf (*node);

            for (int i = 0; i < (int) markers.size(); ++i)
                if (std::abs (timeToX (markers[(size_t) i].warped) - x) < 6.0f)
                    return i;
        }

        return -1;
    }

    std::optional<double> getPlayheadSourceTime() const
    {
        auto* node = song.clip (clipId);

        if (node == nullptr || ! PianoRollLayers::isOnTimeline (*node))
            return std::nullopt;

        const engine::song::Clip c { *node };
        auto pos = Playback (song.tracktionEdit()).getPosition().inSeconds();

        if (pos < c.startSeconds() || pos >= c.endSeconds())
            return std::nullopt;

        return pos - c.startSeconds() + c.offsetSeconds();
    }

    void timerCallback() override
    {
        if (isShowing() && (Playback (song.tracktionEdit()).isPlaying() || thumbnail == nullptr || thumbnail->isGeneratingProxy() || ! thumbnail->isFullyLoaded()))
            repaint();
    }
};

//==============================================================================
/** Audio clip view: gain, transpose, warp settings, and the waveform: a selection editor
    normally, the warp marker editor with Warp Markers on (and for Session clips). Holds the
    clip by id and shows it as the song has it, following every change to it (an undo, a
    collaborator's). */
class AudioClipPanel : public juce::Component, private engine::OpenSong::Listener, private juce::AsyncUpdater
{
public:
    AudioClipPanel (EditViewState& evs, uint64_t clip)
        : song (evs.song()), clipId (clip), editor (evs, clip), selectionEditor (evs, clip)
    {
        auto setup = [this] (juce::Slider& s, juce::Label& l, const juce::String& name, double min, double max, double step)
        {
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
            s.setRange (min, max, step);
            l.setText (name, juce::dontSendNotification);
            l.setJustificationType (juce::Justification::centred);
            l.setColour (juce::Label::textColourId, Colours::textDim);
            l.setFont (juce::FontOptions (11.0f));
            addAndMakeVisible (s);
            addAndMakeVisible (l);
        };

        // A turn of a knob is one step that undoes (a typed value, too)
        setup (gain, gainLabel, "Gain (dB)", -48.0, 24.0, 0.1);
        gain.onDragStart = [this] { song.newStep ("Clip gain"); };
        gain.onValueChange = [this] { setGain (gain.getValue(), ! gain.isMouseButtonDown()); };

        setup (pitch, pitchLabel, "Transpose", -24.0, 24.0, 1.0);
        pitch.onDragStart = [this] { song.newStep ("Transpose clip"); };
        pitch.onValueChange = [this] { setPitch (pitch.getValue(), ! pitch.isMouseButtonDown()); };

        auto toggle = [this] (juce::ToggleButton& b, const juce::String& text, std::function<void()> fn)
        {
            b.setButtonText (text);
            b.onClick = std::move (fn);
            addAndMakeVisible (b);
        };

        toggle (warp, "Follow tempo", [this] { setFollowsTempo (warp.getToggleState()); });
        toggle (warpMarkers, "Warp markers", [this] { setWarpMarkers (warpMarkers.getToggleState()); });
        toggle (reverse, "Reverse", [this] { setReversed (reverse.getToggleState()); });
        toggle (loop, "Loop", [this] { setLooping (loop.getToggleState()); });

        // The selection (or the whole clip, from the warp editor)
        normalize.onClick = [this]
        {
            if (selectionEditor.isVisible() && selectionEditor.hasSelection())
                selectionEditor.normalizeSelection();
            else if (song.clip (clipId) != nullptr)
                Normalise::showForClips (song, { clipId });
        };
        addAndMakeVisible (normalize);

        addChildComponent (editor);
        addChildComponent (selectionEditor);
        refresh();
        song.addListener (this);
    }

    ~AudioClipPanel() override  { song.removeListener (this); }

    //==============================================================================
    // What the controls do, as song edits (public for the tests)
    void setGain (double db, bool ownStep = true)
    {
        if (auto* n = node())
            song.change (ownStep ? "Clip gain" : juce::String(), [&] (engine::song::Writer& w) { engine::song::setClipGain (w, *n, (float) db); });
    }

    void setPitch (double semitones, bool ownStep = true)
    {
        if (auto* n = node())
            song.change (ownStep ? "Transpose clip" : juce::String(), [&] (engine::song::Writer& w)
            {
                engine::song::setProperty (w, *n, "pitchChange", engine::Values::fromDouble ((double) juce::jlimit (-48.0f, 48.0f, (float) semitones)));
            });
    }

    void setFollowsTempo (bool on)
    {
        if (auto* n = node())
            song.change ("Follow tempo", [&] (engine::song::Writer& w) { engine::song::setProperty (w, *n, "autoTempo", on ? "1" : "0"); });
    }

    void setReversed (bool on)
    {
        if (auto* n = node())
            song.change ("Reverse clip", [&] (engine::song::Writer& w) { engine::song::setProperty (w, *n, "isReversed", on ? "1" : "0"); });
    }

    /** Looping on loops the part it plays now (in beats, against what its file says of itself);
        off goes back to playing it once, through Tracktion's clip until 15f-9c-5. */
    void setLooping (bool on)
    {
        auto* n = node();
        auto* c = tracktionClip();

        if (n == nullptr || c == nullptr)
            return;

        if (on)
        {
            const auto b = engine::song::beatsOf (*n, *song.tempo());
            const auto loopBeats = c->getLoopInfo().getNumBeats();
            song.change ("Loop clip", [&] (engine::song::Writer& w) { engine::song::setAudioLoop (w, *n, b.offset, b.end - b.start, loopBeats); });
        }
        else
        {
            song.newStep ("Loop clip");
            engine::edits::disableLooping (*c);
        }
    }

    /** Turns warp markers on or off (on, with the first two if it has none yet). */
    void setWarpMarkers (bool on)
    {
        if (auto* node = song.clip (clipId))
        {
            const auto seconds = fileSeconds();
            song.change ("Warp markers", [&] (engine::song::Writer& w) { engine::song::setWarps (w, *node, on, seconds); });
        }
    }

    AudioSelectionEditor& getSelectionEditor()      { return selectionEditor; }
    SampleEditor& getSampleEditor()                 { return editor; }

    /** For tests: what the controls show. */
    juce::String describeControls() const
    {
        return juce::String (gain.getValue() + 0.0, 1) + " dB, " + juce::String (pitch.getValue() + 0.0, 0) + " st"
             + (warp.getToggleState() ? ", follows tempo" : "") + (warpMarkers.getToggleState() ? ", warp markers" : "")
             + (reverse.getToggleState() ? ", reversed" : "") + (loop.getToggleState() ? ", loops" : "")
             + (editor.isVisible() ? ", warp editor" : ", selection editor");
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panelDark);
        auto left = getLocalBounds().removeFromLeft (controlsW);
        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        const auto* n = node();
        const auto name = n != nullptr ? n->get ("name") : std::string_view();
        g.drawText (juce::String::fromUTF8 (name.data(), (int) name.size()), left.removeFromTop (24).reduced (10, 0), juce::Justification::centredLeft, true);

        // Its file, through Tracktion's clip (the project's files are Tracktion's until 15f-9c-5)
        if (auto* c = tracktionClip())
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (10.5f));
            const auto file = c->getOriginalFile();
            g.drawText (file.getFileName() + "  " + juce::String (engine::FileInfo::of (c->edit.engine, file)->sampleRate / 1000.0, 1) + " kHz",
                        left.removeFromTop (14).reduced (10, 0), juce::Justification::centredLeft, true);
        }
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
    engine::OpenSong& song;
    const uint64_t clipId;
    SampleEditor editor;
    AudioSelectionEditor selectionEditor;
    juce::Slider gain, pitch;
    juce::Label gainLabel, pitchLabel;
    juce::ToggleButton warp, warpMarkers, reverse, loop;
    juce::TextButton normalize { "Normalize..." };

    const engine::Node* node() const                { return song.clip (clipId); }
    te::AudioClipBase* tracktionClip() const        { return dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clipId)); }

    /** How long the clip's file is (read through Tracktion's clip, until 15h). */
    double fileSeconds() const
    {
        if (auto* c = tracktionClip())
            return te::AudioFile (c->edit.engine, c->getOriginalFile()).getLength();

        return 0.0;
    }

    /** The controls as the song has the clip now (a knob being turned is left alone). */
    void refresh()
    {
        auto* n = node();

        if (n == nullptr)
            return;

        const engine::song::AudioClip c { *n };

        if (! gain.isMouseButtonDown())
            gain.setValue (c.gainDb(), juce::dontSendNotification);

        if (! pitch.isMouseButtonDown())
            pitch.setValue (c.pitchChange(), juce::dontSendNotification);

        warp.setToggleState (c.autoTempo(), juce::dontSendNotification);
        warpMarkers.setToggleState (engine::Values::getBool (*n, "warpTime", false), juce::dontSendNotification);
        reverse.setToggleState (c.reversed(), juce::dontSendNotification);
        loop.setToggleState (c.looping(), juce::dontSendNotification);
        showEditor();
        repaint();
    }

    void showEditor()
    {
        auto* n = node();
        const bool warpEditor = n != nullptr && (engine::Values::getBool (*n, "warpTime", false) || ! PianoRollLayers::isOnTimeline (*n));

        if (editor.isVisible() != warpEditor || selectionEditor.isVisible() == warpEditor)
        {
            editor.setVisible (warpEditor);
            selectionEditor.setVisible (! warpEditor);
        }

        (warpEditor ? (juce::Component&) editor : selectionEditor).repaint();
    }

    void songChanged (const engine::Op& op) override
    {
        // A change to the clip or anything in it (its loop, its warp markers)
        if (auto* n = node())
            if (auto* changed = song.root().at (op.path))
                for (auto* p = changed; p != nullptr; p = p->parent())
                    if (p == n)
                    {
                        triggerAsyncUpdate();
                        return;
                    }
    }

    void songReset() override           { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override   { refresh(); }
};

//==============================================================================
/** Bottom panel: shows either the clip editor or the device chain. */
class DetailView : public juce::Component, private juce::ChangeListener, private engine::OpenSong::Listener, private juce::AsyncUpdater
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
        viewState.song().addListener (this);
        refresh();
    }

    ~DetailView() override
    {
        viewState.song().removeListener (this);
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
    uint64_t shownClip = 0;     // the clip open, by id (0 for none)
    std::optional<PianoRoll::View> carriedView;   // where the next piano roll opens, when switching from a ghost note

    /** The clips selected that are still in the song, by id, in the order they were selected. */
    std::vector<uint64_t> selectedClips() const
    {
        std::vector<uint64_t> ids;

        for (auto& item : viewState.selectionManager.getSelection().ofKind (engine::Selection::Kind::clip))
            if (viewState.song().clip (item.id) != nullptr)
                ids.push_back (item.id);

        return ids;
    }

    /** The MIDI clips selected along with the one being edited, which open in the piano roll with it. */
    std::vector<uint64_t> getOtherSelectedMidiClips (uint64_t target) const
    {
        std::vector<uint64_t> result;

        for (auto id : selectedClips())
            if (auto* c = viewState.song().clip (id))
                if (id != target && PianoRollLayers::isMidi (*c) && ! DrumTrack::isSection (*c))
                    result.push_back (id);

        return result;
    }

    void openClipFromPianoRoll (uint64_t clip, bool add)
    {
        // Asked from inside the piano roll's mouse handling, which this may delete
        juce::MessageManager::callAsync ([sp = SafePointer<DetailView> (this), clip, add]
        {
            if (sp == nullptr) return;
            auto& song = sp->viewState.song();
            auto* node = song.clip (clip);

            if (node == nullptr)
                return;

            auto& selection = sp->viewState.selectionManager.getSelection();
            const engine::Selection::Item item { engine::Selection::Kind::clip, clip };

            if (add)
            {
                selection.add (item);
            }
            else
            {
                if (sp->pianoRoll)
                    sp->carriedView = sp->pianoRoll->getView();
                selection.selectOnly (item);
            }

            if (auto* track = engine::OpenSong::trackOf (*node))
                sp->viewState.focusTrack (engine::OpenSong::idOf (*track));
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

        auto& song = viewState.song();
        auto tracks = PianoRollLayers::getTracksWithMidi (song);
        auto* open = pianoRoll != nullptr ? song.clip (pianoRoll->getClipId()) : nullptr;
        auto* editing = open != nullptr ? engine::OpenSong::trackOf (*open) : nullptr;

        if (! tracks.empty())
        {
            m.addSeparator();
            m.addSectionHeader ("Tracks");
        }

        for (auto* t : tracks)
        {
            auto id = engine::OpenSong::idOf (*t);
            auto shown = viewState.hiddenNoteTracks.count (id) == 0;
            m.addItem (juce::String (std::string (engine::song::Track { *t }.displayName())) + (t == editing ? " (editing)" : ""),
                       viewState.showOtherTrackNotes, shown, [this, id, shown]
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

        auto& song = viewState.song();
        const auto selected = selectedClips();
        auto clip = selected.empty() ? uint64_t (0) : selected.front();

        if (clip == 0 && song.clip (shownClip) != nullptr)
            clip = shownClip;   // keep showing the last clip when a track gets selected

        auto* node = song.clip (clip);
        const bool isMidi = node != nullptr && PianoRollLayers::isMidi (*node);

        // A drum section converted to MIDI (or the reverse) needs the other editor
        const bool wantsDrumEditor = node != nullptr && DrumTrack::isSection (*node);
        const bool editorKindChanged = isMidi && wantsDrumEditor != (drumEditor != nullptr);

        if (clip != shownClip || editorKindChanged || (node != nullptr && pianoRoll == nullptr && audioPanel == nullptr && drumEditor == nullptr))
        {
            pianoRoll.reset();
            audioPanel.reset();
            drumEditor.reset();
            shownClip = node != nullptr ? clip : 0;

            // The drum section editor is still on Tracktion's clip, found by id, until 15f-9c-5
            auto* tclip = node != nullptr ? song.tracktionClip (clip) : nullptr;

            if (auto sectionClip = dynamic_cast<te::MidiClip*> (tclip); sectionClip != nullptr && wantsDrumEditor)
            {
                drumEditor = std::make_unique<DrumSectionEditor> (*sectionClip);
                drumEditor->onConverted = [this] { juce::MessageManager::callAsync ([sp = SafePointer<DetailView> (this)] { if (sp) sp->refresh(); }); };
                addChildComponent (*drumEditor);
            }
            else if (isMidi)
            {
                pianoRoll = std::make_unique<PianoRoll> (viewState, clip);
                addChildComponent (*pianoRoll);
                updateGrid();
            }
            else if (dynamic_cast<te::AudioClipBase*> (tclip) != nullptr)
            {
                audioPanel = std::make_unique<AudioClipPanel> (viewState, clip);
                addChildComponent (*audioPanel);
            }

            resized();

            if (pianoRoll)
            {
                pianoRoll->onOpenClip = [this] (uint64_t c, bool add) { openClipFromPianoRoll (c, add); };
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
            pianoRoll->setOtherEditedClips (getOtherSelectedMidiClips (pianoRoll->getClipId()));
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

    /** The clip open may have left the song (or come back, or turned into a drum section). */
    void songChanged (const engine::Op& op) override
    {
        if (shownClip != 0 && (op.kind != engine::Op::Kind::set || op.name == "tdSection"))
            triggerAsyncUpdate();
    }

    void songReset() override           { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override   { refresh(); }

public:
    /** For tests: the piano roll or audio clip panel open, if one is. */
    PianoRoll* getPianoRoll() const             { return pianoRoll.get(); }
    AudioClipPanel* getAudioPanel() const       { return audioPanel.get(); }
};

} // namespace elsewhere
