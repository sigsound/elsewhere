// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Mixing.h"
#include "Theme.h"
#include "engine/SongEdits.h"
#include "engine/adapters/SongState.h"
#include "engine/adapters/SongDevice.h"
#include "engine/adapters/SongMixer.h"

namespace elsewhere
{
//==============================================================================
namespace Automation
{
    /** Whether a control (on its device, by ids) has points in the song. */
    inline bool hasPoints (engine::OpenSong& song, uint64_t device, const std::string& param)
    {
        if (auto* d = SongDevice::find (song.root(), device))
            for (size_t i = 0; i < d->numChildren(); ++i)
                if (auto& c = d->child (i); c.hasType ("AUTOMATIONCURVE") && c.get ("paramID") == param)
                    return ! engine::song::automationOf (c).points.empty();

        return false;
    }

    /** A track's devices as the menu lists them, in the chain's order (the master's are the
        song's master devices), with its fader. */
    inline std::vector<const engine::Node*> devicesFor (engine::OpenSong& song, const engine::Node& track)
    {
        const auto* list = track.hasType ("MASTERTRACK") ? song.root().firstChild ("MASTERPLUGINS") : &track;
        return list != nullptr ? engine::song::devicesOf (*list) : std::vector<const engine::Node*> {};
    }

    /** Every control on one of the song's tracks that can be automated, by ids, grouped for a
        popup menu: its fader's volume and pan (not the master's), its sends' levels, and each other device's
        controls (a dot after one that has automation). */
    inline void addParameterItems (juce::PopupMenu& m, engine::OpenSong& song, uint64_t trackId,
                                   std::function<void (EditViewState::AutomationChoice)> choose)
    {
        auto* track = song.track (trackId);

        if (track == nullptr)
            return;

        auto add = [&] (juce::PopupMenu& menu, const SongControl& control, const juce::String& label)
        {
            const EditViewState::AutomationChoice choice { control.device(), juce::String (control.id()) };
            menu.addItem (label + (hasPoints (song, choice.device, control.id()) ? "  \xe2\x80\xa2" : ""), [choice, choose] { choose (choice); });
        };

        // (not the master's fader: its lane would look for the curve on the track)
        const auto master = track->hasType ("MASTERTRACK");
        const auto fader = master ? (uint64_t) 0 : SongMixer::faderOf (song, trackId);

        if (fader != 0)
        {
            if (auto v = SongMixer::volumeOf (song, trackId)) add (m, v, "Volume");
            if (auto p = SongMixer::panOf (song, trackId))    add (m, p, "Pan");
        }

        for (auto* d : devicesFor (song, *track))
        {
            const auto id = (uint64_t) engine::Values::getInt (*d, "id", 0);
            const auto type = d->get ("type");

            if (type == "auxsend")
            {
                if (SongControl level (song.tracktionEdit(), id, "send level"); level)
                    add (m, level, "Send " + Mixing::busLetter (engine::Values::getInt (*d, "busNum", 0)));

                continue;
            }

            if (type == "level" || type == "auxreturn" || id == fader)
                continue;

            const SongDevice device (song, id);
            juce::PopupMenu sub;

            for (auto& control : device.controls())
                add (sub, control, control.name());

            if (sub.getNumItems() > 0)
                m.addSubMenu (device.name(), sub);
        }
    }

    /** The control a track's automation lane starts on: the first in its chain that has
        automation, or else its fader's volume (not the master's; none if it has neither). */
    inline std::optional<EditViewState::AutomationChoice> defaultChoice (engine::OpenSong& song, uint64_t trackId)
    {
        auto* track = song.track (trackId);

        if (track == nullptr)
            return {};

        for (auto* d : devicesFor (song, *track))
            for (auto& control : SongDevice (song, (uint64_t) engine::Values::getInt (*d, "id", 0)).controls())
                if (hasPoints (song, control.device(), control.id()))
                    return EditViewState::AutomationChoice { control.device(), juce::String (control.id()) };

        if (! track->hasType ("MASTERTRACK"))
            if (auto v = SongMixer::volumeOf (song, trackId))
                return EditViewState::AutomationChoice { v.device(), juce::String (v.id()) };

        return {};
    }
}

//==============================================================================
/** Draws and edits a parameter's automation curve along the timeline. Holds its track by id
    and reads the curve's points from the song; moving, adding and deleting points are song
    edits. The parameter itself (its range, and the curve it starts when it gets its first
    point) is Tracktion's device's, found by id, until 15f-9c-5. */
class AutomationLane : public juce::Component, private engine::OpenSong::Listener, private juce::Timer
{
public:
    AutomationLane (EditViewState& evs, uint64_t track) : viewState (evs), song (evs.song()), trackId (track)
    {
        song.addListener (this);
        startTimerHz (20);
    }

    ~AutomationLane() override  { song.removeListener (this); }

    /** The control the lane shows (found again when the choice changes or its device goes,
        or comes back as another). */
    SongControl getControl() const
    {
        auto it = viewState.automationLanes.find (trackId);

        if (it == viewState.automationLanes.end())
            return {};

        if (! (cachedChoice == it->second) || ! cached.isCurrent())
        {
            cached = viewState.controlFor (trackId);
            cachedChoice = it->second;
        }

        return cached;
    }

    /** The song's curve for the parameter a track's lane shows (on its device, by ids), or
        null if it has no points yet. */
    static const engine::Node* curveOf (engine::OpenSong& song, const EditViewState& vs, uint64_t trackId)
    {
        auto it = vs.automationLanes.find (trackId);
        auto* track = song.track (trackId);

        if (it == vs.automationLanes.end() || track == nullptr)
            return nullptr;

        const auto deviceId = std::to_string (it->second.device);
        const auto param = it->second.param.toStdString();
        const engine::Node* found = nullptr;

        track->visit ([&] (const engine::Node& n)
        {
            if (found == nullptr && n.hasType ("AUTOMATIONCURVE") && n.get ("paramID") == param
                 && n.parent() != nullptr && n.parent()->hasType ("PLUGIN") && n.parent()->get ("id") == deviceId)
                found = &n;
        });

        return found;
    }

    /** For tests: where each point is drawn. */
    std::vector<juce::Point<float>> getPointPositions() const
    {
        std::vector<juce::Point<float>> out;
        const auto automation = automationNow();

        for (int i = 0; i < (int) automation.points.size(); ++i)
            out.push_back (getPointPosition (automation, i));

        return out;
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background.darker (0.15f));
        const auto control = getControl();
        auto* track = song.track (trackId);

        if (! control || track == nullptr)
            return;

        auto colour = Theme::ofTrack (*track);
        const auto automation = automationNow();
        auto num = (int) automation.points.size();

        // Grid lines at 25% steps
        g.setColour (Colours::gridLine);
        for (int i = 1; i < 4; ++i)
            g.drawHorizontalLine (juce::roundToInt (valueArea().getY() + valueArea().getHeight() * (float) i / 4.0f), 0.0f, (float) getWidth());

        if (num == 0)
        {
            // Flat line at the current value
            auto y = valueToY (control.current());
            g.setColour (colour.withAlpha (0.5f));
            g.drawHorizontalLine (juce::roundToInt (y), 0.0f, (float) getWidth());
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (11.0f));
            g.drawText ("Click to add automation points", getLocalBounds().reduced (8, 4), juce::Justification::topLeft);
        }
        else
        {
            // Sample the curve across the visible width so curves/shapes draw correctly
            juce::Path p;
            for (int x = 0; x <= getWidth(); x += 2)
            {
                auto t = viewState.xToTime ((float) x);
                auto y = valueToY (reader.valueAt (automation, t));
                if (x == 0) p.startNewSubPath ((float) x, y); else p.lineTo ((float) x, y);
            }

            juce::Path fill (p);
            fill.lineTo ((float) getWidth(), (float) getHeight());
            fill.lineTo (0.0f, (float) getHeight());
            fill.closeSubPath();
            g.setColour (colour.withAlpha (0.12f));
            g.fillPath (fill);

            g.setColour (colour);
            g.strokePath (p, juce::PathStrokeType (1.5f));

            for (int i = 0; i < num; ++i)
            {
                auto pt = getPointPosition (automation, i);
                g.setColour (i == draggingIndex ? Colours::text : colour.brighter (0.3f));
                g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre (pt));
                g.setColour (Colours::panelDark);
                g.drawEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre (pt), 1.0f);
            }
        }

        // Value readout while dragging
        if (draggingIndex >= 0 && draggingIndex < num)
        {
            auto pt = getPointPosition (automation, draggingIndex);
            g.setColour (Colours::text);
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (control.text (automation.points[(size_t) draggingIndex].value),
                        juce::Rectangle<float> (pt.x + 6.0f, juce::jlimit (0.0f, (float) getHeight() - 14.0f, pt.y - 16.0f), 90.0f, 14.0f).toNearestInt(),
                        juce::Justification::centredLeft);
        }

        g.setColour (Colours::outline);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto control = getControl();
        if (! control)
            return;

        song.newStep ("Edit automation");
        draggingIndex = findPointNear (e.position);

        if (draggingIndex < 0)
        {
            auto time = viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) e.x), e.mods.isCommandDown()));
            const auto value = yToValue ((float) e.y);

            if (auto* curve = curveOf (song, viewState, trackId))
                song.change ({}, [&] (engine::song::Writer& w) { draggingIndex = (int) engine::song::addPoint (w, *curve, time, value, 0.0f); });
            else    // the control's first point starts its curve
                draggingIndex = control.addPoint (time, value);
        }

        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto control = getControl();
        auto* curve = curveOf (song, viewState, trackId);

        if (! control || curve == nullptr || draggingIndex < 0)
            return;

        auto time = viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) e.x), e.mods.isCommandDown()));
        const auto value = control.snap (yToValue ((float) e.y));
        song.change ({}, [&] (engine::song::Writer& w) { draggingIndex = engine::song::movePoint (w, *curve, draggingIndex, time, value, false); });
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        draggingIndex = -1;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const auto control = getControl();
        auto* curve = curveOf (song, viewState, trackId);

        if (! control || curve == nullptr)
            return;

        auto index = findPointNear (e.position);

        if (index >= 0)
        {
            song.newStep ("Delete automation point");

            // The last point takes the curve out with it
            if (automationNow().points.size() <= 1)
                control.removePoint (index);
            else
                song.change ({}, [&] (engine::song::Writer& w) { engine::song::removePoint (w, *curve, (size_t) index); });

            draggingIndex = -1;
            repaint();
        }
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t trackId;
    int draggingIndex = -1;
    mutable SongControl cached;
    mutable EditViewState::AutomationChoice cachedChoice;

    juce::Rectangle<float> valueArea() const    { return getLocalBounds().toFloat().reduced (0.0f, 5.0f); }

    float valueToY (float v) const
    {
        const auto control = getControl();
        auto range = control ? control.valueRange() : juce::Range<float> (0.0f, 1.0f);
        auto norm = range.getLength() > 0.0f ? (v - range.getStart()) / range.getLength() : 0.0f;
        auto a = valueArea();
        return a.getBottom() - juce::jlimit (0.0f, 1.0f, norm) * a.getHeight();
    }

    float yToValue (float y) const
    {
        const auto control = getControl();
        auto range = control ? control.valueRange() : juce::Range<float> (0.0f, 1.0f);
        auto a = valueArea();
        auto norm = juce::jlimit (0.0f, 1.0f, (a.getBottom() - y) / a.getHeight());
        return range.getStart() + norm * range.getLength();
    }

    juce::Point<float> getPointPosition (const engine::Automation& automation, int index) const
    {
        if (index < 0 || index >= (int) automation.points.size())
            return {};

        auto& p = automation.points[(size_t) index];
        return { viewState.timeToX (p.time), valueToY (p.value) };
    }

    /** The lane's automation as the song has it (in seconds: a track's controls keep theirs in
        time). */
    engine::Automation automationNow() const
    {
        if (auto* curve = curveOf (song, viewState, trackId))
            return engine::song::automationOf (*curve);

        return {};
    }

    mutable engine::AutomationReader reader;

    int findPointNear (juce::Point<float> pos) const
    {
        const auto automation = automationNow();

        for (int i = (int) automation.points.size(); --i >= 0;)
            if (getPointPosition (automation, i).getDistanceFrom (pos) < 6.0f)
                return i;

        return -1;
    }

    void songChanged (const engine::Op&) override   { repaint(); }
    void songReset() override                       { repaint(); }

    void timerCallback() override
    {
        // Repaint while automation might be recording or the value is moving
        if (Playback (song.tracktionEdit()).isPlaying() || isMouseButtonDown())
            repaint();
    }
};

//==============================================================================
/** Left part of an automation row: which parameter is shown. Holds its track by id; the
    parameters to choose from are Tracktion's devices', until 15f-9c-5. */
class AutomationLaneHeader : public juce::Component
{
public:
    AutomationLaneHeader (EditViewState& evs, uint64_t track) : viewState (evs), song (evs.song()), trackId (track)
    {
        paramButton.onClick = [this]
        {
            juce::PopupMenu m;
            Automation::addParameterItems (m, song, trackId, [this] (EditViewState::AutomationChoice choice)
            {
                viewState.automationLanes[itemId()] = choice;
                viewState.sendChangeMessage();
            });
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&paramButton));
        };
        paramButton.setColour (juce::TextButton::buttonColourId, Colours::panelDark);
        addAndMakeVisible (paramButton);

        clearButton.setTooltip ("Delete all automation for this parameter");
        clearButton.onClick = [this] { clear(); };
        addAndMakeVisible (clearButton);
        refresh();
    }

    SongControl getControl() const      { return viewState.controlFor (itemId()); }

    /** Deletes all the shown parameter's automation, as the Clear button does. */
    void clear()
    {
        if (auto* curve = AutomationLane::curveOf (song, viewState, trackId))
            song.change ("Clear automation", [&] (engine::song::Writer& w) { engine::song::clearPoints (w, *curve); });
    }

    void refresh()
    {
        const auto control = getControl();
        auto* track = song.track (trackId);

        if (control && track != nullptr)
        {
            const SongDevice device (song, control.device());
            auto* owner = device.node();
            auto label = control.name();

            // (the master's fader isn't one of its devices, so it's named with its device)
            const auto* fader = engine::OpenSong::isMaster (*track) ? nullptr : engine::song::faderOf (song.root(), *track);

            if (owner != nullptr && owner != fader && owner->get ("type") != "auxsend")
                label = device.name() + ": " + label;
            else if (owner != nullptr && owner->get ("type") == "auxsend")
                label = "Send " + Mixing::busLetter (engine::Values::getInt (*owner, "busNum", 0));

            paramButton.setButtonText (label);
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::lift (Colours::panelDark, 0.03f));
        g.setColour (Colours::outline);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    void resized() override
    {
        auto* t = song.track (trackId);
        auto r = getLocalBounds().reduced (6, 6).withTrimmedLeft ((t != nullptr ? engine::OpenSong::depthOf (*t) : 0) * 12 + 6);
        auto top = r.removeFromTop (20);
        clearButton.setBounds (top.removeFromRight (40));
        top.removeFromRight (4);
        paramButton.setBounds (top);
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t trackId;
    juce::TextButton paramButton, clearButton { "Clear" };

    uint64_t itemId() const         { return trackId; }
};

} // namespace elsewhere
