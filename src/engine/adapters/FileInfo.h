// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../../Common.h"
#include "../AudioFiles.h"
#include "../Tree.h"

namespace elsewhere::engine::FileInfo
{
    /** What the engine knows of an audio file (see AudioFiles.h): read once, with the formats'
        readers, and kept until the file changes. */
    std::shared_ptr<const AudioFileInfo> of (te::Engine&, const juce::File&);

    /** The engine's files, for listening for changes. */
    AudioFiles& files (te::Engine&);

    /** Says a file's been written or changed: the engine reads it afresh, and so does
        Tracktion while it's still about. */
    void changed (te::Engine&, const juce::File&);

    /** Lets go of a file that's about to be written over or moved, so nothing has it open. */
    void release (te::Engine&, const juce::File&);

    /** Deletes a file, letting go of it first. */
    bool deleteFile (te::Engine&, const juce::File&);

    /** A file's loop info as a clip keeps it (its LOOPINFO), its properties in the order
        they've always been saved in for that kind of file. */
    std::unique_ptr<Node> loopInfoNode (const AudioFileInfo&);
}
