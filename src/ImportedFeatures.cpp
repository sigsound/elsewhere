// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ImportedFeatures.h"
#include "engine/SongUpgrades.h"
#include "engine/Values.h"
#include "engine/adapters/EditHistory.h"
#include "engine/adapters/ValueTreeMirror.h"

namespace elsewhere::ImportedFeatures
{
void upgrade (juce::ValueTree edit, Report& report)
{
    if (! edit.isValid())
        return;

    auto node = engine::toNode (edit);
    const auto before = node->clone();
    std::vector<std::string> notes;
    engine::upgrades::upgradeImportedFeatures (*node, notes);

    for (auto& n : notes)
        report.notes.addIfNotAlreadyThere (juce::String::fromUTF8 (n.c_str()));

    if (! node->sameAs (*before))
        edit.copyPropertiesAndChildrenFrom (engine::toValueTree (*node), nullptr);
}

void fixKeyFollowingClips (juce::ValueTree edit)
{
    if (! edit.isValid())
        return;

    auto node = engine::toNode (edit);

    if (engine::upgrades::fixKeyFollowingClips (*node) > 0)
        edit.copyPropertiesAndChildrenFrom (engine::toValueTree (*node), nullptr);
}

juce::String describe (const Report& report)
{
    if (report.isEmpty())
        return {};

    juce::String list;

    for (auto& n : report.notes)
        list << "    " << n << "\n";

    return "This project was made with things Elsewhere doesn't have, so it plays a little differently:\n\n" + list;
}

} // namespace elsewhere::ImportedFeatures
