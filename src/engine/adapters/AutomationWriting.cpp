// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AutomationWriting.h"
#include "EditSongWriter.h"
#include "LivePlayback.h"
#include "OwnEngine.h"
#include "SongFromEdit.h"
#include "../SongEdits.h"
#include "../../Playback.h"

namespace elsewhere::engine
{
namespace
{
    std::map<te::Edit*, AutomationWriter*>& writers()
    {
        static std::map<te::Edit*, AutomationWriter*> w;
        return w;
    }

    AutomationWriter* writerFor (te::Edit& edit)
    {
        if (! isOwn())
            return nullptr;

        auto it = writers().find (&edit);
        return it != writers().end() ? it->second : nullptr;
    }

    double now()    { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

    // A control moved without a gesture is let go after this long with no change
    constexpr double pause = 0.5;
}

//==============================================================================
AutomationWriter::AutomationWriter (te::Edit& e) : edit (e)
{
    writers()[&edit] = this;
}

AutomationWriter::~AutomationWriter()
{
    stopTimer();
    stopListening();

    if (auto it = writers().find (&edit); it != writers().end() && it->second == this)
        writers().erase (it);
}

void AutomationWriter::setOn (bool shouldBeOn)
{
    if (on == shouldBeOn)
        return;

    if (! shouldBeOn)
        finishAll();

    on = shouldBeOn;

    // Tracktion's own writing stays off: the engine writes it
    edit.getAutomationRecordManager().setWritingAutomation (false);

    if (on)
    {
        listenToAll();
        startTimer (100);
    }
    else
    {
        stopTimer();
        stopListening();
    }
}

bool AutomationWriter::isHeld (uint64_t device, const std::string& control) const
{
    auto it = controls.find ({ device, control });
    return it != controls.end() && it->second.recorder.isHeld();
}

AutomationWriter::Key AutomationWriter::keyOf (const te::AutomatableParameter& p)
{
    const auto* d = p.getPlugin();
    return { d != nullptr ? d->itemID.getRawID() : p.getOwnerID().getRawID(), p.paramID.toStdString() };
}

void AutomationWriter::listenToAll()
{
    for (auto* p : edit.getAllAutomatableParams (true))
        if (std::find (listened.begin(), listened.end(), p) == listened.end())
        {
            p->addListener (this);
            listened.push_back (p);
            known[p] = p->getCurrentBaseValue();
        }
}

void AutomationWriter::stopListening()
{
    for (auto& p : listened)
        p->removeListener (this);

    listened.clear();
    controls.clear();
    known.clear();
}

std::optional<double> AutomationWriter::songTime() const
{
    if (clockForTests)
        return clockForTests();

    if (! edit.getTransport().isPlaying())
        return {};

    return Playback (edit).getPosition();
}

AutomationWriter::Control* AutomationWriter::playingControl (te::AutomatableParameter& p)
{
    if (! on || ! songTime())
        return nullptr;

    // Only a control the song keeps automation for in seconds
    if (p.getCurve().timeBase != te::AutomationCurve::TimeBase::time)
        return nullptr;

    auto& c = controls[keyOf (p)];
    c.param = &p;
    return &c;
}

void AutomationWriter::hold (const Key& key, bool held)
{
    juce::ignoreUnused (held);
    LivePlayback::controlHeldChanged (edit, key.first, key.second);
}

void AutomationWriter::parameterChangeGestureBegin (te::AutomatableParameter& p)
{
    if (auto* c = playingControl (p))
    {
        if (! c->recorder.isHeld())
            c->before = p.getCurrentBaseValue();

        c->gesture = true;
        c->lastChange = now();
        c->recorder.touch (*songTime(), p.getCurrentBaseValue());
        hold (keyOf (p), true);
    }
}

void AutomationWriter::parameterChanged (te::AutomatableParameter& p, float value)
{
    // Where it was before this change (heard after it's made)
    const auto it = known.find (&p);
    const auto previous = it != known.end() ? it->second : value;
    known[&p] = value;

    if (auto* c = playingControl (p))
    {
        const bool wasHeld = c->recorder.isHeld();

        if (! wasHeld)
            c->before = previous;

        c->lastChange = now();
        c->recorder.move (*songTime(), value);

        // A pass ended by the song looping back goes in now
        write (*c);

        if (! wasHeld)
            hold (keyOf (p), true);
    }
}

void AutomationWriter::parameterChangeGestureEnd (te::AutomatableParameter& p)
{
    auto it = controls.find (keyOf (p));

    if (it == controls.end() || ! it->second.recorder.isHeld())
        return;

    auto& c = it->second;
    c.gesture = false;
    c.recorder.release (songTime().value_or (0.0));
    write (c);
    hold (it->first, false);
}

void AutomationWriter::timerCallback()
{
    listenToAll();

    const bool playing = songTime().has_value();
    const auto t = now();

    for (auto& [key, c] : controls)
        if (c.recorder.isHeld() && (! playing || (! c.gesture && t - c.lastChange > pause)))
        {
            c.recorder.release (songTime().value_or (0.0));
            write (c);
            hold (key, false);
        }
}

void AutomationWriter::finishAll()
{
    for (auto& [key, c] : controls)
        if (c.recorder.isHeld())
        {
            c.recorder.release (songTime().value_or (0.0));
            write (c);
            hold (key, false);
        }
}

void AutomationWriter::write (Control& c)
{
    auto takes = c.recorder.takeFinished();

    if (takes.empty())
        return;

    auto& p = *c.param;
    auto& curve = p.getCurve();
    const auto range = p.getValueRange();
    const auto tolerance = 0.002f * (range.getEnd() - range.getStart());
    const bool stepped = p.isDiscrete();

    for (auto& take : takes)
    {
        // What's there as the song has it (Tracktion's copy of a curve an undo took out of
        // the song keeps its points)
        Automation existing;

        if (auto* node = EditSongWriter (edit).nodeFor (curve.state))
            existing = song::automationOf (*node);

        const auto points = withTake (existing, take, c.before, AutomationWriting::glideSeconds, tolerance, stepped);

        if (points.empty())
            continue;

        // A control with no automation yet is given its curve with its first point
        if (EditSongWriter (edit).nodeFor (curve.state) == nullptr)
            edits::addPoint (curve, te::TimePosition::fromSeconds (points[0].time), points[0].value, points[0].curve);

        EditSongWriter w (edit);

        if (auto* node = w.nodeFor (curve.state))
        {
            song::clearPoints (w, *node);

            if (auto* again = w.nodeFor (curve.state))
                for (auto& point : points)
                    song::addPoint (w, *again, point.time, point.value, point.curve);
        }

        ++passesWritten;
    }
}

//==============================================================================
namespace AutomationWriting
{
    bool isOn (te::Edit& edit)
    {
        if (auto* w = writerFor (edit))
            return w->isOn();

        return edit.getAutomationRecordManager().isWritingAutomation();
    }

    void setOn (te::Edit& edit, bool on)
    {
        if (auto* w = writerFor (edit))
            return w->setOn (on);

        edit.getAutomationRecordManager().setWritingAutomation (on);
    }

    bool isHeld (te::Edit& edit, uint64_t device, const std::string& control)
    {
        auto* w = writerFor (edit);
        return w != nullptr && w->isHeld (device, control);
    }

    void finishAll (te::Edit& edit)
    {
        if (auto* w = writerFor (edit))
            w->finishAll();
        else
            edit.getAutomationRecordManager().punchOut (false);
    }

    int getNumPassesWritten (te::Edit& edit)
    {
        auto* w = writerFor (edit);
        return w != nullptr ? w->getNumPassesWritten() : 0;
    }
}
}
