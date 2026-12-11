// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Comments.h"

namespace elsewhere
{
//==============================================================================
/**
    Seeing each other in a shared project: everyone's mouse pointer, in their colour with their
    name, over the arrangement and the piano roll, and the rings left when someone points at
    something (P), and anywhere else in the window too. PresenceSync (MainComponent) sends and
    receives where everyone is; this draws it.
*/
namespace CollabPresence
{
    /** A pointer arrow with a name tag, its tip at `tip`. */
    inline void drawPointer (juce::Graphics& g, juce::Point<float> tip, juce::Colour colour, const juce::String& name)
    {
        juce::Path arrow;
        arrow.startNewSubPath (tip);
        arrow.lineTo (tip.translated (0.0f, 15.0f));
        arrow.lineTo (tip.translated (4.2f, 11.2f));
        arrow.lineTo (tip.translated (10.5f, 11.0f));
        arrow.closeSubPath();

        g.setColour (juce::Colours::black.withAlpha (0.25f));
        g.fillPath (arrow, juce::AffineTransform::translation (0.8f, 1.2f));
        g.setColour (colour);
        g.fillPath (arrow);
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.strokePath (arrow, juce::PathStrokeType (1.0f));

        if (name.isEmpty())
            return;

        juce::Font font (juce::FontOptions (11.0f, juce::Font::bold));
        auto w = juce::GlyphArrangement::getStringWidth (font, name) + 12.0f;
        juce::Rectangle<float> tag (tip.x + 9.0f, tip.y + 13.0f, w, 17.0f);

        g.setColour (colour);
        g.fillRoundedRectangle (tag, 8.5f);
        g.setColour (colour.getPerceivedBrightness() > 0.6f ? juce::Colours::black : juce::Colours::white);
        g.setFont (font);
        g.drawText (name, tag, juce::Justification::centred);
    }

    /** A ring that widens and fades out over the ping's life. */
    inline void drawPing (juce::Graphics& g, juce::Point<float> centre, const EditViewState::Ping& ping)
    {
        auto age = juce::jlimit (0.0f, 1.0f, ping.age());

        for (int i = 0; i < 2; ++i)
        {
            auto t = juce::jlimit (0.0f, 1.0f, age * 1.6f - (float) i * 0.3f);

            if (t <= 0.0f || t >= 1.0f)
                continue;

            auto radius = 8.0f + t * 34.0f;
            g.setColour (ping.colour.withAlpha ((1.0f - t) * 0.9f));
            g.drawEllipse (juce::Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (centre), 3.0f * (1.0f - t) + 1.0f);
        }

        g.setColour (ping.colour.withAlpha (1.0f - age));
        g.fillEllipse (juce::Rectangle<float> (9.0f, 9.0f).withCentre (centre));

        if (age < 0.8f)
        {
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText (ping.name, juce::Rectangle<float> (centre.x - 60.0f, centre.y - 34.0f, 120.0f, 14.0f), juce::Justification::centred);
        }
    }

    /** True if the mouse is over `area` in its window: not over another window (a menu, a dialog)
        or another part of the window on top of it. While a button's down (dragging a clip, say)
        whatever's being dragged doesn't count as in the way. */
    inline bool mouseIsOver (juce::Component& area)
    {
        if (! area.isShowing() || ! juce::Process::isForegroundProcess())
            return false;

        auto mouse = juce::Desktop::getInstance().getMainMouseSource();
        auto screen = mouse.getScreenPosition();

        if (! area.getScreenBounds().toFloat().contains (screen))
            return false;

        auto* hit = juce::Desktop::getInstance().findComponentAt (screen.roundToInt());

        if (hit == nullptr || hit->getTopLevelComponent() != area.getTopLevelComponent())
            return mouse.isDragging() && hit == nullptr;

        return mouse.isDragging() || hit == &area || area.isParentOf (hit);
    }

    /** True while there's something moving to draw (a ping that hasn't faded out). */
    inline bool hasLivePings (const EditViewState& vs)
    {
        for (auto& p : vs.pings)
            if (p.age() < 1.0f)
                return true;

        return false;
    }

    //==============================================================================
    /** Over the arrangement's tracks: notes where our pointer is, and draws everyone else's. */
    class ArrangementOverlay : public juce::Component, private juce::Timer
    {
    public:
        using Lane = Comments::Overlay::Lane;

        explicit ArrangementOverlay (EditViewState& evs) : viewState (evs)
        {
            setInterceptsMouseClicks (false, false);
            startTimerHz (30);
        }

        void setLanes (std::vector<Lane> l)     { lanes = std::move (l); repaint(); }

        void paint (juce::Graphics& g) override
        {
            for (auto& ping : viewState.pings)
                if (ping.at.where == EditViewState::Pointer::Where::arrangement && ping.age() < 1.0f)
                    if (auto p = positionOf (ping.at))
                        drawPing (g, *p, ping);

            for (auto& c : viewState.collaborators)
                if (c.pointer.where == EditViewState::Pointer::Where::arrangement)
                    if (auto p = positionOf (c.pointer))
                        drawPointer (g, *p, c.colour, c.name);
        }

    private:
        EditViewState& viewState;
        std::vector<Lane> lanes;
        std::vector<juce::Rectangle<int>> drawnAreas;
        bool pingsShowing = false;

        std::optional<juce::Point<float>> positionOf (const EditViewState::Pointer& p) const
        {
            for (auto& l : lanes)
                if (l.track != 0 && l.track == p.track.getRawID())
                    return juce::Point<float> (viewState.beatToX (p.beat), (float) l.y + p.yInTrack * (float) l.h);

            return {};
        }

        void timerCallback() override
        {
            trackLocalPointer();

            // Only the areas around pointers and pings are repainted: the tracks underneath are
            // expensive to draw
            std::vector<juce::Rectangle<int>> areas;

            for (auto& c : viewState.collaborators)
                if (c.pointer.where == EditViewState::Pointer::Where::arrangement)
                    if (auto p = positionOf (c.pointer))
                        areas.push_back (juce::Rectangle<float> (p->x - 2.0f, p->y - 2.0f, 180.0f, 36.0f).getSmallestIntegerContainer());

            bool pings = false;

            for (auto& ping : viewState.pings)
                if (ping.at.where == EditViewState::Pointer::Where::arrangement && ping.age() < 1.0f)
                    if (auto p = positionOf (ping.at))
                    {
                        areas.push_back (juce::Rectangle<float> (130.0f, 110.0f).withCentre (*p).getSmallestIntegerContainer());
                        pings = true;
                    }

            if (areas != drawnAreas || pings || pingsShowing)
            {
                for (auto& r : drawnAreas) repaint (r);
                for (auto& r : areas)      repaint (r);
                drawnAreas = std::move (areas);
                pingsShowing = pings;
            }
        }

        /** Our own pointer, wherever it is over the tracks (also mid-drag, over a clip). */
        void trackLocalPointer()
        {
            if (viewState.holdLocalPointer)
                return;

            auto& local = viewState.localPointer;
            auto mouse = getMouseXYRelative().toFloat();
            bool over = getParentComponent() != nullptr && getLocalBounds().toFloat().contains (mouse) && mouseIsOver (*getParentComponent());

            if (over)
            {
                for (auto& l : lanes)
                {
                    if (l.track != 0 && mouse.y >= (float) l.y && mouse.y < (float) (l.y + l.h))
                    {
                        local.where = EditViewState::Pointer::Where::arrangement;
                        local.beat = juce::jmax (0.0, viewState.xToBeat (mouse.x));
                        local.track = te::EditItemID::fromRawID (l.track);
                        local.yInTrack = (mouse.y - (float) l.y) / (float) juce::jmax (1, l.h);
                        local.clip = {};
                        return;
                    }
                }
            }

            if (local.where == EditViewState::Pointer::Where::arrangement)
                local = {};
        }
    };

    //==============================================================================
    /** Over the whole window: everyone's pointer while it's anywhere other than over the tracks
        or a piano roll (the transport bar, the mixer, the browser...), placed by the part of the
        window it's in, so it lands in the same place whatever size each window is. */
    class WindowOverlay : public juce::Component, private juce::Timer
    {
    public:
        /** `findRegion` gives the component for a region name, or null if it isn't showing here. */
        WindowOverlay (EditViewState& evs, std::function<juce::Component* (const juce::String&)> findRegion)
            : viewState (evs), regionFor (std::move (findRegion))
        {
            setInterceptsMouseClicks (false, false);
            setAlwaysOnTop (true);
            startTimerHz (30);
        }

        void paint (juce::Graphics& g) override
        {
            for (auto& ping : viewState.pings)
                if (ping.age() < 1.0f)
                    if (auto p = positionOf (ping.at))
                        drawPing (g, *p, ping);

            for (auto& c : viewState.collaborators)
                if (auto p = positionOf (c.pointer))
                    drawPointer (g, *p, c.colour, c.name);
        }

    private:
        EditViewState& viewState;
        std::function<juce::Component* (const juce::String&)> regionFor;
        std::vector<juce::Rectangle<int>> drawnAreas;
        bool pingsShowing = false;

        std::optional<juce::Point<float>> positionOf (const EditViewState::Pointer& p) const
        {
            if (p.where != EditViewState::Pointer::Where::window || getParentComponent() == nullptr)
                return {};

            auto* region = p.region == "window" ? getParentComponent() : regionFor (p.region);

            if (region == nullptr || ! region->isShowing())
                return {};

            auto r = getLocalArea (region->getParentComponent(), region->getBounds()).toFloat();
            return juce::Point<float> (r.getX() + juce::jlimit (0.0f, 1.0f, p.fx) * r.getWidth(), r.getY() + juce::jlimit (0.0f, 1.0f, p.fy) * r.getHeight());
        }

        void timerCallback() override
        {
            std::vector<juce::Rectangle<int>> areas;
            bool pings = false;

            for (auto& c : viewState.collaborators)
                if (auto p = positionOf (c.pointer))
                    areas.push_back (juce::Rectangle<float> (p->x - 2.0f, p->y - 2.0f, 180.0f, 36.0f).getSmallestIntegerContainer());

            for (auto& ping : viewState.pings)
                if (ping.age() < 1.0f)
                    if (auto p = positionOf (ping.at))
                    {
                        areas.push_back (juce::Rectangle<float> (130.0f, 110.0f).withCentre (*p).getSmallestIntegerContainer());
                        pings = true;
                    }

            if (areas != drawnAreas || pings || pingsShowing)
            {
                for (auto& r : drawnAreas) repaint (r);
                for (auto& r : areas)      repaint (r);
                drawnAreas = std::move (areas);
                pingsShowing = pings;
            }
        }
    };
}

} // namespace elsewhere
