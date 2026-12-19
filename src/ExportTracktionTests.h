// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Export.h"

namespace elsewhere
{
//==============================================================================
/**
    For the checks: what an export plans, the way it was found through Tracktion's edit (the
    stems, the tracks playing to nothing and the range), to set beside the song's, by id.
*/
namespace Export::tracktionWay
{
    /** The song a node is in (its root). */
    inline const engine::Node* rootOf (const engine::Node& n)
    {
        auto* r = &n;
        while (r->parent() != nullptr)
            r = r->parent();
        return r;
    }

    inline std::vector<uint64_t> getStemTracks (te::Edit& edit)
    {
        std::vector<uint64_t> tracks;
        const bool anySolo = engine::routingOf (edit)->anySoloed();

        for (auto t : te::getAudioTracks (edit))
        {
            if (engine::isMuted (*t, true) || (anySolo && ! engine::isSoloed (*t, true) && ! engine::isSoloIsolated (*t, true)))
                continue;

            if (t->getOutput().getDestinationTrack() != nullptr || t->getOutput().outputsToNone())
                continue;

            auto* node = engine::nodeOf (*t);
            bool hasClips = node != nullptr && ! engine::song::Track { *node }.clips().empty();

            if (! hasClips && ! (engine::returnBusOf (*t) >= 0) && (node == nullptr || ! Routing::isFed (*rootOf (*node), *node)))
                continue;

            tracks.push_back (t->itemID.getRawID());
        }

        return tracks;
    }

    inline std::vector<uint64_t> tracksPlayingToNothing (te::Edit& edit)
    {
        std::vector<uint64_t> tracks;

        for (auto t : te::getAudioTracks (edit))
            if (t->getOutput().outputsToNone())
                tracks.push_back (t->itemID.getRawID());

        return tracks;
    }

    inline std::pair<double, double> getRange (te::Edit& edit, Range r)
    {
        const auto loop = Playback (edit).getLoopRange();
        return r == Range::loop ? std::pair { loop.start, loop.end } : std::pair { 0.0, edit.getLength().inSeconds() };
    }

    /** Whether the song plans the same stems, silent tracks and range by id as Tracktion's
        edit did; if not, what differs, in `detail`. */
    inline bool sameAsTracktion (engine::OpenSong& song, Range range, juce::String& detail)
    {
        auto& edit = song.tracktionEdit();
        auto list = [] (const std::vector<uint64_t>& ids)
        {
            juce::StringArray s;
            for (auto id : ids)
                s.add (juce::String ((juce::int64) id));
            return s.joinIntoString (" ");
        };

        const auto stems = Export::getStemTracks (song), theirStems = getStemTracks (edit);
        const auto silent = Export::tracksPlayingToNothing (song), theirSilent = tracksPlayingToNothing (edit);
        const auto r = Export::getRange (song, range), theirs = getRange (edit, range);

        detail = juce::String ((int) stems.size()) + " stems, " + juce::String ((int) silent.size()) + " playing to nothing";

        if (stems != theirStems)
            detail << "; stems " << list (stems) << " by id, " << list (theirStems) << " Tracktion's way";

        if (silent != theirSilent)
            detail << "; playing to nothing " << list (silent) << " by id, " << list (theirSilent) << " Tracktion's way";

        if (std::abs (r.first - theirs.first) > 1.0e-9 || std::abs (r.second - theirs.second) > 1.0e-9)
            detail << "; range " << juce::String (r.first, 6) << "-" << juce::String (r.second, 6) << " by id, "
                   << juce::String (theirs.first, 6) << "-" << juce::String (theirs.second, 6) << " Tracktion's way";

        return stems == theirStems && silent == theirSilent && std::abs (r.first - theirs.first) <= 1.0e-9
                && std::abs (r.second - theirs.second) <= 1.0e-9;
    }
}
}
