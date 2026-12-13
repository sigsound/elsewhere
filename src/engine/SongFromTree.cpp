// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongFromTree.h"

#include <map>
#include <set>
#include <string>

#include "Values.h"

namespace elsewhere::engine
{
    std::vector<PlayedTrack> playedTracksOf (const Node& edit)
    {
        const song::Routing routing (edit);

        // Every track some device takes its sidechain from (wherever the device is: a track's,
        // a clip's, the song's output's)
        std::set<std::string, std::less<>> keying;

        edit.visit ([&] (const Node& n)
        {
            if (n.hasType ("PLUGIN"))
                if (const auto source = n.get ("sidechainSourceID"); ! source.empty() && source != "0")
                    keying.insert (std::string (source));
        });

        std::map<const Node*, int> ids;

        for (auto& t : routing.tracks())
            if (const auto kind = t.kind(); kind == song::Track::Kind::audio || kind == song::Track::Kind::folder)
                ids[&t.node] = (int) ids.size() + 1;

        auto idOf = [&] (const Node* n)
        {
            const auto i = n != nullptr ? ids.find (n) : ids.end();
            return i != ids.end() ? i->second : 0;
        };

        std::vector<PlayedTrack> played;

        for (auto& t : routing.tracks())
        {
            const auto id = idOf (&t.node);

            if (id == 0)
                continue;

            PlayedTrack p;
            p.node = &t.node;

            auto& track = p.track;
            track.id = id;
            track.folder = idOf (t.folder());
            track.heard = routing.isHeard (t.node);
            track.plays = routing.isProcessing (t.node);
            track.output = idOf (routing.destination (t.node));

            if (t.kind() == song::Track::Kind::audio)
            {
                track.kind = Song::Track::Kind::audio;
                track.keepsPlaying = keying.contains (t.node.get ("id"));

                p.frozenWithOthers = Values::getBool (t.node, "frozen", false);
                p.frozenAlone = Values::getBool (t.node, "frozenIndividually", false);
                p.comped = Values::getInt (t.node, "compGroup", -1) != -1;
            }
            else
            {
                track.kind = Song::Track::Kind::folder;
                track.submix = routing.isSubmix (t.node);
            }

            played.push_back (std::move (p));
        }

        return played;
    }
}
