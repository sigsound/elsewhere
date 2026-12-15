// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ModulatorControls.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

namespace elsewhere::engine::ModulatorControls
{
namespace
{
    using Controls = std::vector<std::unique_ptr<Parameter>>;

    // A continuous control's value, to three places
    std::string threePlaces (float v)
    {
        char text[32];
        std::snprintf (text, sizeof (text), "%.3f", (double) v);
        return text;
    }

    // A skew that puts `centre` halfway along the control
    float skewForCentre (float start, float end, float centre)
    {
        return std::log (0.5f) / std::log ((centre - start) / (end - start));
    }

    // A control that steps through named settings (the first at `start`, the last at `end`)
    std::unique_ptr<Parameter> choice (std::string id, std::string name, float defaultValue, float start, float end,
                                       std::vector<std::string> names)
    {
        return std::make_unique<Parameter> (std::move (id), std::move (name), defaultValue, Parameter::Range { start, end },
                                            [start, end, names] (float v) -> std::string
                                            {
                                                const auto last = (float) names.size() - 1.0f;
                                                const auto state = (int) std::floor ((v - start) / (end - start) * last + 0.5f);
                                                return state >= 0 && state < (int) names.size() ? names[(size_t) state] : std::string();
                                            });
    }

    // A continuous control, its middle at `centre`, its units `units`
    std::unique_ptr<Parameter> knob (std::string id, std::string name, float defaultValue, float start, float end,
                                     float interval, float centre, std::string units)
    {
        auto p = std::make_unique<Parameter> (std::move (id), std::move (name), defaultValue,
                                              Parameter::Range { start, end, interval, skewForCentre (start, end, centre), false },
                                              [interval] (float v)
                                              {
                                                  return interval == 1.0f ? std::to_string ((int) std::lround (v)) : threePlaces (v);
                                              });

        if (! units.empty())
            p->setLabel ([units] { return units; });

        return p;
    }

    std::unique_ptr<Parameter> onOff()
    {
        return choice ("enabled", "Enabled", 1.0f, 0.0f, 1.0f, { "Disabled", "Enabled" });
    }

    Controls lfo()
    {
        Controls c;
        c.push_back (onOff());
        c.push_back (choice ("wave", "Wave", 0.0f, 0.0f, 10.0f,
                             { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "4 Steps Up", "4 Steps Down",
                               "8 Steps Up", "8 Steps Down", "Random", "Noise" }));
        c.push_back (choice ("syncType", "Sync type", 0.0f, 0.0f, 2.0f, { "Free", "Transport", "Note" }));
        c.push_back (knob ("rate", "Rate", 1.0f, 0.01f, 50.0f, 0.0f, 1.0f, {}));
        c.push_back (choice ("rateType", "Rate Type", 3.0f, 0.0f, 21.0f,
                             { "Hertz", "4 Bars", "2 Bars", "1 Bar", "1/2 T", "1/2", "1/2 D", "1/4 T", "1/4", "1/4 D",
                               "1/8 T", "1/8", "1/8 D", "1/16 T", "1/16", "1/16 D", "1/32 T", "1/32", "1/32 D",
                               "1/64 T", "1/64", "1/64 D" }));
        c.push_back (knob ("depth", "Depth", 1.0f, 0.0f, 1.0f, 0.0f, 0.5f, {}));
        c.push_back (choice ("biopolar", "Bipolar", 0.0f, 0.0f, 1.0f, { "Uni-polar", "Bi-polar" }));
        c.push_back (knob ("phase", "Phase", 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, {}));
        c.push_back (knob ("offset", "Offset", 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, {}));
        return c;
    }

    Controls envelopeFollower()
    {
        Controls c;
        c.push_back (onOff());
        c.push_back (knob ("gainDb", "Gain", 0.0f, -20.0f, 20.0f, 0.001f, 0.0f, "dB"));
        c.push_back (knob ("attack", "Attack", 100.0f, 1.0f, 5000.0f, 0.0f, 50.0f, "ms"));
        c.push_back (knob ("hold", "Hold", 0.0f, 0.0f, 5000.0f, 0.0f, 50.0f, "ms"));
        c.push_back (knob ("release", "Release", 500.0f, 1.0f, 5000.0f, 0.0f, 50.0f, "ms"));
        c.push_back (knob ("depth", "Depth", 1.0f, -1.0f, 1.0f, 0.0f, 0.0f, {}));
        c.push_back (knob ("offset", "Offset", 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, {}));
        c.push_back (choice ("lowPassEnabled", "Low-pass Enabled", 0.0f, 0.0f, 1.0f, { "Disabled", "Enabled" }));
        c.push_back (choice ("highPassEnabled", "High-pass Enabled", 0.0f, 0.0f, 1.0f, { "Disabled", "Enabled" }));
        c.push_back (knob ("lowPassFrequency", "Low-pass Frequency", 2000.0f, 20.0f, 20000.0f, 0.0f, 700.0f, "Hz"));
        c.push_back (knob ("highPassFrequency", "High-pass Frequency", 500.0f, 20.0f, 20000.0f, 0.0f, 700.0f, "Hz"));
        return c;
    }
}

const std::vector<std::unique_ptr<Parameter>>& of (std::string_view kind)
{
    static const std::map<std::string, Controls, std::less<>> kinds = []
    {
        std::map<std::string, Controls, std::less<>> m;
        m["LFO"] = lfo();
        m["ENVELOPEFOLLOWER"] = envelopeFollower();
        return m;
    }();

    static const Controls none;
    auto it = kinds.find (kind);
    return it != kinds.end() ? it->second : none;
}

const Parameter* find (std::string_view kind, std::string_view control)
{
    for (auto& p : of (kind))
        if (p->getId() == control)
            return p.get();

    return nullptr;
}
}
