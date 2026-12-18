// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "TransientsOf.h"
#include "FileReader.h"
#include "OwnEngine.h"
#include "OpenSong.h"

namespace elsewhere::engine
{
Transients::Finder& transientFinder()
{
    static Transients::Finder finder;
    return finder;
}

std::optional<std::vector<double>> transientsOf (te::Engine& engine, const juce::File& file)
{
    // The file as it is now: a change to it is a new file
    const auto key = file.getFullPathName() + "|" + juce::String (file.getLastModificationTime().toMilliseconds())
                       + "|" + juce::String (file.getSize());

    return transientFinder().get (key.toStdString(), [&engine, file]() -> std::shared_ptr<AudioReader>
    {
        return FileReader::open (engine, file);
    });
}

std::optional<std::vector<double>> transientsOf (te::AudioClipBase& clip)
{
    if (! isOwn())
    {
        auto [ready, times] = clip.getWarpTimeManager().getTransientTimes();

        if (! ready)
            return {};

        std::vector<double> seconds;

        for (auto t : times)
            seconds.push_back (t.inSeconds());

        return seconds;
    }

    return transientsOf (clip.edit.engine, clip.getOriginalFile());
}

std::optional<std::vector<double>> transientsOf (OpenSong& song, uint64_t clip)
{
    if (auto* c = dynamic_cast<te::AudioClipBase*> (song.tracktionClip (clip)))
        return transientsOf (*c);

    return {};
}
}
