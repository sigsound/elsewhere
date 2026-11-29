// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <JuceHeader.h>

namespace elsewhere
{
//==============================================================================
/** The Elsewhere mark (resources/Mark.svg), drawn as shapes so it's sharp at any size: one petal
    turned four ways round the centre, darker where the two pairs cross, and a dot in the middle.
    In the brand's violets, lighter ones on a dark background. */
namespace Mark
{
    /** The mark's own box, in its units (the SVG's viewBox). */
    inline const juce::Rectangle<float> box { -8.0f, 0.0f, 971.0f, 1041.0f };

    inline const juce::Path& petal()
    {
        static const juce::Path p = juce::Drawable::parseSVGPath (
            "M257.574,708.685C108.621,663.82 0,525.495 0,362C0,162.207 162.207,0 362,0C561.793,0 724,162.207 724,362"
            "C724,364.205 723.98,366.405 723.941,368.6C672.919,286.051 581.588,231 477.5,231C463.942,231 450.6,231.934 437.536,233.741"
            "C423.884,154.978 355.141,95 272.5,95C180.054,95 105,170.054 105,262.5C105,331.774 147.145,391.282 207.171,416.762"
            "C194.788,448.973 188,483.95 188,520.5C188,592.318 214.208,658.063 257.574,708.685Z"
            "M477.5,459C511.443,459 539,486.557 539,520.5C539,554.443 511.443,582 477.5,582C443.557,582 416,554.443 416,520.5"
            "C416,486.557 443.557,459 477.5,459Z");
        return p;
    }

    /** Two petals, opposite each other: turned by `degrees` and by 180 more. */
    inline juce::Path pair (float degrees)
    {
        juce::Path p;
        for (auto d : { degrees, degrees + 180.0f })
            p.addPath (petal(), juce::AffineTransform::rotation (juce::degreesToRadians (d), 477.5f, 520.5f));
        return p;
    }

    /** Draws the mark as large as fits in the area, centred. */
    inline void draw (juce::Graphics& g, juce::Rectangle<float> area, bool onDark)
    {
        const auto petals  = juce::Colour (onDark ? 0xff7d79d6 : 0xff5652a3);
        const auto crossed = juce::Colour (onDark ? 0xffb5b2f2 : 0xff1d1a68);
        const auto dot     = juce::Colour (onDark ? 0xffededea : 0xff1d1a68);

        const auto t = juce::RectanglePlacement (juce::RectanglePlacement::centred).getTransformToFit (box, area);
        const auto upright = pair (0.0f), across = pair (75.0f);

        g.setColour (petals);
        g.fillPath (upright, t);
        g.fillPath (across, t);

        {
            juce::Graphics::ScopedSaveState state (g);
            juce::Path clip (upright);
            clip.applyTransform (t);
            g.reduceClipRegion (clip);
            g.setColour (crossed);
            g.fillPath (across, t);
        }

        g.setColour (dot);
        g.fillEllipse (juce::Rectangle<float> (123.0f, 123.0f).withCentre ({ 477.5f, 520.5f }).transformedBy (t));
    }
}
}
