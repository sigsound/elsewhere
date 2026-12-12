// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "EditViewState.h"
#include "Widgets.h"
#include "PluginMenu.h"
#include "Mixing.h"
#include "Routing.h"
#include "Normalise.h"
#include "Takes.h"
#include "engine/adapters/AudioDevices.h"
#include "engine/adapters/RenderPlanning.h"
#include "engine/adapters/RenderQueue.h"
#include "engine/adapters/FileInfo.h"
#include "engine/adapters/SongState.h"
#include "engine/adapters/SongMixer.h"

namespace elsewhere
{
//==============================================================================
/** Pops up the list of inputs (audio interface channels / MIDI devices) for a track. */
inline void showInputMenu (te::AudioTrack& track, juce::Component* target)
{
    juce::PopupMenu m;
    auto trackRef = te::AudioTrack::Ptr (&track);
    auto current = EngineHelpers::getInputOnTrack (track);

    m.addItem ("No Input", true, current == nullptr, [trackRef]
    {
        EngineHelpers::clearInputsFromTrack (*trackRef);
        engine::edits::setProperty (trackRef->edit, trackRef->state, EngineHelpers::armedByHandProp(), false, false);
    });
    m.addSectionHeader ("Audio Inputs");

    for (auto instance : track.edit.getAllInputDevices())
    {
        auto& dev = instance->getInputDevice();

        if (dev.getDeviceType() == te::InputDevice::waveDevice)
            m.addItem (dev.getAliasOrName(), true, instance == current, [trackRef, instance]
            {
                EngineHelpers::clearInputsFromTrack (*trackRef);
                EngineHelpers::assignInputToTrack (*instance, *trackRef);
            });
    }

    m.addSectionHeader ("MIDI Inputs");

    for (auto instance : track.edit.getAllInputDevices())
    {
        auto& dev = instance->getInputDevice();

        if (dev.getDeviceType() == te::InputDevice::physicalMidiDevice
             || dev.getDeviceType() == te::InputDevice::virtualMidiDevice)
            m.addItem (dev.getAliasOrName(), true, instance == current, [trackRef, instance]
            {
                EngineHelpers::clearInputsFromTrack (*trackRef);
                EngineHelpers::assignInputToTrack (*instance, *trackRef);
                engine::edits::setProperty (trackRef->edit, trackRef->state, EngineHelpers::armedByHandProp(), true, false);   // a chosen input stays
            });
    }

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target));
}

inline juce::String getInputName (te::AudioTrack& track)
{
    if (auto in = EngineHelpers::getInputOnTrack (track))
        return in->getInputDevice().getAliasOrName();

    return "No Input";
}

/** Pops up where a track plays to: Main (the default output), a bus (any other track), a
    hardware output or nowhere (for a track that only keys a sidechain). Tracks in a group play
    through the group, so they don't have the choice; buses that would loop aren't offered. */
inline void showOutputMenu (engine::OpenSong& song, uint64_t trackId, juce::Component* target)
{
    auto* n = song.track (trackId);

    if (n == nullptr || ! n->hasType ("TRACK") || engine::song::Routing (song.root()).isPartOfSubmix (*n))
        return;

    auto* s = &song;
    juce::PopupMenu m;
    m.addItem ("Main", true, SongMixer::playsToMain (song, trackId), [s, trackId] { SongMixer::setOutput (*s, trackId, 0); });
    m.addSectionHeader ("Buses");

    // Buses first-class; any other track can take one in too, from the submenu
    juce::PopupMenu others;

    for (auto& t : engine::song::tracksOf (song.root()))
    {
        const auto id = t.id();

        if (! t.node.hasType ("TRACK") || id == trackId || engine::OpenSong::isReturn (t.node))
            continue;

        auto& menu = engine::song::isBus (song.root(), t.node) ? m : others;
        menu.addItem (SongMixer::nameOf (t.node), SongMixer::canOutputTo (song, trackId, id), SongMixer::playsTo (song, trackId, id),
                      [s, trackId, id] { SongMixer::setOutput (*s, trackId, id); });
    }

    if (others.getNumItems() > 0)
        m.addSubMenu ("Other Tracks", others);

    m.addItem ("New Bus", [s, trackId]
    {
        // One undo for the bus and the route into it (the new track is Tracktion's to make, until 15h)
        s->newStep ("New bus");

        if (auto bus = Routing::createBus (s->tracktionEdit()))
            if (auto* t = s->track (trackId); t != nullptr)
                if (auto* b = s->track (bus->itemID.getRawID()))
                    s->change ({}, [&] (engine::song::Writer& w) { engine::song::setOutputToTrack (w, s->root(), *t, b); });
    });

    m.addSectionHeader ("Audio Outputs");
    const auto current = SongMixer::outputDeviceOf (*n);

    for (auto* dev : engine::AudioDevices::getAudioOutputs (song.tracktionEdit().engine))
    {
        if (dev->isEnabled())
        {
            auto id = dev->getDeviceID();
            m.addItem (dev->getName(), true, ! SongMixer::playsToMain (song, trackId) && juce::String (current) == id,
                       [s, trackId, id, name = dev->getName()]
            {
                if (auto* t = s->track (trackId))
                    s->change ("Output to " + name, [&] (engine::song::Writer& w) { engine::song::setTrackOutput (w, *t, id.toStdString()); });
            });
        }
    }

    m.addSeparator();
    m.addItem ("No Output", true, SongMixer::playsToNothing (song, trackId), [s, trackId] { SongMixer::setNoOutput (*s, trackId); });

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target));
}

//==============================================================================
/** Renders a track (clips + devices) to a WAV and puts it on a new audio track below, muting the original. */
inline void bounceTrack (te::AudioTrack& track, te::Edit& edit, EditViewState& evs)
{
    auto length = edit.getLength();

    if (length <= 0s)
        return;

    auto folder = edit.editFileRetriever ? edit.editFileRetriever().getParentDirectory().getChildFile ("Samples/Bounced")
                                         : juce::File::getSpecialLocation (juce::File::tempDirectory);
    folder.createDirectory();
    auto file = folder.getNonexistentChildFile (juce::File::createLegalFileName (track.getName() + " (bounce)"), ".wav", false);

    Playback (edit).stopAndDisconnect();

    // The track as it sounds through its devices and fader, its tail played out, at the
    // device's rate in 24 bits. Not through the song's output devices: the bounce plays
    // through them again from its own track.
    engine::RenderPlan::Spec spec;
    spec.tracks = { engine::RenderPlanning::idOf (track.itemID) };
    spec.time = std::pair { 0.0, length.inSeconds() };
    spec.destination = file.getFullPathName().toStdString();
    spec.sampleRate = edit.engine.getDeviceManager().getSampleRate();
    spec.bitDepth = 24;
    spec.channelLayout = "stereo";
    spec.usePlugins = true;
    spec.useMasterPlugins = false;
    spec.includeTails = true;

    juce::String error;

    if (! engine::RenderQueue::renderNow (edit, spec, "Bouncing " + track.getName(), error))
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Bounce failed", "Couldn't render " + track.getName() + ": " + error);
        return;
    }

    edit.getUndoManager().beginNewTransaction ("Bounce track");
    auto newTrack = engine::edits::insertNewAudioTrack (edit, track.getParentTrack(), &track);

    if (newTrack == nullptr)
        return;

    engine::edits::setName (*newTrack, track.getName() + " (bounce)");
    engine::edits::setColour (*newTrack, track.getColour());
    newTrack->getClipSlotList().ensureNumberOfSlots (edit.getSceneList().getScenes().size());
    auto af = engine::FileInfo::of (edit.engine, file);

    if (auto clip = engine::edits::insertWaveClip (*newTrack, newTrack->getName(), file, { { 0s, te::TimeDuration::fromSeconds (af->lengthInSeconds()) }, {} }))
    {
        engine::edits::setAutoTempo (*clip, false);
        engine::edits::setFadeIn (*clip, {});
        engine::edits::setFadeOut (*clip, {});
    }

    // The bounce includes the original track's devices and fader
    Mixing::ensureSends (*newTrack);
    engine::edits::setMuted (track, true);
    evs.focusTrack (newTrack.get());
}

//==============================================================================
/** Who a colour choice belongs to. A group has one colour for all of it, and its tracks show tones
    of it (see Theme::ofTrack), so choosing a colour on any of them colours the whole group. */
inline te::Track& colourOwner (te::Track& track)
{
    auto* owner = &track;
    while (auto group = owner->getParentFolderTrack())
        owner = group;
    return *owner;
}

/** The twelve track colours, ticking the current one. Item IDs 1-12. */
inline juce::PopupMenu colourMenu (te::Track& track)
{
    juce::PopupMenu colours;
    auto current = colourOwner (track).getColour();

    for (int i = 0; i < 12; ++i)
    {
        auto stored = EngineHelpers::trackColourFor (i);
        colours.addColouredItem (i + 1, Themes::colourNames[i], Theme::forTrack (stored), true, current == stored, nullptr);
    }

    return colours;
}

inline void applyColourChoice (te::Track& track, int result)
{
    if (result < 1 || result > 12)
        return;

    auto& owner = colourOwner (track);
    owner.edit.getUndoManager().beginNewTransaction (owner.isFolderTrack() ? "Group colour" : "Track colour");
    engine::edits::setColour (owner, EngineHelpers::trackColourFor (result - 1));
}

/** The colour menu on its own, e.g. from the colour disc on a track's header. */
inline void showColourMenu (te::Track& track, juce::Component* target)
{
    colourMenu (track).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target),
                                      [ref = te::Track::Ptr (&track)] (int result) { applyColourChoice (*ref, result); });
}

/** The same, for one of the song's tracks by id: the group at the top of its groups owns the colour. */
inline const engine::Node* colourOwner (const engine::Node& track)
{
    auto* owner = &track;

    while (auto* group = engine::song::Track { *owner }.folder())
        owner = group;

    return owner;
}

inline juce::PopupMenu colourMenu (const engine::Node& track)
{
    juce::PopupMenu colours;
    const auto current = engine::song::colourOf (*colourOwner (track));

    for (int i = 0; i < 12; ++i)
    {
        auto stored = EngineHelpers::trackColourFor (i);
        colours.addColouredItem (i + 1, Themes::colourNames[i], Theme::forTrack (stored), true, current == stored.getARGB(), nullptr);
    }

    return colours;
}

inline void applyColourChoice (engine::OpenSong& song, uint64_t trackId, int result)
{
    auto* track = song.track (trackId);

    if (track == nullptr || result < 1 || result > 12)
        return;

    auto* owner = colourOwner (*track);
    song.change (engine::OpenSong::isFolder (*owner) ? "Group colour" : "Track colour", [&] (engine::song::Writer& w)
    {
        engine::song::setColour (w, *owner, EngineHelpers::trackColourFor (result - 1).getARGB());
    });
}

inline void showColourMenu (engine::OpenSong& song, uint64_t trackId, juce::Component* target)
{
    if (auto* track = song.track (trackId))
        colourMenu (*track).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target),
                                           [s = &song, trackId] (int result) { applyColourChoice (*s, trackId, result); });
}

/** Menu of per-track actions, shared by the arrangement headers and session strips. */
inline void showTrackMenu (te::Track& track, EditViewState& evs, std::function<void()> onRename)
{
    juce::PopupMenu m;
    auto trackRef = te::Track::Ptr (&track);
    auto& edit = track.edit;

    m.addItem ("Rename", [onRename] { if (onRename) onRename(); });
    m.addSubMenu (track.getParentFolderTrack() != nullptr || track.isFolderTrack() ? "Group Colour" : "Colour", colourMenu (track));

    if (dynamic_cast<te::AudioTrack*> (&track) != nullptr || dynamic_cast<te::FolderTrack*> (&track) != nullptr)
        m.addItem ("Add Device...", [trackRef] { PluginMenu::showForTrack (*trackRef, -1); });

    if (auto at = dynamic_cast<te::AudioTrack*> (&track); at != nullptr && ! Mixing::isReturnTrack (track))
    {
        auto atRef = te::AudioTrack::Ptr (at);
        bool frozen = at->isFrozen (te::Track::individualFreeze);

        m.addSeparator();
        m.addItem (frozen ? "Unfreeze Track" : "Freeze Track", [atRef, frozen]
        {
            engine::edits::setFrozen (*atRef, ! frozen);
        });
        m.addItem ("Bounce to New Audio Track", [atRef, &edit, &evs] { bounceTrack (*atRef, edit, evs); });

        // All its clips together by default, so the balance between them stays
        auto& song = evs.song();
        const auto trackId = at->itemID.getRawID();
        m.addItem ("Normalize Track...", ! Normalise::audioClipsOf (song, trackId).empty(), false, [&song, trackId]
        {
            Normalise::showForClips (song, Normalise::audioClipsOf (song, trackId), Normalise::Process::together);
        });
    }

    m.addSeparator();

    auto selectedTracks = evs.selectionManager.getItemsOfType<te::Track>();
    if (! selectedTracks.contains (&track))
        selectedTracks.add (&track);

    m.addItem ("Group Tracks  (Cmd+G)", [selectedTracks, &edit, &evs]
    {
        edit.getUndoManager().beginNewTransaction ("Group tracks");
        if (auto g = Mixing::groupTracks (edit, selectedTracks))
            evs.focusTrack (g);
    });

    // Into a group that's already there (dragging a track onto a group's header does the same)
    {
        juce::PopupMenu groups;
        auto moving = Mixing::movableTracks (edit, selectedTracks);

        for (auto t : te::getAllTracks (edit))
        {
            auto g = dynamic_cast<te::FolderTrack*> (t);

            if (g == nullptr || ! Mixing::canMoveTracks (edit, moving, *g, Mixing::TrackDrop::into))
                continue;

            bool allInIt = true;
            for (auto mt : moving)
                allInIt = allInIt && mt->getParentTrack() == g;

            if (! allInIt)
                groups.addItem (g->getName(), [moving, gRef = te::Track::Ptr (g), &edit]
                {
                    edit.getUndoManager().beginNewTransaction ("Move to group");
                    Mixing::moveTracks (edit, moving, *gRef, Mixing::TrackDrop::into);
                });
        }

        if (groups.getNumItems() > 0)
            m.addSubMenu ("Move to Group", groups);
    }

    // Out of its group, to just after it
    if (auto parent = track.getParentTrack(); parent != nullptr && parent->isFolderTrack())
        m.addItem ("Remove from Group", [selectedTracks, parentRef = te::Track::Ptr (parent), &edit]
        {
            edit.getUndoManager().beginNewTransaction ("Remove from group");
            Mixing::moveTracks (edit, selectedTracks, *parentRef, Mixing::TrackDrop::after);
        });

    if (auto ft = dynamic_cast<te::FolderTrack*> (&track))
        m.addItem ("Ungroup", [ft, &edit, &evs]
        {
            edit.getUndoManager().beginNewTransaction ("Ungroup");
            evs.selectionManager.deselectAll();
            evs.focusTrack (nullptr);
            Mixing::ungroup (edit, *ft);
        });

    m.addSeparator();
    m.addItem ("Delete Track", [trackRef, &edit, &evs]
    {
        evs.selectionManager.deselectAll();
        engine::edits::deleteTrack (trackRef.get());
    });

    m.showMenuAsync ({}, [trackRef] (int result) { applyColourChoice (*trackRef, result); });
}

//==============================================================================
/** How a track is described to screen readers. */
namespace TrackSpeech
{
    inline juce::String name (const te::Track& t)
    {
        return t.isMasterTrack() ? juce::String ("Main") : t.getName();
    }

    /** The name of the track's colour from the colour menu ("Ember"), if it has one of those. */
    inline juce::String colourName (const te::Track& t)
    {
        const auto c = t.getColour();

        for (int i = 0; i < 12; ++i)
            if (c.getARGB() == EngineHelpers::trackColourFor (i).getARGB())
                return Themes::colourNames[i];

        return {};
    }

    /** What kind of track it is and its colour: "group, Ember". */
    inline juce::String kind (const te::Track& t)
    {
        juce::StringArray parts;
        parts.add (t.isMasterTrack() ? "main output" : t.isFolderTrack() ? "group" : Mixing::isReturnTrack (t) ? "return track" : "track");

        if (! t.isMasterTrack())
            parts.add (colourName (t));

        parts.removeEmptyStrings();
        return parts.joinIntoString (", ");
    }

    /** What's switched on: "muted, soloed, armed". */
    inline juce::String states (te::Track& t)
    {
        juce::StringArray parts;

        if (engine::isMuted (t, false))  parts.add ("muted");
        if (engine::isSoloed (t, false))   parts.add ("soloed");

        if (auto at = dynamic_cast<te::AudioTrack*> (&t))
            if (EngineHelpers::isTrackArmed (*at))
                parts.add ("armed");

        return parts.joinIntoString (", ");
    }

    // The same, from the song
    inline juce::String name (const engine::Node& t)
    {
        return engine::OpenSong::isMaster (t) ? juce::String ("Main") : juce::String::fromUTF8 (engine::song::Track { t }.displayName().c_str());
    }

    inline juce::String colourName (const engine::Node& t)
    {
        const auto c = engine::song::colourOf (t);

        for (int i = 0; i < 12; ++i)
            if (c == EngineHelpers::trackColourFor (i).getARGB())
                return Themes::colourNames[i];

        return {};
    }

    inline juce::String kind (const engine::Node& t)
    {
        using S = engine::OpenSong;
        juce::StringArray parts;
        parts.add (S::isMaster (t) ? "main output" : S::isFolder (t) ? "group" : S::isReturn (t) ? "return track" : "track");

        if (! S::isMaster (t))
            parts.add (colourName (t));

        parts.removeEmptyStrings();
        return parts.joinIntoString (", ");
    }

    /** All of it, for announcing a track when it's selected from the keyboard. */
    inline juce::String describe (te::Track& t)
    {
        juce::StringArray parts { name (t), kind (t), states (t) };
        parts.removeEmptyStrings();
        return parts.joinIntoString (", ");
    }
}

//==============================================================================
/** Dragging track headers to reorder tracks or move them into a group. */
namespace TrackDrag
{
    inline const juce::String prefix { "elsewhere-tracks:" };

    /** What a drag from `t` moves: every selected track if `t` is one of them, otherwise just `t`. */
    inline juce::Array<te::Track*> tracksFor (EditViewState& evs, te::Track& t)
    {
        juce::Array<te::Track*> list;

        if (evs.selectionManager.isSelected (&t))
            list = evs.selectionManager.getItemsOfType<te::Track>();

        if (list.isEmpty())
            list.add (&t);

        return Mixing::movableTracks (t.edit, list);
    }

    /** The same, for one of the song's tracks by id. */
    inline std::vector<uint64_t> tracksFor (EditViewState& evs, uint64_t track)
    {
        using K = engine::Selection::Kind;
        const auto& selection = evs.selectionManager.getSelection();
        std::vector<uint64_t> ids;

        if (selection.isSelected ({ K::track, track }))
            for (auto& i : selection.ofKind (K::track))
                ids.push_back (i.id);

        if (ids.empty())
            ids.push_back (track);

        return Mixing::movableTracks (evs.song(), ids);
    }

    inline juce::var describe (const juce::Array<te::Track*>& tracks)
    {
        juce::StringArray ids;
        for (auto t : tracks)
            ids.add (t->itemID.toString());

        return prefix + ids.joinIntoString (",");
    }

    inline juce::var describe (const std::vector<uint64_t>& tracks)
    {
        juce::StringArray ids;
        for (auto id : tracks)
            ids.add (juce::String ((juce::int64) id));

        return prefix + ids.joinIntoString (",");
    }

    /** The tracks a drag carries, by id (those still in the song). */
    inline std::vector<uint64_t> idsIn (const engine::OpenSong& song, const juce::var& description);

    inline bool isTrackDrag (const juce::var& description)
    {
        return description.isString() && description.toString().startsWith (prefix);
    }

    inline juce::Array<te::Track*> tracksIn (te::Edit& edit, const juce::var& description)
    {
        juce::Array<te::Track*> list;

        if (isTrackDrag (description))
            for (auto& id : juce::StringArray::fromTokens (description.toString().fromFirstOccurrenceOf (prefix, false, false), ",", {}))
                if (auto t = te::findTrackForID (edit, te::EditItemID::fromString (id)))
                    list.add (t);

        return list;
    }

    inline std::vector<uint64_t> idsIn (const engine::OpenSong& song, const juce::var& description)
    {
        std::vector<uint64_t> ids;

        if (isTrackDrag (description))
            for (auto& id : juce::StringArray::fromTokens (description.toString().fromFirstOccurrenceOf (prefix, false, false), ",", {}))
                if (auto raw = (uint64_t) id.getLargeIntValue(); song.track (raw) != nullptr)
                    ids.push_back (raw);

        return ids;
    }
}

//==============================================================================
/** A small send knob: the return's letter, blue when post-fader, yellow when pre-fader.
    Right-click to switch between pre- and post-fader. */
class SendKnob : public juce::Component
{
public:
    /** The knob for one of a track's sends, by the track's id and the send's. */
    SendKnob (engine::OpenSong& s, uint64_t track, uint64_t send)
        : song (s), trackId (track), sendId (send), knob (SongControl (s.tracktionEdit(), send, "send level"), juce::Slider::RotaryHorizontalVerticalDrag)
    {
        knob.addMouseListener (this, false);
        addAndMakeVisible (knob);
        setFocusContainerType (juce::Component::FocusContainerType::focusContainer);
        update();
    }

    /** Whether the send's device plays yet: one that has just come over a collaboration
        connection, say, is on the song a moment before the device that plays it is made. */
    static bool canShow (engine::OpenSong& s, uint64_t send)
    {
        return SongControl (s.tracktionEdit(), send, "send level").exists();
    }

    void update()
    {
        const bool pre = isPre();
        // One ink for every send: pre-fader is marked by the line under its letter
        knob.setColour (juce::Slider::rotarySliderFillColourId, Colours::text);
        auto tip = "Send to Return " + letter() + (pre ? " (pre-fader)" : " (post-fader)") + ". Right-click to switch.";
        knob.setTooltip (tip);
        knob.setTitle ("Send to Return " + letter());
        knob.setDescription (pre ? "pre-fader" : "post-fader");
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().removeFromLeft (8);
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (9.0f, juce::Font::bold));
        g.drawText (letter(), area, juce::Justification::centred);

        // Pre-fader sends underline their letter, so the difference isn't only the knob's colour
        if (isPre())
            g.fillRect (juce::Rectangle<float> (6.0f, 1.0f).withCentre ({ (float) area.getCentreX(), (float) area.getCentreY() + 6.0f }));
    }

    void resized() override     { knob.setBounds (getLocalBounds().withTrimmedLeft (8).expanded (0, 2)); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu())
            return;

        const bool pre = isPre();
        juce::PopupMenu m;
        m.addItem ("Post-fader (follows the track's fader)", true, ! pre, [this] { setPre (false); });
        m.addItem ("Pre-fader (independent of the fader)", true, pre, [this] { setPre (true); });
        m.showMenuAsync ({});
    }

    /** Switches it before or after the fader, a step to undo (as its menu does). */
    void setPre (bool pre)                  { SongMixer::setPreFader (song, trackId, sendId, pre); update(); }
    bool isPre() const                      { return SongMixer::isPreFader (song, trackId, sendId); }

    uint64_t getSendId() const noexcept     { return sendId; }
    ParameterSlider& getKnob() noexcept     { return knob; }

private:
    engine::OpenSong& song;
    const uint64_t trackId, sendId;
    ParameterSlider knob;

    juce::String letter() const             { return Mixing::busLetter (juce::jmax (0, SongMixer::busOf (song, sendId))); }
};

//==============================================================================
class TrackHeader : public juce::Component,
                    public juce::DragAndDropTarget,
                    private juce::ChangeListener,
                    private engine::OpenSong::Listener,
                    private juce::Timer
{
public:
    static constexpr int indentPerLevel = 12;

    /** The header for one of the song's tracks, by id (one that plays clips, a group or the master). */
    TrackHeader (EditViewState& evs, uint64_t id)
        : viewState (evs), song (evs.song()), trackId (id), track (song.tracktionTrack (id))
    {
        jassert (track != nullptr);
        auto& t = *track;   // (its devices, input and menus are still Tracktion's until 15f-9c-5)

        name.setFont (juce::FontOptions (13.0f));
        name.setMinimumHorizontalScale (1.0f);     // long names end in "..." rather than squeezing
        name.setInterceptsMouseClicks (false, false);
        name.setEditable (false, true, false);
        name.onTextChange = [this]
        {
            if (auto* n = node())
                song.change ({}, [&] (engine::song::Writer& w) { engine::song::setName (w, *n, name.getText().toStdString()); });
        };
        addAndMakeVisible (name);

        // Screen readers see each header as a group named after its track, holding its controls
        setFocusContainerType (juce::Component::FocusContainerType::focusContainer);

        audioTrack = dynamic_cast<te::AudioTrack*> (&t);
        folderTrack = dynamic_cast<te::FolderTrack*> (&t);
        isMaster = t.isMasterTrack();
        bool hasMixer = audioTrack != nullptr || folderTrack != nullptr;

        if (hasMixer)
        {
            addAndMakeVisible (soloButton);
            addAndMakeVisible (muteButton);

            muteButton.onClick = [this] { toggleMute(); refresh(); };
            soloButton.onClick = [this] { clickSolo(); refresh(); };

            if (auto vp = Mixing::findVolume (t))
            {
                volume = std::make_unique<ParameterSlider> (*vp->volParam, juce::Slider::LinearBar);
                pan = std::make_unique<ParameterSlider> (*vp->panParam, juce::Slider::RotaryHorizontalVerticalDrag);
            }

            if (auto lm = Mixing::findMeter (t))
                meter = std::make_unique<LevelMeter> (lm->measurer);
        }

        if (audioTrack != nullptr && ! isReturn())
        {
            addAndMakeVisible (armButton);
            armButton.onClick = [this]
            {
                if (! EngineHelpers::trackHasInput (*audioTrack))
                {
                    showInputMenu (*audioTrack, &inputButton);
                    return;
                }

                EngineHelpers::armTrack (*audioTrack, ! EngineHelpers::isTrackArmed (*audioTrack));
                refresh();
            };

            inputButton.onClick = [this] { showInputMenu (*audioTrack, &inputButton); };
            inputButton.setColour (juce::TextButton::buttonColourId, Colours::panelDark);
            addAndMakeVisible (inputButton);
        }

        // The output shows in the wide headers (Record & Mix)
        if (audioTrack != nullptr || folderTrack != nullptr)
        {
            outputButton.onClick = [this] { showOutputMenu (song, trackId, &outputButton); };
            outputButton.setColour (juce::TextButton::buttonColourId, Colours::panelDark);
            outputButton.setTooltip ("Output");
            addChildComponent (outputButton);
        }

        if (t.isMasterTrack())
        {
            if (auto vp = t.edit.getMasterVolumePlugin())
            {
                volume = std::make_unique<ParameterSlider> (*vp->volParam, juce::Slider::LinearBar);
                pan = std::make_unique<ParameterSlider> (*vp->panParam, juce::Slider::RotaryHorizontalVerticalDrag);
            }

            if (auto lm = getMasterMeterPlugin (t.edit))
                meter = std::make_unique<LevelMeter> (lm->measurer);
        }

        if (volume != nullptr)
        {
            volume->setColour (juce::Slider::trackColourId, Colours::textDim.withAlpha (0.55f));
            addAndMakeVisible (*volume);
            addAndMakeVisible (*pan);
        }

        if (meter != nullptr)
            addAndMakeVisible (*meter);

        if (folderTrack != nullptr)
        {
            collapseButton.setToggleable (true);
            collapseButton.onClick = [this]
            {
                auto& set = viewState.collapsedGroups;
                if (set.count (itemId())) set.erase (itemId()); else set.insert (itemId());
                viewState.sendChangeMessage();
            };
            addAndMakeVisible (collapseButton);
        }

        if (audioTrack != nullptr)
        {
            arrangementButton.setTitle ("Back to Arrangement");
            arrangementButton.setTooltip ("This track is playing Session clips, so its Arrangement clips are silent. "
                                          "Click to go back to the Arrangement.");
            arrangementButton.setColour (juce::TextButton::buttonColourId, Colours::accent);
            arrangementButton.setColour (juce::TextButton::textColourOffId, Colours::textInverse);
            arrangementButton.onClick = [this] { EngineHelpers::backToArrangement (*audioTrack); refresh(); };
            addChildComponent (arrangementButton);
        }

        rebuildSends();

        automationButton.setTooltip ("Show automation lane");
        automationButton.onClick = [this] { if (onToggleAutomation) onToggleAutomation(); };
        addAndMakeVisible (automationButton);

        // Shows only once the track has takes, with how many
        takesButton.onClick = [this]
        {
            auto& set = viewState.takeLanes;
            if (set.count (itemId())) set.erase (itemId()); else set.insert (itemId());
            viewState.sendChangeMessage();
        };
        addChildComponent (takesButton);

        song.addListener (this);
        viewState.selectionManager.addChangeListener (this);
        refresh();
        startTimerHz (4);
    }

    ~TrackHeader() override
    {
        viewState.selectionManager.removeChangeListener (this);
        song.removeListener (this);
    }

    uint64_t getTrackId() const noexcept    { return trackId; }
    bool isMasterTrack() const noexcept     { return isMaster; }

    /** What it shows, for tests: name, mute, solo, indent, return, colour. */
    juce::String describe() const
    {
        return name.getText() + (muteButton.getToggleState() ? " muted" : "") + (soloButton.getToggleState() ? " soloed" : "")
               + " indent " + juce::String (getIndent()) + (isReturn() ? " return" : "") + " " + getTrackColour().toDisplayString (true);
    }

    /** Tracktion's track, for the Arrangement until it holds ids (15f-9c-3). */
    te::Track* getTrack() const     { return track.get(); }

    std::function<void()> onToggleAutomation;

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<A11y::Handler> (*this, juce::AccessibilityRole::group,
            A11y::Handler::Info {
                [this] { auto* n = node(); return n != nullptr ? TrackSpeech::name (*n) : juce::String(); },
                [this] { auto* n = node(); return n != nullptr ? TrackSpeech::kind (*n) : juce::String(); },
                {},
                [this] (juce::AccessibleState s)
                {
                    s = s.withSelectable();
                    return isSelected() ? s.withSelected() : s;
                } },
            juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this]
            {
                selection().selectOnly (item());
                viewState.focusTrack (trackId);
            }));
    }

    void paint (juce::Graphics& g) override
    {
        bool focused = viewState.isFocused (trackId);
        bool selected = isSelected();

        // Orbit: no panels or lines; the focused track sits on a soft rounded panel
        g.fillAll (Colours::background);

        if (focused || selected)
        {
            g.setColour (selected ? Theme::raisedSurface() : Colours::panel);
            g.fillRoundedRectangle (getLocalBounds().toFloat().withTrimmedLeft ((float) getIndent()).reduced (4.0f, 2.0f), 10.0f);
        }

        // The track's colour as a disc; click it to change it (a group's tracks share the group's)
        if (! isMaster)
        {
            g.setColour (getTrackColour());
            g.fillEllipse (colourDisc.toFloat().withSizeKeepingCentre (folderTrack != nullptr ? 13.0f : 11.0f, folderTrack != nullptr ? 13.0f : 11.0f));
        }

        if (isReturn())
        {
            g.setColour (Colours::textDim);
            g.setFont (juce::FontOptions (9.0f));
            g.drawText ("return", getLocalBounds().removeFromBottom (14).withTrimmedLeft (getIndent() + 14), juce::Justification::centredLeft);
        }
    }

    /** Collaborators working on this track: coloured initials next to the name. */
    void paintOverChildren (juce::Graphics& g) override
    {
        auto x = (float) (arrangementButton.isVisible() ? arrangementButton.getX() : automationButton.getX()) - 4.0f;

        for (auto& c : viewState.collaborators)
        {
            if (c.focusedTrack != itemId())
                continue;

            x -= 15.0f;
            auto dot = juce::Rectangle<float> (x, (float) automationButton.getY() + 2.0f, 14.0f, 14.0f);
            g.setColour (c.colour);
            g.fillEllipse (dot);
            g.setColour (Colours::textInverse);
            g.setFont (juce::FontOptions (9.0f, juce::Font::bold));
            g.drawText (c.name.substring (0, 1).toUpperCase(), dot.toNearestInt(), juce::Justification::centred);
        }

        // Where dragged tracks would land: a line above or below, or the group outlined to go into it
        if (dropPlace.has_value())
        {
            auto area = getLocalBounds().toFloat().withTrimmedLeft ((float) getIndent()).reduced (4.0f, 1.0f);
            g.setColour (Colours::accent);

            if (*dropPlace == Mixing::TrackDrop::into)
                g.drawRoundedRectangle (area.reduced (1.0f), 10.0f, 2.0f);
            else
                g.fillRoundedRectangle (area.withHeight (3.0f).withY (*dropPlace == Mixing::TrackDrop::before ? 0.0f : (float) getHeight() - 3.0f), 1.5f);
        }
    }

    //==============================================================================
    // Dragging headers: onto another track to move next to it, onto a group to move into it
    bool isInterestedInDragSource (const SourceDetails& d) override
    {
        return TrackDrag::isTrackDrag (d.description);
    }

    void itemDragEnter (const SourceDetails& d) override    { itemDragMove (d); }

    void itemDragMove (const SourceDetails& d) override
    {
        setDropPlace (dropPlaceFor (d));

        if (auto vp = findParentComponentOfClass<juce::Viewport>())
        {
            auto p = vp->getLocalPoint (this, d.localPosition);
            vp->autoScroll (p.x, p.y, 30, 12);
        }
    }

    void itemDragExit (const SourceDetails&) override       { setDropPlace (std::nullopt); }

    void itemDropped (const SourceDetails& d) override
    {
        auto where = dropPlaceFor (d);
        setDropPlace (std::nullopt);

        if (! where.has_value())
            return;

        // After this returns: moving tracks rebuilds the rows, this header included (so by id)
        juce::MessageManager::callAsync ([moving = TrackDrag::idsIn (song, d.description), s = &song, target = trackId, w = *where]
        {
            Mixing::moveTracks (*s, moving, target, w, w == Mixing::TrackDrop::into ? "Move to group" : "Move tracks");
        });
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedLeft (getIndent() + 10).withTrimmedRight (6).reduced (0, 6);

        if (meter != nullptr)
            meter->setBounds (r.removeFromRight (5).reduced (0, 2));

        r.removeFromRight (6);
        auto top = r.removeFromTop (20);

        if (folderTrack != nullptr)
            collapseButton.setBounds (top.removeFromLeft (18).reduced (1));

        colourDisc = top.removeFromLeft (20);

        for (auto* b : { &muteButton, &soloButton, &armButton })
            if (b->isVisible())
                b->setBounds (top.removeFromRight (20).reduced (1));

        automationButton.setBounds (top.removeFromRight (20).reduced (1));

        if (takesButton.isVisible())
            takesButton.setBounds (top.removeFromRight (20).reduced (1));

        if (arrangementButton.isVisible())
            arrangementButton.setBounds (top.removeFromRight (22).reduced (1));
        top.removeFromRight (4);
        name.setBounds (top);

        // Each row shows only once it fits at full size (padding, name, fader, input), so dragging a
        // track shorter drops rows instead of squashing them
        auto showMixer = getHeight() >= 6 + 20 + 3 + 18 + 6;

        if (volume != nullptr) volume->setVisible (showMixer);
        if (! showMixer)
            for (auto* s : sends)
                s->setVisible (false);
        if (pan != nullptr)    pan->setVisible (showMixer);

        // Wide headers have the input and output side by side
        auto wide = getWidth() >= 260;
        auto showRouting = showMixer && getHeight() >= 6 + 20 + 3 + 18 + 3 + 16 + 6;
        inputButton.setVisible (showRouting && audioTrack != nullptr && ! isReturn());
        outputButton.setVisible (showRouting && wide && (audioTrack != nullptr || folderTrack != nullptr));

        if (showMixer)
        {
            r.removeFromTop (3);
            auto row = r.removeFromTop (18);

            if (pan != nullptr)
                pan->setBounds (row.removeFromRight (22).expanded (0, 2));

            row.removeFromRight (4);

            // Send knobs between the fader and pan, as many as fit
            for (auto* s : sends)
                s->setVisible (false);

            for (auto* s : sends)
            {
                if (row.getWidth() < 26 + 56)
                    break;
                s->setBounds (row.removeFromRight (26));
                s->setVisible (true);
            }

            if (! sends.isEmpty())
                row.removeFromRight (4);

            if (volume != nullptr)
                volume->setBounds (row);

            r.removeFromTop (3);

            auto routing = r.removeFromTop (16);

            if (outputButton.isVisible())
            {
                auto half = (routing.getWidth() - 4) / 2;
                outputButton.setBounds (routing.removeFromRight (half));
                routing.removeFromRight (4);
            }

            if (inputButton.isVisible())
                inputButton.setBounds (routing);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        canDragTracks = selectOnlyOnMouseUp = false;
        beginResizeIfAtEdge (e);

        if (resizing)
            return;

        if (colourDisc.contains (e.getPosition()) && ! isMaster && ! e.mods.isPopupMenu())
        {
            showColourMenu (song, trackId, this);
            return;
        }

        auto& sm = selection();
        const bool alreadyInSelection = isSelected() && sm.ofKind (engine::Selection::Kind::track).size() > 1;

        // Cmd/shift-click builds a multi-selection (e.g. to group tracks). A plain click on one of
        // several selected tracks waits for the mouse up, so the whole selection can be dragged.
        if (e.mods.isCommandDown() || e.mods.isShiftDown())
            sm.add (item());
        else if (alreadyInSelection && ! e.mods.isPopupMenu())
            selectOnlyOnMouseUp = true;
        else if (! (e.mods.isPopupMenu() && isSelected()))
            sm.selectOnly (item());

        viewState.focusTrack (trackId);
        canDragTracks = ! e.mods.isPopupMenu() && ! isMaster && ! isReturn();

        if (e.mods.isPopupMenu() && ! isMaster)
            showTrackMenu (*track, viewState, [this] { name.showEditor(); });
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (! isMaster)
            name.showEditor();
    }

    /** Drag the bottom edge to resize the track height; drag anywhere else to move the track
        (onto a group's header to put it in the group). */
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (resizing)
        {
            viewState.trackHeights[itemId()] = juce::jmax (EditViewState::minTrackHeight, dragStartHeight + e.getDistanceFromDragStartY());
            viewState.sendChangeMessage();
            return;
        }

        if (canDragTracks && e.getDistanceFromDragStart() > 5)
        {
            canDragTracks = selectOnlyOnMouseUp = false;

            if (auto container = juce::DragAndDropContainer::findParentDragContainerFor (this))
                container->startDragging (TrackDrag::describe (TrackDrag::tracksFor (viewState, trackId)), this,
                                          juce::ScaledImage(), false, nullptr, &e.source);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (e.y > getHeight() - 5 ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (selectOnlyOnMouseUp)
            selection().selectOnly (item());

        resizing = canDragTracks = selectOnlyOnMouseUp = false;
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t trackId;
    te::Track::Ptr track;       // Tracktion's, for its devices, input and menus (until 15f-9c-5)
    te::AudioTrack* audioTrack = nullptr;
    te::FolderTrack* folderTrack = nullptr;
    bool isMaster = false;

    const engine::Node* node() const        { return song.track (trackId); }
    te::EditItemID itemId() const           { return te::EditItemID::fromRawID (trackId); }
    engine::Selection::Item item() const    { return { engine::Selection::Kind::track, trackId }; }
    engine::Selection& selection()          { return viewState.selectionManager.getSelection(); }
    bool isSelected() const                 { return viewState.selectionManager.getSelection().isSelected (item()); }
    bool isReturn() const                   { auto* n = node(); return n != nullptr && engine::OpenSong::isReturn (*n); }

    void toggleMute()
    {
        if (auto* n = node())
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::setMuted (w, *n, ! engine::song::Track { *n }.muted()); });
    }

    void clickSolo()
    {
        if (auto* n = node())
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::clickSolo (w, *n, juce::ModifierKeys::currentModifiers.isCommandDown()); });
    }

    juce::Label name;
    juce::Rectangle<int> colourDisc;
    SmallToggle muteButton { "m", Colours::mute, "Mute" }, soloButton { "s", Colours::solo, "Solo" },
                armButton { juce::String::fromUTF8 ("\xe2\x97\x8f"), Colours::record, "Record Arm" },
                automationButton { "a", Colours::accent, "Automation Lane" }, takesButton { "", Colours::accent, "Take Lanes" };
    juce::TextButton arrangementButton { juce::String::fromUTF8 ("\xe2\x86\xa9") };   // back to arrangement
    juce::TextButton inputButton, outputButton;
    juce::ShapeButton collapseButton { "collapse", Colours::textDim, Colours::text, Colours::text };
    std::unique_ptr<ParameterSlider> volume, pan;
    std::unique_ptr<LevelMeter> meter;
    juce::OwnedArray<SendKnob> sends;
    bool sendsPending = false;

    /** One knob per return track (sends are created automatically for each return). */
    void rebuildSends()
    {
        sendsPending = false;
        sends.clear();

        if (isReturn() || isMaster || ! (audioTrack != nullptr || folderTrack != nullptr))
            return;

        // Sends are listed right-to-left from the pan knob, so add them in reverse
        auto list = SongMixer::sendsOf (song, trackId);
        bool waiting = false;
        for (auto i = list.size(); i-- > 0;)
        {
            if (! SendKnob::canShow (song, list[i]))
            {
                waiting = true;     // shown once its device plays
                continue;
            }

            addChildComponent (sends.add (new SendKnob (song, trackId, list[i])));
        }

        resized();

        if (waiting && sendRetries++ < 50)
            juce::Timer::callAfterDelay (100, [sp = SafePointer<TrackHeader> (this)] { if (sp != nullptr) sp->scheduleSendRebuild(); });
        else if (! waiting)
            sendRetries = 0;
    }

    int sendRetries = 0;

    void scheduleSendRebuild()
    {
        if (sendsPending)
            return;

        sendsPending = true;
        juce::MessageManager::callAsync ([sp = SafePointer<TrackHeader> (this)] { if (sp != nullptr && sp->sendsPending) sp->rebuildSends(); });
    }

    /** Its devices come, go or move (its sends), its own state changes, the song's inputs do, or
        tracks come, go or move. */
    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;
        auto* changed = song.root().at (op.path);
        auto* mine = node();

        if (changed == nullptr || mine == nullptr)
            return;

        if (changed == mine)
        {
            if (op.kind == Kind::set || op.kind == Kind::remove)
                refreshSoon();
            else if (op.kind == Kind::move || op.kind == Kind::erase || (op.node != nullptr && op.node->hasType ("PLUGIN")))
                scheduleSendRebuild();      // (a device removed isn't there to see what it was)
        }
        else if (! op.path.empty() && song.root().child (op.path.front()).hasType ("INPUTDEVICES"))
        {
            refreshSoon();
        }
        else if (op.kind != Kind::set && op.kind != Kind::remove && (changed->parent() == nullptr || engine::OpenSong::isFolder (*changed)))
        {
            refreshSoon();      // tracks came, went or moved: an unnamed track's number may have changed
        }
    }

    void songReset() override       { refreshSoon(); scheduleSendRebuild(); }

    void refreshSoon()
    {
        juce::MessageManager::callAsync ([sp = SafePointer<TrackHeader> (this)] { if (sp) sp->refresh(); });
    }
    bool resizing = false, canDragTracks = false, selectOnlyOnMouseUp = false;
    int dragStartHeight = 0;
    std::optional<Mixing::TrackDrop> dropPlace;

    /** A group's header takes dragged tracks into the group (except along its top edge, which
        puts them before it); any other header puts them before or after its track. */
    std::optional<Mixing::TrackDrop> dropPlaceFor (const SourceDetails& d) const
    {
        auto y = d.localPosition.y;
        auto where = folderTrack != nullptr ? (y < getHeight() / 4 ? Mixing::TrackDrop::before : Mixing::TrackDrop::into)
                                            : (y < getHeight() / 2 ? Mixing::TrackDrop::before : Mixing::TrackDrop::after);

        if (! Mixing::canMoveTracks (song, TrackDrag::idsIn (song, d.description), trackId, where))
            return std::nullopt;

        return where;
    }

    void setDropPlace (std::optional<Mixing::TrackDrop> p)
    {
        if (p != dropPlace)
        {
            dropPlace = p;
            repaint();
        }
    }

    int getIndent() const       { auto* n = node(); return n != nullptr ? engine::OpenSong::depthOf (*n) * indentPerLevel : 0; }

    void beginResizeIfAtEdge (const juce::MouseEvent& e)
    {
        resizing = e.y > getHeight() - 5;
        dragStartHeight = getHeight();
    }

    static te::LevelMeterPlugin* getMasterMeterPlugin (te::Edit& edit)
    {
        for (auto p : edit.getMasterPluginList())
            if (auto lm = dynamic_cast<te::LevelMeterPlugin*> (p))
                return lm;

        return nullptr;
    }

    juce::Colour getTrackColour() const
    {
        auto* n = node();
        return n != nullptr ? Theme::ofTrack (*n) : Colours::textDim;
    }

    void refresh()
    {
        auto* n = node();

        if (n == nullptr)
            return;     // (gone: the rows are being rebuilt)

        muteButton.setToggleState (engine::song::Track { *n }.muted(), juce::dontSendNotification);
        soloButton.setToggleState (engine::song::Track { *n }.soloed(), juce::dontSendNotification);

        if (audioTrack != nullptr)
        {
            armButton.setToggleState (EngineHelpers::isTrackArmed (*audioTrack), juce::dontSendNotification);
            inputButton.setButtonText ("In: " + getInputName (*audioTrack));
        }

        if (outputButton.isVisible())
            outputButton.setButtonText ("Out: " + SongMixer::outputName (song, trackId));

        if (folderTrack != nullptr)
        {
            // A chevron: pointing right when the group is closed, down when it's open
            juce::Path chevron;
            if (viewState.collapsedGroups.count (itemId()))
                chevron.startNewSubPath (0.0f, 0.0f), chevron.lineTo (4.0f, 4.0f), chevron.lineTo (0.0f, 8.0f);
            else
                chevron.startNewSubPath (0.0f, 0.0f), chevron.lineTo (4.0f, 4.0f), chevron.lineTo (8.0f, 0.0f);
            juce::Path outline;
            juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (outline, chevron);
            collapseButton.setShape (outline, false, true, false);
            collapseButton.setBorderSize (juce::BorderSize<int> (5));

            const bool open = viewState.collapsedGroups.count (itemId()) == 0;
            collapseButton.setTitle ("Show Group's Tracks");
            collapseButton.setToggleState (open, juce::dontSendNotification);
        }

        automationButton.setToggleState (viewState.automationLanes.count (itemId()) > 0, juce::dontSendNotification);

        if (audioTrack != nullptr)
        {
            auto numTakes = Takes::getNumTakes (viewState.song(), itemId().getRawID());
            takesButton.setButtonText (juce::String (numTakes));
            takesButton.setTooltip (juce::String (numTakes) + (numTakes == 1 ? " take" : " takes") + ": show the take lanes to comp them");
            takesButton.setToggleState (viewState.takeLanes.count (itemId()) > 0, juce::dontSendNotification);

            if (takesButton.isVisible() != (numTakes > 0))
            {
                takesButton.setVisible (numTakes > 0);
                resized();
            }
        }

        if (audioTrack != nullptr && arrangementButton.isVisible() != EngineHelpers::isPlayingSessionClips (*audioTrack))
        {
            arrangementButton.setVisible (EngineHelpers::isPlayingSessionClips (*audioTrack));
            resized();
        }

        if (! name.isBeingEdited())
            name.setText (TrackSpeech::name (*n), juce::dontSendNotification);

        repaint();
    }

    void timerCallback() override                 { refresh(); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override { repaint(); }
};

} // namespace elsewhere
