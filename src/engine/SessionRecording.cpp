// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SessionRecording.h"

#include <utility>

namespace elsewhere::engine
{
void SessionRecording::start (double recordStartBeat)
{
    recording = true;
    recordStart = recordStartBeat;
    finished.clear();
}

void SessionRecording::stop()
{
    if (! recording)
        return;

    for (auto& [id, clip] : clips)
        if (clip.playing)
            keep (id, clip.playing->played);

    recording = false;
}

void SessionRecording::keep (uint64_t clip, Beats played)
{
    // Only what played after recording started
    if (recording && played.end > recordStart)
        finished.push_back ({ clip, played });
}

void SessionRecording::look (uint64_t id, const Runs& runs)
{
    auto [it, isNew] = clips.try_emplace (id);
    auto& clip = it->second;
    clip.looked = true;

    // First seen: what it finished before is old news
    if (isNew)
        clip.seen = runs.numFinished > 0 ? runs.finished[(size_t) runs.numFinished - 1].number : 0;

    for (int i = 0; i < runs.numFinished; ++i)
    {
        const auto& run = runs.finished[(size_t) i];

        if (run.number > clip.seen)
        {
            keep (id, run.played);
            clip.seen = run.number;
        }
    }

    clip.playing = runs.playing;
}

void SessionRecording::doneLooking()
{
    for (auto it = clips.begin(); it != clips.end();)
    {
        if (! std::exchange (it->second.looked, false))
        {
            if (it->second.playing)
                keep (it->first, it->second.playing->played);

            it = clips.erase (it);
        }
        else
        {
            ++it;
        }
    }
}

std::vector<SessionRecording::Take> SessionRecording::takeFinished()
{
    return std::exchange (finished, {});
}

} // namespace elsewhere::engine
