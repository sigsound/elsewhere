// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditSongWriter.h"
#include "../Values.h"

namespace elsewhere
{
/**
    One of a device's controls as the views work it: known by its device's id and its own id
    (as the song keeps its value), read from the song, and changed on the song, a gesture (a
    drag, a click) at a time, each one step to undo.

    While the devices that play are still made by Tracktion (until 15h), it finds Tracktion's
    parameter for the control to learn its range and how its value reads, to hear where it is
    as it plays (automation and modulation included), and to set the device playing; what's
    still Tracktion's (MIDI mapping, modulation, recording automation, until 15f-9c-5b-3 and
    15g) gets it from tracktion().
*/
class SongControl
{
public:
    SongControl() = default;

    /** The control `id` of the device (or modulator) `device` in the edit; empty if there's none. */
    SongControl (te::Edit& edit, uint64_t device, const std::string& id)
    {
        for (auto* p : edit.getAllAutomatableParams (true))
            if (ownerOf (*p) == device && p->paramID.toStdString() == id)
                param = p;
    }

    /** The control Tracktion's parameter is for (for the mixer's, until 15f-9c-5b-4). */
    explicit SongControl (te::AutomatableParameter& p) : param (&p) {}

    bool exists() const noexcept                    { return param != nullptr; }
    explicit operator bool() const noexcept         { return exists(); }
    bool operator== (const SongControl& o) const    { return param == o.param; }

    /** Its device's (or modulator's) id and its own. */
    uint64_t device() const                         { return ownerOf (*param); }
    std::string id() const                          { return param->paramID.toStdString(); }

    juce::String name() const                       { return param->getParameterName(); }
    juce::String label() const                      { return param->getLabel(); }
    juce::NormalisableRange<float> range() const    { return param->valueRange; }
    std::optional<float> defaultValue() const       { return param->getDefaultValue(); }
    juce::String text (float v) const               { return param->valueToString (v); }
    juce::String currentText() const                { return param->getCurrentValueAsString(); }

    /** Where it's set, as the song keeps it (automation included, modulation not): one the
        song can keep but has no value for is at its default (whatever Tracktion's parameter
        last had: after an undo takes away automation and a move together, it keeps the move);
        a control the song doesn't keep a value for (a hosted plug-in's) as its device has it. */
    float value() const
    {
        if (auto* stored = engine::edits::storedValueOf (*param))
            if (auto* node = engine::EditSongWriter (param->getEdit()).nodeFor (stored->getValueTree()))
            {
                if (const auto property = stored->getPropertyID().toString().toStdString(); node->has (property))
                    return (float) engine::Values::getDouble (*node, property, param->getCurrentBaseValue());

                if (const auto d = param->getDefaultValue())
                    return *d;
            }

        return param->getCurrentBaseValue();
    }

    /** Where it is as it plays now: automation and modulation included. */
    float current() const                           { return param->getCurrentValue(); }

    /** A gesture (a drag, a click) starts, on its own step to undo, named for the control
        unless it's given a name; it ends with end(). */
    void beginStep (const juce::String& undoName = {}) const
    {
        param->getEdit().getUndoManager().beginNewTransaction (undoName.isNotEmpty() ? undoName : "Change " + name());
        begin();
    }

    /** A gesture starts as part of whatever step is under way (a preset loading, say). */
    void begin() const                              { param->parameterChangeGestureBegin(); }    // (recording automation is Tracktion's until 15g)
    void end() const                                { param->parameterChangeGestureEnd(); }

    /** Sets it: within its range and steps, kept on the song, and the device playing told. */
    void set (float v) const
    {
        auto& p = *param;
        const auto r = p.getValueRange();
        auto kept = p.snapToState (r.clipValue (v));

        // (what Tracktion's parameter keeps, when something modulates it)
        if (const auto modifier = p.getCurrentModifierValue(); modifier != 0.0f)
            kept = p.snapToState (r.clipValue (kept + modifier));

        if (kept != p.getCurrentValue())
            if (auto* stored = engine::edits::storedValueOf (p))
            {
                engine::EditSongWriter w (p.getEdit());

                if (auto* node = w.nodeFor (stored->getValueTree()))
                    engine::song::setProperty (w, *node, stored->getPropertyID().toString().toStdString(),
                                               engine::toText (juce::var (kept)));
            }

        p.setParameter (v, juce::sendNotification);
    }

    /** One change, a gesture of its own, as part of whatever step is under way. */
    void change (float v) const
    {
        begin();
        set (v);
        end();
    }

    /** One change, on its own step to undo (a click on a button). */
    void changeAsStep (float v, const juce::String& undoName = {}) const
    {
        beginStep (undoName);
        set (v);
        end();
    }

    void setNormalised (float n) const              { set (param->valueRange.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, n))); }

    /** Tracktion's parameter, for what's still Tracktion's (see above). */
    te::AutomatableParameter& tracktion() const     { return *param; }

private:
    te::AutomatableParameter::Ptr param;

    static uint64_t ownerOf (const te::AutomatableParameter& p)
    {
        if (auto* d = p.getPlugin())
            return d->itemID.getRawID();

        return p.getOwnerID().getRawID();
    }
};

} // namespace elsewhere
