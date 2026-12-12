// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "TrackHeader.h"
#include "ArrangementView.h"
#include "engine/Launcher.h"
#include "engine/adapters/Launching.h"
#include "engine/adapters/OwnEngine.h"
#include "engine/adapters/Recording.h"
#include "engine/adapters/SongTempo.h"
#include "engine/adapters/SongState.h"

namespace elsewhere
{
//==============================================================================
/** The Session view's launching, through the engine. */
namespace Launcher
{
    // Launching goes through the engine (its own handles while it keeps them)
    inline void ensureTransportRunning (te::Edit& edit)
    {
        Playback tc (edit);

        if (! tc.isPlaying())
        {
            engine::BarsAndBeats bar;
            bar.bars = engine::toBarsAndBeats (edit, tc.getPosition()).bars;
            tc.setPosition (engine::toTime (edit, bar));
            tc.waitForSyncPointChange();
        }
    }

    inline void stopClip (te::Clip& c)                      { engine::Launching::stop (c); }
    inline void launchClip (te::Clip& c)                    { engine::Launching::launch (c); }
    inline void stopTrack (te::AudioTrack& t)               { engine::Launching::stopTrack (t); }
    inline void stopAll (te::Edit& e)                       { engine::Launching::stopAll (e); }
    inline void launchScene (te::Edit& edit, int scene)     { engine::Launching::launchScene (edit, scene); }

    //==============================================================================
    // Shared launching: in a live session, what you launch launches for everyone.
    // Actions are addressed by track + slot/scene position (clip IDs differ per person),
    // and each player launches on their own next quantised beat, so it lands on the same
    // bar musically in both interval and low-latency modes.

    /** Set by the live session while connected; sends an action to the other players. */
    inline std::function<void (const juce::var&)>& broadcaster()
    {
        static std::function<void (const juce::var&)> f;
        return f;
    }

    inline void share (const juce::String& action, te::EditItemID track = {}, int index = -1)
    {
        if (! broadcaster())
            return;

        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("a", action);
        if (track.isValid()) o->setProperty ("track", track.toString());
        if (index >= 0) o->setProperty ("i", index);
        broadcaster() (juce::var (o.get()));
    }

    inline int slotIndexOf (te::Clip& c)
    {
        if (auto at = dynamic_cast<te::AudioTrack*> (c.getTrack()))
        {
            auto slots = at->getClipSlotList().getClipSlots();
            for (int i = 0; i < slots.size(); ++i)
                if (slots[i]->getClip() == &c)
                    return i;
        }
        return -1;
    }

    // What the user does (these also tell the other players)
    inline void userLaunchClip (te::Clip& c)
    {
        launchClip (c);
        if (auto t = c.getTrack()) share ("launch", t->itemID, slotIndexOf (c));
    }

    inline void userStopClip (te::Clip& c)
    {
        stopClip (c);
        if (auto t = c.getTrack()) share ("stopTrack", t->itemID);
    }

    inline void userStopTrack (te::AudioTrack& t)   { stopTrack (t); share ("stopTrack", t.itemID); }
    inline void userLaunchScene (te::Edit& e, int i) { launchScene (e, i); share ("scene", {}, i); }
    inline void userStopAll (te::Edit& e)           { stopAll (e); share ("stopAll"); }

    /** Applies an action from another player. Returns a description (for logs), or empty if ignored. */
    inline juce::String applyShared (te::Edit& edit, const juce::var& v)
    {
        const auto action = v["a"].toString();
        const auto trackID = te::EditItemID::fromVar (v["track"]);
        const int index = v.hasProperty ("i") ? (int) v["i"] : -1;

        te::AudioTrack* track = nullptr;
        if (trackID.isValid())
            for (auto at : te::getAudioTracks (edit))
                if (at->itemID == trackID) track = at;

        if (action == "launch" && track != nullptr)
            if (auto slot = track->getClipSlotList().getClipSlots()[index])
                if (auto c = slot->getClip())
                {
                    launchClip (*c);
                    return "launch " + track->getName() + " slot " + juce::String (index + 1);
                }

        if (action == "stopTrack" && track != nullptr)    { stopTrack (*track); return "stop " + track->getName(); }
        if (action == "scene" && index >= 0)              { launchScene (edit, index); return "scene " + juce::String (index + 1); }
        if (action == "stopAll")                          { stopAll (edit); return "stop all"; }
        return {};
    }

    //==============================================================================
    // Recording into a clip slot (Session view)
    struct SlotRecording
    {
        te::EditItemID slotID, trackID;
        bool trackWasArmed = false;
    };

    inline std::optional<SlotRecording>& activeSlotRecording()
    {
        static std::optional<SlotRecording> rec;
        return rec;
    }

    inline bool isRecordingSlot (const te::ClipSlot& slot)
    {
        if (auto recording = engine::Recording::slotRecordingOf (slot.edit))
            return *recording == slot.itemID;

        auto& rec = activeSlotRecording();
        return rec && rec->slotID == slot.itemID;
    }

    /** Starts recording the track's input into an empty slot. Returns false if the track has no input.
        The engine records it while it's on, leaving the input's target as it is; on Tracktion the
        input's moved to the slot for as long as it records. */
    inline bool recordIntoSlot (te::AudioTrack& track, te::ClipSlot& slot)
    {
        if (engine::isOwn())
            return engine::Recording::recordIntoSlot (track, slot);

        auto& edit = track.edit;
        auto input = EngineHelpers::getInputOnTrack (track);

        if (input == nullptr || activeSlotRecording())
            return false;

        SlotRecording rec { slot.itemID, track.itemID, input->isRecordingEnabled (track.itemID) };

        // Record into the slot instead of the arrangement lane
        engine::edits::setRecordingEnabled (*input, track.itemID, false);

        if (! engine::edits::setTarget (*input, slot.itemID, false, false, std::nullopt))
            return false;

        engine::edits::setRecordingEnabled (*input, slot.itemID, true);
        activeSlotRecording() = rec;

        // Let the playback graph pick up the new destination before recording starts
        juce::Timer::callAfterDelay (60, [&edit]
        {
            Playback transport (edit);

            if (! transport.isPlaying())
                ensureTransportRunning (edit);

            transport.record();    // records Session launches and automation even with nothing armed
        });

        return true;
    }

    /** Stops the slot recording, turns the take into a bar-length loop and starts it playing. */
    inline void stopSlotRecording (te::Edit& edit)
    {
        if (engine::Recording::slotRecordingOf (edit))
            return engine::Recording::stopSlotRecording (edit);

        auto rec = activeSlotRecording();

        if (! rec)
            return;

        Playback (edit).stopRecording();
        activeSlotRecording().reset();

        juce::Timer::callAfterDelay (150, [&edit, rec]
        {
            auto track = dynamic_cast<te::AudioTrack*> (te::findTrackForID (edit, rec->trackID));
            auto slot = te::findClipSlotForID (edit, rec->slotID);

            if (track != nullptr)
            {
                if (auto input = EngineHelpers::getInputOnTrack (*track))
                {
                    [[maybe_unused]] auto r = engine::edits::removeTarget (*input, rec->slotID, false);
                    engine::edits::setRecordingEnabled (*input, track->itemID, rec->trackWasArmed);
                }
            }

            if (slot == nullptr)
                return;

            if (auto clip = slot->getClip())
            {
                // Round the take to whole bars so it loops in time
                auto beatsPerBar = engine::quarterNotesPerBar (edit);
                auto lenBeats = clip->getLengthInBeats().inBeats();
                auto bars = juce::jmax (1.0, std::round (lenBeats / beatsPerBar));
                engine::edits::setLoopRangeBeats (*clip, { te::BeatPosition(), te::BeatDuration::fromBeats (bars * beatsPerBar) });
                launchClip (*clip);
            }
        });
    }

    inline bool isPlayingOrQueued (te::Clip& c, bool& isQueued)
    {
        const auto status = engine::Launching::statusOf (c);
        isQueued = status.queued;
        return status.playing;
    }

    //==============================================================================
    // The same by the song's ids, as the Session view works them (each through the clip
    // Tracktion plays, until 15h)

    /** Where a clip of the song is in its track's slots, or -1 if it isn't in one. */
    inline int slotIndexOf (engine::OpenSong& song, uint64_t clip)
    {
        if (auto* n = song.clip (clip))
            if (auto* t = engine::OpenSong::trackOf (*n))
            {
                const auto slots = engine::song::slotsOf (*t);
                for (size_t i = 0; i < slots.size(); ++i)
                    if (engine::song::clipInSlot (*slots[i]) == n)
                        return (int) i;
            }

        return -1;
    }

    inline uint64_t trackOfClip (engine::OpenSong& song, uint64_t clip)
    {
        if (auto* n = song.clip (clip))
            if (auto* t = engine::OpenSong::trackOf (*n))
                return engine::OpenSong::idOf (*t);

        return 0;
    }

    inline void userLaunchClip (engine::OpenSong& song, uint64_t clip)
    {
        if (auto* c = song.tracktionClip (clip))
            userLaunchClip (*c);
    }

    inline void userStopClip (engine::OpenSong& song, uint64_t clip)
    {
        if (auto* c = song.tracktionClip (clip))
            userStopClip (*c);
    }

    inline void userStopTrack (engine::OpenSong& song, uint64_t track)
    {
        if (auto* t = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (track)))
            userStopTrack (*t);
    }

    inline void userLaunchScene (engine::OpenSong& song, int i)     { userLaunchScene (song.tracktionEdit(), i); }
    inline void userStopAll (engine::OpenSong& song)                { userStopAll (song.tracktionEdit()); }

    inline bool isPlayingOrQueued (engine::OpenSong& song, uint64_t clip, bool& isQueued)
    {
        isQueued = false;
        auto* c = song.tracktionClip (clip);
        return c != nullptr && isPlayingOrQueued (*c, isQueued);
    }

    /** Recording into a slot (Tracktion's, until 15f-9c-5d-2). */
    inline bool isRecordingSlot (engine::OpenSong& song, uint64_t slot)
    {
        auto* s = te::findClipSlotForID (song.tracktionEdit(), te::EditItemID::fromRawID (slot));
        return s != nullptr && isRecordingSlot (*s);
    }

    inline bool recordIntoSlot (engine::OpenSong& song, uint64_t track, uint64_t slot)
    {
        auto* t = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (track));
        auto* s = te::findClipSlotForID (song.tracktionEdit(), te::EditItemID::fromRawID (slot));
        return t != nullptr && s != nullptr && recordIntoSlot (*t, *s);
    }
}

//==============================================================================
/** The fader fills in the track's colour, as on Somewhere. */
inline void tintFader (juce::Slider* fader, juce::Colour c)
{
    if (fader != nullptr && (! fader->isColourSpecified (juce::Slider::trackColourId) || fader->findColour (juce::Slider::trackColourId) != c))
        fader->setColour (juce::Slider::trackColourId, c);
}

//==============================================================================
/**
    One of a track's clip slots in the Session view, by the song's ids: its clip (if it has
    one) launched, stopped, made, copied to the Arrangement and deleted on the song. Arming,
    the track's input and recording into it are still Tracktion's until 15f-9c-5d-2.
*/
class SessionSlot : public juce::Component,
                    public juce::FileDragAndDropTarget,
                    public juce::DragAndDropTarget,
                    private juce::Timer,
                    private juce::ChangeListener
{
public:
    SessionSlot (EditViewState& evs, uint64_t track, uint64_t slot) : viewState (evs), song (evs.song()), trackId (track), slotId (slot)
    {
        viewState.selectionManager.addChangeListener (this);
        startTimerHz (20);
    }

    ~SessionSlot() override { viewState.selectionManager.removeChangeListener (this); }

    std::function<void (const juce::File&, uint64_t slot)> onFileDropped;

    uint64_t getSlotId() const noexcept     { return slotId; }

    /** The clip in it, by id, or 0. */
    uint64_t clipId() const
    {
        if (auto* s = engine::song::slotWithId (song.root(), slotId))
            if (auto* c = engine::song::clipInSlot (*s))
                return idOf (*c);

        return 0;
    }

    void paint (juce::Graphics& g) override
    {
        // Orbit: rounded slots; a clip is a wash of its track's colour with an ink play disc
        auto r = getLocalBounds().toFloat().reduced (2.0f, 1.5f);
        const float round = juce::jmin (10.0f, r.getHeight() * 0.5f);
        const auto clip = clipId();
        auto* clipNode = clip != 0 ? song.clip (clip) : nullptr;

        if (clipNode == nullptr)
        {
            bool recording = Launcher::isRecordingSlot (song, slotId);
            g.setColour (recording ? Colours::record.withAlpha (A11y::reduceMotion() ? 0.3f : flash ? 0.35f : 0.2f)
                                   : isDragOver ? Colours::accent.withAlpha (0.2f) : Colours::panel);
            g.fillRoundedRectangle (r, round);

            auto button = r.removeFromLeft (r.getHeight()).withSizeKeepingCentre (8.0f, 8.0f);

            if (recording || isArmed())
            {
                // Armed track: empty slots become record buttons
                g.setColour (Colours::record);
                g.fillEllipse (button);

                if (recording)
                {
                    g.setColour (Colours::text);
                    g.setFont (juce::FontOptions (11.0f));
                    g.drawText ("recording", r.toNearestInt(), juce::Justification::centredLeft);
                }
            }
            else
            {
                // Empty-slot stop button
                g.setColour (Theme::control());
                g.fillRoundedRectangle (button.withSizeKeepingCentre (6.0f, 6.0f), 1.0f);
            }
            return;
        }

        bool queued = false;
        bool playing = Launcher::isPlayingOrQueued (song, clip, queued);
        bool selected = viewState.selectionManager.getSelection().isSelected ({ engine::Selection::Kind::clip, clip });
        // Clips show their track's colour
        auto* trackNode = engine::OpenSong::trackOf (*clipNode);
        auto colour = trackNode != nullptr ? Theme::ofTrack (*trackNode) : Colours::accent;

        g.setColour (Colours::background);
        g.fillRoundedRectangle (r, round);
        g.setColour (selected ? colour.withAlpha (0.4f) : Theme::tint (colour));
        g.fillRoundedRectangle (r, round);

        // Launch key: a disc, ink while playing, flashing while queued. With Reduce Motion a queued
        // clip holds still instead: an ink ring round the disc, waiting for its bar
        auto disc = r.removeFromLeft (r.getHeight()).withSizeKeepingCentre (r.getHeight() - 6.0f, r.getHeight() - 6.0f);
        const bool steady = A11y::reduceMotion();
        const bool lit = playing || (queued && ! steady && flash);
        g.setColour (lit ? Colours::text : Colours::background.withAlpha (0.5f));
        g.fillEllipse (disc);

        if (queued && steady)
        {
            g.setColour (Colours::text);
            g.drawEllipse (disc.reduced (0.75f), 1.5f);
        }
        auto tri = disc.reduced (disc.getWidth() * 0.3f).translated (disc.getWidth() * 0.04f, 0.0f);
        juce::Path p;
        p.addTriangle (tri.getX(), tri.getY(), tri.getX(), tri.getBottom(), tri.getRight(), tri.getCentreY());
        g.setColour (lit ? Colours::textInverse : queued && steady ? Colours::text : Theme::tintLabel (colour));
        g.fillPath (p);

        g.setColour (Theme::tintLabel (colour));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText (nameOf (*clipNode), r.toNearestInt().withTrimmedLeft (2).withTrimmedRight (4), juce::Justification::centredLeft, true);

        // Progress for playing clips: a thin line in the track's colour
        if (playing)
            if (auto* c = song.tracktionClip (clip))
                if (auto played = engine::Launching::statusOf (*c).played)
                {
                    auto len = c->isLooping() ? c->getLoopLengthBeats().inBeats() : c->getLengthInBeats().inBeats();

                    if (len > 0.0)
                    {
                        auto elapsed = played->end - played->start;
                        auto prop = (float) std::fmod (elapsed, len) / (float) len;
                        auto full = getLocalBounds().toFloat().reduced (2.0f + round, 1.5f);
                        g.setColour (colour);
                        g.fillRoundedRectangle (full.removeFromBottom (2.0f).withWidth (full.getWidth() * prop), 1.0f);
                    }
                }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        viewState.focusTrack (trackId);

        if (e.mods.isPopupMenu())
        {
            showMenu();
            return;
        }

        const bool onButton = e.x < getHeight();

        if (const auto clip = clipId())
        {
            selectClip (clip);

            if (onButton)
                Launcher::userLaunchClip (song, clip);

            return;
        }

        if (Launcher::isRecordingSlot (song, slotId))
            Launcher::stopSlotRecording (song.tracktionEdit());
        else if (onButton && isArmed())
            Launcher::recordIntoSlot (song, trackId, slotId);
        else if (onButton)
            Launcher::userStopTrack (song, trackId);

        selectTrack();
        repaint();
    }

    /** What clicking the slot's key does: launch its clip, or (empty) record into it or stop the track. */
    void pressLaunchKey()
    {
        viewState.focusTrack (trackId);

        if (const auto clip = clipId())
        {
            selectClip (clip);
            Launcher::userLaunchClip (song, clip);
            return;
        }

        if (Launcher::isRecordingSlot (song, slotId))
            Launcher::stopSlotRecording (song.tracktionEdit());
        else if (isArmed())
            Launcher::recordIntoSlot (song, trackId, slotId);
        else
            Launcher::userStopTrack (song, trackId);

        selectTrack();
        repaint();
    }

    /** Screen readers: the clip's name (or "Empty slot") and what it's doing; pressing it does
        what clicking its key does. */
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<A11y::Handler> (*this, juce::AccessibilityRole::button,
            A11y::Handler::Info {
                [this] { auto* c = song.clip (clipId()); return c != nullptr ? nameOf (*c) : juce::String ("Empty slot"); },
                [this] { auto* t = song.track (trackId); return t != nullptr ? juce::String::fromUTF8 (engine::song::Track { *t }.displayName().c_str()) : juce::String(); },
                [this] () -> juce::String
                {
                    if (const auto c = clipId())
                    {
                        bool queued = false;
                        const bool playing = Launcher::isPlayingOrQueued (song, c, queued);
                        return queued ? "queued" : playing ? "playing" : "stopped";
                    }

                    if (Launcher::isRecordingSlot (song, slotId))   return "recording";
                    if (isArmed())                                  return "press to record";
                    return "press to stop the track";
                },
                {} },
            juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this] { pressLaunchKey(); }));
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (clipId() == 0)
            createMidiClip();

        viewState.detailMode = EditViewState::DetailMode::clip;
        viewState.sendChangeMessage();
    }

    /** Creates an empty one-bar looping MIDI clip in this slot, a step (the clip made by the
        engine, through the slot Tracktion holds, until 15h). */
    void createMidiClip()
    {
        auto& edit = song.tracktionEdit();

        if (auto* slot = te::findClipSlotForID (edit, te::EditItemID::fromRawID (slotId)))
        {
            auto bar = engine::quarterNotesPerBar (edit);
            song.newStep ("Create MIDI clip");

            if (auto mc = engine::edits::insertMIDIClip (*slot, "MIDI Clip", te::TimeRange (0s, engine::toTime (edit, bar))))
            {
                engine::edits::setLoopRangeBeats (*mc, { 0_bp, te::BeatDuration::fromBeats (bar) });
                selectClip (mc->itemID.getRawID());
            }
        }
    }

    /** Puts a copy of its clip in the Arrangement at the playhead, a step: a looping clip
        lasting one pass of its loop. */
    void copyToArrangement()
    {
        auto* clip = song.tracktionClip (clipId());
        auto* at = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (trackId));

        if (clip == nullptr || at == nullptr)
            return;

        auto& edit = song.tracktionEdit();
        auto state = clip->state.createCopy();
        te::EditItemID::remapIDs (state, nullptr, edit);
        auto pos = Playback (edit).getPosition();
        song.newStep ("Copy to Arrangement");

        if (auto newClip = engine::edits::insertClipWithState (*at, state))
        {
            engine::edits::setClipStart (*newClip, pos, false, true);

            // Session clips loop forever; in the arrangement give it one loop's length
            if (newClip->isLooping())
                engine::edits::setClipLength (*newClip, engine::toTime (edit, (newClip->getStartBeat() + newClip->getLoopLengthBeats()).inBeats()) - pos, false);
        }
    }

    /** Deletes its clip, a step. */
    void deleteClip()
    {
        if (auto* clip = song.tracktionClip (clipId()))
        {
            viewState.selectionManager.deselectAll();
            song.newStep ("Delete clip");
            engine::edits::removeClip (*clip);
        }
    }

    // Files from Finder
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (auto& f : files)
            if (juce::File (f).hasFileExtension (te::soundFileAndMidiExtensions))
                return true;
        return false;
    }

    void fileDragEnter (const juce::StringArray&, int, int) override   { isDragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override              { isDragOver = false; repaint(); }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        isDragOver = false;
        if (onFileDropped && ! files.isEmpty())
            onFileDropped (juce::File (files[0]), slotId);
        repaint();
    }

    // Files from the browser
    bool isInterestedInDragSource (const SourceDetails& d) override    { return getDraggedFile (d).existsAsFile(); }
    void itemDragEnter (const SourceDetails&) override                 { isDragOver = true; repaint(); }
    void itemDragExit (const SourceDetails&) override                  { isDragOver = false; repaint(); }

    void itemDropped (const SourceDetails& d) override
    {
        isDragOver = false;
        if (onFileDropped)
            onFileDropped (getDraggedFile (d), slotId);
        repaint();
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t trackId, slotId;
    bool isDragOver = false, flash = false, wasArmed = false;
    int frame = 0;

    static uint64_t idOf (const engine::Node& n)
    {
        const auto text = n.get ("id");
        return text.empty() ? 0 : (uint64_t) std::strtoull (std::string (text).c_str(), nullptr, 10);
    }

    static juce::String nameOf (const engine::Node& clip)
    {
        const auto name = clip.get ("name");
        return juce::String::fromUTF8 (name.data(), (int) name.size());
    }

    /** Whether its track's armed (Tracktion's, until 15f-9c-5d-2). */
    bool isArmed() const
    {
        auto* t = dynamic_cast<te::AudioTrack*> (song.tracktionTrack (trackId));
        return t != nullptr && EngineHelpers::isTrackArmed (*t);
    }

    void selectClip (uint64_t clip)     { viewState.selectionManager.getSelection().selectOnly ({ engine::Selection::Kind::clip, clip }); }
    void selectTrack()                  { viewState.selectionManager.getSelection().selectOnly ({ engine::Selection::Kind::track, trackId }); }

    void timerCallback() override
    {
        if (++frame % 5 == 0)
            flash = ! flash;

        const bool armed = isArmed();

        if (clipId() != 0 || Launcher::isRecordingSlot (song, slotId) || armed != wasArmed)
        {
            wasArmed = armed;
            repaint();
        }
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override { repaint(); }

    void showMenu()
    {
        juce::PopupMenu m;
        juce::Component::SafePointer<SessionSlot> sp (this);
        auto run = [sp] (void (SessionSlot::*fn)()) { return [sp, fn] { if (sp != nullptr) (sp.getComponent()->*fn)(); }; };

        if (const auto clip = clipId())
        {
            auto* s = &song;
            m.addItem ("Launch", [s, clip] { Launcher::userLaunchClip (*s, clip); });
            m.addItem ("Stop", [s, clip] { Launcher::userStopClip (*s, clip); });
            m.addSeparator();
            m.addItem ("Copy to Arrangement at Playhead", run (&SessionSlot::copyToArrangement));
            m.addSeparator();
            m.addItem ("Delete", run (&SessionSlot::deleteClip));
        }
        else
        {
            m.addItem ("Insert MIDI Clip", run (&SessionSlot::createMidiClip));
        }

        m.showMenuAsync ({});
    }
};

//==============================================================================
/** A column's mixer controls on the song, by its track's id: the fader and pan (SongControls
    on its fader device), sends (one knob per return) and mute and solo, each a step. */
struct SessionMixer
{
    SessionMixer (engine::OpenSong& s, uint64_t track) : song (s), trackId (track) {}

    void make (juce::Component& parent)
    {
        if (auto* t = song.tracktionTrack (trackId))
        {
            te::VolumeAndPanPlugin* vp = nullptr;

            if (auto* at = dynamic_cast<te::AudioTrack*> (t))         vp = at->getVolumePlugin();
            else if (auto* ft = dynamic_cast<te::FolderTrack*> (t))   vp = ft->getVolumePlugin();

            if (vp != nullptr)
            {
                const auto fader = SongMixer::faderOf (song, trackId);
                auto controlOf = [&] (te::AutomatableParameter& p)
                {
                    SongControl c (song.tracktionEdit(), fader, p.paramID.toStdString());
                    return c.exists() ? c : SongControl (p);
                };

                volume = std::make_unique<ParameterSlider> (controlOf (*vp->volParam), juce::Slider::LinearVertical);
                pan = std::make_unique<ParameterSlider> (controlOf (*vp->panParam), juce::Slider::RotaryHorizontalVerticalDrag);
                parent.addAndMakeVisible (*volume);
                parent.addAndMakeVisible (*pan);
            }

            // (its level as it plays is Tracktion's meter's, until 15h)
            if (auto* lm = Mixing::findMeter (*t))
            {
                meter = std::make_unique<LevelMeter> (lm->measurer);
                parent.addAndMakeVisible (*meter);
            }
        }

        for (auto send : SongMixer::sendsOf (song, trackId))
        {
            if (! SendKnob::canShow (song, send))
                continue;

            auto* k = sendKnobs.add (new ParameterSlider (SongControl (song.tracktionEdit(), send, "send level"), juce::Slider::RotaryHorizontalVerticalDrag));
            k->setColour (juce::Slider::rotarySliderFillColourId, Colours::solo);
            parent.addAndMakeVisible (k);

            auto* l = sendLabels.add (new juce::Label ({}, Mixing::busLetter (SongMixer::busOf (song, send))));
            l->setFont (juce::FontOptions (10.0f));
            l->setJustificationType (juce::Justification::centred);
            l->setColour (juce::Label::textColourId, Colours::textDim);
            parent.addAndMakeVisible (l);
        }
    }

    void toggleMute()
    {
        if (auto* n = song.track (trackId))
            song.change ("Mute", [&] (engine::song::Writer& w) { engine::song::setMuted (w, *n, ! engine::song::Track { *n }.muted()); });
    }

    void clickSolo()
    {
        if (auto* n = song.track (trackId))
            song.change ("Solo", [&] (engine::song::Writer& w) { engine::song::clickSolo (w, *n, juce::ModifierKeys::currentModifiers.isCommandDown()); });
    }

    bool muted() const      { auto* n = song.track (trackId); return n != nullptr && engine::song::Track { *n }.muted(); }
    bool soloed() const     { auto* n = song.track (trackId); return n != nullptr && engine::song::Track { *n }.soloed(); }

    void layoutSends (juce::Rectangle<int> sendsArea)
    {
        auto knobW = sendsArea.getWidth() / 4;
        for (int i = 0; i < sendKnobs.size() && i < 4; ++i)
        {
            auto cell = sendsArea.removeFromLeft (knobW);
            sendLabels[i]->setBounds (cell.removeFromBottom (12));
            sendKnobs[i]->setBounds (cell);
        }
    }

    engine::OpenSong& song;
    const uint64_t trackId;
    std::unique_ptr<ParameterSlider> volume, pan;
    std::unique_ptr<LevelMeter> meter;
    juce::OwnedArray<ParameterSlider> sendKnobs;
    juce::OwnedArray<juce::Label> sendLabels;
};

//==============================================================================
/** A column in the Session view, by its track's id: track name, clip slots, then a compact
    mixer strip. */
class SessionTrackColumn : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    SessionTrackColumn (EditViewState& evs, uint64_t track) : viewState (evs), song (evs.song()), trackId (track), mixer (song, track)
    {
        if (auto* n = song.track (trackId))
            for (auto* s : engine::song::slotsOf (*n))
            {
                auto* slot = slots.add (new SessionSlot (evs, trackId, (uint64_t) std::strtoull (std::string (s->get ("id")).c_str(), nullptr, 10)));
                slot->onFileDropped = [this] (const juce::File& f, uint64_t id) { if (onFileDropped) onFileDropped (f, id); };
                addAndMakeVisible (slot);
            }

        stopButton.onClick = [this] { Launcher::userStopTrack (song, trackId); };
        stopButton.setTitle ("Stop Track");
        addAndMakeVisible (stopButton);

        for (auto* b : { &armButton, &soloButton, &muteButton })
            addAndMakeVisible (*b);

        muteButton.onClick = [this] { mixer.toggleMute(); refresh(); };
        soloButton.onClick = [this] { mixer.clickSolo(); refresh(); };

        // Arming and the input are Tracktion's until 15f-9c-5d-2
        armButton.onClick = [this]
        {
            if (auto* at = audioTrack())
            {
                if (! EngineHelpers::trackHasInput (*at))
                    return showInputMenu (*at, &inputButton);

                EngineHelpers::armTrack (*at, ! EngineHelpers::isTrackArmed (*at));
            }

            refresh();
        };

        inputButton.onClick = [this] { if (auto* at = audioTrack()) showInputMenu (*at, &inputButton); };
        inputButton.setColour (juce::TextButton::buttonColourId, Colours::panelDark);
        inputButton.setDescription ("Input");
        addAndMakeVisible (inputButton);

        mixer.make (*this);

        if (auto* n = song.track (trackId); n != nullptr && engine::OpenSong::isReturn (*n))
        {
            armButton.setVisible (false);
            inputButton.setVisible (false);
        }

        viewState.addChangeListener (this);
        refresh();
        startTimerHz (4);
    }

    ~SessionTrackColumn() override { viewState.removeChangeListener (this); }

    std::function<void (const juce::File&, uint64_t slot)> onFileDropped;

    static constexpr int headerH = 30, slotH = 28, mixerH = 230;

    uint64_t getTrackId() const noexcept            { return trackId; }
    SessionSlot* getSlot (int i) const noexcept     { return slots[i]; }
    int getNumSlots() const noexcept                { return slots.size(); }
    SessionMixer& getMixer() noexcept               { return mixer; }

    void paint (juce::Graphics& g) override
    {
        if (auto* n = song.track (trackId))
        {
            auto c = Theme::ofTrack (*n);
            tintFader (mixer.volume.get(), c);
            paintOrbitColumn (g, *this, song, *n, c, viewState.isFocused (trackId), false);
        }
    }

    /** A column's header (colour disc and name, a group's colour as a bar across the top of its
        tracks' columns) and its mixer as a soft panel, as in the Mixer. */
    static void paintOrbitColumn (juce::Graphics& g, juce::Component& column, engine::OpenSong&, const engine::Node& t,
                                  juce::Colour c, bool focused, bool isGroup)
    {
        g.fillAll (Colours::background);
        auto header = column.getLocalBounds().removeFromTop (headerH);

        if (auto* group = isGroup ? &t : engine::song::Track { t }.folder())
        {
            g.setColour (Theme::ofTrack (*group));
            g.fillRoundedRectangle (header.toFloat().removeFromTop (4.0f).withTrimmedLeft (1.0f).withTrimmedRight (1.0f), 2.0f);
        }

        auto label = header.withTrimmedTop (4).reduced (8, 0);
        g.setColour (c);
        g.fillEllipse (label.removeFromLeft (12).toFloat().withSizeKeepingCentre (isGroup ? 12.0f : 10.0f, isGroup ? 12.0f : 10.0f));
        label.removeFromLeft (5);
        g.setColour (Colours::text);
        g.setFont (juce::FontOptions (12.5f, isGroup ? juce::Font::bold : juce::Font::plain));
        g.drawText (juce::String::fromUTF8 (engine::song::Track { t }.displayName().c_str()), label, juce::Justification::centredLeft, true);

        g.setColour (focused ? Theme::raisedSurface() : Colours::panel);
        g.fillRoundedRectangle (column.getLocalBounds().removeFromBottom (mixerH).toFloat().reduced (3.0f, 2.0f), 14.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        r.removeFromTop (headerH);
        auto area = r.removeFromBottom (mixerH).reduced (9, 8);

        for (auto* s : slots)
            s->setBounds (r.removeFromTop (slotH));

        stopButton.setBounds (r.removeFromTop (slotH).withSizeKeepingCentre (22, 22));

        inputButton.setBounds (area.removeFromTop (18));
        area.removeFromTop (4);
        auto buttons = area.removeFromTop (20);
        auto bw = buttons.getWidth() / 3;
        auto disc = [] (juce::Rectangle<int> b) { return b.withSizeKeepingCentre (20, 20); };
        armButton.setBounds (disc (buttons.removeFromLeft (bw)));
        soloButton.setBounds (disc (buttons.removeFromLeft (bw)));
        muteButton.setBounds (disc (buttons));
        area.removeFromTop (4);

        // Sends: up to 4 knobs per row
        mixer.layoutSends (area.removeFromTop (38));

        if (mixer.pan != nullptr)
            mixer.pan->setBounds (area.removeFromTop (30).withSizeKeepingCentre (30, 30));

        area.removeFromTop (4);

        if (mixer.meter != nullptr)
            mixer.meter->setBounds (area.removeFromRight (10));

        if (mixer.volume != nullptr)
            mixer.volume->setBounds (area.withSizeKeepingCentre (juce::jmin (area.getWidth(), 40), area.getHeight()));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        viewState.focusTrack (trackId);
        viewState.selectionManager.getSelection().selectOnly ({ engine::Selection::Kind::track, trackId });

        // (the track menu is Tracktion's track's until 15f-9c-5e)
        if (e.mods.isPopupMenu() && e.y < headerH)
            if (auto* t = song.tracktionTrack (trackId))
                showTrackMenu (*t, viewState, [this] { rename(); });
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (e.y < headerH)
            rename();
    }

    /** Clicks its mute button. */
    void pressMute()                        { muteButton.onClick(); }

    /** For tests: what it shows (its name, mute, solo and each slot's clip by id). */
    juce::String describe() const
    {
        juce::String d;

        if (auto* n = song.track (trackId))
            d << juce::String::fromUTF8 (engine::song::Track { *n }.displayName().c_str());

        d << (muteButton.getToggleState() ? " muted" : "") << (soloButton.getToggleState() ? " soloed" : "") << ":";

        for (auto* s : slots)
            d << " " << (juce::int64) s->clipId();

        return d;
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t trackId;
    SessionMixer mixer;
    juce::OwnedArray<SessionSlot> slots;
    juce::TextButton stopButton { juce::String::fromUTF8 ("\xe2\x96\xa0") };
    SmallToggle muteButton { "m", Colours::mute, "Mute" }, soloButton { "s", Colours::solo, "Solo" },
                armButton { juce::String::fromUTF8 ("\xe2\x97\x8f"), Colours::record, "Record Arm" };
    juce::TextButton inputButton;

    te::AudioTrack* audioTrack() const      { return dynamic_cast<te::AudioTrack*> (song.tracktionTrack (trackId)); }

    void rename()
    {
        auto* n = song.track (trackId);

        if (n == nullptr)
            return;

        auto* aw = Theme::newAlertWindow ("Rename Track", {});
        Theme::addTextField (*aw, "name", juce::String::fromUTF8 (std::string (engine::song::Track { *n }.name()).c_str()));
        aw->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([aw, s = &song, id = trackId] (int res)
        {
            if (res == 1)
                if (auto* t = s->tracktionTrack (id))
                {
                    s->newStep ("Rename track");
                    engine::edits::setName (*t, aw->getTextEditorContents ("name"));
                }
        }), true);
    }

    void refresh()
    {
        muteButton.setToggleState (mixer.muted(), juce::dontSendNotification);
        soloButton.setToggleState (mixer.soloed(), juce::dontSendNotification);

        if (auto* at = audioTrack())
        {
            armButton.setToggleState (EngineHelpers::isTrackArmed (*at), juce::dontSendNotification);
            inputButton.setButtonText (getInputName (*at));
        }

        repaint();
    }

    void timerCallback() override { refresh(); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override { repaint(); }
};

//==============================================================================
/** A group (submix) track in the Session view, by id: name and mixer, no clip slots. */
class SessionGroupColumn : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    SessionGroupColumn (EditViewState& evs, uint64_t track) : viewState (evs), song (evs.song()), trackId (track), mixer (song, track)
    {
        for (auto* b : { &soloButton, &muteButton })
            addAndMakeVisible (*b);

        muteButton.onClick = [this] { mixer.toggleMute(); refresh(); };
        soloButton.onClick = [this] { mixer.clickSolo(); refresh(); };
        mixer.make (*this);

        viewState.addChangeListener (this);
        refresh();
        startTimerHz (4);
    }

    ~SessionGroupColumn() override { viewState.removeChangeListener (this); }

    uint64_t getTrackId() const noexcept    { return trackId; }

    void paint (juce::Graphics& g) override
    {
        auto* n = song.track (trackId);

        if (n == nullptr)
            return;

        auto c = Theme::ofTrack (*n);
        tintFader (mixer.volume.get(), c);
        SessionTrackColumn::paintOrbitColumn (g, *this, song, *n, c, viewState.isFocused (trackId), true);

        // Each scene's row: what the group plays there, a dot per track with a clip, in its tone
        std::vector<const engine::Node*> members;
        std::function<void (const engine::Node&)> addMembers = [&] (const engine::Node& folder)
        {
            for (auto* child : engine::song::tracksIn (folder))
            {
                if (child->hasType ("TRACK"))
                    members.push_back (child);
                else if (child->hasType ("FOLDERTRACK"))
                    addMembers (*child);
            }
        };
        addMembers (*n);

        auto rows = getLocalBounds().withTrimmedTop (SessionTrackColumn::headerH).withTrimmedBottom (SessionTrackColumn::mixerH);
        const auto numScenes = engine::song::scenesOf (song.root()).size();

        for (size_t i = 0; i < numScenes; ++i)
        {
            auto row = rows.removeFromTop (SessionTrackColumn::slotH).toFloat().reduced (2.0f, 1.5f);
            juce::Array<juce::Colour> playing;

            for (auto* m : members)
                if (const auto slots = engine::song::slotsOf (*m); i < slots.size() && engine::song::clipInSlot (*slots[i]) != nullptr)
                    playing.add (Theme::ofTrack (*m));

            g.setColour (playing.isEmpty() ? Colours::panel : Theme::tint (c));
            g.fillRoundedRectangle (row, juce::jmin (10.0f, row.getHeight() * 0.5f));

            auto x = row.getX() + 10.0f;
            for (auto pc : playing)
            {
                g.setColour (pc);
                g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre ({ x + 4.0f, row.getCentreY() }));
                x += 12.0f;
            }
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().removeFromBottom (SessionTrackColumn::mixerH).reduced (9, 8);
        area.removeFromTop (22);
        auto buttons = area.removeFromTop (20);
        auto bw = buttons.getWidth() / 3;
        buttons.removeFromLeft (bw);
        soloButton.setBounds (buttons.removeFromLeft (bw).withSizeKeepingCentre (20, 20));
        muteButton.setBounds (buttons.withSizeKeepingCentre (20, 20));
        area.removeFromTop (4);

        mixer.layoutSends (area.removeFromTop (38));

        if (mixer.pan != nullptr)
            mixer.pan->setBounds (area.removeFromTop (30).withSizeKeepingCentre (30, 30));

        area.removeFromTop (4);

        if (mixer.meter != nullptr)
            mixer.meter->setBounds (area.removeFromRight (10));

        if (mixer.volume != nullptr)
            mixer.volume->setBounds (area.withSizeKeepingCentre (juce::jmin (area.getWidth(), 40), area.getHeight()));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        viewState.focusTrack (trackId);
        viewState.selectionManager.getSelection().selectOnly ({ engine::Selection::Kind::track, trackId });

        if (e.mods.isPopupMenu() && e.y < SessionTrackColumn::headerH)
            if (auto* t = song.tracktionTrack (trackId))
                showTrackMenu (*t, viewState, {});
    }

private:
    EditViewState& viewState;
    engine::OpenSong& song;
    const uint64_t trackId;
    SessionMixer mixer;
    SmallToggle muteButton { "m", Colours::mute, "Mute" }, soloButton { "s", Colours::solo, "Solo" };

    void refresh()
    {
        muteButton.setToggleState (mixer.muted(), juce::dontSendNotification);
        soloButton.setToggleState (mixer.soloed(), juce::dontSendNotification);
        repaint();
    }

    void timerCallback() override { refresh(); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override { repaint(); }
};

//==============================================================================
/** The scenes, from the song: each launched by its disc, all stopped, and one added (a step,
    with a slot for it on every track). */
class SceneColumn : public juce::Component
{
public:
    SceneColumn (engine::OpenSong& s) : song (s)
    {
        const auto scenes = engine::song::scenesOf (song.root());

        for (int i = 0; i < (int) scenes.size(); ++i)
        {
            // Scenes are numbered discs, as on Somewhere
            const auto name = getSceneName (i);
            auto* b = buttons.add (new juce::TextButton (name));
            b->setColour (juce::TextButton::buttonColourId, Colours::panelLight);
            b->setTooltip ("Launch scene " + name);
            b->onClick = [this, i] { Launcher::userLaunchScene (song, i); };
            addAndMakeVisible (b);
        }

        stopAll.onClick = [this] { Launcher::userStopAll (song); };
        addAndMakeVisible (stopAll);

        addScene.onClick = [this] { addSceneStep(); };
        addAndMakeVisible (addScene);
    }

    /** Adds a scene, a step. */
    void addSceneStep()
    {
        const auto count = engine::song::scenesOf (song.root()).size();
        song.change ("Add scene", [&] (engine::song::Writer& w) { engine::song::ensureScenes (w, w.root(), count + 1); });
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Colours::background);
        g.setColour (Colours::textDim);
        g.setFont (juce::FontOptions (10.0f));
        g.drawText ("scenes", getLocalBounds().removeFromTop (SessionTrackColumn::headerH).withTrimmedTop (4), juce::Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        r.removeFromTop (SessionTrackColumn::headerH);

        for (auto* b : buttons)
        {
            auto row = r.removeFromTop (SessionTrackColumn::slotH);
            b->setBounds (row.withSizeKeepingCentre (row.getHeight() - 2, row.getHeight() - 2));
        }

        stopAll.setBounds (r.removeFromTop (SessionTrackColumn::slotH).reduced (8, 2));
        r.removeFromTop (6);
        addScene.setBounds (r.removeFromTop (SessionTrackColumn::slotH).withSizeKeepingCentre (26, 26));
    }

    int getNumScenes() const noexcept   { return buttons.size(); }

private:
    engine::OpenSong& song;
    juce::OwnedArray<juce::TextButton> buttons;
    juce::TextButton stopAll { "stop all" }, addScene { "+" };

    juce::String getSceneName (int i)
    {
        const auto scenes = engine::song::scenesOf (song.root());

        if (i < (int) scenes.size())
            if (const auto name = scenes[(size_t) i]->get ("name"); ! name.empty())
                return juce::String::fromUTF8 (name.data(), (int) name.size());

        return juce::String (i + 1);
    }
};

//==============================================================================
/** The Session view: a column for each track the song shows (groups before their tracks, as
    in the Arrangement), and the scenes; made again when the song's tracks, slots, scenes or
    sends change. */
class SessionView : public juce::Component,
                    private engine::OpenSong::Listener,
                    private juce::AsyncUpdater
{
public:
    static constexpr int columnWidth = 124, sceneWidth = 110;

    SessionView (EditViewState& evs) : viewState (evs), song (evs.song())
    {
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, true);
        viewport.setScrollBarThickness (10);

        // The scenes stay at the right, scrolling up and down with the grid
        addChildComponent (sceneViewport);
        sceneViewport.setScrollBarsShown (false, false);
        sceneViewport.setInterceptsMouseClicks (true, true);
        viewport.onScrolled = [this] (int y) { sceneViewport.setViewPosition (0, y); };

        song.addListener (this);
        rebuild();
    }

    ~SessionView() override
    {
        song.removeListener (this);
        sceneViewport.setViewedComponent (nullptr, false);
    }

    std::function<void (const juce::File&, uint64_t slot)> onFileDropped;

    void paint (juce::Graphics& g) override { g.fillAll (Colours::background); }

    void resized() override
    {
        auto r = getLocalBounds();

        if (showScenes)
            sceneViewport.setBounds (r.removeFromRight (sceneWidth).withTrimmedBottom (viewport.getScrollBarThickness()));

        viewport.setBounds (r);
        layout();
    }

    /** The scene launch column, on the right (View > Show Scenes). */
    void setShowScenes (bool b)
    {
        if (b == showScenes)
            return;

        showScenes = b;
        sceneViewport.setVisible (b);
        resized();
    }

    /** For tests: the columns, and the scenes. */
    const juce::OwnedArray<juce::Component>& getColumns() const noexcept   { return columns; }
    SceneColumn* getScenes() const noexcept                                 { return scenes.get(); }
    void rebuildNow()                                                       { cancelPendingUpdate(); rebuild(); }

private:
    struct ScrollWatchingViewport : public juce::Viewport
    {
        std::function<void (int)> onScrolled;
        void visibleAreaChanged (const juce::Rectangle<int>& area) override   { if (onScrolled) onScrolled (area.getY()); }
    };

    EditViewState& viewState;
    engine::OpenSong& song;
    ScrollWatchingViewport viewport;
    juce::Viewport sceneViewport;
    bool showScenes = false;
    juce::Component content;
    juce::OwnedArray<juce::Component> columns;
    std::unique_ptr<SceneColumn> scenes;

    void rebuild()
    {
        // A song with no scenes gets eight, and every track a slot for each: what the view
        // needs to show, not a step to undo (Tracktion's way made them as part of whatever
        // step came before)
        const auto had = engine::song::scenesOf (song.root()).size();
        const auto numScenes = had == 0 ? size_t (8) : had;
        bool missing = had < numScenes;

        for (auto* t : song.tracks())
            if (t->hasType ("TRACK") && engine::song::slotsOf (*t).size() < numScenes)
                missing = true;

        if (missing)
            song.change ({}, [&] (engine::song::Writer& w) { engine::song::ensureScenes (w, w.root(), numScenes, engine::song::Writer::Undo::no); });

        columns.clear();

        // Same order as the arrangement: groups appear right before their tracks
        for (auto* t : song.tracks())
        {
            if (EditViewState::isTrackHidden (*t))
                continue;

            const auto id = engine::OpenSong::idOf (*t);
            engine::song::Track::Kind kind;

            if (! engine::song::Track::kindOf (*t, kind))
                continue;

            if (kind == engine::song::Track::Kind::audio)
            {
                auto* col = new SessionTrackColumn (viewState, id);
                col->onFileDropped = [this] (const juce::File& f, uint64_t slot) { if (onFileDropped) onFileDropped (f, slot); };
                columns.add (col);
                content.addAndMakeVisible (col);
            }
            else if (kind == engine::song::Track::Kind::folder)
            {
                auto* col = new SessionGroupColumn (viewState, id);
                columns.add (col);
                content.addAndMakeVisible (col);
            }
        }

        sceneViewport.setViewedComponent (nullptr, false);
        scenes = std::make_unique<SceneColumn> (song);
        sceneViewport.setViewedComponent (scenes.get(), false);
        layout();
    }

    void layout()
    {
        auto numScenes = scenes != nullptr ? scenes->getNumScenes() : 0;
        auto h = juce::jmax (viewport.getMaximumVisibleHeight(),
                             SessionTrackColumn::headerH + (numScenes + 1) * SessionTrackColumn::slotH + SessionTrackColumn::mixerH + 10);
        int x = 0;

        for (auto* c : columns)
        {
            c->setBounds (x, 0, columnWidth, h);
            x += columnWidth;
        }

        content.setSize (juce::jmax (viewport.getMaximumVisibleWidth(), x), h);

        if (scenes != nullptr)
            scenes->setBounds (0, 0, sceneWidth, h);

        sceneViewport.setViewPosition (0, viewport.getViewPositionY());
    }

    void handleAsyncUpdate() override { rebuild(); }

    /** Whether a node's coming or going changes the columns: a track, a scene, a slot, a send
        or a slot's clip. */
    static bool isStructural (const engine::Node& n)
    {
        return engine::song::Track::isTrack (n) || n.hasType ("SCENE") || n.hasType ("SCENES") || n.hasType ("CLIPSLOT")
                || n.hasType ("CLIPSLOTS") || (n.hasType ("PLUGIN") && n.get ("type") == "auxsend")
                || (engine::song::Clip::isClip (n) && n.parent() != nullptr && n.parent()->hasType ("CLIPSLOT"));
    }

    void songChanged (const engine::Op& op) override
    {
        using Kind = engine::Op::Kind;

        if (op.kind == Kind::insert)
        {
            if (op.node != nullptr && isStructural (*op.node))
                triggerAsyncUpdate();
        }
        else if (op.kind == Kind::erase || op.kind == Kind::move)
        {
            // What went is looked at where it was: its parent
            if (auto* parent = song.root().at (op.path); parent != nullptr && (parent->hasType ("CLIPSLOT") || parent->hasType ("CLIPSLOTS")
                                                                                || parent->hasType ("SCENES") || engine::song::Track::isTrack (*parent)
                                                                                || parent->hasType ("EDIT") || parent->hasType ("FOLDERTRACK")))
                return triggerAsyncUpdate();
        }
        else if (auto* changed = song.root().at (op.path); changed != nullptr && engine::song::Track::isTrack (*changed)
                   && (op.name == "name" || op.name == "colour" || op.name == EditViewState::hiddenProperty.toString().toStdString()))
        {
            triggerAsyncUpdate();
        }
    }

    void songReset() override       { triggerAsyncUpdate(); }
};

} // namespace elsewhere
