// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Markers.h"

namespace elsewhere
{
inline constexpr const char* clipDragPrefix = "elsewhere-clip:";

//==============================================================================
/**
    The panel on the right: every clip in the arrangement (click to find it, drag one onto a
    track to place a copy) and every marker (click to go there).
*/
class ClipList : public juce::Component,
                 private engine::OpenSong::Listener,
                 private juce::ChangeListener,
                 private juce::AsyncUpdater
{
public:
    static constexpr int width = 250;
    enum class Tab { clips, markers };

    ClipList (EditViewState& evs) : viewState (evs)
    {
        for (auto* b : { &clipsTab, &markersTab })
        {
            b->setClickingTogglesState (false);
            b->setColour (juce::TextButton::buttonOnColourId, Colours::accent);
            b->setColour (juce::TextButton::textColourOnId, Colours::background);
            b->setColour (juce::TextButton::buttonColourId, Colours::panelLight);
            addAndMakeVisible (b);
        }

        clipsTab.setConnectedEdges (juce::Button::ConnectedOnRight);
        markersTab.setConnectedEdges (juce::Button::ConnectedOnLeft);
        clipsTab.onClick = [this] { setTab (Tab::clips); };
        markersTab.onClick = [this] { setTab (Tab::markers); };

        filter.setTextToShowWhenEmpty ("Find", Colours::textDim);
        filter.setIndents (10, filter.getTopIndent());
        filter.onTextChange = [this] { rebuild(); };
        filter.onEscapeKey = [this] { filter.clear(); rebuild(); unfocusAllComponents(); };
        addAndMakeVisible (filter);

        addMarker.setTooltip ("Add a marker at the playhead (Return)");
        addMarker.onClick = [this] { Markers::add (viewState.song(), Playback (viewState.song()).getPosition()); };
        addChildComponent (addMarker);

        list.setModel (&model);
        list.setRowHeight (34);
        list.setColour (juce::ListBox::backgroundColourId, Colours::panel);
        addAndMakeVisible (list);

        viewState.song().addListener (this);
        viewState.selectionManager.addChangeListener (this);
        setTab (Tab::clips);
    }

    ~ClipList() override
    {
        viewState.song().removeListener (this);
        viewState.selectionManager.removeChangeListener (this);
    }

    Tab getTab() const      { return tab; }

    /** For tests: each row listed, as "name | detail | where". */
    juce::StringArray describeRows() const
    {
        juce::StringArray out;

        for (auto& r : model.rows)
            out.add (r.name + " | " + r.detail + " | " + r.time);

        return out;
    }

    void setTab (Tab t)
    {
        tab = t;
        clipsTab.setToggleState (t == Tab::clips, juce::dontSendNotification);
        markersTab.setToggleState (t == Tab::markers, juce::dontSendNotification);
        addMarker.setVisible (t == Tab::markers);
        list.setRowHeight (t == Tab::clips ? 34 : 24);
        resized();
        rebuild();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::panel);
        g.setColour (Colours::outline);
        g.drawVerticalLine (0, 0.0f, (float) getHeight());

        if (model.rows.empty())
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (12.0f));
            auto text = tab == Tab::markers ? "No markers yet.\nPress Return to add one at the playhead."
                                            : filter.isEmpty() ? "No clips yet." : "Nothing matches.";
            g.drawFittedText (text, list.getBounds().withHeight (60).reduced (12, 0), juce::Justification::centred, 3);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedLeft (1).reduced (6, 0);
        r.removeFromTop (5);
        auto tabs = r.removeFromTop (22);
        clipsTab.setBounds (tabs.removeFromLeft (tabs.getWidth() / 2));
        markersTab.setBounds (tabs);
        r.removeFromTop (5);
        auto search = r.removeFromTop (22);

        if (addMarker.isVisible())
        {
            addMarker.setBounds (search.removeFromRight (26));
            search.removeFromRight (4);
        }

        filter.setBounds (search);
        r.removeFromTop (5);
        list.setBounds (r.withTrimmedLeft (-6).withWidth (getWidth() - 1));
    }

private:
    /** A clip or marker, by its id, as the song had it when the list was made. */
    struct Row
    {
        uint64_t id = 0;
        bool marker = false;
        juce::String name, detail, time;
        juce::Colour colour;
    };

    struct Model : public juce::ListBoxModel
    {
        Model (ClipList& o) : owner (o) {}

        int getNumRows() override   { return (int) rows.size(); }

        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
        {
            if (! juce::isPositiveAndBelow (row, (int) rows.size()))
                return;

            auto& r = rows[(size_t) row];
            auto area = juce::Rectangle<int> (0, 0, w, h);

            if (selected)
            {
                g.setColour (Colours::panelLight);
                g.fillRect (area);
            }

            g.setColour (r.colour);
            g.fillRect (area.removeFromLeft (4).reduced (0, 3));
            area.removeFromLeft (6);
            area.removeFromRight (6);

            g.setFont (juce::FontOptions (11.0f));
            g.setColour (Colours::textDim);
            g.drawText (r.time, area.removeFromRight (70), juce::Justification::centredRight);

            if (owner.tab == Tab::clips)
            {
                auto top = area.removeFromTop (h / 2).withTrimmedTop (3);
                g.setColour (Colours::text);
                g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
                g.drawText (r.name, top, juce::Justification::centredLeft, true);
                g.setColour (Colours::textDim);
                g.setFont (juce::FontOptions (11.0f));
                g.drawText (r.detail, area.withTrimmedBottom (3), juce::Justification::centredLeft, true);
            }
            else
            {
                g.setColour (Colours::textDim);
                g.drawText (r.detail, area.removeFromLeft (22), juce::Justification::centredLeft);
                g.setColour (Colours::text);
                g.setFont (juce::FontOptions (12.0f));
                g.drawText (r.name, area, juce::Justification::centredLeft, true);
            }

            g.setColour (Colours::outline.withAlpha (0.5f));
            g.drawHorizontalLine (h - 1, 0.0f, (float) w);
        }

        void listBoxItemClicked (int row, const juce::MouseEvent& e) override
        {
            if (! juce::isPositiveAndBelow (row, (int) rows.size()))
                return;

            const auto r = rows[(size_t) row];

            if (e.mods.isPopupMenu())
                return owner.showMenu (r);

            owner.reveal (r);
        }

        void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override
        {
            if (! juce::isPositiveAndBelow (row, (int) rows.size()))
                return;

            if (const auto r = rows[(size_t) row]; r.marker)
                Markers::rename (owner.viewState.song(), r.id);
            else
                owner.renameClip (r.id);
        }

        void deleteKeyPressed (int row) override
        {
            if (juce::isPositiveAndBelow (row, (int) rows.size()) && rows[(size_t) row].marker)
                Markers::remove (owner.viewState.song(), rows[(size_t) row].id);
        }

        juce::var getDragSourceDescription (const juce::SparseSet<int>& selected) override
        {
            if (owner.tab != Tab::clips || selected.isEmpty() || ! juce::isPositiveAndBelow (selected[0], (int) rows.size()))
                return {};

            return juce::String (clipDragPrefix) + juce::String ((juce::int64) rows[(size_t) selected[0]].id);
        }

        ClipList& owner;
        std::vector<Row> rows;
    };

    EditViewState& viewState;
    Tab tab = Tab::clips;
    juce::TextButton clipsTab { "Clips" }, markersTab { "Markers" }, addMarker { "+" };
    juce::TextEditor filter;
    Model model { *this };
    juce::ListBox list;

    void rebuild()
    {
        auto needle = filter.getText().trim();
        model.rows.clear();
        const auto& song = viewState.song().root();
        const auto tempo = viewState.song().tempo();

        auto text = [] (std::string_view t) { return juce::String::fromUTF8 (t.data(), (int) t.size()); };

        if (tab == Tab::markers)
        {
            for (auto& marker : Markers::getSorted (song))
            {
                const auto name = text (marker.name);

                if (needle.isEmpty() || name.containsIgnoreCase (needle))
                    model.rows.push_back ({ Markers::idOf (*marker.node), true, name, juce::String (marker.number),
                                            engine::barsBeatsText (*tempo, marker.start), Markers::colour() });
            }
        }
        else
        {
            // Every clip on a track that plays them (not markers, chords or the arranger's)
            for (auto& track : engine::song::tracksOf (song))
            {
                if (track.kind() != engine::song::Track::Kind::audio)
                    continue;

                const auto trackName = text (track.name());

                for (auto* c : track.clips())
                {
                    const engine::song::Clip clip { *c };
                    const auto name = text (c->get ("name"));

                    if (needle.isNotEmpty() && ! name.containsIgnoreCase (needle) && ! trackName.containsIgnoreCase (needle))
                        continue;

                    model.rows.push_back ({ clip.id(), false, name.isNotEmpty() ? name : juce::String ("(unnamed)"),
                                            trackName + juce::String::fromUTF8 ("  \xc2\xb7  ") + formatLength (clip.lengthSeconds()),
                                            engine::barsBeatsText (*tempo, clip.startSeconds()),
                                            Theme::ofTrack (track.node) });
                }
            }

            std::stable_sort (model.rows.begin(), model.rows.end(), [] (auto& a, auto& b) { return a.name.compareNatural (b.name) < 0; });
        }

        list.updateContent();
        list.repaint();
        repaint();
    }

    static juce::String formatLength (double secs)
    {
        return secs >= 60.0 ? juce::String ((int) secs / 60) + ":" + juce::String ((int) secs % 60).paddedLeft ('0', 2)
                            : juce::String (secs, 1) + " s";
    }

    /** Selects the clip and puts the playhead at its start, scrolling the arrangement to it. */
    void reveal (const Row& r)
    {
        auto& song = viewState.song();
        auto* node = engine::song::clipWithId (song.root(), r.id);

        if (node == nullptr)
            return;

        const auto start = te::TimePosition::fromSeconds (engine::song::Clip { *node }.startSeconds());

        if (! r.marker)
        {
            viewState.selectionManager.getSelection().selectOnly (engine::Selection::Item { engine::Selection::Kind::clip, r.id });

            if (auto* t = engine::OpenSong::trackOf (*node))
                viewState.focusTrack (engine::OpenSong::idOf (*t));
        }

        Playback (song).setPosition (start);

        if (viewState.revealTime)
            viewState.revealTime (start);
    }

    void renameClip (uint64_t id)
    {
        juce::String name;

        {
            auto* node = engine::song::clipWithId (viewState.song().root(), id);

            if (node == nullptr)
                return;

            name = juce::String::fromUTF8 (node->get ("name").data(), (int) node->get ("name").size());
        }

        auto* aw = Theme::newAlertWindow ("Rename Clip", {});
        Theme::addTextField (*aw, "name", name);
        aw->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<ClipList> safe (this);
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([aw, id, safe] (int res)
        {
            if (res == 1 && safe != nullptr)
            {
                // (renaming the clip's file too, if that's set, is Tracktion's until 15f-9c-5c)
                auto& song = safe->viewState.song();
                song.newStep ("Rename clip");
                engine::edits::setClipName (song.tracktionEdit(), id, aw->getTextEditorContents ("name"));
            }
        }), true);
    }

    void showMenu (const Row& r)
    {
        auto& song = viewState.song();
        const auto id = r.id;
        juce::PopupMenu m;
        m.addItem ("Go To", [this, r] { reveal (r); });

        if (r.marker)
        {
            m.addItem ("Rename...", [&song, id] { Markers::rename (song, id); });
            m.addSeparator();
            m.addItem ("Delete", [&song, id] { Markers::remove (song, id); });
        }
        else
        {
            m.addItem ("Rename...", [this, id] { renameClip (id); });
        }

        m.showMenuAsync ({});
    }

    void handleAsyncUpdate() override                                   { rebuild(); }
    void changeListenerCallback (juce::ChangeBroadcaster* b) override
    {
        if (b == &viewState.selectionManager)
        {
            // Keep the list's highlight on the selected clip
            auto selected = viewState.selectionManager.getSelection().ofKind (engine::Selection::Kind::clip);

            for (int i = 0; ! selected.empty() && i < (int) model.rows.size(); ++i)
                if (! model.rows[(size_t) i].marker && model.rows[(size_t) i].id == selected.front().id)
                    return list.selectRow (i, true, true);

            return;
        }

        triggerAsyncUpdate();
    }

    // Clips and tracks coming and going, or renamed, moved, lengthened or recoloured (and the
    // tempo, which the bars they're at are read by)
    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;

        if (op.kind != Kind::set && op.kind != Kind::remove)
            return triggerAsyncUpdate();

        if (op.name == "name" || op.name == "start" || op.name == "length" || op.name == "colour" || op.name == "bpm"
             || op.name == "numerator" || op.name == "denominator")
            triggerAsyncUpdate();
    }

    void songReset() override   { triggerAsyncUpdate(); }
};

} // namespace elsewhere
