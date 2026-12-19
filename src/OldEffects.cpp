// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "OldEffects.h"
#include "engine/SongUpgrades.h"
#include "engine/adapters/EditHistory.h"
#include "engine/adapters/ValueTreeMirror.h"

namespace elsewhere::OldEffects
{
Report upgrade (juce::ValueTree v)
{
    Report report;

    if (! v.isValid())
        return report;

    auto node = engine::toNode (v);
    const auto done = engine::upgrades::upgradeOldEffects (*node);
    report.translated = done.translated;

    for (auto& t : done.quietTracks)
        report.quietTracks.add (juce::String::fromUTF8 (t.c_str()));

    if (done.changedAnything())
        v.copyPropertiesAndChildrenFrom (engine::toValueTree (*node), nullptr);

    return report;
}

juce::String deviceTypeFor (const juce::String& oldType)
{
    return juce::String::fromUTF8 (engine::upgrades::deviceTypeForOldEffect (oldType.toStdString()).c_str());
}

juce::String describeQuietTracks (const juce::StringArray& tracks)
{
    if (tracks.isEmpty())
        return {};

    juce::String list;

    for (auto& t : tracks)
        list << "    " << t << "\n";

    return juce::String (tracks.size() == 1 ? "This track played" : "These tracks played")
             + " through the Sampler, which Elsewhere no longer has, so "
             + (tracks.size() == 1 ? "it keeps its notes but is" : "they keep their notes but are") + " quiet now:\n\n"
             + list + "\nGive " + (tracks.size() == 1 ? "it" : "them") + " an instrument, or play the sounds from Somewhere.";
}

} // namespace elsewhere::OldEffects
