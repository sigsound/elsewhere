// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "AudioFiles.h"
#include "Tree.h"

#include <cstdint>
#include <optional>
#include <string>

namespace elsewhere::engine
{
/**
    Which file an audio clip plays, worked out from its node in the song's tree.

    A clip plays its own file as it is, or a copy made from it, kept in the song's folder for
    such files:

    - its source: the file, or one made from it with what it plays first (reversed, warped,
      or through its clip effects), named for all of that (sourceKeyOf);
    - then, if it may play from a copy (it isn't played in beats, and the song makes copies):
      a copy of its source stretched as the clip plays it, named for the stretching; or, for
      a file that can't be read quickly where it is (any but WAV or AIFF), a plain copy.

    A copy's name says everything that goes into it, so a copy that's there is the one wanted
    and a changed clip plays a new one. Making them is another matter: this only names them.
*/
namespace ClipFiles
{
    /** What's needed of a clip's file and the song it's in. */
    struct Context
    {
        std::string folder;                 ///< where the song keeps its copies
        std::string file;                   ///< the clip's own file
        std::shared_ptr<const AudioFileInfo> fileInfo;    ///< what's known of it (null if nothing)
        int64_t fileModified = 0;           ///< its last change, in ms (it may be recorded over)
        int64_t fileSize = 0;
        bool songPlays = true;              ///< a song only for reading makes no copies at all
        bool songMakesCopies = true;        ///< false while copies aren't being made (a render, say)
        std::string clipId;                 ///< the clip's id, for a stretched copy's name
        std::optional<uint64_t> stretchedKey;   ///< what the stretched copy's made from, if it has one
    };

    /** Whether a clip plays a source made from its file (reversed, warped, through its
        effects) rather than the file as it is. */
    bool makesSource (const Node& clip, const Context&);

    /** The name of a clip's source, from its file (and its last change and size) and, for
        one made from it, how it's reversed, warped and its clip effects. */
    uint64_t sourceKeyOf (const Node& clip, const Context&);

    /** Its source: the file it's played from before any stretching, as playedFileOf names it. */
    std::string sourceOf (const Node& clip, const Context&);

    /** Whether it plays a stretched copy of its source. */
    bool playsStretched (const Node& clip, const Context&);

    /** The file a clip plays, and whether it's a copy (made, or still being made). Empty if
        it has no file. */
    struct Played
    {
        std::string path;
        bool copy = false;
    };

    Played playedFileOf (const Node& clip, const Context&);
}

} // namespace elsewhere::engine
