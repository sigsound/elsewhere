// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongEdits.h"
#include "Song.h"

namespace elsewhere::engine::song
{
namespace
{
    // A switch is saved as "1" or "0"
    std::string switchText (bool on)    { return on ? "1" : "0"; }

    void setSwitch (Writer& w, const Node& track, const char* name, bool on)
    {
        if (! canMute (track))
            return;

        // Set even when it's missing and would read the same, as it always has been
        w.apply (Op::set (track.path(), name, switchText (on)), Writer::Undo::no);
    }

    // The node for a path in the writer's song as it is now
    const Node* now (Writer& w, const std::vector<size_t>& path)
    {
        return w.root().at (path);
    }
}

bool canMute (const Node& track) noexcept
{
    Track::Kind kind;
    return Track::kindOf (track, kind) && (kind == Track::Kind::audio || kind == Track::Kind::folder);
}

void setMuted (Writer& w, const Node& track, bool muted)            { setSwitch (w, track, "mute", muted); }
void setSoloed (Writer& w, const Node& track, bool soloed)          { setSwitch (w, track, "solo", soloed); }
void setSoloIsolated (Writer& w, const Node& track, bool isolated)  { setSwitch (w, track, "soloIsolate", isolated); }

void clickSolo (Writer& w, const Node& track, bool justThisOne)
{
    if (! justThisOne)
    {
        setSoloed (w, track, ! Track { track }.soloed());
        return;
    }

    // Paths, as each change made through the writer may change the nodes it hands back
    const auto self = track.path();
    bool onlyThisOne = Track { track }.soloed();
    std::vector<std::vector<size_t>> others;

    for (const auto& t : tracksOf (w.root()))
        if (&t.node != &track && canMute (t.node) && t.soloed())
            others.push_back (t.node.path());

    for (const auto& path : others)
    {
        onlyThisOne = false;

        if (auto* n = now (w, path))
            setSoloed (w, *n, false);
    }

    if (auto* n = now (w, self))
        setSoloed (w, *n, ! onlyThisOne);
}

} // namespace elsewhere::engine::song
