// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../SongEdits.h"
#include "ValueTreeMirror.h"

namespace elsewhere::engine
{
class OpenSong;

/**
    The engine's song edits (SongEdits.h) made to an edit while Tracktion's edit holds the song.

    The edit's tree is read as the engine's (the one its history mirrors, or, with the engine
    off, the one kept for the song: see SongState.h), and each change is made to the edit's tree
    through its UndoManager, as the app's own changes always have been: the engine's history
    keeps it (or, with the engine off, the UndoManager does), the engine's tree hears of it,
    and what Tracktion holds for the song follows it as it follows any change. A change that
    isn't a step that undoes is made without the UndoManager, so the history only moves what it
    keeps along with it.

    Make one where the change is made; it's good while the edit is.
*/
class EditSongWriter final : public song::Writer
{
public:
    explicit EditSongWriter (te::Edit&);
    ~EditSongWriter() override;

    const Node& root() const override;
    void apply (const Op&, Undo) override;

    /** Takes the very tree out of the edit and puts it in the new parent, as Tracktion moves a
        track, so what Tracktion holds for it is kept. */
    void moveTo (const Node& child, const Node& newParent, size_t index, Undo) override;

private:
    void madeAStep (class EditHistory*);
public:

    /** The edit's next item id (the engine's, from the collaborator's range once claimed). */
    uint64_t newItemId() override;

    /** Whether the app has every new device follow tempo changes. */
    bool devicesFollowTempoChanges() const override;

    /** The engine's node for part of the edit (a track's state, say), or nullptr. */
    const Node* nodeFor (const juce::ValueTree&) const;
    const Node* nodeFor (const te::Track& t) const          { return nodeFor (t.state); }

    /** The edit's track for one of the engine's nodes, or nullptr. */
    te::Track* trackFor (const Node&) const;

    /** The edit's tree for one of the engine's nodes (invalid if there's none). */
    juce::ValueTree stateFor (const Node&) const;

    /** What the app has new clips do. */
    song::ClipDefaults clipDefaults() const override;

private:
    te::Edit& edit;
    const ValueTreeMirror* mirror = nullptr;

    JUCE_DECLARE_NON_COPYABLE (EditSongWriter)
};

//==============================================================================
/** Song edits for one track of an edit, as the app makes them. Each does nothing for a track
    no longer in its edit. */
namespace edits
{
    void setMuted (te::Track&, bool);
    void setSoloed (te::Track&, bool);
    void setSoloIsolated (te::Track&, bool);

    /** A click on a track's solo button (see song::clickSolo). */
    void clickSolo (te::Track&, bool justThisOne);

    /** Moves a track into a folder (or the top of the song, given none), just after `preceding`
        (see song::moveTrack). */
    void moveTrack (te::Track&, te::Track* folder, te::Track* preceding);

    /** See song::movableTracks and song::canMoveTracks. */
    juce::Array<te::Track*> movableTracks (te::Edit&, const juce::Array<te::Track*>&);
    bool canMoveTracks (te::Edit&, const juce::Array<te::Track*>&, te::Track& target, song::Drop);

    /** Moves dragged tracks there, keeping their order, telling `moved` of each (see song::moveTracks). */
    void moveTracks (te::Edit&, const juce::Array<te::Track*>&, te::Track& target, song::Drop,
                     const std::function<void (te::Track&, bool wasPartOfSubmix)>& moved = {});

    /** Sends (see song::ensureSends and the rest). */
    void ensureSends (te::Track&);
    void ensureSendsOnAllTracks (te::Edit&);
    void removeSends (te::Track&);
    void setPreFader (te::Track&, te::Plugin& send, bool pre);

    /** A new track in a folder (or, with none, the top of the song) just after `preceding` (see
        song::insertTrack), as the edit has always made them: none past the edit's limit, and
        the app told of each. */
    te::AudioTrack::Ptr insertNewAudioTrack (te::Edit&, te::Track* folder, te::Track* preceding, bool withDevices = true);
    te::FolderTrack::Ptr insertNewFolderTrack (te::Edit&, te::Track* folder, te::Track* preceding, bool asSubmix);

    /** A copy of a track just after it, with ids of its own; the app is told of it. */
    te::AudioTrack::Ptr duplicateTrack (te::AudioTrack&);

    /** Deletes a track: what Tracktion holds for it (selection, inputs, windows) lets go, then
        the engine takes it out of the song. Nothing for the master, markers, tempo or chords,
        or a track that isn't in its edit. */
    void deleteTrack (te::Track*);

    /** Renames a track (its first 64 characters), as a step that undoes. */
    void setName (te::Track&, const juce::String& name);

    /** Colours a track, as a step that undoes. */
    void setColour (te::Track&, juce::Colour);

    /** A clip's start, end, length and offset, as Clip's own setters move them (see
        song::setClipStart and the rest). */
    void setClipStart (te::Clip&, te::TimePosition, bool preserveSync, bool keepLength);
    void setClipEnd (te::Clip&, te::TimePosition, bool preserveSync);
    void setClipLength (te::Clip&, te::TimeDuration, bool preserveSync);
    void setClipOffset (te::Clip&, te::TimeDuration);

    /** Takes a clip out: its automation lets go first, as it always has, then the engine takes
        it out of the song. */
    void removeClip (te::Clip&);

    /** New clips in a track or clip slot, made by the engine as Tracktion has made them: none
        past the track's limit of clips or starting past the longest a song can be; a track
        frozen with its group is unfrozen; an audio clip is given what its file says (its loop
        info, whether it's stretched to the tempo); and once it's in, it's coloured after its
        track, given its edge fades and the rest of what new clips start with, the app is told
        of it, and in a clip slot it's made ready to launch. With `clearUnder`, the region it
        goes in is cleared first (see deleteRegion). */
    te::Clip* insertClipWithState (te::ClipOwner&, const juce::ValueTree& state, const juce::String& name,
                                   te::ClipPosition, bool clearUnder = false);
    te::WaveAudioClip::Ptr insertWaveClip (te::ClipOwner&, const juce::String& name, const juce::File&, te::ClipPosition,
                                           bool clearUnder = false);
    te::MidiClip::Ptr insertMIDIClip (te::ClipOwner&, const juce::String& name, te::TimeRange);

    /** A clip from a state that already has its name, place and id (a copy given ids of its own). */
    te::Clip* insertClipWithState (te::ClipOwner&, const juce::ValueTree& state);

    /** A copy of a clip (its state with ids of its own) put in, keeping what the clip had:
        given its track's hue if it had the default colour, and, going into a clip slot from
        the arrangement, made ready to launch. */
    te::Clip* insertClipCopy (te::ClipOwner&, const juce::ValueTree& state, bool fromClipSlot);

    /** A copy of a clip, everything in it with ids of its own, put on its track (a clip
        slot's clip, on the slot's track). */
    te::Clip::Ptr duplicateClip (const te::Clip&);

    /** Splits a clip in two at a time well within it (not a clip in a group, nor a clip slot's,
        as a slot holds one clip), and returns the
        second: a copy with an id of its own, its front moved to the time (what's in it
        staying put), the first's end moved back to it, the fades kept at the outer ends; a
        marker's second half numbered as the next marker, and a looped clip's starting within
        its loop. */
    te::Clip* splitClip (te::Clip&, te::TimePosition);

    /** Clears a region of a track (or clip slot): unfreezes it, takes out the clips the
        region covers, splits one it falls in the middle of (leaving the gap) and trims back
        one it overlaps at an end. Returns the second halves of clips split, added to the
        selection if one's given. */
    juce::Array<te::Clip*> deleteRegion (te::ClipOwner&, te::TimeRange, engine::EditSelection* = nullptr);

    /** Puts a clip there, as Clip::setPosition has (see song::place). */
    void setClipPosition (te::Clip&, te::ClipPosition);

    /** A clip's gain (an audio clip's, or a MIDI clip's volume), see song::setClipGain. */
    void setClipGain (te::Clip&, float db);

    /** An audio clip's fades (see song::setFadeIn). */
    void setFadeIn (te::AudioClipBase&, te::TimeDuration);
    void setFadeOut (te::AudioClipBase&, te::TimeDuration);

    /** A clip's loop in beats: a MIDI clip's (song::setMidiLoop) or an audio clip's, within
        its loop info's beats (song::setAudioLoop); other clips as Tracktion loops them. */
    void setLoopRangeBeats (te::Clip&, te::BeatRange);

    /** Stops a MIDI or audio clip looping, as Tracktion has: it's left playing what its loop
        played the once (its end at the loop's end, what's in it from the loop's start), and
        an audio clip no longer than its file allows. */
    void disableLooping (te::Clip&);
    /** One setting of anything in an edit (a clip's state or a track's, say), as its text in
        the project file (see song::setProperty); a step that undoes unless told otherwise. */
    void setProperty (te::Edit&, const juce::ValueTree&, const juce::Identifier&, const juce::var&, bool undoable = true);
    void removeProperty (te::Edit&, const juce::ValueTree&, const juce::Identifier&, bool undoable = true);

    /** Something added on the end of part of the edit (its very tree, as the engine adds a
        device), or taken out of it; a step that undoes unless told otherwise. */
    void appendChild (te::Edit&, const juce::ValueTree& parent, const juce::ValueTree& child, bool undoable = true);
    void insertChild (te::Edit&, const juce::ValueTree& parent, const juce::ValueTree& child, int index, bool undoable = true);
    void removeChild (te::Edit&, const juce::ValueTree& child, bool undoable = true);

    /** A note added to a MIDI clip's current take, at its end (see song::addNote); the
        note as Tracktion has it, or nullptr. */
    te::MidiNote* addNote (te::MidiClip&, const song::NewNote&);

    /** A note of a MIDI clip moved, resized or another pitch (see song::setNote). */
    void setNote (te::MidiClip&, te::MidiNote&, int pitch, double startBeat, double lengthBeats);

    /** A note taken out of a MIDI clip (see song::removeNote). */
    void removeNote (te::MidiClip&, te::MidiNote&);

    /** What the velocity and controller lanes change, in a MIDI clip's current take, each
        child named by where it is in the take (see song::setVelocity, addController,
        setController, removeController, removeControllersBetween). Undoable unless asked. */
    void setVelocity (te::MidiClip&, size_t note, int velocity, bool undoable = true);
    void addController (te::MidiClip&, double beat, int type, int value, bool undoable = true);
    void setController (te::MidiClip&, size_t change, double beat, int value, bool undoable = true);
    void removeController (te::MidiClip&, size_t change, bool undoable = true);
    void removeControllersBetween (te::MidiClip&, int type, double from, double to, bool undoable = true);

    /** A curve's points all taken out (see song::clearPoints). */
    void clearPoints (te::AutomationCurve&);

    /** A MIDI clip's notes (its current take's) replaced (see song::replaceNotes). */
    void replaceNotes (te::MidiClip&, const std::vector<song::NewNote>&, bool undoable = true);
    /** Puts a device on a list as its `index`th (see song::deviceSlot), or moves it there if
        it's already in the edit (song::moveDevice), refusing what Tracktion refuses (and
        saying so, as it does), and selects it if given a selection. Whether it's
        there now. */
    bool insertDevice (te::PluginList&, const te::Plugin::Ptr&, int index, engine::EditSelection* = nullptr);

    /** Adds a new device of a kind to a list as its `index`th, selecting it if given a
        selection: its node made by the engine (DeviceRegistry::newState, then `setUp`, if
        given, for what it starts with), put in by the engine's edits, and Tracktion's plug-in
        made for it as Tracktion hears of it. A folder's list, or one the engine doesn't see,
        has it put in as Tracktion does. Returns the device playing it, or null where it can't
        go. */
    te::Plugin* addDevice (te::PluginList&, const juce::String& type, int index, engine::EditSelection*,
                           const std::function<void (juce::ValueTree&)>& setUp);

    /** Adds a new hosted plug-in to a list, as addDevice does a device of a kind: its node made
        by the engine from the description (DeviceRegistry::newHostedState) where one of
        Elsewhere's own hosts plays it, otherwise made by Tracktion's plug-in cache. */
    te::Plugin* addHostedDevice (te::PluginList&, const juce::PluginDescription&, int index, engine::EditSelection*);

    /** Takes a device out of its list, as Tracktion's removeFromParent does: kept as it is, to
        go back in (see song::removeDevice). */
    void removeDevice (te::Plugin&);

    /** Takes a device out of its edit, as Tracktion's deleteFromParent does (see song::removeDevice). */
    void deleteDevice (te::Plugin&);

    /** Turns a device on or off (one that can't be turned off stays on), see song::setDeviceEnabled. */
    void setDeviceEnabled (te::Plugin&, bool on);
    /** A clip's name (its file keeps its own). */
    void setClipName (te::Clip&, const juce::String&);

    /** Mutes or unmutes a clip (see song::setClipMuted). */
    void setClipMuted (te::Clip&, bool muted);

    /** The same for a clip by its id, as a step that undoes; nothing if there's no such clip. */
    void setClipName (te::Edit&, uint64_t clipId, const juce::String&);

    /** An audio clip following the tempo, playing backwards, pitched (-48 to 48 semitones)
        and stretched how, each as Tracktion sets it. */
    void setAutoTempo (te::AudioClipBase&, bool);

    /** What an audio clip's file is, in beats, when it was recorded against the song: so many
        beats at a tempo, so it follows the tempo and loops in beats. */
    void setRecordedBeats (te::AudioClipBase&, double numBeats, double bpm);
    void setReversed (te::AudioClipBase&, bool);
    void setPitchChange (te::AudioClipBase&, float semitones);
    void setTimeStretchMode (te::AudioClipBase&, te::TimeStretcher::Mode);

    /** An audio clip's speed (0.01 to 20), its loop kept in step, for one not following the
        tempo (which keeps its speed). */
    void setSpeedRatio (te::AudioClipBase&, double);

    /** Moves a clip onto the end of another track (see song::moveClip), refusing what
        Tracktion refuses. Whether it moved. */
    bool moveClip (te::Clip&, te::ClipTrack&);

    //==============================================================================
    /** A tempo's beats per minute and curve (see song::setTempo). If either changes, clips
        and automation keep their bars and beats, moved by Tracktion's remapper for now. */
    void setTempo (te::TempoSetting&, double bpm, float curve);
    void setBpm (te::TempoSetting&, double bpm);
    void setCurve (te::TempoSetting&, float curve);

    /** A new tempo on a beat (see song::insertTempo); returns the tempo in force there. */
    te::TempoSetting::Ptr insertTempo (te::TempoSequence&, te::BeatPosition, double bpm, float curve);

    /** A new time signature on the nearest beat (see song::insertTimeSignature); returns the
        one in force there. */
    te::TimeSigSetting::Ptr insertTimeSig (te::TempoSequence&, te::BeatPosition);

    /** A time signature from text such as "3/4"; anything without a "/" is ignored. */
    void setTimeSignature (te::TimeSigSetting&, const juce::String&);

    //==============================================================================
    /** What keeps its parameters' values in settings of its own (a device) says which setting
        holds each, so the engine can write it. */
    struct StoredParameters
    {
        virtual ~StoredParameters() = default;
        virtual juce::CachedValue<float>* storedValueOf (const te::AutomatableParameter&) = 0;
    };

    /** The setting a parameter keeps its value in, where that's known: a device's (see
        StoredParameters), the volume's and pan's, and a modulator's. */
    juce::CachedValue<float>* storedValueOf (te::AutomatableParameter&);

    /** Sets a parameter as Tracktion's setParameter did, telling whoever listens: the value it
        keeps (kept within its range and steps, with what modulates it added) is written by the
        engine, then Tracktion's parameter takes it up (automation with a single point moved
        with it, or recorded while automation's being written). A parameter that keeps its value
        elsewhere (a hosted plugin's) is set by Tracktion. */
    void setParameter (te::AutomatableParameter&, float value);
    void setNormalisedParameter (te::AutomatableParameter&, float normalised);

    /** A track's (or the master's) volume, in decibels or as a fader position (0 to 1), and
        pan (-1 to 1, within half a percent of the middle taken as the middle). */
    void setVolumeDb (te::VolumeAndPanPlugin&, float db);
    void setSliderPos (te::VolumeAndPanPlugin&, float position);
    void setPan (te::VolumeAndPanPlugin&, float pan);

    /** Automation points (see song::addPoint, removePoint and movePoint): a curve with no
        points isn't in the song, so it goes in with its first point and comes out with its
        last. movePoint keeps the value within the parameter's range and steps. */
    int addPoint (te::AutomationCurve&, te::TimePosition, float value, float curve);
    void removePoint (te::AutomationCurve&, int index);
    int movePoint (te::AutomationCurve&, te::AutomatableParameter&, int index, te::TimePosition, float value, bool removeInterveningPoints);

    //==============================================================================
    /** Where a track's sound goes (see song::setTrackOutput): another track that plays clips,
        a device by its id, or the default audio or MIDI output. */
    void setOutputToTrack (te::AudioTrack&, te::AudioTrack* destination);
    void setOutputToDeviceID (te::AudioTrack&, const juce::String& deviceId);
    void setOutputToDefaultDevice (te::AudioTrack&, bool isMidi);
    void setOutputToNone (te::AudioTrack&);

    /** The track a device's sidechain comes from (none for an invalid id), and its wires
        guessed from the device's inputs (see song::addSidechainWires). */
    void setSidechainSource (te::Plugin&, te::EditItemID);
    void guessSidechainWires (te::Plugin&);

    /** Puts a modulator on a track's list (see song::insertModulator): the very tree, given an id of
        its own first if it has none, taken off any list it's on. Returns it, selected if
        given a selection. */
    te::Modifier::Ptr insertModulator (te::Track&, juce::ValueTree, int index, engine::EditSelection*);

    /** The same for one of the song's tracks by id, a new modulator of a type ("LFO"): its id,
        or 0 for a track that can't have one. */
    uint64_t insertModulator (OpenSong&, uint64_t track, const std::string& type, int index);

    /** Freezes a track (or unfreezes it) on its own; one whose sound goes to another track
        can't be, as Tracktion has said. */
    void setFrozen (te::AudioTrack&, bool);

    /** An input's targets and arming (see song::setInputTarget, removeInputTarget and
        setInputArmed), refused while it records as Tracktion refused. A track's own input
        (one track recording another) is still Tracktion's. */
    tl::expected<te::InputDeviceInstance::Destination*, juce::String>
        setTarget (te::InputDeviceInstance&, te::EditItemID, bool only, bool undoable, std::optional<int> index = std::nullopt);
    juce::Result removeTarget (te::InputDeviceInstance&, te::EditItemID, bool undoable);
    void setRecordingEnabled (te::InputDeviceInstance&, te::EditItemID, bool);

    /** The same, from the device itself, with no instance of Tracktion's (none's made where the
        engine holds the song): written to the song, where the device's settings for the song
        are kept. Refused for a track's own input (still Tracktion's), and but for arming, while
        recording. */
    juce::Result setTarget (te::Edit&, te::InputDevice&, te::EditItemID, bool only, bool undoable, std::optional<int> index = std::nullopt);
    juce::Result removeTarget (te::Edit&, te::InputDevice&, te::EditItemID, bool undoable);
    juce::Result setRecordingEnabled (te::Edit&, te::InputDevice&, te::EditItemID, bool);

    /** The inputs this computer has that go to a target (a track or a slot), as the song has
        them, and whether each is armed to record onto it: with no instance of Tracktion's. */
    struct InputGoing { te::InputDevice* device = nullptr; bool armed = false; };

    /** Every input the song has that this computer knows (a track's own too, and those
        switched off): its device, and the targets it goes to, each armed or not. */
    struct InputRoutes { te::InputDevice* device = nullptr; std::vector<std::pair<te::EditItemID, bool>> targets; };
    std::vector<InputRoutes> songInputRoutes (te::Edit&);
    std::vector<InputGoing> inputsGoingTo (te::Edit&, te::EditItemID target);

    /** The song's loop, within the song and three quarters of the longest a song can be past
        it; looping, and punching in and out (each turning the other off). */
    void setLoopRange (te::Edit&, te::TimeRange);

    /** Puts the play head, the song's own way (Tracktion's transport following it). */
    void setPutPosition (te::Edit&, double seconds);
    void setLooping (te::Edit&, bool);
    void setPunching (te::Edit&, bool);

    //==============================================================================
    // Clips by the open song's ids, made and taken out as above (through the clips Tracktion
    // plays, until 15h). Each does nothing for an id no longer in the song.

    /** Takes a clip out. */
    void removeClip (OpenSong&, uint64_t clip);

    /** Moves a clip onto the end of another track (see moveClip above); whether it moved. */
    bool moveClip (OpenSong&, uint64_t clip, uint64_t track);

    /** A new MIDI clip on a track or in a clip slot (`owner`, either's id), from `start` to
        `end` in seconds; its id, or 0 if none was made. */
    uint64_t insertMIDIClip (OpenSong&, uint64_t owner, const juce::String& name, double start, double end);

    /** Loops a clip over a range of its beats. */
    void setLoopRangeBeats (OpenSong&, uint64_t clip, double startBeat, double lengthBeats);

    /** A copy of a clip (a clip slot's, say), with ids of its own, put on a track as a new clip
        starting at `start`; with `onePass`, a looping one lasts one pass of its loop. Its id,
        or 0. */
    uint64_t copyClipOnto (OpenSong&, uint64_t clip, uint64_t track, double start, bool onePass);

    /** Splits a clip on a track at a time (see splitClip above); the second half's id, or 0. */
    uint64_t splitClip (OpenSong&, uint64_t clip, double seconds);

    /** A copy of a clip, with ids of its own, on its track (see duplicateClip above); its id, or 0. */
    uint64_t duplicateClip (OpenSong&, uint64_t clip);

    /** Moves a clip's start (see setClipStart above), in seconds. */
    void setClipStart (OpenSong&, uint64_t clip, double seconds, bool preserveSync, bool keepLength);

    //==============================================================================
    // Tracks by the open song's ids

    /** Takes a track out (see deleteTrack above). */
    void deleteTrack (OpenSong&, uint64_t track);

    /** A copy of a track that plays clips, after it (see duplicateTrack above); its id, or 0. */
    uint64_t duplicateTrack (OpenSong&, uint64_t track);

    /** A new track that plays clips, with its fader and meter, after `preceding` (a track's
        id; 0 for the start of the song); its id, or 0. */
    uint64_t insertNewTrack (OpenSong&, uint64_t preceding);

    /** The same in a folder (0 for none), after `preceding` (0 for the folder's start). */
    uint64_t insertNewTrack (OpenSong&, uint64_t folder, uint64_t preceding);

    /** An audio clip played at a speed other than its file's (seconds of the file per second),
        stretched to keep its pitch or played faster or slower; not for one that follows the
        tempo. */
    void setPlaySpeed (OpenSong&, uint64_t clip, double speed, bool stretch);

    /** An audio clip's speed changing along the way: points map the song's seconds to the
        file's, in order, from the clip's start to its end. Plays a warped copy, rendered in
        the background. */
    void warpToPoints (OpenSong&, uint64_t clip, const std::vector<std::pair<double, double>>& songToFile);

    /** How far an audio clip's pitch is moved (semitones, within four octaves either way). */
    void setPitchChange (OpenSong&, uint64_t clip, float semitones);

    /** A built-in device on a track's chain, as its `index`th (-1 for the end, before the
        mixer's own devices); its id, or 0. */
    uint64_t addDevice (OpenSong&, uint64_t track, const juce::String& type, int index = -1,
                        const std::function<void (juce::ValueTree&)>& setUp = {});

    /** A built-in device on the master's chain, as its `index`th (-1 for the end); its id, or 0. */
    uint64_t addMasterDevice (OpenSong&, const juce::String& type, int index = -1);

    /** A new folder track (a submix, or not) in `folder` after `preceding` (ids; 0 for none),
        as insertNewFolderTrack above; its id, or 0. */
    uint64_t insertNewFolder (OpenSong&, uint64_t folder, uint64_t preceding, bool asSubmix);

    /** Moves a track into `folder` (0 for the song) after `preceding` (0 for first), as moveTrack above. */
    void moveTrack (OpenSong&, uint64_t track, uint64_t folder, uint64_t preceding);

    /** Moves dragged tracks (keeping their order), telling `moved` of each by id, as moveTracks above. */
    void moveTracks (OpenSong&, const std::vector<uint64_t>& tracks, uint64_t target, song::Drop,
                     const std::function<void (uint64_t, bool wasPartOfSubmix)>& moved = {});

    /** A track's sends: one for each return (see song::ensureSends), or none (taking what
        Tracktion holds for each away first, as removeSends above). */
    void ensureSends (OpenSong&, uint64_t track);
    void removeSends (OpenSong&, uint64_t track);

    /** The file a "source" in the song names, and the "source" for a file (relative to the
        song where it can be), as Tracktion finds and writes them, until 15h. */
    juce::File fileFromSource (OpenSong&, std::string_view source);
    std::string sourceForFile (OpenSong&, const juce::File&);

    /** Clears a stretch of a track (see deleteRegion above), in seconds. */
    void deleteRegion (OpenSong&, uint64_t track, double start, double end, EditSelection* = nullptr);

    /** A new audio clip on a track (or in a Session slot) playing a file from `offset` seconds in (see insertWaveClip
        above); its id, or 0. */
    uint64_t insertWaveClip (OpenSong&, uint64_t track, const juce::String& name, const juce::File&,
                             double start, double end, double offset, bool clearUnder = false);

    /** Names a send bus (what its sends and return are called); Tracktion's, until 15h. */
    /** A MIDI file made into a clip on a track or in a Session slot (by id); its id, or 0. */
    uint64_t insertMidiFile (OpenSong&, uint64_t owner, const juce::File&);

        void setAuxBusName (OpenSong&, int bus, const juce::String& name);

    /** Whether a clip can loop, and whether it does. */
    bool canLoop (OpenSong&, uint64_t clip);
    bool isLooping (OpenSong&, uint64_t clip);

    /** Loops a clip over what it plays now, or stops it looping (keeping what it plays). */
    void setLooping (OpenSong&, uint64_t clip, bool);

    /** How many beats an audio clip's file says it holds (0 for one that says nothing, or
        isn't audio). */
    double fileBeats (OpenSong&, uint64_t clip);
}

} // namespace elsewhere::engine
