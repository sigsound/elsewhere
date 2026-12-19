// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Widgets.h"
#include "Mark.h"
#include "Theme.h"
#include "engine/adapters/EditSongWriter.h"
#include "engine/adapters/AutomationWriting.h"
#include "engine/adapters/Launching.h"
#include "engine/adapters/SongTempo.h"
#include "engine/adapters/ValueTreeMirror.h"
#include "engine/Values.h"
#include "io/adapters/DeviceLayer.h"
#include "engine/adapters/AudioDevices.h"

namespace elsewhere
{
//==============================================================================
/** Orbit's disc key with a small glyph, used for play/stop/record etc. "On" fills the disc with
    the key's colour (ink, or red for record) and turns the glyph inverse. A glyph colour can be
    given for "off" too (record shows a red dot on a grey disc). */
class IconButton : public juce::Button
{
public:
    IconButton (const juce::String& name, juce::Path p, juce::Colour onCol, std::optional<juce::Colour> glyphOff = {})
        : juce::Button (name), path (std::move (p)), onColour (onCol), offGlyph (glyphOff) {}

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto bounds = getLocalBounds().toFloat();
        const auto d = juce::jmin (bounds.getWidth(), bounds.getHeight()) - 1.0f;
        auto r = juce::Rectangle<float> (d, d).withCentre (bounds.getCentre());
        auto on = getToggleState();

        g.setColour (on ? onColour : (down ? Theme::lift (Colours::panelLight, 0.15f) : over ? Theme::lift (Colours::panelLight, 0.07f) : Colours::panelLight));
        g.fillEllipse (r);

        if (Theme::moreContrast() && ! on)
        {
            g.setColour (Theme::control());
            g.drawEllipse (r.reduced (0.5f), 1.0f);
        }

        auto iconArea = r.reduced (d * 0.33f);
        g.setColour (on ? (onColour == Colours::record ? juce::Colours::white : Colours::textInverse) : offGlyph.value_or (Colours::text));
        g.fillPath (path, path.getTransformToScaleToFit (iconArea, true));
    }

    static juce::Path play()     { juce::Path p; p.addTriangle (0, 0, 0, 10, 9, 5); return p; }
    static juce::Path stop()     { juce::Path p; p.addRectangle (0, 0, 10, 10); return p; }
    static juce::Path record()   { juce::Path p; p.addEllipse (0, 0, 10, 10); return p; }

    /** A capsule outline, as on Somewhere. */
    static juce::Path loop()
    {
        juce::Path p;
        p.addRoundedRectangle (0.0f, 0.0f, 16.0f, 10.0f, 5.0f);
        juce::Path inner; inner.addRoundedRectangle (1.8f, 1.8f, 12.4f, 6.4f, 3.2f);
        p.addPath (inner);
        p.setUsingNonZeroWinding (false);
        return p;
    }

    /** Punch: brackets around the stretch that's recorded, with a dot for the recording. */
    static juce::Path punch()
    {
        juce::Path stroke;
        stroke.startNewSubPath (4.0f, 1.0f);  stroke.lineTo (1.0f, 1.0f);  stroke.lineTo (1.0f, 11.0f); stroke.lineTo (4.0f, 11.0f);
        stroke.startNewSubPath (14.0f, 1.0f); stroke.lineTo (17.0f, 1.0f); stroke.lineTo (17.0f, 11.0f); stroke.lineTo (14.0f, 11.0f);
        juce::Path p;
        juce::PathStrokeType (1.8f, juce::PathStrokeType::mitered, juce::PathStrokeType::square).createStrokedPath (p, stroke);
        p.addEllipse (6.0f, 3.0f, 6.0f, 6.0f);
        return p;
    }

    /** Automation: a line that moves between points, as a knob's moves are written. */
    static juce::Path automation()
    {
        juce::Path stroke;
        stroke.startNewSubPath (1.0f, 10.0f);
        stroke.lineTo (6.0f, 3.0f);
        stroke.lineTo (12.0f, 8.0f);
        stroke.lineTo (17.0f, 2.0f);
        juce::Path p;
        juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (p, stroke);
        for (auto pt : { juce::Point<float> (6.0f, 3.0f), juce::Point<float> (12.0f, 8.0f) })
            p.addEllipse (juce::Rectangle<float> (4.4f, 4.4f).withCentre (pt));
        return p;
    }

private:
    juce::Path path;
    juce::Colour onColour;
    std::optional<juce::Colour> offGlyph;
};

//==============================================================================
/** The metronome and its count-in as one pill: the dot toggles the click, the chevron opens
    the count-in choices. Each half fills with ink while it's on, like the other keys. */
class MetronomePill : public juce::Component, public juce::TooltipClient
{
public:
    std::function<void()> onToggleClick, onShowCountIn;

    MetronomePill()
    {
        // Each half is a key of its own for screen readers and the keyboard. They draw nothing
        // and take no clicks: the pill paints both and handles the mouse.
        clickKey.setTitle ("Metronome");
        clickKey.setToggleable (true);
        clickKey.onClick = [this] { if (onToggleClick) onToggleClick(); };
        countInKey.setTitle ("Count-in");
        countInKey.onClick = [this] { if (onShowCountIn) onShowCountIn(); };

        for (auto* k : { &clickKey, &countInKey })
        {
            k->setInterceptsMouseClicks (false, false);
            addAndMakeVisible (*k);
        }
    }

    void resized() override
    {
        clickKey.setBounds (getLocalBounds().withRight (divider()));
        countInKey.setBounds (getChevronArea());
    }

    void setState (bool clickIsOn, bool countInIsOn, const juce::String& countInName)
    {
        if (clickIsOn == clickOn && countInIsOn == countOn && countInName == countName)
            return;

        clickOn = clickIsOn;
        countOn = countInIsOn;
        countName = countInName;
        clickKey.setToggleState (clickOn, juce::dontSendNotification);
        countInKey.setDescription (countOn ? countName : "Off");
        countInKey.setTooltip (countOn ? "Count-in: " + countName : "Count-in before recording");
        repaint();
    }

    juce::Rectangle<int> getChevronArea() const     { return getLocalBounds().withTrimmedLeft (divider()); }

    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced (0.5f);
        const float radius = b.getHeight() * 0.5f, split = (float) divider();

        juce::Path pill;
        pill.addRoundedRectangle (b, radius);
        g.saveState();
        g.reduceClipRegion (pill);

        auto half = [&] (Part p) { return p == Part::click ? b.withRight (split) : b.withLeft (split); };

        for (auto p : { Part::click, Part::countIn })
        {
            const bool on = p == Part::click ? clickOn : countOn;
            auto base = Colours::panelLight;

            if (! on && p == hover)
                base = Theme::lift (base, p == pressed ? 0.15f : 0.07f);

            g.setColour (on ? Colours::accent : base);
            g.fillRect (half (p));
        }

        g.restoreState();

        // A short rule between the two, as in the other split controls (hidden against ink)
        if (! clickOn && ! countOn)
        {
            g.setColour (Colours::textDim.withAlpha (0.3f));
            g.fillRect (juce::Rectangle<float> (1.5f, b.getHeight() * 0.4f).withCentre ({ split, b.getCentreY() }));
        }

        const float h = b.getHeight();
        auto glyph = [] (bool on) { return on ? Colours::textInverse : Colours::text; };

        // Click: the same small dot as Somewhere's click key
        auto dotArea = half (Part::click).withTrimmedLeft (h * 0.12f);
        g.setColour (glyph (clickOn));
        g.fillEllipse (juce::Rectangle<float> (h * 0.3f, h * 0.3f).withCentre (dotArea.getCentre()));

        // Count-in: the same small chevron as the combo boxes
        auto c = half (Part::countIn).withTrimmedRight (h * 0.12f).getCentre();
        juce::Path chevron;
        chevron.startNewSubPath (c.x - 3.5f, c.y - 1.75f);
        chevron.lineTo (c.x, c.y + 1.75f);
        chevron.lineTo (c.x + 3.5f, c.y - 1.75f);
        g.setColour (glyph (countOn));
        g.strokePath (chevron, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    juce::String getTooltip() override
    {
        if (hover == Part::countIn)
            return countOn ? "Count-in: " + countName : "Count-in before recording";

        return clickOn ? "Metronome: on" : "Metronome";
    }

    void mouseMove (const juce::MouseEvent& e) override     { setHover (partAt (e.getPosition())); }
    void mouseEnter (const juce::MouseEvent& e) override    { setHover (partAt (e.getPosition())); }
    void mouseExit (const juce::MouseEvent&) override       { setHover (Part::none); }
    void mouseDown (const juce::MouseEvent& e) override     { pressed = partAt (e.getPosition()); repaint(); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        auto p = pressed;
        pressed = Part::none;
        repaint();

        if (p != partAt (e.getPosition()))
            return;

        if (p == Part::click && onToggleClick)          onToggleClick();
        else if (p == Part::countIn && onShowCountIn)   onShowCountIn();
    }

private:
    struct Key : public juce::Button
    {
        Key() : juce::Button ({}) {}
        void paintButton (juce::Graphics&, bool, bool) override {}
    };

    Key clickKey, countInKey;

    enum class Part { none, click, countIn };
    Part hover = Part::none, pressed = Part::none;
    bool clickOn = false, countOn = false;
    juce::String countName;

    int divider() const     { return juce::roundToInt (getWidth() * 0.54f); }

    Part partAt (juce::Point<int> p) const
    {
        if (! getLocalBounds().contains (p))
            return Part::none;

        return p.x < divider() ? Part::click : Part::countIn;
    }

    void setHover (Part p)
    {
        if (p != hover)
        {
            hover = p;
            repaint();
        }
    }
};

//==============================================================================
class TransportBar : public juce::Component, public juce::TooltipClient, private juce::Timer,
                     private engine::OpenSong::Listener, private juce::AsyncUpdater
{
public:
    TransportBar (EditViewState& evs) : viewState (evs), edit (evs.edit), transport (evs.song())
    {
        tempo.onValueChange = [this] (double bpm)
        {
            edit.getUndoManager().beginNewTransaction ("Tempo");
            engine::setSongBpm (edit, bpm);
        };
        addAndMakeVisible (tempo);

        tapButton.onClick = [this] { tap(); };
        tapButton.setTitle ("Tap Tempo");
        tapButton.setTooltip ("Tap tempo: click in time to set the tempo");
        addAndMakeVisible (tapButton);
        tempo.accessibleName = "Tempo";
        tempo.unit = "BPM";
        tempo.setTooltip ("Tempo. Drag up or down, or use the arrow keys; double-click or Return to type it");

        // Orbit: the tempo in big light digits, the time signature quietly beside it
        tempo.setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        tempo.setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
        tempo.setFont (juce::FontOptions (24.0f, juce::Font::plain).withStyle ("Light"));
        tempo.setJustificationType (juce::Justification::centredRight);

        timeSig.setEditable (false, true, false);
        timeSig.setJustificationType (juce::Justification::centredLeft);
        timeSig.setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        timeSig.setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
        timeSig.setColour (juce::Label::textColourId, Colours::textDim);
        timeSig.setFont (juce::FontOptions (11.0f));
        timeSig.setTooltip ("Time signature. Double-click to change it");
        timeSig.onTextChange = [this]
        {
            auto s = timeSig.getText();
            if (s.containsChar ('/'))
                engine::setSongTimeSignature (edit, s.upToFirstOccurrenceOf ("/", false, false).getIntValue(),
                                              s.fromFirstOccurrenceOf ("/", false, false).getIntValue());
            refresh();
        };
        addAndMakeVisible (timeSig);

        metronome.onToggleClick = [this] { setClick (! clickOn()); refresh(); };
        metronome.onShowCountIn = [this] { showCountInMenu(); };
        addAndMakeVisible (metronome);

        playButton.onClick = [this]
        {
            if (transport.isPlaying())
                transport.stop();
            else
                transport.play();
        };
        stopButton.onClick = [this] { Playback (viewState.song()).stopOrReturnToZero(); };
        recordButton.onClick = [this] { Playback (viewState.song()).toggleRecord(); };
        loopButton.onClick = [this] { Playback (viewState.song()).setLooping (! transport.isLooping()); refresh(); };
        loopButton.setTooltip ("Loop (Cmd+L)");
        playButton.setTooltip ("Play (Space)");
        stopButton.setTooltip ("Stop; press again to go back to the start");
        recordButton.setTooltip ("Record (F9)");

        for (auto* b : { &playButton, &recordButton, &loopButton })
            b->setToggleable (true);

        for (auto* b : { &playButton, &stopButton, &recordButton, &loopButton })
            addAndMakeVisible (*b);

        automationArm.setTooltip ("Automation: record knob and fader moves while playing");
        automationArm.setTitle ("Automation Arm");
        automationArm.onClick = [this]
        {
            engine::AutomationWriting::setOn (edit, ! engine::AutomationWriting::isOn (edit));
            refresh();
        };
        addAndMakeVisible (automationArm);

        punchButton.setTooltip ("Punch: record only between the brace's ends on the ruler. Right-click for pre-roll");
        punchButton.setTitle ("Punch Recording");
        punchButton.onClick = [this]
        {
            if (juce::ModifierKeys::currentModifiers.isPopupMenu())
                return showPreRollMenu();

            Playback (viewState.song()).setPunching (! Playback (viewState.song()).isPunching());
            refresh();
        };
        addAndMakeVisible (punchButton);


        liveButton.setTooltip ("Play together live over the internet (Cmd+J)");
        liveButton.setTitle ("Live Session");
        liveButton.setColour (juce::TextButton::buttonOnColourId, Colours::record);
        liveButton.onClick = [this] { if (onLiveClicked) onLiveClicked(); };
        addAndMakeVisible (liveButton);

        backToArrangement.setTitle ("Back to Arrangement");
        backToArrangement.setTooltip ("Some tracks are playing Session clips. Click to play the Arrangement on all tracks again.");
        backToArrangement.setColour (juce::TextButton::buttonColourId, Colours::accent);
        backToArrangement.setColour (juce::TextButton::textColourOffId, Colours::textInverse);
        backToArrangement.onClick = [this]
        {
            auto& song = viewState.song();

            for (auto* n : song.tracks())
                if (n->hasType ("TRACK"))
                    engine::Launching::backToArrangement (song, engine::OpenSong::idOf (*n));
        };
        addChildComponent (backToArrangement);

        backToAlbum.setColour (juce::TextButton::buttonColourId, Colours::accent);
        backToAlbum.setColour (juce::TextButton::textColourOffId, Colours::textInverse);
        backToAlbum.onClick = [this] { if (onBackToAlbum) onBackToAlbum(); };
        addChildComponent (backToAlbum);

        position.setJustificationType (juce::Justification::centredLeft);
        position.setFont (juce::FontOptions (18.0f, juce::Font::plain).withStyle ("Light"));
        position.setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        position.setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible (position);
        position.setTooltip ("Playhead position: bars, beats and time");

        quantBox.addItemList ({ "None", "1/16", "1/8", "1/4", "1/2", "1 Bar", "2 Bars", "4 Bars" }, 1);
        quantBox.setTooltip ("Launch quantisation for Session clips");
        quantBox.setTitle ("Launch Quantisation");
        quantBox.onChange = [this] { applyLaunchQuantisation(); };
        quantBox.setSelectedId (6, juce::dontSendNotification);
        applyLaunchQuantisation();
        addAndMakeVisible (quantBox);

        gridBox.addItemList ({ "Adaptive", "1/16", "1/8", "1/4", "1/2", "1 Bar", "Off" }, 1);
        gridBox.setTooltip ("Arrangement snap grid");
        gridBox.setTitle ("Snap Grid");
        gridBox.setSelectedId (4, juce::dontSendNotification);
        gridBox.onChange = [this] { applyGrid(); };
        addAndMakeVisible (gridBox);

        for (int i = 0; i < 4; ++i)
            editModeBox.addItem (EditViewState::getEditModeName ((EditViewState::EditMode) i), i + 1);

        editModeBox.setTooltip ("Edit mode: Shuffle (F1) closes clips up, Slip (F2) moves freely, "
                                "Spot (F3) asks for an exact time, Grid (F4) snaps");
        editModeBox.setSelectedId ((int) viewState.editMode + 1, juce::dontSendNotification);
        editModeBox.setTitle ("Edit Mode");
        editModeBox.onChange = [this]
        {
            if (onEditMode)
                onEditMode ((EditViewState::EditMode) (editModeBox.getSelectedId() - 1));
        };
        addAndMakeVisible (editModeBox);

        viewToggle.onClick = [this] { if (onToggleView) onToggleView(); };
        viewToggle.setTooltip ("Show the mixer (Cmd+=)");
        viewToggle.setTitle ("Mixer");
        viewToggle.setColour (juce::TextButton::buttonOnColourId, Colours::accent);
        viewToggle.setColour (juce::TextButton::textColourOnId, Colours::background);
        addAndMakeVisible (viewToggle);


        cpu.setJustificationType (juce::Justification::centredRight);
        cpu.setColour (juce::Label::textColourId, Colours::textDim);
        cpu.setFont (juce::FontOptions (11.0f));
        cpu.setTitle ("Processor load and dropouts");
        addAndMakeVisible (cpu);

        status.setJustificationType (juce::Justification::centredRight);
        status.setColour (juce::Label::textColourId, Colours::textDim);
        status.setFont (juce::FontOptions (11.0f));
        addAndMakeVisible (status);

        // Who's in the project, for screen readers (the chips are painted)
        collaboratorInfo.setInterceptsMouseClicks (false, false);
        addChildComponent (collaboratorInfo);

        // The talk mic, beside the people it talks to
        talkButton.setToggleable (true);
        talkButton.setTooltip ("Talk to everyone in the project (T). Wear headphones, or they'll hear themselves back");
        talkButton.setColour (juce::TextButton::buttonOnColourId, Colours::accent);
        talkButton.onClick = [this] { if (onTalkClicked) onTalkClicked(); };
        addChildComponent (talkButton);

        for (auto* b : { (juce::Button*) &automationArm, (juce::Button*) &liveButton, (juce::Button*) &punchButton, (juce::Button*) &viewToggle })
            b->setToggleable (true);

        setTitle ("Transport");
        setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);

        watch = std::make_unique<Playback::Watch> (edit, [this] { refresh(); });
        viewState.song().addListener (this);
        refresh();
        startTimerHz (20);
    }

    ~TransportBar() override
    {
        viewState.song().removeListener (this);
        watch.reset();
    }

    std::function<void()> onToggleView, onLiveClicked;
    std::function<void (EditViewState::EditMode)> onEditMode;

    /** Launch quantisation is only for the Session grid. */
    void setHasSession (bool b)
    {
        if (quantBox.isVisible() != b)
        {
            quantBox.setVisible (b);
            resized();
        }
    }


    void setLiveActive (bool active)    { liveButton.setToggleState (active, juce::dontSendNotification); }

    void setMixerShowing (bool b)                   { viewToggle.setToggleState (b, juce::dontSendNotification); }
    void setStatusText (const juce::String& s)      { status.setText (s, juce::dontSendNotification); }
    juce::String getStatusText() const              { return status.getText(); }

    /** A song opened from a mastering project shows a button back to it; empty hides it. */
    void setBackToAlbum (const juce::String& albumName)
    {
        if (albumName == backToAlbumName)
            return;

        backToAlbumName = albumName;
        backToAlbum.setTitle ("Back to " + albumName);
        backToAlbum.setTooltip ("Go back to the mastering project " + albumName + ". If you saved changes to this song, the album plays them once its render is updated.");
        updateSideButtons();
        resized();
    }

    std::function<void()> onBackToAlbum;

    /** A collaborator who's in the project right now, shown as a coloured name chip. */
    struct Chip
    {
        juce::String userId, name;
        juce::Colour colour;
        bool following = false;     // we're following their view
        bool talking = false;       // their voice is coming in (kept up by the transport bar itself)
        bool cantConnect = false;   // no direct connection to them: edits come the slow way (kept up here too)
        bool recording = false;     // they're recording (kept up here too)

        bool operator== (const Chip& o) const { return userId == o.userId && name == o.name && colour == o.colour && following == o.following; }
        bool operator!= (const Chip& o) const { return ! operator== (o); }
    };

    void setCollaborators (std::vector<Chip> people)
    {
        if (people != collaborators)
        {
            collaborators = std::move (people);
            updateTalking();
            updateSideButtons();
            talkButton.setVisible (! collaborators.empty());
            resized();      // the side's room depends on whether anyone's here

            updateCollaboratorInfo();
            collaboratorInfo.setVisible (! collaborators.empty());
            repaint();
        }
    }

    /** The talk mic: the button, whether it's on, who's talking and how loud our mic is. */
    std::function<void()> onTalkClicked;
    std::function<juce::StringArray()> getTalkingUserIds;
    std::function<juce::StringArray()> getUnreachableUserIds;
    std::function<juce::StringArray()> getRecordingUserIds;
    std::function<float()> getMicLevel;

    void setTalking (bool on)
    {
        talkButton.setToggleState (on, juce::dontSendNotification);
        talkButton.setTitle (on ? "Talk (on)" : "Talk");
    }

    /** A chip was clicked (its bounds on screen, to put a menu by it). */
    std::function<void (const juce::String& userId, juce::Rectangle<int> screenBounds)> onCollaboratorClicked;

    void mouseDown (const juce::MouseEvent& e) override
    {
        for (auto& [userId, r] : chipAreas)
            if (r.contains (e.getPosition()) && onCollaboratorClicked)
                return onCollaboratorClicked (userId, localAreaToGlobal (r));
    }

    /** Over a chip we can't connect to: why, and what still works. */
    juce::String getTooltip() override
    {
        auto mouse = getMouseXYRelative();

        for (auto& [userId, r] : chipAreas)
            if (r.contains (mouse))
                for (auto& c : collaborators)
                    if (c.userId == userId)
                    {
                        if (c.cantConnect)
                            return cantConnectText (c.name);
                        if (compactChips)
                            return c.name + (c.recording ? " (recording)" : c.following ? " (following)" : c.talking ? " (talking)" : "");
                    }

        return {};
    }

    static juce::String cantConnectText (const juce::String& name)
    {
        return "Can't connect directly to " + name + "'s computer, so edits still sync through the shared folder, "
               "just more slowly. Pointers, Follow and Talk need the connection. Elsewhere keeps trying.";
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        bool overChip = false;
        for (auto& [userId, r] : chipAreas)
            overChip = overChip || r.contains (e.getPosition());

        setMouseCursor (overChip ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);

        // The mark, on the left: the transport and the rest get the room
        Mark::draw (g, mark.toFloat().removeFromLeft (markSize).withSizeKeepingCentre (markSize, markSize), ! Theme::isLight());

        // Collaborator chips replace the status text while someone else is in the project
        for (auto& [userId, chipBounds] : chipAreas)
        {
            auto it = std::find_if (collaborators.begin(), collaborators.end(), [&] (const Chip& c) { return c.userId == userId; });

            if (it == collaborators.end())
                continue;

            auto chip = chipBounds.toFloat();
            g.setColour (it->colour.withAlpha (it->following ? 0.35f : 0.2f));
            g.fillRoundedRectangle (chip, 10.0f);

            if (it->following)
            {
                g.setColour (it->colour);
                g.drawRoundedRectangle (chip.reduced (0.75f), 9.25f, 1.5f);
            }

            auto dot = compactChips ? chip.reduced (it->following ? 4.5f : 3.0f) : chip.withWidth (12.0f).withHeight (12.0f).translated (5.0f, 4.0f);
            g.setColour (it->colour);

            if (it->cantConnect)
            {
                // Not connected: a hollow dot and a dashed edge (the tooltip says why)
                g.drawEllipse (dot.reduced (1.0f), 1.5f);
                juce::Path edge, dashed;
                edge.addRoundedRectangle (chip.reduced (0.75f), 9.25f);
                const float dashes[] { 3.0f, 3.0f };
                juce::PathStrokeType (1.0f).createDashedStroke (dashed, edge, dashes, 2);
                g.setColour (Colours::textDim);
                g.fillPath (dashed);
            }
            else
            {
                g.fillEllipse (dot);
            }

            if (it->talking)
            {
                // Talking: rings around their dot, like sound coming off it
                auto t = (float) (juce::Time::getMillisecondCounter() % 900) / 900.0f;
                g.setColour (it->colour.withAlpha (1.0f - t));
                g.drawEllipse (dot.expanded (1.0f + 3.0f * t), 1.2f);
            }
            if (it->recording)
            {
                // Recording: a red dot on the chip's corner
                auto rec = juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ chip.getRight() - 3.5f, chip.getY() + 3.5f });
                g.setColour (Colours::background);
                g.fillEllipse (rec.expanded (1.5f));
                g.setColour (Colours::record);
                g.fillEllipse (rec);
            }

            if (compactChips)
            {
                g.setColour (it->cantConnect ? it->colour : (it->colour.getPerceivedBrightness() > 0.6f ? juce::Colours::black : juce::Colours::white));
                g.setFont (juce::FontOptions (9.5f, juce::Font::bold));
                g.drawText (it->name.substring (0, 1).toUpperCase(), dot, juce::Justification::centred);
                continue;
            }

            g.setColour (it->cantConnect ? Colours::textDim : Colours::text);
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (it->name, chip.withTrimmedLeft (21.0f).toNearestInt(), juce::Justification::centredLeft);
        }
    }

    /** Our mic level, along the bottom of the Talk button while it's on. */
    void paintOverChildren (juce::Graphics& g) override
    {
        if (! talkButton.isVisible() || ! talkButton.getToggleState())
            return;

        auto b = talkButton.getBounds().toFloat().reduced (10.0f, 0.0f).removeFromBottom (2.0f).translated (0.0f, -3.0f);
        // On the lit button, so in the colour of its text
        auto ink = talkButton.findColour (juce::TextButton::textColourOnId);
        g.setColour (ink.withAlpha (0.25f));
        g.fillRoundedRectangle (b, 1.5f);
        g.setColour (ink);
        g.fillRoundedRectangle (b.withWidth (b.getWidth() * juce::jlimit (0.0f, 1.0f, std::sqrt (micLevel))), 1.5f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (16, 9);
        const int h = r.getHeight();
        const int key = h, smallH = 26;
        auto small = [smallH] (juce::Rectangle<int> b) { return b.withSizeKeepingCentre (b.getWidth(), smallH); };

        mark = r.removeFromLeft (juce::roundToInt (markSize) + 6);
        tempo.setBounds (r.removeFromLeft (84));
        r.removeFromLeft (4);
        timeSig.setBounds (r.removeFromLeft (34));
        tapButton.setBounds (small (r.removeFromLeft (40)));
        r.removeFromLeft (6);
        metronome.setBounds (small (r.removeFromLeft (smallH * 2 + 4)));
        r.removeFromLeft (10);

        viewToggle.setBounds (small (r.removeFromRight (76)));
        r.removeFromRight (8);
        // The transport gets its room first; the status (or Back to Arrangement, which shows
        // in its place) has what's left, up to 180. A song from an album always keeps a way
        // back: when there's no room for it, it takes the CPU meter's place (not a dropout count)
        const int centreW = quantBox.isVisible() ? 760 : 670;
        // With people here, Back shares the side with them: Talk and at least a round chip each
        const int peopleW = collaborators.empty() ? 0 : 48 + juce::jmax (40, 24 * (int) collaborators.size());
        int cpuW = dropouts > 0 ? 150 : 64;
        if (backToAlbum.isVisible() && dropouts == 0 && r.getWidth() - cpuW - centreW < backToAlbumMinWidth() + 8 + peopleW)
            cpuW = 0;
        cpu.setBounds (cpuW > 0 ? r.removeFromRight (cpuW) : juce::Rectangle<int>());

        // With people here it holds the talk button too
        const int sideW = juce::jlimit (0, collaborators.empty() ? 180 : 240, r.getWidth() - centreW);
        auto side = r.removeFromRight (backToAlbum.isVisible() && cpuW == 0
                                         ? juce::jlimit (0, r.getWidth(), juce::jmax (sideW, backToAlbumMinWidth() + 8 + peopleW))
                                         : sideW);
        status.setBounds (side.getWidth() >= 70 ? side : juce::Rectangle<int>());

        // A Back button keeps its room on the left (at least the arrow), and the people have the rest
        // on the right; Back then takes whatever they leave
        const bool back = backToAlbum.isVisible() || backToArrangement.isVisible();
        const int backRoom = ! back || collaborators.empty() ? 0
                               : juce::jlimit (34, juce::jmax (34, side.getWidth()),
                                               juce::jmin (side.getWidth() - peopleW, backToArrangement.isVisible() ? 168 : backToAlbumMinWidth() + 8));
        collaboratorInfo.setBounds (side.withTrimmedLeft (backRoom));
        layOutChips();

        auto buttons = side;
        if (! collaborators.empty())
        {
            int left = collaboratorInfo.getRight();
            for (auto& [id, chip] : chipAreas)
                left = juce::jmin (left, chip.getX());
            if (! talkButton.getBounds().isEmpty())
                left = juce::jmin (left, talkButton.getX());
            buttons = side.withRight (left - 4);
        }
        backToArrangement.setBounds (buttons.withSizeKeepingCentre (juce::jmin (buttons.getWidth(), 160), h));
        layOutBackToAlbum (buttons.withTrimmedLeft (collaborators.empty() ? 8 : 0), ! collaborators.empty());

        auto centre = r.withSizeKeepingCentre (juce::jmin (r.getWidth(), centreW), h);

        loopButton.setBounds (centre.removeFromLeft (key));
        centre.removeFromLeft (8);
        playButton.setBounds (centre.removeFromLeft (key));
        centre.removeFromLeft (8);
        stopButton.setBounds (centre.removeFromLeft (key));
        centre.removeFromLeft (8);
        recordButton.setBounds (centre.removeFromLeft (key));
        centre.removeFromLeft (12);
        position.setBounds (centre.removeFromLeft (170));
        centre.removeFromLeft (4);

        // Punch and automation are keys like the transport's, beside the position they act on
        for (auto* b : { &punchButton, &automationArm })
        {
            b->setBounds (centre.getWidth() >= key ? centre.removeFromLeft (key) : juce::Rectangle<int>());
            centre.removeFromLeft (juce::jmin (8, centre.getWidth()));
        }

        centre.removeFromLeft (juce::jmin (4, centre.getWidth()));

        // In a narrow window the controls that don't fit whole are left out, not cut in half
        auto place = [&] (juce::Component& c, int w, int gapAfter)
        {
            c.setBounds (centre.getWidth() >= w ? small (centre.removeFromLeft (w)) : juce::Rectangle<int>());
            centre.removeFromLeft (juce::jmin (gapAfter, centre.getWidth()));
        };
        place (liveButton, 40, 12);
        place (editModeBox, 80, 4);
        place (gridBox, 80, 4);
        place (quantBox, 80, 0);
    }

private:
    EditViewState& viewState;
    te::Edit& edit;
    Playback transport;
    std::unique_ptr<Playback::Watch> watch;

    DragNumberBox tempo { 20.0, 999.0, 2 };
    juce::TextButton tapButton { "tap" };
    juce::Rectangle<int> mark;
    static constexpr float markSize = 24.0f;
    juce::Label timeSig;
    MetronomePill metronome;
    IconButton playButton { "Play", IconButton::play(), Colours::accent },
               stopButton { "Stop", IconButton::stop(), Colours::accent },
               recordButton { "Record", IconButton::record(), Colours::record, Colours::record },
               loopButton { "Loop", IconButton::loop(), Colours::accent };
    juce::Label position, cpu, status;
    juce::ComboBox quantBox, gridBox, editModeBox;
    IconButton punchButton { "Punch Recording", IconButton::punch(), Colours::record },
               automationArm { "Automation Arm", IconButton::automation(), Colours::record };
    juce::TextButton viewToggle { "mixer" }, liveButton { "live" };
    juce::TextButton backToArrangement { juce::String::fromUTF8 ("\xe2\x86\xa9 Back to Arrangement") };
    juce::TextButton backToAlbum;
    juce::String backToAlbumName;

    /** The width "Back" needs (the arrow-alone fallback is for windows too narrow even for that). */
    int backToAlbumMinWidth()
    {
        const auto text = backToAlbum.getButtonText();
        backToAlbum.setButtonText (juce::String::fromUTF8 ("\xe2\x86\xa9 Back"));
        const int w = backToAlbum.getBestWidthForHeight (26) + 8;
        backToAlbum.setButtonText (text);
        return w;
    }

    /** The longest label that fits: "Back to <album>", then "Back", then the arrow alone, centred
        or (beside the people here) on the right. The title and tooltip always name the album. */
    void layOutBackToAlbum (juce::Rectangle<int> area, bool onRight = false)
    {
        const auto arrow = juce::String::fromUTF8 ("\xe2\x86\xa9");
        const juce::String labels[] { arrow + " Back to " + backToAlbumName, arrow + " Back", arrow };
        int w = 0;
        for (auto& label : labels)
        {
            backToAlbum.setButtonText (label);
            w = backToAlbum.getBestWidthForHeight (26) + 8;
            if (w <= area.getWidth())
                break;
        }
        w = juce::jmax (w, 26);
        auto at = area.withSizeKeepingCentre (w, 26);
        backToAlbum.setBounds (area.getWidth() < w ? juce::Rectangle<int>() : onRight ? at.withX (area.getRight() - w) : at);
    }

    /** One thing has the space beside the transport: Back to Arrangement, then Back to Album, then the status. */
    void updateSideButtons()
    {
        const bool wasShowing = backToAlbum.isVisible();
        backToAlbum.setVisible (backToAlbumName.isNotEmpty() && ! backToArrangement.isVisible());
        if (backToAlbum.isVisible() != wasShowing)
            resized();
        status.setVisible (collaborators.empty() && ! backToArrangement.isVisible() && ! backToAlbum.isVisible());
    }
    juce::Array<double> tapTimes;
    std::vector<Chip> collaborators;
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> chipAreas;   // as laid out
    juce::TextButton talkButton { "talk" };
    float micLevel = 0.0f;
    bool compactChips = false;      // too little room for names: initials only

    /** The chips, from the right of the status's place, as many as fit; the Talk button left of them. */
    void layOutChips()
    {
        auto area = collaboratorInfo.getBounds();
        int x = area.getRight();
        chipAreas.clear();

        // The talk button's room comes first: chips that don't fit beside it are left out
        constexpr int talkW = 48;
        const bool roomToTalk = area.getWidth() >= talkW + 40;
        const int chipsLeft = area.getX() + (roomToTalk ? talkW : 0);

        // Names if they all fit; otherwise everyone as a round chip with their initial (the
        // tooltip names them), so nobody drops off
        auto fullWidth = [] (const Chip& c) { return juce::jmin (100, juce::GlyphArrangement::getStringWidthInt (juce::FontOptions (11.0f), c.name) + 24); };
        int allFull = 0;
        for (auto& c : collaborators)
            allFull += fullWidth (c) + 4;
        compactChips = x - allFull < chipsLeft;

        for (auto it = collaborators.rbegin(); it != collaborators.rend(); ++it)
        {
            auto w = compactChips ? 20 : fullWidth (*it);

            if (x - w - 4 < chipsLeft)
                break;

            x -= w + 4;
            chipAreas.push_back ({ it->userId, juce::Rectangle<int> (x, area.getCentreY() - 10, w, 20) });
        }

        talkButton.setBounds (roomToTalk ? juce::Rectangle<int> (x - talkW, area.getCentreY() - 13, talkW - 4, 26) : juce::Rectangle<int>());
        repaint();
    }

    /** What the chips show, for screen readers. */
    void updateCollaboratorInfo()
    {
        juce::StringArray names, unreachable;

        for (auto& p : collaborators)
        {
            names.add (p.name + (p.following ? " (following)" : ""));
            if (p.cantConnect) unreachable.add (p.name);
        }

        collaboratorInfo.text = "In the project now: " + names.joinIntoString (", ");

        for (auto& n : unreachable)
            collaboratorInfo.text << ". " << cantConnectText (n);
    }

    /** Who's talking and who we can't reach (on the transport's timer, while anyone's here). */
    void updateTalking()
    {
        auto talking = getTalkingUserIds ? getTalkingUserIds() : juce::StringArray();
        auto unreachable = getUnreachableUserIds ? getUnreachableUserIds() : juce::StringArray();
        auto recording = getRecordingUserIds ? getRecordingUserIds() : juce::StringArray();
        bool changed = false, reachChanged = false;

        for (auto& c : collaborators)
        {
            auto now = talking.contains (c.userId);
            changed = changed || now != c.talking || now;    // talking chips animate
            c.talking = now;

            auto rec = recording.contains (c.userId);
            reachChanged = reachChanged || rec != c.recording;
            c.recording = rec;

            auto cant = unreachable.contains (c.userId);
            reachChanged = reachChanged || cant != c.cantConnect;
            c.cantConnect = cant;
        }

        if (reachChanged)
        {
            updateCollaboratorInfo();
            changed = true;
        }

        auto level = talkButton.getToggleState() && getMicLevel ? getMicLevel() : 0.0f;

        if (changed)
            for (auto& [id, r] : chipAreas)
                repaint (r.expanded (4));

        if (! juce::approximatelyEqual (level, micLevel))
        {
            micLevel = level;
            repaint (talkButton.getBounds());
        }
    }

    /** Paints nothing: it tells screen readers what the collaborator chips show. */
    struct InfoText : public juce::Component
    {
        juce::String text;

        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
        {
            return std::make_unique<A11y::Handler> (*this, juce::AccessibilityRole::staticText,
                                                    A11y::Handler::Info { [this] { return text; }, {}, {}, {} });
        }
    } collaboratorInfo;

    // What the transport was doing last time, so a change can be announced
    bool wasPlaying = false, wasRecording = false;
    int dropouts = 0, xrunsAtStart = 0;
    bool countingDropouts = false, saidDropout = false;

    void tap()
    {
        auto now = juce::Time::getMillisecondCounterHiRes();

        if (! tapTimes.isEmpty() && now - tapTimes.getLast() > 2000.0)
            tapTimes.clear();

        tapTimes.add (now);

        if (tapTimes.size() > 8)
            tapTimes.remove (0);

        if (tapTimes.size() >= 3)
        {
            auto avg = (tapTimes.getLast() - tapTimes.getFirst()) / (tapTimes.size() - 1);
            tempo.setValue (60000.0 / avg, true);
        }
    }

    juce::String countInName() const
    {
        const auto name = engine::countInName (Settings::countIn());
        return juce::String (name.data(), name.size());
    }

    void showCountInMenu()
    {
        juce::PopupMenu m;
        m.addSectionHeader ("Count-in");

        for (auto mode : engine::countIns)
        {
            const auto name = engine::countInName (mode);
            m.addItem (juce::String (name.data(), name.size()), true, Settings::countIn() == mode,
                       [this, mode] { Settings::setCountIn (mode); refresh(); });
        }

        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (metronome.getChevronArea() + metronome.getScreenPosition()));
    }

    void showPreRollMenu()
    {
        juce::PopupMenu m;
        m.addSectionHeader ("Pre-roll before the punch-in");

        for (int bars : { 0, 1, 2 })
            m.addItem (bars == 0 ? "None" : bars == 1 ? "1 Bar" : "2 Bars", true, Playback (viewState.song()).getPreRollBars() == bars,
                       [this, bars] { Playback (viewState.song()).setPreRollBars (bars); });

        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&punchButton));
    }

    /** During the count-in: the beats left before recording starts, otherwise 0. */
    int getCountInBeatsLeft() const
    {
        const auto& tempo = *engine::tempoOf (edit);

        if (! transport.isRecording() || engine::countInBeats (Settings::countIn(), tempo.timeSignatureAt (0.0).numerator) == 0)
            return 0;

        auto left = tempo.toBeats (transport.getRecordStartTime()) - tempo.toBeats (transport.getPosition());
        return left > 0.0 ? (int) std::ceil (left) : 0;
    }

    /** The launch quantisations to choose from, as fractions of a bar (as the song keeps them). */
    static constexpr double launchQuantisations[] = { 0.0, 1.0 / 16.0, 1.0 / 8.0, 1.0 / 4.0, 1.0 / 2.0, 1.0, 2.0, 4.0 };

public:
    /** How Session launches are quantised, as the song has it (a bar, if it doesn't say). */
    double launchQuantisation() const
    {
        return engine::Values::getDouble (viewState.song().root(), "launchQuantisation", 1.0);
    }

    /** Quantises Session launches to one of the choices (by its index), as a step to undo. */
    void setLaunchQuantisation (int index)
    {
        const auto fraction = launchQuantisations[juce::jlimit (0, 7, index)];
        auto& song = viewState.song();

        if (std::abs (launchQuantisation() - fraction) > 1.0e-9)
            song.change ("Launch quantisation", [&] (engine::song::Writer& w)
            {
                engine::song::setProperty (w, song.root(), "launchQuantisation", engine::toText (juce::var (fraction)));
            });
    }

    /** The click (the metronome), as the song has it. */
    bool clickOn() const
    {
        auto* click = viewState.song().root().firstChild ("CLICKTRACK");
        return click != nullptr && engine::Values::getBool (*click, "active", false);
    }

    void setClick (bool on)
    {
        auto& song = viewState.song();

        if (auto* click = song.root().firstChild ("CLICKTRACK"))
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::setProperty (w, *click, "active", on ? "1" : "0", engine::song::Writer::Undo::no); });
    }

private:
    void applyLaunchQuantisation()
    {
        setLaunchQuantisation (quantBox.getSelectedId() - 1);
    }

    void applyGrid()
    {
        static const double grids[] = { 0.0, 0.25, 0.5, 1.0, 2.0, -1.0, 0.0 };
        auto id = gridBox.getSelectedId();
        viewState.snapEnabled = id != 7;
        auto g = grids[juce::jlimit (0, 6, id - 1)];
        viewState.gridBeats = g < 0.0 ? viewState.getBeatsPerBar() : g;
        viewState.sendChangeMessage();
    }

    void refresh()
    {
        // Screen readers hear the transport start and stop, however it happened (a key, a
        // collaborator, a controller)
        if (transport.isRecording() != wasRecording || transport.isPlaying() != wasPlaying)
        {
            A11y::announce (transport.isRecording() ? (wasRecording ? "" : "Recording")
                                                    : transport.isPlaying() ? (wasRecording ? "Recording stopped, playing" : "Playing")
                                                                            : (wasRecording ? "Recording stopped" : "Stopped"));
            wasPlaying = transport.isPlaying();
            wasRecording = transport.isRecording();
        }

        playButton.setToggleState (transport.isPlaying(), juce::dontSendNotification);
        recordButton.setToggleState (transport.isRecording(), juce::dontSendNotification);
        loopButton.setToggleState (transport.isLooping(), juce::dontSendNotification);
        punchButton.setToggleState (Playback (viewState.song()).isPunching(), juce::dontSendNotification);

        editModeBox.setSelectedId ((int) viewState.editMode + 1, juce::dontSendNotification);
        metronome.setState (clickOn(), Settings::countIn() != engine::CountIn::none, countInName());

        // The launch quantisation the song has (opening a song, an undo, a collaborator)
        for (int i = 0; i < 8; ++i)
            if (std::abs (launchQuantisation() - launchQuantisations[i]) < 1.0e-9 && quantBox.getSelectedId() != i + 1)
                quantBox.setSelectedId (i + 1, juce::dontSendNotification);
        automationArm.setToggleState (engine::AutomationWriting::isOn (edit), juce::dontSendNotification);
        const auto tracks = viewState.song().tracks();
        const bool sessionClips = std::any_of (tracks.begin(), tracks.end(), [] (const engine::Node* n)
        {
            return n->hasType ("TRACK") && engine::song::Track { *n }.playsSessionClips();
        });
        if (sessionClips != backToArrangement.isVisible())
        {
            backToArrangement.setVisible (sessionClips);
            resized();
        }
        updateSideButtons();

        if (! tempo.isBeingEdited() && ! tempo.isMouseButtonDown())
            tempo.setValue (engine::songBpm (edit), false);

        if (! timeSig.isBeingEdited())
            timeSig.setText (juce::String (engine::songTimeSignature (edit).numerator) + "/" + juce::String (engine::songTimeSignature (edit).denominator),
                             juce::dontSendNotification);
    }

    // The loop, the click, the launch quantisation, the tempo: changed from anywhere
    void songChanged (const engine::Op&) override   { triggerAsyncUpdate(); }
    void songReset() override                       { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override               { refresh(); }

    void timerCallback() override
    {
        if (! collaborators.empty())
            updateTalking();

        // The count-in counts down in the position display, in red, as it does on a tape machine's remote
        if (auto left = getCountInBeatsLeft(); left > 0)
        {
            position.setText ("count in   " + juce::String (left), juce::dontSendNotification);
            position.setColour (juce::Label::textColourId, Theme::readable (Colours::record));
        }
        else
        {
            auto pos = transport.getPosition();
            position.setText (engine::barsBeatsText (*viewState.song().tempo(), pos) + "   " + EngineHelpers::formatTime (pos), juce::dontSendNotification);
            position.setColour (juce::Label::textColourId, Colours::text);
        }

        // Dropouts: times the interface was kept waiting for its audio, counted from when the
        // transport last started, so a take that has a click in it says so (and keeps saying so
        // after it stops, until the next one starts)
        auto xruns = engine::AudioDevices::getNumLateBlocks (edit.engine);
        const bool running = transport.isPlaying() || transport.isRecording();

        if (running && ! countingDropouts)
            xrunsAtStart = xruns;

        if (running)
        {
            auto now = juce::jmax (0, xruns - xrunsAtStart);

            if (now > dropouts && transport.isRecording() && ! saidDropout)
            {
                A11y::announce ("Dropout while recording");
                saidDropout = true;
            }

            if ((now > 0) != (dropouts > 0))
            {
                dropouts = now;
                resized();
            }

            dropouts = now;
        }

        if (running != countingDropouts && running)
            saidDropout = false;

        countingDropouts = running;

        auto load = engine::AudioDevices::getLoad (edit.engine);
        auto loadText = "CPU " + juce::String (juce::roundToInt (load * 100.0f)) + "%";
        cpu.setText (dropouts > 0 ? juce::String (dropouts) + (dropouts == 1 ? " dropout   " : " dropouts   ") + loadText : loadText,
                     juce::dontSendNotification);
        cpu.setColour (juce::Label::textColourId, load > 0.8f || dropouts > 0 ? Theme::readable (Colours::record) : Colours::textDim);
        cpu.setTooltip (dropouts > 0 ? "The audio interface was kept waiting " + juce::String (dropouts) + (dropouts == 1 ? " time" : " times")
                                         + " since playback last started: each can be a click. If it happens while recording, "
                                           "raise the buffer size in Audio Settings or freeze heavy tracks."
                                     : juce::String ("Processor load of the audio engine"));

        refresh();
    }

};

} // namespace elsewhere
