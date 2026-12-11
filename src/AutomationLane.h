// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Mixing.h"
#include "Theme.h"
#include "engine/SongEdits.h"
#include "engine/adapters/SongState.h"

namespace elsewhere
{
//==============================================================================
namespace Automation
{
    /** Every automatable parameter on a track, grouped for a popup menu. */
    inline void addParameterItems (juce::PopupMenu& m, te::Track& track, std::function<void (te::AutomatableParameter&)> choose)
    {
        auto addParam = [&choose] (juce::PopupMenu& menu, te::AutomatableParameter* p, const juce::String& label)
        {
            auto ptr = te::AutomatableParameter::Ptr (p);
            menu.addItem (label + (p->hasAutomationPoints() ? "  \xe2\x80\xa2" : ""), [ptr, choose] { choose (*ptr); });
        };

        if (auto vp = Mixing::findVolume (track))
        {
            addParam (m, vp->volParam.get(), "Volume");
            addParam (m, vp->panParam.get(), "Pan");
        }

        for (auto p : track.pluginList)
        {
            if (auto send = dynamic_cast<te::AuxSendPlugin*> (p))
            {
                addParam (m, send->gain.get(), "Send " + Mixing::busLetter (send->getBusNumber()));
                continue;
            }

            if (dynamic_cast<te::LevelMeterPlugin*> (p) != nullptr || p == Mixing::findVolume (track)
                 || dynamic_cast<te::AuxReturnPlugin*> (p) != nullptr)
                continue;

            juce::PopupMenu sub;
            for (auto param : p->getAutomatableParameters())
                addParam (sub, param, param->getParameterName());

            if (sub.getNumItems() > 0)
                m.addSubMenu (p->getName(), sub);
        }
    }

    inline te::AutomatableParameter* getDefaultParameter (te::Track& track)
    {
        // Prefer a parameter that already has automation
        for (auto p : track.getAllAutomatableParams())
            if (p->hasAutomationPoints())
                return p;

        if (auto vp = Mixing::findVolume (track))
            return vp->volParam.get();

        return nullptr;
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

    te::AutomatableParameter* getParam() const   { return viewState.parameterFor (te::EditItemID::fromRawID (trackId)); }

    /** The song's curve for the parameter a track's lane shows (on its device, by ids), or
        null if it has no points yet. */
    static const engine::Node* curveOf (engine::OpenSong& song, const EditViewState& vs, uint64_t trackId)
    {
        auto it = vs.automationLanes.find (te::EditItemID::fromRawID (trackId));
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
        auto param = getParam();
        auto* track = song.track (trackId);

        if (param == nullptr || track == nullptr)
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
            auto y = valueToY (param->getCurrentValue());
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
                auto y = valueToY (reader.valueAt (automation, t.inSeconds()));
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
            g.drawText (param->valueToString (automation.points[(size_t) draggingIndex].value),
                        juce::Rectangle<float> (pt.x + 6.0f, juce::jlimit (0.0f, (float) getHeight() - 14.0f, pt.y - 16.0f), 90.0f, 14.0f).toNearestInt(),
                        juce::Justification::centredLeft);
        }

        g.setColour (Colours::outline);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        auto param = getParam();
        if (param == nullptr)
            return;

        song.newStep ("Edit automation");
        draggingIndex = findPointNear (e.position);

        if (draggingIndex < 0)
        {
            auto time = viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) e.x), e.mods.isCommandDown()));
            const auto value = yToValue ((float) e.y);

            if (auto* curve = curveOf (song, viewState, trackId))
                song.change ({}, [&] (engine::song::Writer& w) { draggingIndex = (int) engine::song::addPoint (w, *curve, time.inSeconds(), value, 0.0f); });
            else    // the parameter's first point starts its curve, Tracktion's way (until 15f-9c-5)
                draggingIndex = engine::edits::addPoint (param->getCurve(), time, value, 0.0f);
        }

        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        auto param = getParam();
        auto* curve = curveOf (song, viewState, trackId);

        if (param == nullptr || curve == nullptr || draggingIndex < 0)
            return;

        auto time = viewState.beatToTime (viewState.snapBeat (viewState.xToBeat ((float) e.x), e.mods.isCommandDown()));
        const auto value = param->getValueRange().clipValue (param->snapToState (yToValue ((float) e.y)));
        song.change ({}, [&] (engine::song::Writer& w) { draggingIndex = engine::song::movePoint (w, *curve, draggingIndex, time.inSeconds(), value, false); });
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        draggingIndex = -1;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        auto param = getParam();
        auto* curve = curveOf (song, viewState, trackId);

        if (param == nullptr || curve == nullptr)
            return;

        auto index = findPointNear (e.position);

        if (index >= 0)
        {
            song.newStep ("Delete automation point");

            // The last point takes the curve out with it, as Tracktion's parameter expects (until 15f-9c-5)
            if (automationNow().points.size() <= 1)
                engine::edits::removePoint (param->getCurve(), index);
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

    juce::Rectangle<float> valueArea() const    { return getLocalBounds().toFloat().reduced (0.0f, 5.0f); }

    float valueToY (float v) const
    {
        auto param = getParam();
        auto range = param != nullptr ? param->getValueRange() : juce::Range<float> (0.0f, 1.0f);
        auto norm = range.getLength() > 0.0f ? (v - range.getStart()) / range.getLength() : 0.0f;
        auto a = valueArea();
        return a.getBottom() - juce::jlimit (0.0f, 1.0f, norm) * a.getHeight();
    }

    float yToValue (float y) const
    {
        auto param = getParam();
        auto range = param != nullptr ? param->getValueRange() : juce::Range<float> (0.0f, 1.0f);
        auto a = valueArea();
        auto norm = juce::jlimit (0.0f, 1.0f, (a.getBottom() - y) / a.getHeight());
        return range.getStart() + norm * range.getLength();
    }

    juce::Point<float> getPointPosition (const engine::Automation& automation, int index) const
    {
        if (index < 0 || index >= (int) automation.points.size())
            return {};

        auto& p = automation.points[(size_t) index];
        return { viewState.timeToX (te::TimePosition::fromSeconds (p.time)), valueToY (p.value) };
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
            auto* t = song.tracktionTrack (trackId);

            if (t == nullptr)
                return;

            juce::PopupMenu m;
            Automation::addParameterItems (m, *t, [this] (te::AutomatableParameter& p)
            {
                viewState.automationLanes[itemId()] = EditViewState::choiceOf (p);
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

    te::AutomatableParameter* getParam() const   { return viewState.parameterFor (itemId()); }

    /** Deletes all the shown parameter's automation, as the Clear button does. */
    void clear()
    {
        if (auto* curve = AutomationLane::curveOf (song, viewState, trackId))
            song.change ("Clear automation", [&] (engine::song::Writer& w) { engine::song::clearPoints (w, *curve); });
    }

    void refresh()
    {
        if (auto p = getParam())
        {
            auto* track = song.tracktionTrack (trackId);
            auto owner = p->getPlugin();
            auto label = p->getParameterName();

            if (owner != nullptr && track != nullptr && owner != Mixing::findVolume (*track) && dynamic_cast<te::AuxSendPlugin*> (owner) == nullptr)
                label = owner->getName() + ": " + label;
            else if (auto send = dynamic_cast<te::AuxSendPlugin*> (owner))
                label = "Send " + Mixing::busLetter (send->getBusNumber());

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

    te::EditItemID itemId() const   { return te::EditItemID::fromRawID (trackId); }
};

} // namespace elsewhere
