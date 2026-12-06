// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "TransientsOf.h"
#include "FileReader.h"
#include "OwnEngine.h"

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

std::optional<juce::Array<te::TimePosition>> transientsOf (te::AudioClipBase& clip)
{
    if (! isOwn())
    {
        auto [ready, times] = clip.getWarpTimeManager().getTransientTimes();

        if (! ready)
            return {};

        return times;
    }

    auto times = transientsOf (clip.edit.engine, clip.getOriginalFile());

    if (! times)
        return {};

    juce::Array<te::TimePosition> result;

    for (auto t : *times)
        result.add (te::TimePosition::fromSeconds (t));

    return result;
}
}
