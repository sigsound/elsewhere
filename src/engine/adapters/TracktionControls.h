// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "ProcessorPlugin.h"

namespace elsewhere
{
/**
    Tracktion's parameters for a device's own controls (engine::Parameters), made to match
    them, while Tracktion still keeps the song: each made from the control's description (its
    id, name, default, range and how its value reads), keeping its value in the device's state
    under its id as projects have it, with the control following it. Automation, the views,
    undo and collaboration go through these until the song is the engine's.
*/
class TracktionControls
{
public:
    explicit TracktionControls (te::Plugin& p) : plugin (p) {}

    ~TracktionControls()
    {
        for (auto* e : controls)
            e->follow (nullptr);

        for (auto& p : made)
            p->reset();
    }

    /** Makes Tracktion's for one of the device's controls, made to match it. The control
        takes where it's set from the song (SongDevices), not from Tracktion's; Tracktion's
        hands its own value over only where it moves one (handOver()). */
    te::AutomatableParameter& add (engine::Parameter& control)
    {
        const auto id = str (control.getId());
        const auto& r = control.getRange();
        juce::NormalisableRange<float> range (r.start, r.end, r.interval, r.skew, r.symmetricSkew);

        auto p = std::make_unique<te::ParameterWithStateValue> (plugin, id, juce::Identifier (id), str (control.getName()), control.getDefault(), range,
                                                                [&control] (float v) { return str (control.toText (v)); },
                                                                [] (const juce::String& s) { return s.getFloatValue(); });
        control.set (p->getParameter().getCurrentBaseValue());     // (from then on as the song has it: SongDevices)
        controls.push_back (&control);
        made.push_back (std::move (p));
        return made.back()->getParameter();
    }

    /** Where Tracktion plays the device itself: each control where Tracktion has it now
        (automation and modulation included), for the block about to play; one where it's set
        goes back to where the song has it. */
    void handOver()
    {
        for (size_t i = 0; i < made.size(); ++i)
        {
            auto& p = made[i]->getParameter();
            const auto now = p.getCurrentValue();

            if (now != p.getCurrentBaseValue())
                controls[i]->setAutomated (now);
            else
                controls[i]->stopAutomating();
        }
    }

    size_t size() const noexcept                                    { return made.size(); }
    te::AutomatableParameter& operator[] (size_t i) const           { return made[i]->getParameter(); }

    /** The setting a parameter keeps its value in; null for one that isn't one of these. */
    juce::CachedValue<float>* storedValueOf (const te::AutomatableParameter& p) const
    {
        for (auto& m : made)
            if (m->parameter.get() == &p)
                return m->value.get();

        return nullptr;
    }

    /** Each set again from a saved state. */
    void restore (const juce::ValueTree& v)
    {
        for (auto& m : made)
            m->setFromValueTree (v);
    }

private:
    static juce::String str (const std::string& s)     { return juce::String::fromUTF8 (s.c_str()); }

    te::Plugin& plugin;
    std::vector<engine::Parameter*> controls;
    std::vector<std::unique_ptr<te::ParameterWithStateValue>> made;
};

} // namespace elsewhere
