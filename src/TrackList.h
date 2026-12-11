// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "TrackHeader.h"
#include "engine/adapters/SongState.h"
#include "engine/adapters/OpenSong.h"

namespace elsewhere
{
//==============================================================================
/**
    Every track in the project, in order, for big sessions: click the dot to show or hide a track
    (in the Arrangement and the Mixer), click a name to select it, drag names to reorder (or onto a group's name to move them into
    the group).
*/
class TrackList : public juce::Component,
                  private engine::OpenSong::Listener,
                  private juce::AsyncUpdater,
                  private juce::ChangeListener
{
public:
    static constexpr int width = 190;

    TrackList (EditViewState& evs) : viewState (evs), song (evs.song())
    {
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&rows, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);

        menuButton.setTooltip ("Show or hide tracks");
        menuButton.setColour (juce::TextButton::buttonColourId, Colours::panelLight);
        menuButton.onClick = [this] { showMenu(); };
        menuButton.setTitle ("Show or Hide Tracks");
        addAndMakeVisible (menuButton);

        song.addListener (this);
        viewState.selectionManager.addChangeListener (this);
        viewState.addChangeListener (this);
        rebuild();
    }

    ~TrackList() override
    {
        song.removeListener (this);
        viewState.selectionManager.removeChangeListener (this);
        viewState.removeChangeListener (this);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panel);

        auto header = getLocalBounds().removeFromTop (headerH).reduced (8, 0);
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (11.0f));
        g.drawText ("TRACKS", header, juce::Justification::centredLeft);

        int hidden = 0;
        for (auto id : tracks)
            if (auto* t = song.track (id))
                hidden += EditViewState::isTrackHidden (*t) ? 1 : 0;

        if (hidden > 0)
            g.drawText (juce::String (hidden) + " hidden", header.withTrimmedRight (menuButton.getWidth() + 6), juce::Justification::centredRight);

        g.setColour (Colours::outline);
        g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedRight (1);
        auto header = r.removeFromTop (headerH);
        menuButton.setBounds (header.removeFromRight (30).reduced (4, 5));
        viewport.setBounds (r);
        rows.setSize (viewport.getMaximumVisibleWidth(), juce::jmax (viewport.getMaximumVisibleHeight(), (int) tracks.size() * rowH + 8));
    }

    /** For tests: the tracks listed, by id, in order. */
    const std::vector<uint64_t>& getListedTracks() const noexcept   { return tracks; }

private:
    static constexpr int headerH = 26, rowH = 22, eyeW = 22;
    using K = engine::Selection::Kind;

    /** Where dragged names would land. */
    struct Drop
    {
        uint64_t target = 0;
        Mixing::TrackDrop where = Mixing::TrackDrop::before;
    };

    //==============================================================================
    struct Rows : public juce::Component
    {
        Rows (TrackList& o) : owner (o) {}

        void paint (juce::Graphics& g) override
        {
            for (int i = 0; i < (int) owner.tracks.size(); ++i)
                if (auto* t = owner.song.track (owner.tracks[(size_t) i]))
                    owner.paintRow (g, *t, getRowArea (i));

            if (auto i = drop.has_value() ? owner.indexOf (drop->target) : -1; i >= 0)
            {
                g.setColour (Colours::accent);

                if (drop->where == Mixing::TrackDrop::into)
                {
                    g.drawRect (getRowArea (i).withTrimmedLeft (eyeW), 2);
                }
                else if (auto* target = owner.song.track (drop->target))
                {
                    // At the depth it lands at, so going into a group or out of one shows
                    auto x = eyeW + engine::OpenSong::depthOf (*target) * 10;
                    auto y = (drop->where == Mixing::TrackDrop::before ? i : i + 1) * rowH;
                    g.fillRect (x, y - 1, getWidth() - x, 2);
                }
            }
        }

        juce::Rectangle<int> getRowArea (int i) const   { return { 0, i * rowH, getWidth(), rowH }; }
        int getRowAt (int y) const                      { return y >= 0 ? y / rowH : -1; }

        void mouseDown (const juce::MouseEvent& e) override
        {
            pressed = getRowAt (e.y);
            drop.reset();
            selectOnlyOnMouseUp = false;

            if (! juce::isPositiveAndBelow (pressed, (int) owner.tracks.size()))
                return;

            const auto id = owner.tracks[(size_t) pressed];
            auto* t = owner.song.track (id);

            if (t == nullptr)
                return;

            // The dot shows / hides; alt-click does it to every track
            if (e.x < eyeW && ! e.mods.isPopupMenu())
            {
                auto hide = ! EditViewState::isTrackHidden (*t);

                if (e.mods.isAltDown())
                    owner.setHidden (owner.tracks, hide);
                else
                    owner.setHidden ({ id }, hide);

                pressed = -1;
                return;
            }

            auto& sm = owner.viewState.selectionManager.getSelection();
            const engine::Selection::Item item { K::track, id };

            // A plain click on one of several selected tracks waits for the mouse up, so the
            // whole selection can be dragged
            if (e.mods.isCommandDown() || e.mods.isShiftDown())
                sm.add (item);
            else if (! e.mods.isPopupMenu() && sm.isSelected (item) && sm.ofKind (K::track).size() > 1)
                selectOnlyOnMouseUp = true;
            else if (! (e.mods.isPopupMenu() && sm.isSelected (item)))
                sm.selectOnly (item);

            owner.viewState.focusTrack (id);

            if (e.mods.isPopupMenu())
            {
                pressed = -1;

                // (the track menu is the headers', still on Tracktion's tracks)
                if (auto* tt = owner.song.tracktionTrack (id))
                    showTrackMenu (*tt, owner.viewState, [o = &owner, id] { o->renameTrack (id); });
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (pressed < 0 || std::abs (e.getDistanceFromDragStartY()) < 4)
                return;

            selectOnlyOnMouseUp = false;
            drop = owner.dropAt (e.y, owner.draggedTracks (pressed));
            repaint();

            if (auto vp = findParentComponentOfClass<juce::Viewport>())
            {
                auto p = vp->getLocalPoint (this, e.getPosition());
                vp->autoScroll (p.x, p.y, 20, 8);
            }
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (pressed >= 0 && drop.has_value())
                owner.move (owner.draggedTracks (pressed), *drop);
            else if (selectOnlyOnMouseUp && juce::isPositiveAndBelow (pressed, (int) owner.tracks.size()))
                owner.viewState.selectionManager.getSelection().selectOnly ({ K::track, owner.tracks[(size_t) pressed] });

            pressed = -1;
            selectOnlyOnMouseUp = false;
            drop.reset();
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            auto i = getRowAt (e.y);

            if (e.x >= eyeW && juce::isPositiveAndBelow (i, (int) owner.tracks.size()))
                owner.renameTrack (owner.tracks[(size_t) i]);
        }

        TrackList& owner;
        int pressed = -1;
        bool selectOnlyOnMouseUp = false;
        std::optional<Drop> drop;
    };

    EditViewState& viewState;
    engine::OpenSong& song;
    juce::Viewport viewport;
    Rows rows { *this };
    juce::TextButton menuButton { juce::String::fromUTF8 ("\xe2\x80\xa6") };
    std::vector<uint64_t> tracks;       // the song's tracks and folders, by id

    void rebuild()
    {
        tracks.clear();

        for (auto* t : song.tracks())
            tracks.push_back (engine::OpenSong::idOf (*t));

        resized();
        rows.repaint();
        repaint();
    }

    void paintRow (juce::Graphics& g, const engine::Node& t, juce::Rectangle<int> r)
    {
        const auto id = engine::OpenSong::idOf (t);
        const bool hidden = EditViewState::isTrackHidden (t);
        const bool selected = viewState.selectionManager.getSelection().isSelected ({ K::track, id });
        const bool focused = viewState.isFocused (id);
        const bool folder = t.hasType ("FOLDERTRACK");

        if (selected || focused)
        {
            g.setColour (Theme::lift (Colours::panelLight, selected ? 0.08f : 0.0f));
            g.fillRect (r);
        }

        // Shown / hidden dot
        auto eye = r.removeFromLeft (eyeW).toFloat().withSizeKeepingCentre (9.0f, 9.0f);
        auto colour = Theme::ofTrack (t);

        if (hidden)
        {
            g.setColour (Colours::textDim.withAlpha (0.6f));
            g.drawEllipse (eye, 1.2f);
        }
        else
        {
            g.setColour (colour);
            g.fillEllipse (eye);
        }

        r.removeFromLeft (engine::OpenSong::depthOf (t) * 10);

        if (folder)
        {
            juce::Path arrow;
            arrow.addTriangle (0.0f, 0.0f, 7.0f, 0.0f, 3.5f, 6.0f);
            g.setColour (Colours::textDim);
            g.fillPath (arrow, juce::AffineTransform::translation ((float) r.getX(), (float) r.getCentreY() - 3.0f));
            r.removeFromLeft (11);
        }

        g.setColour (hidden ? Colours::textDim : Colours::text);
        g.setFont (juce::FontOptions (12.0f, folder ? juce::Font::bold : juce::Font::plain));
        g.drawText (juce::String::fromUTF8 (engine::song::Track { t }.displayName().c_str()), r.withTrimmedRight (4), juce::Justification::centredLeft, true);

        g.setColour (Colours::outline.withAlpha (0.5f));
        g.drawHorizontalLine (r.getBottom() - 1, 0.0f, (float) rows.getWidth());
    }

    int indexOf (uint64_t id) const
    {
        for (size_t i = 0; i < tracks.size(); ++i)
            if (tracks[i] == id)
                return (int) i;

        return -1;
    }

    /** What dragging the name in `row` moves: the selection if it's in it, or just that track. */
    std::vector<uint64_t> draggedTracks (int row)
    {
        if (! juce::isPositiveAndBelow (row, (int) tracks.size()))
            return {};

        return TrackDrag::tracksFor (viewState, tracks[(size_t) row]);
    }

    /** Where a drag at `y` lands: into a group when over the middle of its name, otherwise
        between two names, alongside the track below the line (in its group, if it has one). */
    std::optional<Drop> dropAt (int y, const std::vector<uint64_t>& moving) const
    {
        const int num = (int) tracks.size();

        if (num == 0 || moving.empty())
            return std::nullopt;

        auto canDrop = [&] (Drop d) -> std::optional<Drop>
        {
            if (Mixing::canMoveTracks (song, moving, d.target, d.where))
                return d;

            return std::nullopt;
        };

        if (auto row = y / rowH; y >= 0 && row < num)
        {
            if (auto* t = song.track (tracks[(size_t) row]); t != nullptr && t->hasType ("FOLDERTRACK"))
            {
                auto within = y - row * rowH;

                if (within > rowH / 4 && within < rowH - rowH / 4)
                    return canDrop ({ tracks[(size_t) row], Mixing::TrackDrop::into });
            }
        }

        auto index = juce::jlimit (0, num, (y + rowH / 2) / rowH);

        if (index < num)
            return canDrop ({ tracks[(size_t) index], Mixing::TrackDrop::before });

        return canDrop ({ tracks.back(), Mixing::TrackDrop::after });
    }

    void move (const std::vector<uint64_t>& moving, Drop d)
    {
        juce::String name ("Move tracks");

        if (d.where == Mixing::TrackDrop::into)
            name = "Move to group";
        else if (auto* t = moving.size() == 1 ? song.track (moving.front()) : nullptr)
            name = "Move " + juce::String::fromUTF8 (engine::song::Track { *t }.displayName().c_str());

        Mixing::moveTracks (song, moving, d.target, d.where, name);
    }

    void setHidden (const std::vector<uint64_t>& ids, bool hide)
    {
        for (auto id : ids)
            if (auto* t = song.track (id))
                EditViewState::setTrackHidden (song, *t, hide);
    }

    void renameTrack (uint64_t id)
    {
        auto* t = song.track (id);

        if (t == nullptr)
            return;

        auto* aw = Theme::newAlertWindow ("Rename Track", {});
        Theme::addTextField (*aw, "name", juce::String::fromUTF8 (engine::song::Track { *t }.displayName().c_str()));
        aw->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([aw, s = &song, id] (int res)
        {
            // (by id: the track may have gone while the box was up)
            if (res == 1)
                if (auto* track = s->track (id))
                    s->change ("Rename track", [&] (engine::song::Writer& w)
                    {
                        engine::song::setName (w, *track, aw->getTextEditorContents ("name").toStdString());
                    });
        }), true);
    }

    void showMenu()
    {
        juce::PopupMenu m;
        auto* list = this;

        m.addItem ("Show All Tracks", [list] { list->setHidden (list->tracks, false); });
        m.addItem ("Show Only Selected Tracks", [list]
        {
            auto& sel = list->viewState.selectionManager.getSelection();
            auto isSelected = [&] (const engine::Node& n) { return sel.isSelected ({ K::track, engine::OpenSong::idOf (n) }); };
            std::vector<uint64_t> show, hide;

            for (auto id : list->tracks)
            {
                auto* t = list->song.track (id);

                if (t == nullptr)
                    continue;

                // A selected group's tracks stay too
                bool keep = false;
                for (auto* p = t; p != nullptr && ! keep; p = engine::song::Track { *p }.folder())
                    keep = isSelected (*p);

                // ...and so do the groups that hold a selected track
                for (auto otherId : list->tracks)
                    if (auto* other = list->song.track (otherId))
                        for (auto* p = engine::song::Track { *other }.folder(); p != nullptr && ! keep; p = engine::song::Track { *p }.folder())
                            keep = p == t && isSelected (*other);

                (keep ? show : hide).push_back (id);
            }

            list->setHidden (show, false);
            list->setHidden (hide, true);
        });
        m.addItem ("Hide Muted Tracks", [list]
        {
            std::vector<uint64_t> muted;

            for (auto id : list->tracks)
                if (auto* t = list->song.track (id); t != nullptr && engine::song::Track { *t }.muted())
                    muted.push_back (id);

            list->setHidden (muted, true);
        });
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuButton));
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { rows.repaint(); }
    void handleAsyncUpdate() override                                   { rebuild(); }

    // Tracks come, go, move, or are renamed, recoloured, hidden or shown
    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;

        if (op.kind == Kind::insert || op.kind == Kind::erase || op.kind == Kind::move)
        {
            triggerAsyncUpdate();
        }
        else if (op.name == "name" || op.name == "colour" || op.name == EditViewState::hiddenProperty.toString().toStdString())
        {
            if (auto* n = song.root().at (op.path); n != nullptr && engine::song::Track::isTrack (*n))
                triggerAsyncUpdate();
        }
    }

    void songReset() override                                           { triggerAsyncUpdate(); }
};

} // namespace elsewhere
