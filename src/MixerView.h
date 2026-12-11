// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "TrackHeader.h"
#include "devices/DeviceBase.h"
#include "devices/EqDevice.h"
#include "PluginWindows.h"
#include "engine/adapters/SongState.h"

namespace elsewhere
{
//==============================================================================
/** A mixer fader: it catches on the numbered marks of its scale as it's dragged past them
    (View > Faders Catch on Marks), so 0 dB and the other round levels are easy to land on. */
class MixerFader : public ParameterSlider
{
public:
    using ParameterSlider::ParameterSlider;

    double snapValue (double attempted, juce::Slider::DragMode mode) override
    {
        if (mode == juce::Slider::notDragging || ! FaderScale::snap() || juce::ModifierKeys::currentModifiers.isCommandDown())
            return attempted;

        const auto y = getPositionOfValue (attempted);

        for (auto m : FaderScale::marks)
        {
            const auto v = (double) te::decibelsToVolumeFaderPosition (m);

            if (std::abs (getPositionOfValue (v) - y) < catchDistance)
                return v;
        }

        return attempted;
    }

private:
    static constexpr double catchDistance = 4.0;
};

//==============================================================================
/** A track's EQ at a glance, on a small LED screen: the curve of the first EQ in its chain, or a
    flat line when it has none. Click to open the EQ (adding one if there isn't one yet). */
class MixerEqThumb : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit MixerEqThumb (te::Track& t) : track (&t)
    {
        setTitle ("EQ");
        setWantsKeyboardFocus (true);
        startTimerHz (10);
        update();
    }

    /** The first EQ in a track's chain, if there is one. */
    static EqDevice* findEq (te::Track& t)
    {
        for (auto p : EngineHelpers::getUserPlugins (t))
            if (auto eq = deviceOf<EqDevice> (p))
                return eq;

        return nullptr;
    }

    EqDevice* getEq() const     { return eq; }

    std::function<void (te::Plugin&)> onMenu;

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Led::screen());
        g.fillRoundedRectangle (r, 6.0f);

        if (hasKeyboardFocus (false))
        {
            g.setColour (Colours::text);
            g.drawRoundedRectangle (r.reduced (0.5f), 5.5f, 1.0f);
        }

        auto plot = r.reduced (5.0f, 4.0f);
        g.setColour (Led::grid());
        g.fillRect (juce::Rectangle<float> (plot.getWidth(), 0.75f).withPosition (plot.getX(), plot.getCentreY()));

        auto* e = eq;
        const bool live = e != nullptr && e->plugin().isEnabled() && ! e->isFlat();

        if (! live)
        {
            g.setColour (e == nullptr ? Led::faint() : Led::dim());
            g.fillRect (juce::Rectangle<float> (plot.getWidth(), 1.25f).withCentre (plot.getCentre()));
            return;
        }

        juce::Path curve;

        for (float x = plot.getX(); x <= plot.getRight(); x += 1.5f)
        {
            const auto f = 20.0 * std::pow (1000.0, (double) (x - plot.getX()) / plot.getWidth());
            const auto db = juce::jlimit (-18.0f, 18.0f, (float) e->getResponseDb (f));
            const auto y = juce::jmap (db, 18.0f, -18.0f, plot.getY(), plot.getBottom());
            if (x == plot.getX()) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
        }

        g.setColour (Led::ink());
        g.strokePath (curve, juce::PathStrokeType (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (eq != nullptr && onMenu)
                onMenu (eq->plugin());

            return;
        }

        open();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k.isKeyCode (juce::KeyPress::returnKey) || k.isKeyCode (juce::KeyPress::spaceKey))
        {
            open();
            return true;
        }

        return false;
    }

    void focusGained (FocusChangeType) override     { repaint(); }
    void focusLost (FocusChangeType) override       { repaint(); }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::button,
            juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this] { open(); }));
    }

    void open()
    {
        if (eq == nullptr)
        {
            auto p = DeviceRegistry::create (track->edit, EqDevice::xmlTypeName);

            if (p == nullptr)
                return;

            track->edit.getUndoManager().beginNewTransaction ("Add EQ");
            PluginMenu::insertIntoTrack (*track, p);
            update();
        }

        if (eq != nullptr)
            PluginWindows::show (eq->plugin());
    }

private:
    te::Track::Ptr track;
    EqDevice* eq = nullptr;
    te::Plugin::Ptr eqKept;     // keeps the EQ while this shows it
    juce::String lastState;

    void update()
    {
        eq = findEq (*track);
        eqKept = eq != nullptr ? &eq->plugin() : nullptr;
        setTooltip (eq == nullptr ? "Add an EQ" : "EQ" + (eq->getPresetName().isNotEmpty() ? ": " + eq->getPresetName() : juce::String())
                                                   + ". Click to open, right-click for more");
        setDescription (eq == nullptr ? "none" : ! eq->plugin().isEnabled() ? "bypassed" : eq->isFlat() ? "flat" : "on");
    }

    void timerCallback() override
    {
        // Repaint only when the EQ (or which EQ) has changed
        update();
        auto now = eq == nullptr ? juce::String() : juce::String ((juce::pointer_sized_int) eq) + eq->state.toXmlString();

        if (now != lastState)
        {
            lastState = now;
            repaint();
        }
    }
};

//==============================================================================
/**
    A full channel strip, top to bottom: input and output, inserts (the track's devices and
    plug-ins, in a well), its EQ, sends, pan, the fader with its scale and meter, the level,
    record / solo / mute, and the track's name. For audio and MIDI tracks, groups, returns and
    the master.

    The strip is one colour: its controls are ink on the panel, so what's on, chosen or moved
    reads at a glance. The track's colour is on its clips.
*/
class MixerStrip : public juce::Component, public juce::TooltipClient, private juce::Timer
{
public:
    static constexpr int width = 104, insertRowH = 20, sendRowH = 28, eqH = 30, panSize = 32;

    MixerStrip (EditViewState& evs, te::Track& t) : viewState (evs), track (&t), eqThumb (t)
    {
        audioTrack = dynamic_cast<te::AudioTrack*> (&t);
        folderTrack = dynamic_cast<te::FolderTrack*> (&t);
        isMaster = t.isMasterTrack();
        isReturn = Mixing::isReturnTrack (t);

        // Screen readers see each strip as a group named after its track, holding its controls
        setFocusContainerType (juce::Component::FocusContainerType::focusContainer);

        te::VolumeAndPanPlugin* vp = nullptr;
        te::LevelMeterPlugin* lm = nullptr;

        if (isMaster)
        {
            vp = t.edit.getMasterVolumePlugin().get();

            for (auto p : t.edit.getMasterPluginList())
                if (auto m = dynamic_cast<te::LevelMeterPlugin*> (p))
                    lm = m;
        }
        else
        {
            vp = audioTrack != nullptr ? audioTrack->getVolumePlugin() : folderTrack != nullptr ? folderTrack->getVolumePlugin() : nullptr;
            lm = Mixing::findMeter (t);
        }

        if (vp != nullptr)
        {
            volumePlugin = vp;
            volume = std::make_unique<MixerFader> (*vp->volParam, juce::Slider::LinearVertical);
            pan = std::make_unique<ParameterSlider> (*vp->panParam, juce::Slider::RotaryHorizontalVerticalDrag);
            volume->setTooltip ("Volume. Double-click to type a level, Option-click for 0 dB");
            pan->setTooltip ("Pan. Double-click to type, Option-click to centre");
            volume->setPopupDisplayEnabled (false, false, nullptr);   // the level under the fader shows it
            volume->onTypeRequest = [this] { typeLevel(); };
            addAndMakeVisible (*volume);
            addAndMakeVisible (*pan);
        }

        if (lm != nullptr)
        {
            meter = std::make_unique<LevelMeter> (lm->measurer);
            addAndMakeVisible (*meter);
        }

        level.setJustificationType (juce::Justification::centred);
        level.setFont (juce::FontOptions (11.0f));
        level.setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
        level.setColour (juce::Label::textColourId, Colours::text);
        level.setDescription ("Fader level");
        level.setTooltip ("Level. Double-click to type one");
        level.addMouseListener (this, false);
        addAndMakeVisible (level);

        // Input (recording tracks) and output
        if (audioTrack != nullptr && ! isReturn)
        {
            inputButton.onClick = [this] { showInputMenu (*audioTrack, &inputButton); };
            inputButton.setTooltip ("Input");
            inputButton.setDescription ("Input");
            styleRoutingButton (inputButton);
            addAndMakeVisible (inputButton);

            armButton.onClick = [this]
            {
                if (! EngineHelpers::trackHasInput (*audioTrack))
                    return showInputMenu (*audioTrack, &inputButton);

                EngineHelpers::armTrack (*audioTrack, ! EngineHelpers::isTrackArmed (*audioTrack));
                refresh();
            };
            addAndMakeVisible (armButton);
        }

        outputButton.onClick = [this] { showOutputMenu (*track, &outputButton); };
        outputButton.setTooltip ("Output");
        outputButton.setDescription ("Output");
        styleRoutingButton (outputButton);
        addAndMakeVisible (outputButton);

        if (! isMaster)
        {
            muteButton.onClick = [this] { engine::edits::setMuted (*track, ! engine::isMuted (*track, false)); refresh(); };
            soloButton.onClick = [this] { Mixing::clickSolo (*track); refresh(); };
            addAndMakeVisible (muteButton);
            addAndMakeVisible (soloButton);
        }

        // Inserts: everything in the chain but the EQ, which has its own screen below
        auto* firstEq = MixerEqThumb::findEq (t);

        for (auto p : EngineHelpers::getUserPlugins (t))
        {
            if (firstEq != nullptr && p == &firstEq->plugin())
                continue;

            auto* b = insertButtons.add (new juce::TextButton (p->getName()));
            b->setColour (juce::TextButton::buttonColourId, Colours::panelLight);
            b->setTooltip ("Click to open, right-click for more");
            b->onClick = [this, ref = te::Plugin::Ptr (p)]
            {
                if (juce::ModifierKeys::currentModifiers.isPopupMenu())
                    return;

                openPlugin (*ref);
            };
            b->addMouseListener (this, false);
            plugins.add (p);
            addAndMakeVisible (b);
        }

        addInsert.setTooltip ("Add a device or plug-in");
        addInsert.setTitle ("Add Device");
        addInsert.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        addInsert.setColour (juce::TextButton::textColourOffId, Colours::textDim);
        addInsert.onClick = [this] { PluginMenu::showForTrack (*track, -1, &addInsert, [this] (te::Plugin& p) { openPlugin (p); }); };
        addAndMakeVisible (addInsert);

        moreInserts.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        moreInserts.setColour (juce::TextButton::textColourOffId, Colours::textDim);
        moreInserts.onClick = [this] { showDevices(); };
        addChildComponent (moreInserts);

        eqThumb.onMenu = [this] (te::Plugin& p) { showInsertMenu (p); };
        addAndMakeVisible (eqThumb);

        // Sends, one knob per return
        for (auto s : Mixing::getSends (t))
            addAndMakeVisible (sendKnobs.add (new SendKnob (t, *s)));

        refresh();
        startTimerHz (5);
    }

    te::Track* getTrack() const     { return track.get(); }
    int getNumInserts() const       { return plugins.size(); }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<A11y::Handler> (*this, juce::AccessibilityRole::group,
            A11y::Handler::Info { [this] { return TrackSpeech::name (*track); }, [this] { return TrackSpeech::kind (*track); }, {}, {} },
            juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this]
            {
                if (! isMaster)
                    viewState.focusTrack (track.get());
            }));
    }

    /** All the strips line up: the mixer gives each one the same number of insert and send rows. */
    void setRows (int inserts, int sends)
    {
        insertRows = inserts;
        sendRows = sends;
        resized();
    }

    /** Where each kind of row sits, for the mixer's legend at the left. */
    struct Row { const char* name; juce::Range<int> y; };
    const std::vector<Row>& getRows() const     { return rows; }

    std::function<void()> onShowDevices;

    juce::String getTooltip() override
    {
        // The name, in full, when it's cut short
        auto name = getDisplayName();

        if (nameArea.contains (getMouseXYRelative())
             && juce::GlyphArrangement::getStringWidth (nameFont(), name) > (float) nameArea.getWidth())
            return name;

        return {};
    }

    void paint (juce::Graphics& g) override
    {
        bool focused = viewState.focusedTrack == track.get();

        // Each strip is a soft rounded panel on the background, raised when focused
        g.fillAll (Colours::background);
        g.setColour (focused ? Theme::raisedSurface() : Colours::panel);
        g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (3.0f, 0.0f).withTrimmedTop (8.0f).withTrimmedBottom (2.0f), 16.0f);

        // The inserts sit in a well, cut into the strip
        if (! insertWell.isEmpty())
        {
            g.setColour (Colours::background);
            g.fillRoundedRectangle (insertWell.toFloat(), 12.0f);
            g.setColour (juce::Colours::black.withAlpha (Theme::isLight() ? 0.06f : 0.25f));
            g.drawRoundedRectangle (insertWell.toFloat().reduced (0.5f), 11.5f, 1.0f);
        }

        paintScale (g);

        // The name at the bottom, on one line
        if (! editingName)
        {
            g.setColour (isMaster || isReturn ? Colours::textDim : Colours::text);
            g.setFont (nameFont());
            g.drawText (getDisplayName(), nameArea, juce::Justification::centred, true);
        }
    }

    void resized() override
    {
        rows.clear();
        auto r = getLocalBounds().reduced (10, 0);
        r.removeFromTop (16);

        auto row = [this] (const char* name, juce::Rectangle<int> area) { rows.push_back ({ name, area.getVerticalRange() }); };

        // Routing
        auto in = r.removeFromTop (20);
        inputButton.setBounds (in);
        row ("in", in);
        r.removeFromTop (4);
        auto out = r.removeFromTop (20);
        outputButton.setBounds (out);
        row ("out", out);
        r.removeFromTop (8);

        // Inserts, in their well: as many as fit in the rows, then "N more", then +
        insertWell = r.removeFromTop (insertRows * insertRowH + 8).expanded (4, 0);
        row ("inserts", insertWell);
        auto well = insertWell.reduced (5, 4);
        auto shown = juce::jmin (plugins.size(), insertRows - 1);
        bool overflow = plugins.size() > insertRows - 1;

        if (overflow)
            shown = insertRows - 2;

        for (int i = 0; i < insertButtons.size(); ++i)
        {
            insertButtons[i]->setVisible (i < shown);

            if (i < shown)
                insertButtons[i]->setBounds (well.removeFromTop (insertRowH).reduced (0, 1));
        }

        moreInserts.setVisible (overflow);

        if (overflow)
        {
            moreInserts.setButtonText ("+" + juce::String (plugins.size() - shown) + " more");
            moreInserts.setBounds (well.removeFromTop (insertRowH).reduced (0, 1));
        }

        addInsert.setBounds (well.removeFromTop (insertRowH).reduced (0, 1));
        r.removeFromTop (8);

        // The EQ's screen
        auto eqArea = r.removeFromTop (eqH);
        eqThumb.setBounds (eqArea);
        row ("eq", eqArea);
        r.removeFromTop (8);

        // Sends: two to a row
        auto sendsArea = r.removeFromTop (sendRows * sendRowH);

        if (sendRows > 0)
            row ("sends", sendsArea);

        for (int i = 0; i < sendKnobs.size(); ++i)
        {
            auto sendRow = sendsArea.withHeight (sendRowH).translated (0, (i / 2) * sendRowH);
            auto cellW = sendRow.getWidth() / 2;
            sendKnobs[i]->setBounds (sendRow.withWidth (cellW).translated ((i % 2) * cellW, 0).reduced (1));
            sendKnobs[i]->setVisible (i / 2 < sendRows);
        }

        r.removeFromTop (sendRows > 0 ? 6 : 0);

        auto panArea = r.removeFromTop (panSize + 4);
        if (pan != nullptr)
            pan->setBounds (panArea.withSizeKeepingCentre (panSize, panSize));
        row ("pan", panArea);
        r.removeFromTop (6);

        // Bottom up: name, buttons, level, then the fader and its scale fill the rest
        nameArea = r.removeFromBottom (nameH).reduced (0, 4);
        auto buttons = r.removeFromBottom (disc);
        r.removeFromBottom (8);
        level.setBounds (r.removeFromBottom (18));
        r.removeFromBottom (6);

        // Three discs, spaced apart: arm, solo, mute
        const int gap = 8;
        auto discs = buttons.withSizeKeepingCentre (disc * 3 + gap * 2, disc);
        armButton.setBounds (discs.removeFromLeft (disc));
        discs.removeFromLeft (gap);
        soloButton.setBounds (discs.removeFromLeft (disc));
        discs.removeFromLeft (gap);
        muteButton.setBounds (discs.removeFromLeft (disc));

        // Fader: the scale at the left, then the fader, then the meter
        auto fader = r;

        if (meter != nullptr)
            meter->setBounds (fader.removeFromRight (12).withSizeKeepingCentre (7, fader.getHeight() - (int) ElsewhereLookAndFeel::capHeight));

        scaleArea = fader.removeFromLeft (30);

        if (volume != nullptr)
            volume->setBounds (fader.withSizeKeepingCentre ((int) ElsewhereLookAndFeel::capWidth + 4, fader.getHeight()));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        // Right-click on an insert: its menu
        for (int i = 0; i < insertButtons.size(); ++i)
            if (e.eventComponent == insertButtons[i] && e.mods.isPopupMenu())
                return showInsertMenu (*plugins[i]);

        if (e.eventComponent != this)
            return;

        if (! isMaster)
        {
            viewState.focusTrack (track.get());
            viewState.selectionManager.selectOnly (track.get());
        }

        if (e.mods.isPopupMenu() && nameArea.contains (e.getPosition()) && ! isMaster)
            showTrackMenu (*track, viewState, [this] { rename(); });
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (e.eventComponent == &level)
            return typeLevel();

        if (e.eventComponent == this && nameArea.contains (e.getPosition()) && ! isMaster)
            rename();
    }

private:
    static constexpr int nameH = 30, disc = 22;

    EditViewState& viewState;
    te::Track::Ptr track;
    te::AudioTrack* audioTrack = nullptr;
    te::FolderTrack* folderTrack = nullptr;
    bool isMaster = false, isReturn = false, editingName = false;
    te::VolumeAndPanPlugin::Ptr volumePlugin;

    juce::TextButton inputButton, outputButton, addInsert { "+" }, moreInserts;
    juce::OwnedArray<juce::TextButton> insertButtons;
    juce::Array<te::Plugin*> plugins;
    MixerEqThumb eqThumb;
    juce::OwnedArray<SendKnob> sendKnobs;
    std::unique_ptr<MixerFader> volume;
    std::unique_ptr<ParameterSlider> pan;
    std::unique_ptr<LevelMeter> meter;
    juce::Label level;
    SmallToggle muteButton { "m", Colours::mute, "Mute" }, soloButton { "s", Colours::solo, "Solo" },
                armButton { juce::String::fromUTF8 ("\xe2\x97\x8f"), Colours::record, "Record Arm" };
    int insertRows = 5, sendRows = 1;
    juce::Rectangle<int> insertWell, scaleArea, nameArea;
    std::vector<Row> rows;
    float lastDb = 1000.0f;

    juce::Font nameFont() const     { return juce::FontOptions (12.0f, folderTrack != nullptr ? juce::Font::bold : juce::Font::plain); }

    /** The fader's scale: a long mark and a number at each round level, short marks between. The
        mark the fader sits on, and its number, are drawn in full ink. */
    void paintScale (juce::Graphics& g)
    {
        if (volume == nullptr || scaleArea.isEmpty())
            return;

        const auto top = volume->getY();
        const auto right = (float) volume->getX() + 2.0f;
        const auto current = volumePlugin != nullptr ? FaderScale::markAt (volumePlugin->getVolumeDb()) : std::nullopt;
        auto yOf = [&] (float db) { return (float) top + (float) volume->getPositionOfValue (te::decibelsToVolumeFaderPosition (db)); };

        g.setColour (Colours::textDim.withAlpha (0.5f));
        for (auto m : FaderScale::minorMarks)
            g.fillRect (juce::Rectangle<float> (4.0f, 1.0f).withPosition (right - 4.0f, yOf (m) - 0.5f));

        for (auto m : FaderScale::marks)
        {
            const bool on = current.has_value() && *current == m;
            const auto y = yOf (m);
            g.setColour (on ? Colours::text : Colours::textDim);
            g.fillRect (juce::Rectangle<float> (8.0f, on ? 1.5f : 1.0f).withPosition (right - 8.0f, y - (on ? 0.75f : 0.5f)));
            g.setFont (juce::FontOptions (9.5f, on ? juce::Font::bold : juce::Font::plain));
            g.drawText (m > 0 ? "+" + juce::String ((int) m) : juce::String ((int) m),
                        juce::Rectangle<float> ((float) scaleArea.getX() - 4.0f, y - 6.0f, right - 11.0f - (float) scaleArea.getX() + 4.0f, 12.0f),
                        juce::Justification::centredRight, false);
        }

        // Silence, at the bottom of the travel
        const auto y = (float) top + (float) volume->getPositionOfValue (0.0);
        g.setColour (Colours::textDim);
        g.fillRect (juce::Rectangle<float> (8.0f, 1.0f).withPosition (right - 8.0f, y - 0.5f));
        g.setFont (juce::FontOptions (9.5f));
        g.drawText (juce::String::fromUTF8 ("\xe2\x88\x9e"), juce::Rectangle<float> ((float) scaleArea.getX() - 4.0f, y - 6.0f,
                    right - 11.0f - (float) scaleArea.getX() + 4.0f, 12.0f), juce::Justification::centredRight, false);
    }

    static void styleRoutingButton (juce::TextButton& b)
    {
        b.setColour (juce::TextButton::buttonColourId, Colours::panelDark);
        b.setColour (juce::TextButton::textColourOffId, Colours::textDim);
    }

    juce::String getDisplayName() const
    {
        if (isMaster)
            return "Main";

        return track->getName();
    }

    void openPlugin (te::Plugin& p)
    {
        // Elsewhere's own devices show in the panel below; plug-ins open their window
        if (deviceOf<ElsewhereDevice> (&p) != nullptr)
            showDevices();
        else
            PluginWindows::show (p);
    }

    void showDevices()
    {
        if (! isMaster)
            viewState.focusTrack (track.get());

        viewState.detailMode = EditViewState::DetailMode::devices;
        viewState.sendChangeMessage();

        if (onShowDevices)
            onShowDevices();
    }

    void showInsertMenu (te::Plugin& p)
    {
        auto ref = te::Plugin::Ptr (&p);
        juce::PopupMenu m;
        m.addItem ("Open", [this, ref] { if (deviceOf<EqDevice> (ref.get()) != nullptr) PluginWindows::show (*ref); else openPlugin (*ref); });
        m.addItem (p.isEnabled() ? "Bypass" : "Turn On", [ref] { engine::edits::setDeviceEnabled (*ref, ! ref->isEnabled()); });

        if (! p.isSynth())
            m.addItem ("Match Level", true, p.isGainMatched(), [ref]
            {
                ref->edit.getUndoManager().beginNewTransaction ("Match Level");
                ref->setGainMatched (! ref->isGainMatched());
            });
        m.addSeparator();
        m.addItem ("Remove", [ref, &edit = track->edit]
        {
            edit.getUndoManager().beginNewTransaction ("Remove " + ref->getName());
            engine::edits::deleteDevice (*ref);
        });
        m.showMenuAsync ({});
    }

    /** A field over the level, to type one in ("-6", "0", "-inf"). */
    void typeLevel()
    {
        if (volume == nullptr)
            return;

        InlineField::show (*this, level.getBounds().expanded (2, 1), volume->typingText(),
                           [sp = juce::Component::SafePointer<MixerFader> (volume.get())] (const juce::String& s)
        {
            if (sp != nullptr)
                sp->setFromTyped (s);
        }, true, juce::Justification::centred, 11.0f);
    }

    /** The name becomes a field in place. */
    void rename()
    {
        editingName = true;
        repaint (nameArea);

        InlineField::show (*this, nameArea.reduced (0, 2), track->getName(),
                           [sp = juce::Component::SafePointer<MixerStrip> (this), t = track] (const juce::String& s)
        {
            if (s.trim().isNotEmpty() && s != t->getName())
            {
                t->edit.getUndoManager().beginNewTransaction ("Rename Track");
                engine::edits::setName (*t, s.trim());
            }

            if (sp != nullptr)
            {
                sp->editingName = false;
                sp->repaint();
            }
        });
    }

    void refresh()
    {
        muteButton.setToggleState (engine::isMuted (*track, false), juce::dontSendNotification);
        soloButton.setToggleState (engine::isSoloed (*track, false), juce::dontSendNotification);

        if (audioTrack != nullptr && ! isReturn)
        {
            armButton.setToggleState (EngineHelpers::isTrackArmed (*audioTrack), juce::dontSendNotification);
            inputButton.setButtonText (getInputName (*audioTrack));
        }

        outputButton.setButtonText (getOutputName (*track));

        // A bypassed insert is dimmed (still readable) and struck through
        for (int i = 0; i < insertButtons.size(); ++i)
        {
            auto* b = insertButtons[i];
            const bool on = plugins[i]->isEnabled();
            b->setColour (juce::TextButton::textColourOffId, on ? Colours::text : Colours::textDim);

            if ((bool) b->getProperties()["struckThrough"] == on)
            {
                b->getProperties().set ("struckThrough", ! on);
                b->setDescription (on ? juce::String() : juce::String ("bypassed"));
                b->repaint();
            }
        }

        if (volumePlugin != nullptr)
        {
            auto db = volumePlugin->getVolumeDb();
            const auto shown = std::abs (db) < 0.05f ? 0.0f : db;   // never "-0.0"
            level.setText (db <= -96.0f ? juce::String::fromUTF8 ("-\xe2\x88\x9e") : juce::String (shown, 1) + " dB", juce::dontSendNotification);

            if (db != lastDb)
            {
                lastDb = db;
                repaint (scaleArea.expanded (8, 0));
            }
        }
    }

    void timerCallback() override { refresh(); }
};

//==============================================================================
/**
    The Mix view: a channel strip for every track, group and return, in the arrangement's
    order, with the master always at the right.
*/
class MixerView : public juce::Component,
                  private juce::ValueTree::Listener,
                  private juce::AsyncUpdater,
                  private juce::ChangeListener
{
public:
    MixerView (EditViewState& evs) : viewState (evs)
    {
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (false, true);
        viewport.setScrollBarThickness (10);

        viewState.edit.state.addListener (this);
        viewState.addChangeListener (this);
        rebuild();
    }

    ~MixerView() override
    {
        viewState.edit.state.removeListener (this);
        viewState.removeChangeListener (this);
    }

    /** Called when an insert that shows in the panel below is opened. */
    std::function<void()> onShowDevices;

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);

        if (strips.isEmpty())
        {
            g.setColour (Colours::textDim);
            g.drawText ("No tracks yet", getLocalBounds().withTrimmedRight (MixerStrip::width), juce::Justification::centred);
        }

        paintLegend (g);
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        juce::ignoreUnused (g);
    }

    /** The legend at the left: what each row of the strips is, said once for them all. */
    void paintLegend (juce::Graphics& g)
    {
        auto* s = master != nullptr ? master.get() : strips.isEmpty() ? nullptr : strips.getFirst();

        if (s == nullptr || legend.isEmpty())
            return;

        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.0f));

        for (auto& row : s->getRows())
        {
            // A tall row (the inserts) is named at its top, the others at their middle
            auto y = row.y.getLength() > 40 ? row.y.getStart() + 4 : row.y.getStart() + (row.y.getLength() - 12) / 2;
            g.drawText (row.name, legend.getX() + 10, s->getY() + y, legend.getWidth() - 12, 12, juce::Justification::centredLeft, true);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        legend = strips.isEmpty() && master == nullptr ? juce::Rectangle<int>() : r.removeFromLeft (legendWidth);

        if (master != nullptr)
        {
            master->setBounds (r.removeFromRight (MixerStrip::width).withTrimmedBottom (viewport.getScrollBarThickness()));
            r.removeFromRight (3);
        }

        viewport.setBounds (r);
        layout();
    }

private:
    static constexpr int legendWidth = 52;

    EditViewState& viewState;
    juce::Viewport viewport;
    juce::Component content;
    juce::Rectangle<int> legend;
    juce::OwnedArray<MixerStrip> strips;
    std::unique_ptr<MixerStrip> master;
    te::Track::Ptr lastFocused;
    std::set<te::EditItemID> lastCollapsed;

    void rebuild()
    {
        auto scroll = viewport.getViewPositionX();
        strips.clear();
        master.reset();

        for (auto t : te::getAllTracks (viewState.edit))
        {
            if (t->isMasterTrack() || ! (t->isAudioTrack() || t->isFolderTrack()) || EditViewState::isTrackHidden (*t)
                 || viewState.isHiddenByCollapsedGroup (*t))
                continue;

            auto* s = strips.add (new MixerStrip (viewState, *t));
            s->onShowDevices = [this] { if (onShowDevices) onShowDevices(); };
            content.addAndMakeVisible (s);
        }

        if (auto mt = viewState.edit.getMasterTrack())
        {
            master = std::make_unique<MixerStrip> (viewState, *mt);
            master->onShowDevices = [this] { if (onShowDevices) onShowDevices(); };
            addAndMakeVisible (*master);
        }

        // Every strip gets the same rows, so the faders line up
        int inserts = master != nullptr ? master->getNumInserts() : 0;
        for (auto* s : strips)
            inserts = juce::jmax (inserts, s->getNumInserts());

        auto rows = juce::jlimit (4, 8, inserts + 1);
        auto buses = Mixing::getReturnBuses (viewState.edit).size();
        auto sendRows = (buses + 1) / 2;

        for (auto* s : strips)
            s->setRows (rows, sendRows);

        if (master != nullptr)
            master->setRows (rows, sendRows);

        resized();
        viewport.setViewPosition (scroll, 0);
    }

    void layout()
    {
        // Room is kept for the scrollbar whether it shows or not, so every strip ends where the master does
        auto h = juce::jmax (0, viewport.getHeight() - viewport.getScrollBarThickness());
        int x = 0;

        for (auto* s : strips)
        {
            s->setBounds (x, 0, MixerStrip::width, h);
            x += MixerStrip::width;
        }

        content.setSize (juce::jmax (x, viewport.getMaximumVisibleWidth()), h);
    }

    /** Keeps the focused track's strip in view. */
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        // A closed group is one strip
        if (viewState.collapsedGroups != lastCollapsed)
        {
            lastCollapsed = viewState.collapsedGroups;
            triggerAsyncUpdate();
        }

        auto focused = viewState.focusedTrack.get();

        if (focused == lastFocused.get())
            return repaint();

        lastFocused = focused;

        for (auto* s : strips)
        {
            if (s->getTrack() == focused)
            {
                auto view = viewport.getViewArea();

                if (s->getX() < view.getX() || s->getRight() > view.getRight())
                    viewport.setViewPosition (juce::jmax (0, s->getX() - MixerStrip::width), 0);
            }

            s->repaint();
        }
    }

    void handleAsyncUpdate() override { rebuild(); }

    static bool isStructural (const juce::ValueTree& c)
    {
        return te::TrackList::isTrack (c) || c.hasType (te::IDs::PLUGIN);
    }

    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree& c) override            { if (isStructural (c)) triggerAsyncUpdate(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree& c, int) override     { if (isStructural (c)) triggerAsyncUpdate(); }
    void valueTreeChildOrderChanged (juce::ValueTree& p, int, int) override             { if (p.hasType (te::IDs::EDIT) || p.hasType (te::IDs::FOLDERTRACK)) triggerAsyncUpdate(); }

    void valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id) override
    {
        if ((te::TrackList::isTrack (v) && (id == te::IDs::name || id == te::IDs::colour || id == EditViewState::hiddenProperty))
             || (v.hasType (te::IDs::PLUGIN) && id == te::IDs::name))
            triggerAsyncUpdate();
    }
};

} // namespace elsewhere
