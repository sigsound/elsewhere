// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ClipFiles.h"
#include "Song.h"
#include "SongFromTree.h"
#include "Values.h"

#include <filesystem>

namespace elsewhere::engine
{
namespace
{
    constexpr int stretchedInPlugin = 5;

    struct Hash
    {
        uint64_t h = 14695981039346656037ull;

        void add (std::string_view s)
        {
            for (auto c : s)
                h = (h ^ (uint8_t) c) * 1099511628211ull;

            h = (h ^ 0xff) * 1099511628211ull;      // (so "ab" "c" isn't "a" "bc")
        }

        void add (uint64_t v)
        {
            for (int i = 0; i < 8; ++i)
                h = (h ^ ((v >> (i * 8)) & 0xff)) * 1099511628211ull;
        }

        /** A node: its type, its properties in order and its children, all the way down. */
        void add (const Node& n)
        {
            add (n.type());

            for (auto& p : n.properties())
            {
                add (p.name);
                add (p.value);
            }

            add ((uint64_t) n.numChildren());

            for (size_t i = 0; i < n.numChildren(); ++i)
                add (n.child (i));
        }
    };

    bool warped (const Node& clip)      { return Values::getBool (clip, "warpTime", false); }
    bool reversed (const Node& clip)    { return Values::getBool (clip, "isReversed", false); }

    /** Its clip effects play only if it's neither warped nor reversed. */
    const Node* effectsOf (const Node& clip)
    {
        return warped (clip) || reversed (clip) ? nullptr : clip.firstChild ("EFFECTS");
    }

    bool mayPlayCopy (const Node& clip, const ClipFiles::Context& c)
    {
        return song::AudioClip { { clip } }.proxyAllowed() && c.songMakesCopies;
    }

    std::string inFolder (const ClipFiles::Context& c, const std::string& name)
    {
        return (std::filesystem::path (c.folder) / name).string();
    }

    std::string hex (uint64_t v)
    {
        static constexpr char digits[] = "0123456789abcdef";
        std::string s;

        do
        {
            s.insert (s.begin(), digits[v & 15]);
            v >>= 4;
        } while (v != 0);

        return s;
    }
}

bool ClipFiles::makesSource (const Node& clip, const Context& c)
{
    if (! c.songPlays || Values::getInt (clip, "elastiqueMode", 0) == stretchedInPlugin)
        return false;

    return (reversed (clip) || (warped (clip) && mayPlayCopy (clip, c)) || effectsOf (clip) != nullptr)
            && c.fileInfo != nullptr && c.fileInfo->valid;
}

uint64_t ClipFiles::sourceKeyOf (const Node& clip, const Context& c)
{
    Hash h;
    h.add (c.file);
    h.add ((uint64_t) c.fileModified);
    h.add ((uint64_t) c.fileSize);

    if (reversed (clip))
        h.add ("reversed");

    if (warped (clip))
    {
        h.add ("warped");

        if (auto* warp = clip.firstChild ("WARPTIME"))
            h.add (*warp);
    }

    if (auto* effects = effectsOf (clip))
        h.add (*effects);

    return h.h;
}

bool ClipFiles::playsStretched (const Node& clip, const Context&)
{
    return audioClipPlayingOf (clip, 0, {}).stretched;
}

std::string ClipFiles::sourceOf (const Node& clip, const Context& c)
{
    if (makesSource (clip, c))
        return inFolder (c, "render_" + std::to_string ((int64_t) sourceKeyOf (clip, c)) + ".wav");

    return c.file;
}

ClipFiles::Played ClipFiles::playedFileOf (const Node& clip, const Context& c)
{
    if (c.file.empty())
        return {};

    const Played source { sourceOf (clip, c), makesSource (clip, c) };

    if (! mayPlayCopy (clip, c))
        return source;

    if (playsStretched (clip, c))
    {
        const auto key = c.stretchedKey.value_or (0);
        return { inFolder (c, "clip_0_" + c.clipId + "_" + hex (key) + ".wav"), true };
    }

    // A source made from the file is a WAV; the file itself may need a copy
    if (! source.copy && c.fileInfo != nullptr && c.fileInfo->valid
         && c.fileInfo->kind != FileKind::wav && c.fileInfo->kind != FileKind::aiff)
        return { inFolder (c, "proxy_" + hex (sourceKeyOf (clip, c)) + ".wav"), true };

    return source;
}

} // namespace elsewhere::engine
