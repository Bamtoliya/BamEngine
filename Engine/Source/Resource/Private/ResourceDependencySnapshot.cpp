#include "ResourceDependencySnapshot.h"
#include <cstddef>
#include <unordered_map>

BEGIN(Engine)

bool ResourceDependencySnapshot::HasKnownCycle() const
{
    std::unordered_map<Handle, std::size_t> indices;
    indices.reserve(Nodes.size());

    for (std::size_t i = 0; i < Nodes.size(); ++i)
        indices.emplace(Nodes[i].Id, i);

    std::vector<std::size_t> incoming(Nodes.size(), 0);

    for (const auto& node : Nodes)
    {
        for (const Handle& dependency : node.Dependencies)
        {
            const auto it = indices.find(dependency);

            if (it != indices.end())
                ++incoming[it->second];
        }
    }

    std::vector<std::size_t> ready;
    ready.reserve(Nodes.size());

    for (std::size_t i = 0; i < incoming.size(); ++i)
    {
        if (incoming[i] == 0)
            ready.push_back(i);
    }

    std::size_t processed = 0;

    while (!ready.empty())
    {
        const std::size_t index = ready.back();
        ready.pop_back();

        ++processed;

        for (const Handle& dependency : Nodes[index].Dependencies)
        {
            const auto it = indices.find(dependency);

            if (it == indices.end())
                continue;

            if (--incoming[it->second] == 0)
                ready.push_back(it->second);
        }
    }

    return processed != Nodes.size();
}

END