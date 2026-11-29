// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MidiLanesTests.h"
#include "MidiLanes.h"
#include "DetailView.h"
#include "PianoRollLayers.h"
#include "Project.h"

namespace elsewhere::MidiLanesTests
{
namespace
{
    struct Log
    {
        int failures = 0;
        juce::String text;
        void check (bool ok, const juce::String& what)  { text << (ok ? "  PASS  " : "  FAIL  ") << what << "\n"; if (! ok) ++failures; }
    };

    juce::String velocities (te::MidiList& seq)
    {
        juce::StringArray v;
        for (auto n : seq.getNotes())
            v.add (juce::String (n->getVelocity()));
        return v.joinIntoString (" ");
    }

    /** "beat:value" for each event of a type, values as the lane shows them. */
    juce::String events (te::MidiList& seq, int type)
    {
        juce::StringArray v;
        for (auto e : MidiLanes::getEvents (seq, type))
            v.add (juce::String (e->getBeatPosition().inBeats(), 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + ":"
                   + MidiLanes::valueText (type, e->getControllerValue()));
        return v.joinIntoString (" ");
    }

    /** Sends a press, drags and a release to a component, as the mouse would. */
    void gesture (juce::Component& c, std::initializer_list<juce::Point<float>> points, bool rightButton = false, juce::ModifierKeys extra = {})
    {
        auto source = juce::Desktop::getInstance().getMainMouseSource();
        auto mods = juce::ModifierKeys (rightButton ? juce::ModifierKeys::rightButtonModifier : juce::ModifierKeys::leftButtonModifier).withFlags (extra.getRawFlags());
        auto first = *points.begin();
        auto now = juce::Time::getCurrentTime();
        auto event = [&] (juce::Point<float> p, juce::ModifierKeys m)
        {
            return juce::MouseEvent (source, p, m, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, now, first, now, 1, false);
        };

        c.mouseDown (event (first, mods));
        for (auto p : points)
            c.mouseDrag (event (p, mods));
        c.mouseUp (event (*std::prev (points.end()), {}));
    }

    /** "start:pitch" for each ghost, beats in the target's sequence. */
    juce::String ghostText (const std::vector<PianoRollLayers::Ghost>& ghosts)
    {
        juce::StringArray v;
        for (auto& g : ghosts)
            v.add (juce::String (g.start, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + ":" + juce::String (g.pitch));
        return v.joinIntoString (" ");
    }

    /** Several tracks' notes in one piano roll: lining clips up, the faint notes of other tracks,
        and editing clips opened together. 120 bpm, so a beat is half a second. */
    void pianoRollLayers (te::Engine& engine, const juce::File& outDir, Log& log)
    {
        auto edit = te::Edit::createSingleTrackEdit (engine);
        edit->ensureNumberOfAudioTracks (3);
        auto tracks = te::getAudioTracks (*edit);
        auto beats = [] (double b) { return te::TimePosition::fromSeconds (b * 0.5); };
        auto midiClip = [&] (te::AudioTrack& t, double from, double to)
        {
            return dynamic_cast<te::MidiClip*> (t.insertNewClip (te::TrackItem::Type::midi, "Notes", { beats (from), beats (to) }, nullptr));
        };

        auto a = midiClip (*tracks[0], 0.0, 16.0);   // the target, bars 1-4
        auto b = midiClip (*tracks[1], 4.0, 8.0);    // bar 2 of another track
        auto c = midiClip (*tracks[2], 8.0, 14.0);   // a two-beat loop, three times
        log.check (a != nullptr && b != nullptr && c != nullptr, "three MIDI clips on three tracks");

        if (a == nullptr || b == nullptr || c == nullptr)
            return;

        a->getSequence().addNote (60, te::BeatPosition::fromBeats (0.0), te::BeatDuration::fromBeats (1.0), 100, 0, nullptr);
        b->getSequence().addNote (64, te::BeatPosition::fromBeats (1.0), te::BeatDuration::fromBeats (1.0), 100, 0, nullptr);
        b->getSequence().addNote (65, te::BeatPosition::fromBeats (3.5), te::BeatDuration::fromBeats (2.0), 100, 0, nullptr);  // runs past the clip's end
        b->getSequence().addNote (66, te::BeatPosition::fromBeats (6.0), te::BeatDuration::fromBeats (1.0), 100, 0, nullptr);  // after it: never plays
        c->setLoopRangeBeats ({ te::BeatPosition(), te::BeatPosition::fromBeats (2.0) });
        c->getSequence().addNote (67, te::BeatPosition::fromBeats (0.5), te::BeatDuration::fromBeats (1.0), 100, 0, nullptr);

        using namespace PianoRollLayers;
        log.check (std::abs (beatShift (*b, *a) - 4.0) < 1e-6 && std::abs (beatShift (*a, *b) + 4.0) < 1e-6,
                   "a clip starting on beat 4 is 4 beats on from the target (" + juce::String (beatShift (*b, *a)) + ")");

        auto all = getGhosts (*a, { a }, {}, 0.0, 16.0);
        log.check (ghostText (all) == "5:64 7.5:65 8.5:67 10.5:67 12.5:67",
                   "other tracks' notes land where they play: cut at the clip's end, a loop repeated each pass (" + ghostText (all) + ")");

        if (all.size() > 1)
            log.check (std::abs (all[1].length - 0.5) < 1e-6, "a note running past its clip's end is cut there");

        log.check (ghostText (getGhosts (*a, { a }, {}, 9.0, 11.0)) == "8.5:67 10.5:67", "only the notes in view are found");
        log.check (ghostText (getGhosts (*a, { a }, { tracks[2]->itemID }, 0.0, 16.0)) == "5:64 7.5:65", "a track turned off doesn't show");
        log.check (ghostText (getGhosts (*a, { a, b }, {}, 0.0, 16.0)) == "8.5:67 10.5:67 12.5:67", "a clip open for editing isn't also a ghost");

        auto withMidi = getTracksWithMidi (*edit);
        log.check (withMidi.size() == 3, "the tracks to choose from are the ones with MIDI clips");

        // The piano roll: 100 px a beat from beat 0, and note 60 at y = 60 (12 px a row, so 64 is at y = 12)
        te::SelectionManager sm (engine);
        EditViewState evs (*edit, sm);
        PianoRoll roll (evs, *a);
        roll.setSize (1000, 500);
        roll.setView ({ 100.0, 0.0, 744.0f });
        auto x = [] (double beat) { return 56.0f + (float) beat * 100.0f; };
        auto y = [] (int pitch) { return 60.0f + (float) (60 - pitch) * 12.0f + 6.0f; };

        log.check (roll.getVisibleGhosts().empty(), "other tracks are hidden until turned on");
        evs.showOtherTrackNotes = true;
        log.check (ghostText (roll.getVisibleGhosts()) == "5:64 7.5:65 8.5:67", "turned on, the ones in view show (" + ghostText (roll.getVisibleGhosts()) + ")");

        te::MidiClip* opened = nullptr;
        bool openedAlongside = false;
        roll.onOpenClip = [&] (te::MidiClip& clicked, bool add) { opened = &clicked; openedAlongside = add; };
        auto notesInA = a->getSequence().getNumNotes();
        gesture (roll, { { x (5.5), y (64) } });
        log.check (opened == b && ! openedAlongside && a->getSequence().getNumNotes() == notesInA,
                   "clicking another track's note asks to edit its clip, and draws nothing");
        gesture (roll, { { x (5.5), y (64) } }, false, juce::ModifierKeys::shiftModifier);
        log.check (opened == b && openedAlongside, "Shift-clicking it asks to open its clip alongside");

        // Open b with a: its notes are edited in place, in song time
        roll.setOtherEditedClips ({ b });
        log.check (ghostText (roll.getVisibleGhosts()) == "8.5:67", "once open with the target, its notes aren't ghosts");

        auto* b64 = b->getSequence().getNotes()[0];
        log.check (std::abs (roll.getNoteBounds (*b64).getX() - x (5.0)) < 0.01f, "an opened clip's note is drawn in song time");

        gesture (roll, { { x (5.5), y (64) }, { x (6.0), y (64) }, { x (6.5), y (62) } });
        log.check (std::abs (b64->getStartBeat().inBeats() - 2.0) < 1e-6 && b64->getNoteNumber() == 62,
                   "dragging it moves the note in its own clip (beat " + juce::String (b64->getStartBeat().inBeats()) + ", note " + juce::String (b64->getNoteNumber()) + ")");

        gesture (roll, { { x (2.1), y (72) } });
        log.check (a->getSequence().getNumNotes() == notesInA + 1 && b->getSequence().getNumNotes() == 3, "new notes go into the target");

        roll.setSelectedNotes ({ a->getSequence().getNotes()[0], b64 });
        juce::KeyPress up (juce::KeyPress::upKey);
        roll.keyPressed (up);
        log.check (a->getSequence().getNotes()[0]->getNoteNumber() == 61 && b64->getNoteNumber() == 63, "notes selected in both clips transpose together");

        roll.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        log.check (a->getSequence().getNumNotes() == notesInA && b->getSequence().getNumNotes() == 2, "and delete together, each from its own clip");

        // Quantising lines up on the target's grid, even when the other clip starts off it
        b->setStart (beats (4.1), false, true);
        auto* b65 = b->getSequence().getNotes()[0];
        roll.setSelectedNotes ({ b65 });
        roll.gridOverride = 1.0;
        roll.quantise();
        auto songBeat = b65->getStartBeat().inBeats() + beatShift (*b, *a);
        log.check (std::abs (songBeat - 8.0) < 1e-6, "quantising snaps to the target's beats (song beat " + juce::String (songBeat, 3) + ")");

        // A picture of the target, the clip opened with it and a ghost loop, to look at
        roll.setView ({ 60.0, 0.0, 700.0f });
        if (auto png = juce::PNGImageFormat(); true)
            if (auto out = outDir.getChildFile ("piano-roll-layers.png").createOutputStream())
                png.writeImageToStream (roll.createComponentSnapshot (roll.getLocalBounds()), *out);

        roll.setView ({ 100.0, 6.0, 744.0f });
        auto view = roll.getView();
        PianoRoll other (evs, *b);
        other.setSize (1000, 500);
        other.setView (view);
        log.check (std::abs (other.getView().songBeat - view.songBeat) < 1e-6, "switching clips keeps the view where it was in the song");
    }
}

int run (te::Engine& engine, const juce::File& outDir)
{
    Log log;
    outDir.deleteRecursively();
    outDir.createDirectory();

    Project p (engine, Project::createProjectFolder (outDir, "Lanes"));
    auto& edit = p.getEdit();
    auto& um = edit.getUndoManager();
    auto& track = *te::getAudioTracks (edit).getFirst();
    auto clip = dynamic_cast<te::MidiClip*> (track.insertNewClip (te::TrackItem::Type::midi, "Lanes",
                                                                  { 0_tp, te::TimePosition::fromSeconds (8.0) }, nullptr));
    log.check (clip != nullptr, "a MIDI clip to edit");

    if (clip == nullptr)
        return 1;

    auto& seq = clip->getSequence();

    for (int i = 0; i < 8; ++i)
        seq.addNote (60 + i, te::BeatPosition::fromBeats (i * 0.5), te::BeatDuration::fromBeats (0.5), 100, 0, nullptr);

    // Velocity
    um.beginNewTransaction();
    MidiLanes::paintVelocities (seq, {}, 0.0, 20, 3.5, 90, &um);
    log.check (velocities (seq) == "20 30 40 50 60 70 80 90", "painting a line sets each note it passes (" + velocities (seq) + ")");

    um.beginNewTransaction();
    MidiLanes::paintVelocities (seq, { seq.getNotes()[1], seq.getNotes()[2] }, 0.0, 127, 3.5, 127, &um);
    log.check (velocities (seq) == "20 127 127 50 60 70 80 90", "with notes selected, only they change (" + velocities (seq) + ")");

    um.undo();
    log.check (velocities (seq) == "20 30 40 50 60 70 80 90", "and that undoes in one step");

    MidiLanes::setVelocity (*seq.getNotes()[0], 0, nullptr);
    MidiLanes::setVelocity (*seq.getNotes()[1], 300, nullptr);
    log.check (seq.getNotes()[0]->getVelocity() == 1 && seq.getNotes()[1]->getVelocity() == 127, "velocity stays within 1-127");

    // Controllers
    um.beginNewTransaction();
    MidiLanes::drawControllers (seq, 1, 0.0, 0, 1.0, 127 << 7, 0.25, &um);
    log.check (events (seq, 1) == "0:0 0.25:31 0.5:63 0.75:95 1:127", "a drawn mod wheel ramp, a point a step (" + events (seq, 1) + ")");

    um.beginNewTransaction();
    MidiLanes::drawControllers (seq, 1, 0.5, 64 << 7, 2.0, 64 << 7, 0.25, &um);
    log.check (events (seq, 1) == "0:0 0.25:31 0.5:64", "drawing over it replaces what was there, and a held value is one point (" + events (seq, 1) + ")");

    um.undo();
    log.check (events (seq, 1) == "0:0 0.25:31 0.5:63 0.75:95 1:127", "undo brings the ramp back");

    MidiLanes::drawControllers (seq, MidiLanes::pitchType, 0.0, 8192, 0.0, 8192, 0.25, nullptr);
    MidiLanes::drawControllers (seq, MidiLanes::pitchType, 1.0, 16383, 1.0, 16383, 0.25, nullptr);
    log.check (events (seq, MidiLanes::pitchType) == "0:+0 1:+8191", "pitch bend keeps its 14 bits, centred on 0 (" + events (seq, MidiLanes::pitchType) + ")");
    log.check (events (seq, 1).startsWith ("0:0 0.25:31"), "and leaves the mod wheel alone");

    log.check (MidiLanes::quantiseValue (11, (100 << 7) + 90) == (100 << 7), "a CC is stored on its 7-bit steps");
    log.check (MidiLanes::valueText (64, 64 << 7) == "On" && MidiLanes::valueText (64, 10 << 7) == "Off", "sustain reads on or off");
    log.check (MidiLanes::hasData (seq, 1) && ! MidiLanes::hasData (seq, 11), "the lanes with something in them are known");
    log.check (MidiLanes::laneName (74).startsWith ("CC 74"), "other controllers are named by number (" + MidiLanes::laneName (74) + ")");

    // The lane itself, 100 px a beat with the values from y = 10 (top) to 80 (bottom)
    juce::Array<te::MidiNote*> selection;
    MidiLanes::Host host;
    host.keyboardW = 56;
    host.beatToX = [] (double b) { return 56.0f + (float) b * 100.0f; };
    host.xToBeat = [] (float x) { return (x - 56.0) / 100.0; };
    host.snap = [] (double b) { return std::round (b * 4.0) / 4.0; };
    host.getGrid = [] { return 0.25; };
    host.getSelection = [&selection] { return selection; };

    MidiLanes::Lane lane (*clip, host);
    lane.setSize (900, MidiLanes::Lane::openHeight);
    lane.setType (MidiLanes::velocityType);
    log.check (lane.isOpen(), "the lane starts open");

    // Note 3 (beat 1.5) is at x = 206: drag its stem to the top
    gesture (lane, { { 206.0f, 60.0f }, { 206.0f, 30.0f }, { 206.0f, 0.0f } });
    log.check (seq.getNotes()[3]->getVelocity() == 127 && seq.getNotes()[2]->getVelocity() == 40, "dragging a stem sets that note");

    // With two selected, dragging one moves both by the same amount
    selection = { seq.getNotes()[4], seq.getNotes()[5] };
    auto before4 = seq.getNotes()[4]->getVelocity(), before5 = seq.getNotes()[5]->getVelocity();
    gesture (lane, { { 256.0f, 50.0f }, { 256.0f, 40.0f } });
    auto d4 = seq.getNotes()[4]->getVelocity() - before4, d5 = seq.getNotes()[5]->getVelocity() - before5;
    log.check (d4 > 0 && d4 == d5, "selected stems move together, keeping their shape (+" + juce::String (d4) + ", +" + juce::String (d5) + ")");
    um.undo();
    log.check (seq.getNotes()[4]->getVelocity() == before4, "one drag is one undo");
    selection.clear();

    // Sweep the bottom from between two stems across the first half: those notes go quiet
    gesture (lane, { { 80.0f, 80.0f }, { 50.0f, 80.0f }, { 240.0f, 80.0f } });
    log.check (velocities (seq).startsWith ("1 1 1 1"), "sweeping paints the notes passed (" + velocities (seq) + ")");

    // Expression: click to place a point, drag it, double-click it away
    lane.setType (11);
    gesture (lane, { { 156.0f, 45.0f } });
    auto exp = MidiLanes::getEvents (seq, 11);
    log.check (exp.size() == 1 && exp[0]->getBeatPosition().inBeats() == 1.0, "a click adds a point on the grid (" + events (seq, 11) + ")");

    if (exp.size() == 1)
    {
        auto y = 80.0f - 70.0f * (float) exp[0]->getControllerValue() / 16383.0f;
        gesture (lane, { { 156.0f, y }, { 182.0f, 10.0f } });
        log.check (events (seq, 11) == "1.25:127", "dragging a point moves it, snapped (" + events (seq, 11) + ")");
    }

    gesture (lane, { { 256.0f, 80.0f }, { 356.0f, 10.0f } });
    log.check (MidiLanes::getEvents (seq, 11).size() > 3, "dragging across empty space draws (" + juce::String (MidiLanes::getEvents (seq, 11).size()) + " points)");

    pianoRollLayers (engine, outDir, log);

    std::cout << "MIDI lanes tests\n" << log.text << (log.failures == 0 ? "All passed\n" : juce::String (log.failures) + " failed\n");
    return log.failures;
}
}
