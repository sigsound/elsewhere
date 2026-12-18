// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/adapters/SongTempo.h"
#include "engine/adapters/EditSelection.h"
#include "engine/adapters/OpenSong.h"
#include "engine/adapters/SongControl.h"
#include "engine/Values.h"

namespace elsewhere
{
//==============================================================================
/** Shared UI state for one open edit: zoom, scroll, grid, selection. */
class EditViewState : public juce::ChangeBroadcaster
{
public:
    EditViewState (te::Edit& e, engine::EditSelection& sm) : edit (e), selectionManager (sm), openSong (e, sm) {}

    te::Edit& edit;
    engine::EditSelection& selectionManager;

private:
    engine::OpenSong openSong;      // (after the selection it holds)
    uint64_t focused = 0;           // the focused track's id

public:

    //==============================================================================
    // Horizontal zoom/scroll, in beats (the grid follows the tempo map)
    double viewStartBeat = 0.0;
    double pixelsPerBeat = 24.0;

    // Snap grid in beats, 0 = off
    double gridBeats = 1.0;
    bool snapEnabled = true;

    /** How dragging clips behaves (the edit modes):
            slip     clips move freely
            grid     clips snap to the grid
            shuffle  clips on a track close up: moving one slots it between the others, deleting
                     or trimming one moves the clips after it
            spot     clicking a clip asks for an exact start time
    */
    enum class EditMode { slip, grid, shuffle, spot };
    EditMode editMode = EditMode::grid;

    static juce::String getEditModeName (EditMode m)
    {
        switch (m)
        {
            case EditMode::slip:     return "Slip";
            case EditMode::grid:     return "Grid";
            case EditMode::shuffle:  return "Shuffle";
            case EditMode::spot:     return "Spot";
        }

        return {};
    }

    // Tracks hidden from the Arrangement and the Mixer (the track list shows them all).
    // Kept on the track, so it's saved with the project.
    static inline const juce::Identifier hiddenProperty { "elsewhereHidden" };

    static bool isTrackHidden (const te::Track& t)            { return t.state.getProperty (hiddenProperty, false); }
    static bool isTrackHidden (const engine::Node& track)     { return engine::Values::getBool (track, hiddenProperty.toString().toRawUTF8(), false); }

    /** Hides or shows one of the song's tracks (not a step that can be undone). */
    static void setTrackHidden (engine::OpenSong& song, const engine::Node& track, bool hidden)
    {
        const std::string name (hiddenProperty.toString().toRawUTF8());

        song.change ({}, [&] (engine::song::Writer& w)
        {
            if (hidden)
                engine::song::setProperty (w, track, name, "1", engine::song::Writer::Undo::no);
            else
                engine::song::removeProperty (w, track, name, engine::song::Writer::Undo::no);
        });
    }

    static void setTrackHidden (te::Track& t, bool hidden)
    {
        if (hidden)
            engine::edits::setProperty (t.edit, t.state, hiddenProperty, true, false);
        else
            engine::edits::removeProperty (t.edit, t.state, hiddenProperty, false);
    }

    // Which bottom panel is showing
    enum class DetailMode { devices, clip, comments, live };

    /** Where someone's mouse pointer is in the song, so the others can see it: over a track in
        the arrangement, or over a note row in a clip's piano roll. */
    struct Pointer
    {
        enum class Where { none, arrangement, pianoRoll, window };
        Where where = Where::none;
        double beat = 0.0;              // song beats (piano roll: song beats too, not the clip's)
        uint64_t track = 0;             // arrangement: the track it's over (its id)
        float yInTrack = 0.0f;          // arrangement: 0..1 down that track
        float pitch = 0.0f;             // piano roll: note number, fractional (60.5 is halfway up middle C's row)
        uint64_t clip = 0;              // piano roll: the clip open in it (its id)
        juce::String region;            // window: the part of the window it's over ("transport", "mixer"...)
        float fx = 0.0f, fy = 0.0f;     // window: 0..1 across and down that part

        bool operator== (const Pointer& o) const
        {
            return where == o.where && beat == o.beat && track == o.track && yInTrack == o.yInTrack
                    && pitch == o.pitch && clip == o.clip && region == o.region && fx == o.fx && fy == o.fy;
        }
    };

    /** Our own pointer (set by the arrangement and the piano roll as the mouse moves). */
    Pointer localPointer;
    bool holdLocalPointer = false;      // (self-tests) set localPointer themselves: the views leave it alone

    // Collaborators currently in the project (from the collaboration session)
    struct Collaborator
    {
        juce::String name;
        juce::Colour colour;
        uint64_t focusedTrack = 0;      // the track they have selected (its id)
        juce::String userId;
        Pointer pointer;                // where their mouse is, while it's somewhere we can show
    };

    std::vector<Collaborator> collaborators;

    /** A moment someone pointed at something (pressed P), shown as a ring on everyone's screen. */
    struct Ping
    {
        juce::String name;
        juce::Colour colour;
        Pointer at;
        juce::uint32 startMs = 0;

        static constexpr juce::uint32 durationMs = 2200;
        float age() const   { return (float) (juce::Time::getMillisecondCounter() - startMs) / (float) durationMs; }   // 0..1
    };

    std::vector<Ping> pings;

    /** The collaborator whose view we're following (their scroll, zoom, view and open clip), or empty. */
    juce::String followingUserId;

    /** Adds a comment on a stretch of a clip or track (set by MainComponent when comments are available). */
    std::function<void (uint64_t target, engine::TimeRange range, const juce::String& targetName)> addComment;     // a track or clip, by id

    /** Comments: marking out a new one's region in the arrangement, the one open in the notes
        book, and whether resolved ones show (in the book and on the tracks). */
    bool addingComment = false;
    juce::String openCommentId;
    bool showResolvedComments = false;

    /** Number of open comments on an item (set by MainComponent). */
    std::function<int (uint64_t)> getCommentCount;
    std::function<juce::String (uint64_t)> getCommentText;
    DetailMode detailMode = DetailMode::devices;

    /** Scrolls the arrangement so a time is in view (set by the arrangement). */
    std::function<void (double seconds)> revealTime;

    //==============================================================================
    double timeToBeat (double seconds) const        { return engine::tempoOf (edit)->toBeats (seconds); }
    double beatToTime (double b) const              { return engine::tempoOf (edit)->toSeconds (b); }

    float beatToX (double beat) const               { return (float) ((beat - viewStartBeat) * pixelsPerBeat); }
    double xToBeat (float x) const                  { return viewStartBeat + x / pixelsPerBeat; }

    float timeToX (double seconds) const            { return beatToX (timeToBeat (seconds)); }
    double xToTime (float x) const                  { return beatToTime (juce::jmax (0.0, xToBeat (x))); }

    double getBeatsPerBar() const
    {
        return engine::quarterNotesPerBar (edit);
    }

    /** Grid size that stays readable at the current zoom level. */
    double getEffectiveGrid() const
    {
        if (gridBeats > 0.0)
            return gridBeats;

        // "Adaptive" grid
        double g = 1.0 / 16.0;
        while (g * pixelsPerBeat < 12.0)
            g *= 2.0;
        return g;
    }

    double snapBeat (double beat, bool bypassSnap = false) const
    {
        if (! snapEnabled || bypassSnap || editMode == EditMode::slip)
            return juce::jmax (0.0, beat);

        auto g = getEffectiveGrid();
        return juce::jmax (0.0, std::round (beat / g) * g);
    }

    double snapBeatDown (double beat) const
    {
        auto g = getEffectiveGrid();
        return juce::jmax (0.0, std::floor (beat / g) * g);
    }

    void setZoom (double newPixelsPerBeat, float anchorX)
    {
        auto anchorBeat = xToBeat (anchorX);
        pixelsPerBeat = juce::jlimit (1.0, 800.0, newPixelsPerBeat);
        viewStartBeat = juce::jmax (0.0, anchorBeat - anchorX / pixelsPerBeat);
        sendChangeMessage();
    }

    void scrollBy (double beats)
    {
        viewStartBeat = juce::jmax (0.0, viewStartBeat + beats);
        sendChangeMessage();
    }

    //==============================================================================
    /** Whether a clip is selected. */
    bool hasSelectedClip() const
    {
        return ! selectionManager.getSelection().ofKind (engine::Selection::Kind::clip).empty();
    }

    /** The song as the views hold it (see engine::OpenSong). */
    engine::OpenSong& song() noexcept                       { return openSong; }

    /** The track the device view shows, by id: kept apart from what's selected, so selecting a
        clip or a device doesn't lose it. 0 for none, or once the track's gone. */
    uint64_t focusedTrackId() const                         { return focused != 0 && openSong.track (focused) != nullptr ? focused : 0; }
    bool isFocused (uint64_t trackId) const                 { return trackId != 0 && focusedTrackId() == trackId; }

    /** Tracktion's track for it, for what's still Tracktion's (adding and importing to it). */
    te::Track* focusedTracktionTrack() const                { return openSong.tracktionTrack (focusedTrackId()); }

    void focusTrack (uint64_t trackId)
    {
        if (focused != trackId)
        {
            focused = trackId;
            sendChangeMessage();
        }
    }

    void focusTrack (te::Track* t)                          { focusTrack (t != nullptr ? t->itemID.getRawID() : (uint64_t) 0); }

    // Group tracks whose children are hidden
    std::set<uint64_t> collapsedGroups;       // folders closed, by id

    /** The piano roll shows other tracks' notes faintly behind the clip being edited, apart from
        the tracks turned off here. */
    bool showOtherTrackNotes = false;
    std::set<uint64_t> hiddenNoteTracks;      // the tracks whose notes don't show behind the piano roll, by id

    /** The parameter an automation lane shows, by ids: its device's and its own. */
    struct AutomationChoice
    {
        uint64_t device = 0;
        juce::String param;
        bool operator== (const AutomationChoice&) const = default;
    };

    static AutomationChoice choiceOf (te::AutomatableParameter& p)
    {
        auto* device = p.getPlugin();
        return { device != nullptr ? device->itemID.getRawID() : 0, p.paramID };
    }

    /** The control a track's automation lane shows (one that doesn't exist if it shows none). */
    SongControl controlFor (uint64_t track)
    {
        auto it = automationLanes.find (track);

        if (it == automationLanes.end() || openSong.track (track) == nullptr)
            return {};

        return SongControl (openSong.tracktionEdit(), it->second.device, it->second.param.toStdString());
    }

    /** The parameter a track's automation lane shows, as Tracktion's device has it (the devices
        are Tracktion's until 15f-9c-5), or null. */
    te::AutomatableParameter* parameterFor (uint64_t track) const
    {
        auto it = automationLanes.find (track);
        auto* t = it != automationLanes.end() ? openSong.tracktionTrack (track) : nullptr;

        if (t != nullptr)
            for (auto* p : t->getAllAutomatableParams())
                if (choiceOf (*p) == it->second)
                    return p;

        return nullptr;
    }

    // Tracks showing an automation lane, and which parameter it shows
    std::map<uint64_t, AutomationChoice> automationLanes;     // by track id
    static constexpr int automationLaneHeight = 70;

    /** Tracks showing their take lanes (the takes kept from recording, for comping). */
    std::set<uint64_t> takeLanes;     // by track id
    static constexpr int takeLaneHeight = 38;

    bool isHiddenByCollapsedGroup (te::Track& t) const
    {
        for (auto p = t.getParentTrack(); p != nullptr; p = p->getParentTrack())
            if (collapsedGroups.count (p->itemID.getRawID()))
                return true;

        return false;
    }

    bool isHiddenByCollapsedGroup (const engine::Node& track) const
    {
        for (auto* p = engine::song::Track { track }.folder(); p != nullptr; p = engine::song::Track { *p }.folder())
            if (collapsedGroups.count (engine::OpenSong::idOf (*p)))
                return true;

        return false;
    }

    // Track heights, keyed by track ID
    std::map<uint64_t, int> trackHeights;
    static constexpr int defaultTrackHeight = 90;    // room for the name, fader and input rows
    static constexpr int minTrackHeight = 26;

    int getTrackHeight (te::Track& t) const     { return getTrackHeight (t.itemID.getRawID()); }

    int getTrackHeight (uint64_t id) const
    {
        auto it = trackHeights.find (id);
        return it != trackHeights.end() ? it->second : defaultTrackHeight;
    }
};

} // namespace elsewhere
