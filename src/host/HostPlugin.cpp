// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HostPlugin.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <thread>

namespace elsewhere::host
{
namespace
{
    std::atomic<std::thread::id> mainThreadId {};
}

void markMainThread()       { mainThreadId = std::this_thread::get_id(); }
bool isMainThread()         { return std::this_thread::get_id() == mainThreadId.load(); }

HostDetails& hostDetails()
{
    static HostDetails d;
    return d;
}

//==============================================================================
double Param::toNormalised (double plain) const
{
    return max > min ? std::clamp ((plain - min) / (max - min), 0.0, 1.0) : 0.0;
}

double Param::fromNormalised (double normalised) const
{
    normalised = std::clamp (normalised, 0.0, 1.0);

    if (isStepped())
        normalised = std::round (normalised * (steps - 1)) / (steps - 1);

    return min + normalised * (max - min);
}

//==============================================================================
void Plugin::setParams (std::vector<Param> newParams)
{
    params = std::move (newParams);
    values = std::make_unique<std::atomic<double>[]> (params.size());

    for (size_t i = 0; i < params.size(); ++i)
        values[i] = params[i].defaultValue;
}

void Plugin::deliverParamEvents()
{
    ParamEvent e;

    while (fromPlugin.pop (e))
    {
        if (listener == nullptr || e.index >= params.size())
            continue;

        switch (e.type)
        {
            case ParamEvent::changed:   listener->paramChangedByPlugin (e.index, e.value); break;
            case ParamEvent::began:     listener->paramGestureBegan (e.index); break;
            case ParamEvent::ended:     listener->paramGestureEnded (e.index); break;
        }
    }
}

//==============================================================================
std::vector<size_t> groupedOrder (const std::vector<int64_t>& groupOf, int64_t rootGroup,
                                  const std::function<std::optional<int64_t> (int64_t)>& parentOf)
{
    // A tree of groups and parameters, built in the order the parameters come
    struct Node
    {
        std::vector<std::pair<bool, size_t>> children;   // (is a group, parameter index or node index)
    };

    std::vector<Node> nodes (1);                         // node 0: the root
    std::map<int64_t, size_t> nodeForGroup { { rootGroup, 0 } };

    std::function<size_t (int64_t, int)> findOrCreate = [&] (int64_t group, int depth) -> size_t
    {
        if (auto it = nodeForGroup.find (group); it != nodeForGroup.end())
            return it->second;

        auto parent = parentOf (group);

        if (! parent || depth > 64)
            return 0;

        auto index = nodes.size();
        nodes.emplace_back();
        nodeForGroup[group] = index;

        auto parentNode = findOrCreate (*parent, depth + 1);
        nodes[parentNode].children.push_back ({ true, index });
        return index;
    };

    for (size_t i = 0; i < groupOf.size(); ++i)
    {
        auto node = findOrCreate (groupOf[i], 0);
        nodes[node].children.push_back ({ false, i });
    }

    std::vector<size_t> order;
    order.reserve (groupOf.size());

    std::function<void (size_t)> flatten = [&] (size_t node)
    {
        for (auto [isGroup, index] : nodes[node].children)
        {
            if (isGroup)
                flatten (index);
            else
                order.push_back (index);
        }
    };

    flatten (0);
    return order;
}

} // namespace elsewhere::host
