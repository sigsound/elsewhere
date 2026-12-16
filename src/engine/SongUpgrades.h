// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <memory>
#include <string>
#include <vector>

namespace elsewhere::engine::upgrades
{
/**
    What's done to a song (or a preset, or part of a song) as it's read, so one saved by an
    older Elsewhere opens as today's would have saved it. Plain C++, on the engine's tree.
*/

/** The new spelling of a name from before Elsewhere was renamed (it was Tandem until 0.17),
    or an empty string if it isn't one: "tandem…" becomes "elsewhere…", "TANDEM_…"
    becomes "ELSEWHERE_…". */
std::string renamedFromTandem (std::string_view name);

/** Renames every Tandem-era name in a tree: node types ("TANDEM_COMMENTS"), properties'
    names ("tandemSavedBy") and devices' types ("tandemDrums"), keeping each property's
    place and value. Returns the tree, a new node in place of its root if the root's own type
    changed. Returns how many names changed in `renamed`, if given. */
std::unique_ptr<Node> renameTandemNames (std::unique_ptr<Node>, int* renamed = nullptr);

/** What the old effects' upgrade did. */
struct OldEffectsReport
{
    int translated = 0;                         ///< effects that became devices
    std::vector<std::string> quietTracks;       ///< tracks whose Sampler went, by name, once each

    bool changedAnything() const                { return translated > 0 || ! quietTracks.empty(); }
};

/** Projects made before Elsewhere had its own effects used Tracktion's built-in ones: each
    becomes the device that does the same job, in place, keeping its place, id, on/off
    state, window and anything else on it, its settings, automation, modulation and MIDI
    mappings carried across as closely as the device's controls allow (EQ, compressor,
    reverb, delay, 4OSC, chorus, phaser, low/high pass and pitch shift; see OldEffects.h for
    the table). The Sampler goes (sampling is Somewhere's job): its track keeps its notes
    and goes quiet, and is named in the report. For a song, a rack, a preset or a device. */
OldEffectsReport upgradeOldEffects (Node&);

/** The device type an old effect's type becomes, or empty if it isn't one. */
std::string deviceTypeForOldEffect (std::string_view oldType);

/** A song saved by another app built on Tracktion can use things Elsewhere has no controls
    for: each becomes the nearest thing Elsewhere has, in place (see ImportedFeatures.h for
    the table): a rack that's a plain chain becomes its devices, other racks, inserts, clips'
    effects, clips of clips, fades on the output and resampling go, stretching becomes
    Elsewhere's, and frozen or comped tracks each play live. Each kind of change that sounds
    different is noted once, in the order found, as a sentence for the musician. */
void upgradeImportedFeatures (Node& song, std::vector<std::string>& notes);

/** An audio clip on a track that follows the song's key only ever followed the key where
    it starts, so it becomes that transpose, fixed (within two octaves either way), and stops
    following: it sounds just the same. Returns how many clips it fixed. */
int fixKeyFollowingClips (Node& song);

/** Whether a song has anything only Tracktion's oldest formats had (no project id, its view
    or tempo kept the old ways, "CLIP", "FILTER" or "MIDISEQUENCE" nodes, LFOs of the old
    kind, items named by "mediaId", folders by "parentId" and the like), which Tracktion's
    own conversion still brings up to date, for now. */
bool isInTracktionsOldFormats (const Node& song);

/** What Tracktion's conversion of songs as they open does to one in today's format, done
    on the engine's tree, just as it did: every device given its (empty) list of what
    modulates it, tracks' tags tidied, marker tracks made one, the timecode named as today
    and inputs' targets named as today. For a song that isn't in an old format. */
void upgradeTracktionFormat (Node& song);

} // namespace elsewhere::engine::upgrades
