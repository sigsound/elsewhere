// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SongUpgrades.h"

namespace elsewhere::engine::upgrades
{
std::string renamedFromTandem (std::string_view name)
{
    if (name.starts_with ("tandem"))     return "elsewhere" + std::string (name.substr (6));
    if (name.starts_with ("TANDEM_"))    return "ELSEWHERE_" + std::string (name.substr (7));
    return {};
}

namespace
{
    int renameIn (Node& n)
    {
        int count = 0;

        // Properties renamed where they are, so their order's kept
        for (size_t i = 0; i < n.properties().size(); ++i)
        {
            const auto p = n.properties()[i];

            if (auto newName = renamedFromTandem (p.name); ! newName.empty())
            {
                n.remove (p.name);
                n.set (newName, p.value, i);
                ++count;
            }
        }

        if (auto newType = renamedFromTandem (n.get ("type")); ! newType.empty())
        {
            n.set ("type", newType);
            ++count;
        }

        for (size_t i = 0; i < n.numChildren(); ++i)
        {
            auto child = n.take (i);
            int inChild = 0;
            n.insert (renameTandemNames (std::move (child), &inChild), i);
            count += inChild;
        }

        return count;
    }
}

std::unique_ptr<Node> renameTandemNames (std::unique_ptr<Node> node, int* renamed)
{
    if (node == nullptr)
        return node;

    int count = 0;

    if (auto newType = renamedFromTandem (node->type()); ! newType.empty())
    {
        auto replaced = std::make_unique<Node> (newType);

        for (auto& p : node->properties())
            replaced->set (p.name, p.value);

        while (node->numChildren() > 0)
            replaced->insert (node->take (0));

        node = std::move (replaced);
        ++count;
    }

    count += renameIn (*node);

    if (renamed != nullptr)
        *renamed = count;

    return node;
}

} // namespace elsewhere::engine::upgrades
