// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Automation.h"
#include "Tree.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/*
    Changes to a song, made the way the app makes them: what the song should be is worked out
    from the engine's tree of it, and each change goes through a Writer as an operation on that
    tree.

    The Writer is whoever holds the song. While Tracktion's edit still holds it, that's an
    adapter (EditSongWriter.h) that makes each change to the edit through its UndoManager, so
    the engine's history keeps it and the engine's tree hears of it as any other change; once
    the engine holds the song it's the engine's own tree.

    Each edit leaves the song just as Elsewhere has always left it: the same properties, set
    to the same text, in the same order.
*/
class TempoMap;

namespace song
{
    /** What a new clip is made to do when it doesn't say (app settings). */
    struct ClipDefaults
    {
        bool midiFollowsTempo = true;           ///< MIDI clips keep to bars and beats as the tempo changes
        bool audioFollowsTempo = true;          ///< so do audio clips
        bool stretchedFollowsTempo = true;      ///< and audio clips stretched to the song's tempo
        bool crossfade = false;                 ///< audio clips crossfade where they overlap
    };

    /** Whoever holds the song: its tree as it is now, and a way to change it. */
    class Writer
    {
    public:
        virtual ~Writer() = default;

        /** The song as it is now, changes made so far included. */
        virtual const Node& root() const = 0;

        /** Whether a change is a step that undoes, or one (a mute, say) that never has been. */
        enum class Undo { yes, no };

        /** Makes a change (Op's path leads from root()). */
        virtual void apply (const Op&, Undo = Undo::yes) = 0;

        /** Moves a child into another parent, at an index there (or on the end): taken out and
            put back in as the same one, so whoever holds the song keeps what it holds for it.
            As operations it's the child erased and a copy inserted, which is what this does
            unless the writer can do better. */
        virtual void moveTo (const Node& child, const Node& newParent, size_t index, Undo = Undo::yes);

        /** An id for something new: one past the highest in the song, unless the writer hands
            them out some other way (from a collaborator's range, say). */
        virtual uint64_t newItemId();

        /** Whether every new device is marked to follow changes of tempo (an app setting). */
        virtual bool devicesFollowTempoChanges() const      { return false; }

        /** What new clips do when they don't say (app settings). */
        virtual ClipDefaults clipDefaults() const           { return {}; }
    };

    /** A Writer that changes a Tree directly. */
    class TreeWriter final : public Writer
    {
    public:
        explicit TreeWriter (Tree& t) : tree (t)    {}

        const Node& root() const override           { return tree.root(); }
        void apply (const Op& op, Undo) override    { tree.apply (op); }

    private:
        Tree& tree;
    };

    //==============================================================================
    /** Whether a track can be muted, soloed or isolated: one that plays clips, or a folder. */
    bool canMute (const Node& track) noexcept;

    /** Mutes or unmutes a track (anything that can't be muted is left as it is). Mute, solo and
        isolate aren't steps that undo, as they never have been. */
    void setMuted (Writer&, const Node& track, bool muted);

    /** Solos or unsolos a track. */
    void setSoloed (Writer&, const Node& track, bool soloed);

    /** Isolates a track from others' solos, or stops isolating it. */
    void setSoloIsolated (Writer&, const Node& track, bool isolated);

    /** A click on a track's solo button. Solos add up, so a click turns this one's solo on or
        off and leaves the others'. With `justThisOne`, it solos only this track, taking the
        others' solos off, or, when it's already the only one soloed, takes its solo off. (On a
        track that can't be soloed, that takes the others' solos off and does nothing more.) */
    void clickSolo (Writer&, const Node& track, bool justThisOne);

    //==============================================================================
    /** Which of the song's mix buses a return track carries, or -1 for a track that isn't one. */
    int returnBus (const Node& track) noexcept;
    inline bool isReturnTrack (const Node& track) noexcept     { return returnBus (track) >= 0; }

    /** The tracks directly in a folder, or (given the song) at the top of the song, in order. */
    std::vector<const Node*> tracksIn (const Node& folderOrSong);

    /** Where dragged tracks land: just before or after another track (alongside it, so in its
        folder if it has one), or into a folder, after the tracks already in it. */
    enum class Drop { before, after, into };

    /** The tracks of a drag that can move: tracks and folders, not returns or the master, and
        not a track whose folder is moving too (it goes with its folder). In the song's order. */
    std::vector<const Node*> movableTracks (const Node& song, std::vector<const Node*> tracks);

    /** Whether tracks can go there: not onto or into themselves, and not among the returns (just
        before the first return is fine: that's the end of the other tracks). */
    bool canMoveTracks (const Node& song, const std::vector<const Node*>& tracks, const Node& target, Drop);

    /** Moves a track into a folder (or, with none, the top of the song), just after `preceding`
        (or, with none, just after whatever's first there), as tracks have always moved. Nothing
        moves into itself. Returns the track where it is now (it may be a new node). */
    const Node* moveTrack (Writer&, const Node& track, const Node* folder, const Node* preceding);

    /** Told of each track moved, where it is now, and whether it was part of a submix before. */
    using Moved = std::function<void (const Node& track, bool wasPartOfSubmix)>;

    /** Moves dragged tracks there, keeping their order (if they can go, see canMoveTracks). */
    void moveTracks (Writer&, const std::vector<const Node*>& tracks, const Node& target, Drop, const Moved& = {});

    //==============================================================================
    /*
        Sends. Each track that's heard on its own (not a return, and not inside a submix, which
        sends for it) has a send for every return bus, made silent and after its fader, so the
        mixer can show one knob per return. A send is a device on the track (a PLUGIN of type
        "auxsend" with its bus in "busNum").
    */

    /** The buses the song's returns carry, each once, lowest first. */
    std::vector<int> returnBuses (const Node& song);

    /** A track's devices, in order. */
    std::vector<const Node*> devicesOf (const Node& track);

    /** A track's send to a bus, or null. */
    const Node* sendFor (const Node& track, int bus);

    /** Whether a track has sends of its own: one that plays clips or a folder, not a return,
        and not part of a submix. */
    bool sendsOnItsOwn (const Node& song, const Node& track);

    /** Gives a track a silent send after its fader (before its meter) for each return bus it
        hasn't one for, if it has sends of its own (see sendsOnItsOwn). */
    void ensureSends (Writer&, const Node& track);

    /** ensureSends for every track. */
    void ensureSendsOnAllTracks (Writer&);

    /** Takes a track's sends off (as when it joins a submix, which sends for it). */
    void removeSends (Writer&, const Node& track);

    /** Takes a device out of whatever it's in. */
    void removeDevice (Writer&, const Node& device);

    /** Takes a device out of the song with what goes with it: a track showing the lane of one
        of its controls or its macros shows none, and an automation track showing one goes.
        (Its window and its selection go as the views hear of it.) */
    void deleteDevice (Writer&, const Node& device);

    /** Whether a send comes before the track's fader (the first "volume" device), so the fader
        doesn't change how much is sent. */
    bool isPreFader (const Node& track, const Node& send);

    /** Moves a send to just before the fader, or back to just after it (before the meter, where
        new sends go). Nothing for a track without a fader. */
    void setPreFader (Writer&, const Node& track, const Node& send, bool pre);

    //==============================================================================
    /*
        Making tracks. A new track goes into a folder (or the top of the song) just after the
        track it follows there, or first if that isn't one of the folder's own; it's made with
        an id of its own and nothing else, as tracks always have been (whoever holds the song
        fills in what every track has), then given its devices.
    */

    /** Puts a new, empty track of a type ("TRACK", "FOLDERTRACK") in, and returns it. */
    const Node* insertTrack (Writer&, std::string_view type, const Node* folder, const Node* preceding);

    /** Gives a new track the devices every track starts with: a fader and a meter, or, for a
        folder that isn't a submix, a VCA. */
    void addDefaultDevices (Writer&, const Node& track, bool vca);

    /** A new track that plays clips, with a fader and a meter unless asked not to. */
    const Node* insertAudioTrack (Writer&, const Node* folder, const Node* preceding, bool withDevices = true);

    /** A new folder: a submix (with a fader and a meter of its own) or a VCA folder. */
    const Node* insertFolderTrack (Writer&, const Node* folder, const Node* preceding, bool asSubmix);

    //==============================================================================
    /** Gives a copy of part of the song ids of its own: everything in it with an id gets a new
        one, in the order they come, and whatever points to one of them points to its new one
        (what points outside the copy still does; lists of ids keep only those in it). */
    void giveNewIds (Node& copy, const std::function<uint64_t()>& newId);

    /** Puts a copy of a track that plays clips just after it, everything in it with ids of its
        own, and returns it. */
    const Node* duplicateTrack (Writer&, const Node& track);

    /** Whether a track can be deleted: any but the master, markers, tempo and chords. */
    bool canDelete (const Node& track) noexcept;

    /** Takes a track (and whatever's in it) out of the song; other tracks stop showing it as
        a ghost. What else holds on to it (inputs recording into it, say) lets go first. */
    void deleteTrack (Writer&, const Node& track);

    //==============================================================================
    /** A track's name: its first 64 characters, as names have always been kept. A step that
        undoes, unless the name is already that. */
    void setName (Writer&, const Node& track, std::string_view name);

    /** A track's colour (0xAARRGGBB), written as hex as it always has been ("ff8b8e94"). A
        step that undoes, unless it's already that colour (a track with none takes any, even
        none). */
    void setColour (Writer&, const Node& track, uint32_t argb);

    /** A track's colour, or 0 (none) if it hasn't one. */
    uint32_t colourOf (const Node& track) noexcept;

    //==============================================================================
    /*
        Clips' places. A clip keeps where it starts and how long it is in the song, in
        seconds ("start", "length"), and how far into its content it starts ("offset"). A clip
        stays within the longest a song can be (48 hours), never ends before it starts, and
        never starts before its content does.
    */

    /** Where a clip is: when it starts and ends in the song, and how far into its content it
        starts, in seconds. */
    struct ClipPlace
    {
        double start = 0, end = 0, offset = 0;
    };

    /** The longest a song can be, in seconds. */
    inline constexpr double longestSong = 48.0 * 60.0 * 60.0;

    ClipPlace placeOf (const Node& clip) noexcept;

    /** Puts a clip there (kept within the song, its end no earlier than its start, its offset
        no less than 0). Each of start, length and offset is a step that undoes, and only if it
        changes. */
    void place (Writer&, const Node& clip, ClipPlace);

    /** Moves a clip's start: keeping its length (the whole clip moves), or keeping its end (it
        gets longer or shorter at the front). With `keepContent`, what's in it stays where it
        was in the song (the offset moves with the start). */
    void setClipStart (Writer&, const Node& clip, double start, bool keepContent, bool keepLength);

    /** Moves a clip's end. Without `keepContent`, what's in it moves with the end. */
    void setClipEnd (Writer&, const Node& clip, double end, bool keepContent);

    /** setClipEnd, to its start plus a length. */
    void setClipLength (Writer&, const Node& clip, double length, bool keepContent);

    /** How far into its content a clip starts (no less than 0). */
    void setClipOffset (Writer&, const Node& clip, double offset);

    /** Takes a clip out of its track (or clip slot), whatever's in it with it. */
    void removeClip (Writer&, const Node& clip);

    //==============================================================================
    /*
        Making clips. A new clip is made with a name, a place and an id of its own, and nothing
        else; whatever the clip doesn't say of what new clips do (ClipDefaults) is filled in;
        and it goes in on the end of its track's clips, or into a clip slot in place of what
        was there, as one step that undoes.
    */

    /** Gives a clip a name, a place and an id, each where it is in the clip if it has it and
        on the end if not, in that order (name, start, length, offset, id). */
    void setClipState (Node& clip, std::string_view name, uint64_t id, ClipPlace);

    /** A new clip of a type ("MIDICLIP", "AUDIOCLIP"), not yet in the song: a name, a place
        and an id, nothing more. It ends no later than the longest a song can be; one that
        would start there or later is none (nullptr). */
    std::unique_ptr<Node> newClip (std::string_view type, std::string_view name, uint64_t id, ClipPlace);

    /** Fills in what a clip doesn't say: whether it keeps to bars and beats as the tempo
        changes ("sync", "0", or "1" to stay put in time), and, for audio, whether it
        crossfades. An audio clip stretched to the tempo ("autoTempo") goes by its own default. */
    void fillInClipDefaults (Node& clip, const ClipDefaults&);

    /** Puts a new clip on the end of a track's clips (or into a clip slot, taking out the clip
        that was there), with what the writer's defaults fill in, and returns it. */
    const Node* insertClip (Writer&, const Node& owner, std::unique_ptr<Node> clip);

    /** A copy of a clip, where it is, with ids of its own, on the end of its track's clips (a
        clip slot's clip's copy goes on the slot's track). Null if it's on no track. */
    const Node* duplicateClip (Writer&, const Node& clip);

    //==============================================================================
    /** A marker: a named place in the song, numbered so it can be gone to. */
    struct Marker
    {
        const Node* node = nullptr;
        int number = 0;
        double start = 0, length = 0;
        std::string_view name;
    };

    /** How a clip's laid out in beats, to draw it: where it starts and ends in the song, how far
        into what it plays it starts, and its loop (no length if it doesn't loop). */
    struct ClipBeats
    {
        double start = 0, end = 0, offset = 0, loopStart = 0, loopLength = 0;
        double contentStart = 0;    ///< where what it plays would start in the song: the beat of its start less its offset
    };

    /** A note as a clip plays it, in some clip's beats: the part of it that sounds in one pass. */
    struct PlayedNote
    {
        const Node* note = nullptr;
        double start = 0, length = 0;
        int pitch = 0;
    };

    /** The notes a MIDI clip on the timeline plays, moved by `shift` beats, that sound in
        [from, to): each cut at the clip's ends, and for a looped clip, at the loop's end and
        once for each pass. Appended to `out`. */
    void playedNotes (const Node& clip, const TempoMap&, double shift, double from, double to, std::vector<PlayedNote>& out);

    /** A note moved, made longer or shorter, or another pitch, a step that undoes: its start
        no earlier than the clip's start, its length at least one tick (a 960th of a beat), its
        pitch 0 to 127; only what changes is written. */
    void setNote (Writer&, const Node& note, int pitch, double startBeat, double lengthBeats);

    /** A note taken out, a step that undoes. */
    void removeNote (Writer&, const Node& note);

    /** A note's velocity, 0 to 127, a step that undoes if it changes. */
    void setVelocity (Writer&, const Node& note, int velocity, Writer::Undo = Writer::Undo::yes);

    /** A controller change in a MIDI clip's SEQUENCE: where (in beats from the start of what
        the clip plays), which controller ("type": 0 to 127, or pitch bend and channel
        pressure as the song numbers them) and its value in 14 bits. */
    struct Controller
    {
        const Node* node = nullptr;
        double beat = 0;
        int type = 0, value = 0;
    };

    /** A sequence's changes of one controller, in order of their beats (those on the same
        beat in the order the song holds them). */
    std::vector<Controller> controllersOf (const Node& sequence, int type);

    /** Adds a controller change to the end of a sequence. */
    void addController (Writer&, const Node& sequence, double beat, int type, int value, Writer::Undo = Writer::Undo::yes);

    /** A controller change moved (no earlier than the start) or given another value; only
        what changes is written. */
    void setController (Writer&, const Node& change, double beat, int value, Writer::Undo = Writer::Undo::yes);

    /** A controller change taken out. */
    void removeController (Writer&, const Node& change, Writer::Undo = Writer::Undo::yes);

    /** Takes out a controller's changes from beat `from` up to (not at) `to`. */
    void removeControllersBetween (Writer&, const Node& sequence, int type, double from, double to, Writer::Undo = Writer::Undo::yes);

    /** An AUTOMATIONCURVE's points as the engine plays them, in seconds (or beats, for a
        curve kept in beats). */
    Automation automationOf (const Node& curve, bool inBeats = false);

    /** Takes all of a curve's points out, last first. */
    void clearPoints (Writer&, const Node& curve);

    ClipBeats beatsOf (const Node& clip, const TempoMap&);

    /** Mutes or unmutes a clip (it's kept, silent), a step that undoes. */
    void setClipMuted (Writer&, const Node& clip, bool muted);

    /** Whether an audio clip follows the song's tempo (it's warped to it). */
    void setAutoTempo (Writer&, const Node& clip, bool on);

    /** Whether an audio clip plays its file backwards. */
    void setReversed (Writer&, const Node& clip, bool on);

    /** A clip anywhere in the song (on a track or in a slot) by its id, or nullptr. */
    const Node* clipWithId (const Node& edit, uint64_t id);

    /** The song's marker track, or nullptr. */
    const Node* markerTrackOf (const Node& edit) noexcept;

    /** The song's markers, in time order, those at the same time in the order the song keeps
        them (always the same order, unlike Tracktion's marker manager). */
    std::vector<Marker> markersOf (const Node& edit);

    /** The marker with a number, or nullptr. */
    const Node* markerNumbered (const Node& edit, int number);

    /** The nearest marker more than a millisecond after a time (or before it), or nullptr. */
    const Node* markerAfter (const Node& edit, double seconds);
    const Node* markerBefore (const Node& edit, double seconds);

    /** The lowest number from `from` on that no marker has. */
    int nextMarkerNumber (const Node& edit, int from = 1);

    /** How long the bar from a time lasts, in seconds, whatever changes of tempo it holds. */
    double barFrom (const TempoMap&, double seconds);

    /** Adds a marker to the song's marker track, numbered (with the lowest number free if
        `number` is less than 0), named and lasting `length` seconds, keeping to bars and beats
        as the tempo changes or staying put in time. Nothing if the song has no marker track. */
    const Node* addMarker (Writer&, const Node& edit, double start, double length, std::string_view name, int number,
                           bool followsBars);

    //==============================================================================
    /*
        Splitting clips and clearing regions. A clip is split into two that are the same but
        for their places: the second a copy with an id of its own. Clearing a region of a
        track takes out the clips it covers, splits one it falls in the middle of and trims
        back one it overlaps at an end.
    */

    /** A copy of a clip to be the second half of a split: the same, but with an id of its
        own, and its automation curves' modifiers given ids of their own too. */
    std::unique_ptr<Node> splitCopy (const Node& clip, const std::function<uint64_t()>& newId);

    /** How much of a clip a region (from, to) covers: none of it, all of it, a part in the
        middle (the clip goes on either side), or one end of it. */
    enum class Covered { none, all, middle, end };
    Covered covered (ClipPlace, double from, double to) noexcept;

    /** Trims a clip back from a region overlapping one of its ends, what's in it staying
        where it is in the song: its front up to the region's end if the clip goes on past
        that, otherwise its end back to the region's start. */
    void trimAway (Writer&, const Node& clip, double from, double to);

    //==============================================================================
    /*
        Clips' gain, fades and loops. Each is a step that undoes, and each value is written
        only if it changes (or isn't there yet).
    */

    /** A clip's gain in dB: an audio clip's "gain" (-100 to +24), a MIDI or step clip's
        "volDb" (-100 to 0), kept as a float as it always has been. */
    void setClipGain (Writer&, const Node& clip, float db);

    /** An audio clip's fade in or out, in seconds: no longer than the clip, and if the two
        would overlap, both scaled back to fit. */
    void setFadeIn (Writer&, const Node& clip, double seconds);
    void setFadeOut (Writer&, const Node& clip, double seconds);

    /** Whether a clip loops: by beats ("loopLengthBeats"), or for an audio clip not stretched
        to the tempo, by time ("loopLength"). */
    bool isLooping (const Node& clip) noexcept;

    /** A MIDI clip's loop, in beats from the start of what's in it (no less than 0); a clip
        starting to loop keeps its length in beats ("originalLength") and plays at its own
        speed. */
    void setMidiLoop (Writer&, const Node& clip, double startBeats, double lengthBeats, double clipLengthBeats);

    /** An audio clip's loop in beats: within its loop's beats (its length up to twice them);
        it plays at its own speed, stretched to the tempo. */
    void setAudioLoop (Writer&, const Node& clip, double startBeats, double lengthBeats, double loopBeats);

    /** An audio clip's loop in time (for one not stretched to the tempo), already kept
        within what its file allows. */
    void setAudioLoopTime (Writer&, const Node& clip, double start, double length);

    //==============================================================================
    /*
        The Session's clip slots and scenes. A track keeps its slots in CLIPSLOTS, each a
        CLIPSLOT with an id holding at most one clip; the song keeps its scenes in SCENES, each
        a SCENE (with a "name", if it's been given one). A track has a slot for each scene.
    */

    /** A track's slots, in order. */
    std::vector<const Node*> slotsOf (const Node& track);

    /** The clip in a slot, or nullptr. */
    const Node* clipInSlot (const Node& slot) noexcept;

    /** The song's scenes, in order. */
    std::vector<const Node*> scenesOf (const Node& edit);

    /** A slot anywhere in the song by its id, or nullptr. */
    const Node* slotWithId (const Node& edit, uint64_t id);

    /** Gives a track slots (each with an id of its own) until it has `count`. */
    void ensureSlots (Writer&, const Node& track, size_t count, Writer::Undo = Writer::Undo::yes);

    /** Adds scenes until the song has `count`, and gives every track a slot for each. */
    void ensureScenes (Writer&, const Node& edit, size_t count, Writer::Undo = Writer::Undo::yes);

    //==============================================================================
    /*
        Warp markers. An audio clip that warps ("warpTime") keeps its markers in a WARPTIME
        (with "warpEndMarkerTime") holding WARPMARKERS, each WARPMARKER a place in its file
        ("sourceTime") and where it lands once warped ("warpTime"), in warped order. There are
        always at least two: the file's start and its end, which move but don't go.
    */
    struct WarpMarker { double source = 0.0, warped = 0.0; };

    /** Whether an audio clip warps. */
    bool warps (const Node& clip) noexcept;

    /** A clip's warp markers, in order; none if it has never warped. */
    std::vector<WarpMarker> warpMarkersOf (const Node& clip);

    /** Where its warped audio ends ("warpEndMarkerTime"), or 0 if it isn't kept. */
    double warpEndOf (const Node& clip) noexcept;

    /** Where a place in a clip's file lands once warped, as the engine plays it: between two
        markers stretched to fit, before the first and after the last as it is. */
    double warpedOf (const std::vector<WarpMarker>&, double source) noexcept;

    /** Where in a clip's file a warped place is (the same, the other way). */
    double sourceOf (const std::vector<WarpMarker>&, double warped) noexcept;

    /** Gives a clip its first two markers (its file's start and end, `fileSeconds` long) if it
        has none yet. */
    void ensureWarpMarkers (Writer&, const Node& clip, double fileSeconds);

    /** Turns warping on or off (on, with its first markers if it has none). */
    void setWarps (Writer&, const Node& clip, bool on, double fileSeconds);

    /** Adds a marker in warped order (after any at the same place); its index. */
    int insertWarpMarker (Writer&, const Node& clip, WarpMarker);

    /** Moves a marker to a warped place, kept from stretching what's either side of it more
        than 20 times or squeezing it below a tenth, and from landing before the clip's start;
        where it went. */
    double moveWarpMarker (Writer&, const Node& clip, int index, double warped);

    /** Takes a marker out; an end marker goes back to where it is in the file instead. */
    void removeWarpMarker (Writer&, const Node& clip, int index);

    //==============================================================================
    /*
        Takes. A track keeps the takes recorded on it in a list of its own ("ELSEWHERE_TAKES",
        made the first time one's added), each a TAKE: its number, the file it plays, where
        it was recorded ("start", "length") and how far into its file that is ("offset").
        Collaboration names the list and each take by "cid".
    */

    /** A track's list of takes, or null if it has none yet. */
    const Node* takesOf (const Node& track) noexcept;

    /** Adds a take to a track (making its list if it hasn't one), numbered next after the
        last, and returns it. */
    const Node* addTake (Writer&, const Node& track, std::string_view cid, std::string_view source,
                         double start, double length, double offset);

    /** Takes a take off its track's list (its file is left alone: a comp may still use it). */
    void removeTake (Writer&, const Node& take);

    //==============================================================================
    /*
        Comments: the song's ELSEWHERE_COMMENTS, at the end of the EDIT, holding a COMMENT for
        each note about a stretch of a track or clip: its "cid", "author", "colour", "text",
        "time" written (milliseconds), "target" (the track's or clip's id), "resolved", and
        "position" to "end" (seconds; older ones are a point, with no end).
    */

    /** The song's comments, or null if it has none yet. */
    const Node* commentsOf (const Node& edit) noexcept;

    /** Adds a comment with these properties, in this order, at the end of the list (making the
        list if there isn't one, which isn't a step of its own to undo), and returns it. */
    const Node* addComment (Writer&, const Node& edit, const std::vector<std::pair<std::string, std::string>>& properties);

    /** Takes a comment out. */
    void removeComment (Writer&, const Node& comment);

    //==============================================================================
    /** Any one setting of anything in the song (a drum section's, say), as the text the
        project file holds for it: set only if it isn't that already, as the app's own
        settings always have been. */
    void setProperty (Writer&, const Node&, std::string_view name, std::string_view value, Writer::Undo = Writer::Undo::yes);

    /** Takes a setting away, if it's there. */
    void removeProperty (Writer&, const Node&, std::string_view name, Writer::Undo = Writer::Undo::yes);

    //==============================================================================
    /** A note of a MIDI clip's SEQUENCE: its pitch, where it starts and how long it is in
        beats, how hard it's played and its colour. */
    struct NewNote
    {
        int pitch = 60;
        double beat = 0.0, length = 1.0;
        int velocity = 100;
        int colour = 0;
    };

    /** Takes everything out of a SEQUENCE (notes, controllers, the lot), last first. */
    void clearSequence (Writer&, const Node& sequence, Writer::Undo = Writer::Undo::yes);

    /** Adds a note to the end of a SEQUENCE (a length below nothing becomes nothing). */
    void addNote (Writer&, const Node& sequence, const NewNote&, Writer::Undo = Writer::Undo::yes);

    /** Clears a SEQUENCE and fills it with notes, in their order. */
    void replaceNotes (Writer&, const Node& sequence, const std::vector<NewNote>&, Writer::Undo = Writer::Undo::yes);
    //==============================================================================
    /** Devices on a list (a track's, a clip's or the song's master devices): each a PLUGIN
        child of the list's node, among whatever else it holds.

        Where a device goes as the `index`th of the list's devices goes in the tree: just
        before the device that's there now, or, for an index past the last (or below 0), just
        after the last device (on the end, if there are none).
    */
    size_t deviceSlot (const Node& list, int index) noexcept;

    /** Puts a new device on a list as its `index`th (see deviceSlot). `source` is what the
        device came from, for a writer to put in as the very one (the engine doesn't look at
        it). Returns the device. */
    const Node* insertDevice (Writer&, const Node& list, std::shared_ptr<const Node> device, int index,
                              std::shared_ptr<const void> source = {});

    /** Moves a device already in the song to be the `index`th on a list (its own or another):
        where it goes is worked out before it's taken out, as devices have always moved.
        Returns the device. */
    const Node* moveDevice (Writer&, const Node& device, const Node& list, int index);

    /** A device (a PLUGIN) or a modulator (one in a MODIFIERS list) by its id, or null. */
    const Node* deviceOrModulatorWithId (const Node& edit, uint64_t id);

    /** Where the song keeps one of a device's (or modulator's) controls' values: the property
        on its node that holds it, or nothing if the song keeps none (a hosted plug-in's
        controls are as the plug-in has them). A track's or the song's fader keeps its volume
        and pan, a send its level, a modulator whether it's on and an LFO its settings, each
        under its own name; one of Elsewhere's devices (`ownDevice`) keeps each control
        under the control's id. */
    std::optional<std::string> keptValueOf (const Node& owner, std::string_view controlId, bool ownDevice);

    /** (removeDevice, above, takes one out.) Turns a device on or off ("enabled"; set if it isn't that already, or isn't set). */
    void setDeviceEnabled (Writer&, const Node& device, bool on);

    /** Whether a device can be turned off (a level meter, a freeze point or a patch bay
        can't: setDeviceEnabled leaves one on). */
    bool canBeTurnedOff (const Node& device) noexcept;

    /** A control's value as a preset lists it: its id and its value as text. */
    struct PresetValue
    {
        std::string id, value;
    };

    /** A device's preset, as Elsewhere has always saved one: a copy of its node (its settings,
        as the song keeps them) with every control's value listed in an ELSEWHERE_PARAMS child
        (a PARAM with its "id" and "value" for each), so one at its default, which the song
        doesn't keep, is put back too. */
    std::unique_ptr<Node> presetOf (const Node& device, const std::vector<PresetValue>& controls);

    /** Puts a preset (presetOf's) on a device: each of its settings but the device's id, type
        and window position, then each control's value where the song keeps it (see
        keptValueOf; `ownDevice` for one of Elsewhere's). Returns the controls' values the song
        doesn't keep, for the device to be told of them some other way. */
    std::vector<PresetValue> putPreset (Writer&, const Node& device, const Node& preset, bool ownDevice);
    /** Moves a clip onto the end of another track (as the very one), as clips have always
        moved between tracks. Returns it. */
    const Node* moveClip (Writer&, const Node& clip, const Node& track);

    //==============================================================================
    /*
        Tempo and time signatures: TEMPO and TIMESIG children of the song's TEMPOSEQUENCE, each
        starting on a beat ("startBeat"). A tempo has its beats per minute ("bpm") and how it
        moves on to the next ("curve", -1 to 1); a time signature its "numerator" and
        "denominator".

        These write the song only. Clips and automation that keep their beats when the tempo
        changes are moved by whoever changes it (see docs/own-engine.md).
    */
    inline constexpr double minBpm = 20.0, maxBpm = 300.0;

    /** Sets a tempo's beats per minute and curve, kept within their limits (the curve is kept
        as a float, as it always has been). Nothing's written if neither changes. Returns
        whether anything did. */
    bool setTempo (Writer&, const Node& tempo, double bpm, double curve);

    /** Puts a new tempo in on a beat, just after the tempo that's in force there (on the end,
        if there are none). Its numbers are written as given. Returns it. */
    const Node* insertTempo (Writer&, const Node& sequence, double beat, double bpm, double curve);

    /** Puts a new time signature in on the nearest whole beat: a copy of the one in force
        there, just after it, or, if one already starts on that beat, nothing (that one's
        returned). With none yet, a 4/4 goes in on the end, starting at the beginning. */
    const Node* insertTimeSignature (Writer&, const Node& sequence, double beat);

    /** Sets a time signature's numerator and denominator, each if it isn't that already. */
    void setTimeSignature (Writer&, const Node& timeSignature, int numerator, int denominator);

    //==============================================================================
    /*
        Automation: an AUTOMATIONCURVE's POINTs, each at a time in seconds ("t") with a value
        ("v") and how it moves on to the next ("c"), kept in order of time. Values and curves
        are kept as floats, as they always have been.
    */

    /** Where a point at a time goes: just after the last that's at or before it. */
    size_t pointSlot (const Node& curve, double seconds) noexcept;

    /** Puts a point in where it goes (see pointSlot). Returns its index. */
    size_t addPoint (Writer&, const Node& curve, double seconds, float value, float curve_);

    /** Takes a point out. */
    void removePoint (Writer&, const Node& curve, size_t index);

    /** Moves a point to a time and value: kept between the points either side (and not
        before the start), and, if asked, the points it passes over taken out (not those at
        its old time on the side it's leaving). The value's written as given. Returns its
        index after. */
    int movePoint (Writer&, const Node& curve, int index, double seconds, float value, bool removeInterveningPoints);

    //==============================================================================
    /** Where a track's sound goes: its OUTPUTDEVICES' DEVICE "name" (a device's name or id,
        "track N" for the Nth track that plays clips, or nothing for the default), the two
        made if they're not there. */
    void setTrackOutput (Writer&, const Node& track, std::string_view destination);

    /** A track's sound to another track that plays clips ("track N"), or to the default if
        it's null or isn't one. */
    void setOutputToTrack (Writer&, const Node& edit, const Node& track, const Node* destination);

    //==============================================================================
    /** The tracks whose sound a track takes in directly: tracks playing into it, a submix
        folder's own tracks, the tracks keying its devices and those sending to a return it
        carries. */
    std::vector<const Node*> inputsOf (const Node& song, const Node& track);

    /** Whether any of b's sound reaches a, by any of those ways. */
    bool dependsOn (const Node& song, const Node& a, const Node& b);

    /** Whether a track that plays clips gathers others: made as a bus ("elsewhereBus"), or
        something plays into it. */
    bool isBus (const Node& song, const Node& track);

    /** Whether a track can play into another: not itself, not from inside a submix (it plays
        through the folder), and not one that already reaches it. */
    bool canOutputTo (const Node& song, const Node& track, const Node& destination);

    /** Whether a device can be keyed from a track: one other than its own that doesn't
        already hear the device's track. */
    bool canKeyFrom (const Node& song, const Node& device, const Node& source);

    /** The track a device is on (not the master's devices), or null. */
    const Node* trackOfDevice (const Node& device) noexcept;

    /** A track's fader (its last volume device), or the song's (in MASTERVOLUME) for the master. */
    const Node* faderOf (const Node& song, const Node& track);

    /** A track's level meter (its first "level" device), or the song's output's (on the
        master's list, MASTERPLUGINS) for the master; null if it has none. */
    const Node* levelMeterOf (const Node& song, const Node& track);

    /** The track a device's sidechain comes from: its id, or "0" for none. */
    void setSidechainSource (Writer&, const Node& device, std::string_view trackId);

    /** Wires a device's sidechain as it was always guessed from how many inputs the device
        has: the track's own channels to the first (one or two) inputs and the key's to the
        next. Wires already there aren't doubled; the SIDECHAINCONNECTIONS list goes in on the
        end of the device if it isn't there. */
    void addSidechainWires (Writer&, const Node& device, int numInputs);

    //==============================================================================
    /** Whether a node is a modulator (an LFO, breakpoint oscillator, step, envelope follower,
        random or MIDI tracker). */
    bool isModulator (const Node&) noexcept;

    /** Puts a modulator on a MODIFIERS list as its `index`th (just before the modulator
        that's there now; on the end past the last or below 0). `source` as for insertDevice.
        Returns it. */
    const Node* insertModulator (Writer&, const Node& list, std::shared_ptr<const Node> modulator, int index,
                                 std::shared_ptr<const void> source = {});

    /*
        What a modulator moves: an assignment each, kept by the thing whose control it moves (a
        device's or another modulator's MODIFIERASSIGNMENTS), a node of the modulator's own type
        with the modulator's id ("source"), the control's id ("paramID") and how far it moves
        it ("value", -1 to 1, negative the other way).
    */

    /** The assignments of a modulator (by its id) anywhere in the song, in the song's order. */
    std::vector<const Node*> assignmentsOf (const Node& song, std::string_view modulator);

    /** A modulator's assignment on a device (or modulator) for one of its controls, or null. */
    const Node* assignmentFor (const Node& device, std::string_view modulator, std::string_view control);

    /** Has a modulator move a control of a device (or another modulator) by `amount` (as text),
        as Tracktion makes one: on the end of the device's MODIFIERASSIGNMENTS (made if it has
        none). Nothing if it already does, or for a modulator and its own control. Returns the
        assignment. */
    const Node* modulate (Writer&, const Node& device, const Node& modulator, std::string_view control, std::string amount);

    /** Takes a modulator away: what it moves first, then the modulator. */
    void removeModulator (Writer&, const Node& modulator);

    //==============================================================================
    /*
        Inputs: each input's INPUTDEVICE (in the song's INPUTDEVICES) holds its targets, an
        INPUTDEVICEDESTINATION each, with the target's id ("targetID"), where it goes in a
        track's inputs ("targetIndex", if given) and whether it's armed to record ("armed").
    */

    /** Sends an input to a target: off every other target first if `only`, otherwise off any
        it already had for this one, then onto the end. */
    void setInputTarget (Writer&, const Node& input, std::string_view targetId, bool only, std::optional<int> index,
                         Writer::Undo = Writer::Undo::yes);

    /** Takes an input off a target (every destination it has for it). */
    void removeInputTarget (Writer&, const Node& input, std::string_view targetId, Writer::Undo = Writer::Undo::yes);

    /** Arms (or disarms) an input to record onto a target, for each destination it has for it. */
    void setInputArmed (Writer&, const Node& input, std::string_view targetId, bool armed);

    //==============================================================================
    /** The song's loop (TRANSPORT's "loopPoint1" and "loopPoint2", in seconds), each kept from
        0 to `latest`. Not undone, as the transport never has been. */
    void setLoopRange (Writer&, const Node& transport, double start, double end, double latest);

    /** Looping on or off; turning it on turns punching in and out off (they share the brace). */
    void setLooping (Writer&, const Node& transport, bool on);

    /** Punching in and out on or off; turning it on turns looping off. */
    void setPunching (Writer&, const Node& transport, bool on);

    /** The brace on the ruler as the song has it (its TRANSPORT): whether it loops or punches
        in and out, and where, in seconds, the earlier of its two points first. */
    struct LoopBrace
    {
        bool looping = false, punching = false;
        double start = 0.0, end = 0.0;

        bool operator== (const LoopBrace&) const = default;
    };

    LoopBrace loopBraceOf (const Node& song);

    /** Where the play head was put, in seconds, as the song keeps it (its TRANSPORT's
        "position", which is saved with it): where it stopped, was moved to, or was last seen
        playing. */
    double putPositionOf (const Node& song);

    /** Whether winding the play head snaps to the grid (its TRANSPORT's "snapToTimecode", on
        unless it says otherwise). */
    bool snapsOf (const Node& song);

    /** Puts the play head (its TRANSPORT's "position"), where it's asked to go: what plays the
        song decides where that lands. Not undone, as the transport never has been. */
    void setPutPosition (Writer&, const Node& transport, double seconds);
}

} // namespace elsewhere::engine
