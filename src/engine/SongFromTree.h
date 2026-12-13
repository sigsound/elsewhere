// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Song.h"
#include "SongGraph.h"

namespace elsewhere::engine
{
    /**
        The tracks the engine plays, read from the song's own tree: each one that plays clips and
        each folder, in the song's order (each folder before what's in it), numbered from 1 in
        that order, with where it is and how it's heard:

        - its folder, and where its sound goes (song::Routing: another track, or the song's
          output), and for a folder whether it's a submix;
        - whether it's heard (muted, soloed) and whether it plays at all (switched off, or in
          a folder that is);
        - and whether it keeps playing while it isn't heard: a track a device anywhere in the
          song takes its sidechain from does, so the device still hears it.

        With what the engine doesn't play from it (yet): whether it's frozen on its own or
        with the tracks going into it, and whether it's comped.

        The tracks' clips, live inputs and devices are left for whoever builds the rest.
    */
    struct PlayedTrack
    {
        const Node* node = nullptr;
        Song::Track track;                  ///< id, kind, folder, output, submix, heard, plays, keepsPlaying

        bool frozenAlone = false;           ///< frozen on its own: it plays its frozen sound
        bool frozenWithOthers = false;      ///< frozen with the tracks going into it
        bool comped = false;                ///< in a comp group
    };

    std::vector<PlayedTrack> playedTracksOf (const Node& edit);
}
