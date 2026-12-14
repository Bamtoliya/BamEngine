#include "RenderGraph.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <queue>
#include <type_traits>
#include <unordered_set>

namespace Engine
{
    namespace
    {
        bool IsResourceValid(std::uint16_t index, std::size_t size) noexcept
        {
            return index != RGTextureHandle::InvalidIndex && static_cast<std::size_t>(index) < size;
        }
    }

    template<typename THandle>
    THandle RenderGraph::RegisterAccess(std::uint32_t passIndex, THandle handle, AccessMode mode, ERGResourceState state)
    {
        constexpr bool isTexture = std::is_same_v<THandle, RGTextureHandle>;
        static_assert(isTexture || std::is_same_v<THandle, RGBufferHandle>);
        constexpr auto kind = isTexture ? "texture" : "buffer";
        auto& resources = isTexture ? m_Textures : m_Buffers;
        auto& pass = m_Passes[passIndex];

        if (!IsResourceValid(handle.Index, resources.size()))
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + pass.Name + "' referenced an invalid " + kind + " handle.";
            return handle;
        }

        auto& res = resources[handle.Index];
        if (handle.Version != res.CurrentVersion)
        {
            const auto reason = handle.Version > res.CurrentVersion ? "future" : "overwritten";
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + pass.Name + "' referenced " + reason +
                    " version of " + kind + " '" + res.Name + "'.";
            return handle;
        }
        if (mode != AccessMode::Write && !res.Imported && handle.Version == 0)
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + pass.Name + "' reads transient " + kind + " '" + res.Name + "' before any write.";
            return handle;
        }

        ResourceAccess access;
        access.IsTexture = isTexture;
        access.ResourceIndex = handle.Index;
        access.ReadVersion = handle.Version;
        access.IsRead = mode != AccessMode::Write;
        access.IsWrite = mode != AccessMode::Read;
        access.RequiredState = state;

        if (access.IsWrite)
        {
            if (res.CurrentVersion == (std::numeric_limits<std::uint16_t>::max)())
            {
                if (m_SetupError.empty())
                    m_SetupError = "Pass '" + pass.Name + "' exceeded version limit of " + kind + " '" + res.Name + "'.";
                return handle;
            }
            res.VersionProducerPass.push_back(static_cast<std::int32_t>(passIndex));
            handle.Version = ++res.CurrentVersion;
        }

        pass.Accesses.push_back(access);
        return handle;
    }

    RGPassBuilder::RGPassBuilder(RenderGraph& graph, std::uint32_t passIndex) noexcept
        : m_Graph(graph)
        , m_PassIndex(passIndex)
    {
    }

    RGTextureHandle RGPassBuilder::CreateTexture(std::string name, const RGTextureDesc& desc)
    {
        return m_Graph.CreateTexture(std::move(name), desc);
    }

    RGBufferHandle RGPassBuilder::CreateBuffer(std::string name, const RGBufferDesc& desc)
    {
        return m_Graph.CreateBuffer(std::move(name), desc);
    }

    RGTextureHandle RGPassBuilder::Read(RGTextureHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterAccess(m_PassIndex, handle, RenderGraph::AccessMode::Read, state);
    }

    RGBufferHandle RGPassBuilder::Read(RGBufferHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterAccess(m_PassIndex, handle, RenderGraph::AccessMode::Read, state);
    }

    RGTextureHandle RGPassBuilder::Write(RGTextureHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterAccess(m_PassIndex, handle, RenderGraph::AccessMode::Write, state);
    }

    RGBufferHandle RGPassBuilder::Write(RGBufferHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterAccess(m_PassIndex, handle, RenderGraph::AccessMode::Write, state);
    }

    RGTextureHandle RGPassBuilder::ReadWrite(RGTextureHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterAccess(m_PassIndex, handle, RenderGraph::AccessMode::ReadWrite, state);
    }

    RGBufferHandle RGPassBuilder::ReadWrite(RGBufferHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterAccess(m_PassIndex, handle, RenderGraph::AccessMode::ReadWrite, state);
    }

    void RenderGraph::Reset()
    {
        m_Textures.clear();
        m_Buffers.clear();
        m_Passes.clear();
        m_ExecutionOrder.clear();
        m_EpilogueBarriers.clear();
        m_Snapshot = {};
        m_SetupError.clear();
        m_Compiled = false;
    }

    RGTextureHandle RenderGraph::CreateTexture(std::string name, const RGTextureDesc& desc)
    {
        ResourceNode node;
        node.Name = std::move(name);
        node.Imported = false;
        node.TextureDesc = desc;
        node.VersionProducerPass.push_back(-1);

        const auto index = static_cast<std::uint16_t>(m_Textures.size());
        m_Textures.push_back(std::move(node));
        return RGTextureHandle{ index, 0 };
    }

    RGBufferHandle RenderGraph::CreateBuffer(std::string name, const RGBufferDesc& desc)
    {
        ResourceNode node;
        node.Name = std::move(name);
        node.Imported = false;
        node.BufferDesc = desc;
        node.VersionProducerPass.push_back(-1);

        const auto index = static_cast<std::uint16_t>(m_Buffers.size());
        m_Buffers.push_back(std::move(node));
        return RGBufferHandle{ index, 0 };
    }

    RGTextureHandle RenderGraph::ImportTexture(std::string name, const RGTextureDesc& desc,
        ERGResourceState initialState, ERGResourceState finalState)
    {
        ResourceNode node;
        node.Name = std::move(name);
        node.Imported = true;
        node.InitialState = initialState;
        node.FinalState = finalState;
        node.TextureDesc = desc;
        node.VersionProducerPass.push_back(-1);

        const auto index = static_cast<std::uint16_t>(m_Textures.size());
        m_Textures.push_back(std::move(node));
        return RGTextureHandle{ index, 0 };
    }

    RGBufferHandle RenderGraph::ImportBuffer(std::string name, const RGBufferDesc& desc,
        ERGResourceState initialState, ERGResourceState finalState)
    {
        ResourceNode node;
        node.Name = std::move(name);
        node.Imported = true;
        node.InitialState = initialState;
        node.FinalState = finalState;
        node.BufferDesc = desc;
        node.VersionProducerPass.push_back(-1);

        const auto index = static_cast<std::uint16_t>(m_Buffers.size());
        m_Buffers.push_back(std::move(node));
        return RGBufferHandle{ index, 0 };
    }

    void RenderGraph::MarkOutput(RGTextureHandle handle)
    {
        if (!IsResourceValid(handle.Index, m_Textures.size()))
        {
            if (m_SetupError.empty())
                m_SetupError = "MarkOutput called with invalid texture handle.";
            return;
        }
        m_Textures[handle.Index].IsOutput = true;
    }

    void RenderGraph::MarkOutput(RGBufferHandle handle)
    {
        if (!IsResourceValid(handle.Index, m_Buffers.size()))
        {
            if (m_SetupError.empty())
                m_SetupError = "MarkOutput called with invalid buffer handle.";
            return;
        }
        m_Buffers[handle.Index].IsOutput = true;
    }

    std::uint32_t RenderGraph::AddPass(std::string name, ERGPassFlags flags, SetupCallback setup, ExecuteCallback execute)
    {
        const auto passIndex = static_cast<std::uint32_t>(m_Passes.size());
        PassNode pass;
        pass.Name = std::move(name);
        pass.Flags = flags;
        pass.Execute = std::move(execute);
        m_Passes.push_back(std::move(pass));

        if (setup)
        {
            RGPassBuilder builder(*this, passIndex);
            setup(builder);
        }

        m_Compiled = false;
        return passIndex;
    }

    RGCompileResult RenderGraph::Compile()
    {
        m_ExecutionOrder.clear();
        m_EpilogueBarriers.clear();
        m_Snapshot = {};
        m_Compiled = false;

        if (!m_SetupError.empty())
            return { false, m_SetupError };

        const std::size_t passCount = m_Passes.size();
        for (auto& pass : m_Passes)
        {
            pass.PreBarriers.clear();
            pass.Culled = false;
            pass.CulledReason.clear();
            pass.ExecutionIndex = -1;
        }

        // 1. Build dependency graph (RAW, WAW, WAR)
        std::vector<std::vector<std::uint32_t>> adj(passCount);
        std::vector<std::vector<std::uint32_t>> revAdj(passCount);
        std::vector<std::uint32_t> inDegree(passCount, 0);
        std::vector<std::unordered_set<std::uint32_t>> edgeSet(passCount);

        auto addEdge = [&](std::uint32_t from, std::uint32_t to)
        {
            if (from == to) return;
            if (edgeSet[from].insert(to).second)
            {
                adj[from].push_back(to);
                revAdj[to].push_back(from);
                ++inDegree[to];
            }
        };

        for (std::uint32_t p = 0; p < passCount; ++p)
        {
            for (const auto& acc : m_Passes[p].Accesses)
            {
                const auto& pool = acc.IsTexture ? m_Textures : m_Buffers;
                const auto& res = pool[acc.ResourceIndex];

                // RAW / WAW from producer of ReadVersion
                if (acc.ReadVersion < res.VersionProducerPass.size())
                {
                    const std::int32_t producer = res.VersionProducerPass[acc.ReadVersion];
                    if (producer >= 0)
                        addEdge(static_cast<std::uint32_t>(producer), p);
                }

                // WAR: the producer of version v + 1 overwrites the value read at v.
                const auto nextVersion = static_cast<std::size_t>(acc.ReadVersion) + 1;
                if (acc.IsRead && nextVersion < res.VersionProducerPass.size())
                    addEdge(p, static_cast<std::uint32_t>(res.VersionProducerPass[nextVersion]));
            }
        }

        // 2. Deterministic topological sort (Kahn with min-heap on passIndex)
        std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<std::uint32_t>> ready;
        for (std::uint32_t p = 0; p < passCount; ++p)
        {
            if (inDegree[p] == 0)
                ready.push(p);
        }

        std::vector<std::uint32_t> topoOrder;
        topoOrder.reserve(passCount);
        while (!ready.empty())
        {
            const std::uint32_t u = ready.top();
            ready.pop();
            topoOrder.push_back(u);
            for (std::uint32_t v : adj[u])
            {
                if (--inDegree[v] == 0)
                    ready.push(v);
            }
        }

        if (topoOrder.size() != passCount)
            return { false, "Cycle detected in RenderGraph pass dependencies." };

        // 3. Unreachable pass culling (reverse BFS from outputs / imported writes / NeverCull)
        std::vector<bool> reachable(passCount, false);
        std::queue<std::uint32_t> bfs;
        for (std::uint32_t p = 0; p < passCount; ++p)
        {
            bool isRoot = HasFlag(m_Passes[p].Flags, ERGPassFlags::NeverCull);
            if (!isRoot)
            {
                for (const auto& acc : m_Passes[p].Accesses)
                {
                    if (!acc.IsWrite) continue;
                    const auto& res = (acc.IsTexture ? m_Textures : m_Buffers)[acc.ResourceIndex];
                    if (res.IsOutput || res.Imported)
                    {
                        isRoot = true;
                        break;
                    }
                }
            }
            if (isRoot)
            {
                reachable[p] = true;
                bfs.push(p);
            }
        }

        while (!bfs.empty())
        {
            const std::uint32_t cur = bfs.front();
            bfs.pop();
            for (std::uint32_t dep : revAdj[cur])
            {
                if (!reachable[dep])
                {
                    reachable[dep] = true;
                    bfs.push(dep);
                }
            }
        }

        for (std::uint32_t p : topoOrder)
        {
            if (!reachable[p])
            {
                m_Passes[p].Culled = true;
                m_Passes[p].CulledReason = "Unreachable from outputs or imported writes";
                continue;
            }
            m_Passes[p].ExecutionIndex = static_cast<std::int32_t>(m_ExecutionOrder.size());
            m_ExecutionOrder.push_back(p);
        }

        // 4. Lifetime calculation & barrier planning
        struct ResourceUsage
        {
            ERGResourceState State;
            std::int32_t FirstUse = -1;
            std::int32_t LastUse = -1;
            bool LastWasWrite = false;
        };
        const auto initialUsage = [](const std::vector<ResourceNode>& resources)
        {
            std::vector<ResourceUsage> usage;
            usage.reserve(resources.size());
            for (const auto& resource : resources)
                usage.push_back(ResourceUsage{ resource.InitialState });
            return usage;
        };
        auto textureUsage = initialUsage(m_Textures);
        auto bufferUsage = initialUsage(m_Buffers);

        for (std::uint32_t execIdx = 0; execIdx < m_ExecutionOrder.size(); ++execIdx)
        {
            auto& pass = m_Passes[m_ExecutionOrder[execIdx]];
            for (const auto& acc : pass.Accesses)
            {
                const std::uint16_t idx = acc.ResourceIndex;
                auto& usage = acc.IsTexture ? textureUsage[idx] : bufferUsage[idx];
                if (usage.FirstUse == -1)
                    usage.FirstUse = static_cast<std::int32_t>(execIdx);
                usage.LastUse = static_cast<std::int32_t>(execIdx);

                const ERGResourceState prevState = usage.State;
                if (prevState != acc.RequiredState)
                {
                    pass.PreBarriers.push_back(RGResourceBarrier{
                        acc.IsTexture, idx, prevState, acc.RequiredState, false
                    });
                    usage.State = acc.RequiredState;
                }
                else if (acc.RequiredState == ERGResourceState::UnorderedAccess && usage.LastWasWrite)
                {
                    pass.PreBarriers.push_back(RGResourceBarrier{
                        acc.IsTexture, idx, prevState, acc.RequiredState, true
                    });
                }

                usage.LastWasWrite = acc.IsWrite;
            }
        }

        // Epilogue barriers for imported resources
        const auto appendEpilogue = [&](const std::vector<ResourceNode>& resources,
            const std::vector<ResourceUsage>& usage, bool isTexture)
        {
            for (std::size_t i = 0; i < resources.size(); ++i)
            {
                if (!resources[i].Imported || usage[i].State == resources[i].FinalState)
                    continue;
                m_EpilogueBarriers.push_back(RGResourceBarrier{
                    isTexture, static_cast<std::uint16_t>(i), usage[i].State, resources[i].FinalState, false
                });
            }
        };
        appendEpilogue(m_Textures, textureUsage, true);
        appendEpilogue(m_Buffers, bufferUsage, false);

        // 5. Build immutable debug snapshot
        m_Snapshot.ExecutionOrder = m_ExecutionOrder;
        m_Snapshot.EpilogueBarriers = m_EpilogueBarriers;
        m_Snapshot.Passes.reserve(passCount);
        for (std::uint32_t p = 0; p < passCount; ++p)
        {
            const auto& pass = m_Passes[p];
            m_Snapshot.Passes.push_back(RGDebugPassInfo{
                p, pass.ExecutionIndex, pass.Name, pass.Flags, pass.Culled, pass.CulledReason, pass.PreBarriers
            });
        }

        m_Snapshot.Textures.reserve(m_Textures.size());
        for (std::size_t i = 0; i < m_Textures.size(); ++i)
        {
            const auto& tex = m_Textures[i];
            m_Snapshot.Textures.push_back(RGDebugResourceInfo{
                true, static_cast<std::uint16_t>(i), tex.Name, tex.Imported, tex.IsOutput,
                textureUsage[i].FirstUse, textureUsage[i].LastUse, tex.InitialState, tex.FinalState, tex.TextureDesc, {}
            });
        }

        m_Snapshot.Buffers.reserve(m_Buffers.size());
        for (std::size_t i = 0; i < m_Buffers.size(); ++i)
        {
            const auto& buf = m_Buffers[i];
            m_Snapshot.Buffers.push_back(RGDebugResourceInfo{
                false, static_cast<std::uint16_t>(i), buf.Name, buf.Imported, buf.IsOutput,
                bufferUsage[i].FirstUse, bufferUsage[i].LastUse, buf.InitialState, buf.FinalState, {}, buf.BufferDesc
            });
        }

        m_Compiled = true;
        return { true, {} };
    }

    void RenderGraph::Execute(const BarrierCallback& onBarriers) const
    {
        if (!m_Compiled)
            return;

        for (std::uint32_t execIdx = 0; execIdx < m_ExecutionOrder.size(); ++execIdx)
        {
            const std::uint32_t passIndex = m_ExecutionOrder[execIdx];
            const auto& pass = m_Passes[passIndex];
            if (onBarriers && !pass.PreBarriers.empty())
                onBarriers(pass.PreBarriers);

            if (pass.Execute)
                pass.Execute(RGPassContext{ passIndex, execIdx });
        }

        if (onBarriers && !m_EpilogueBarriers.empty())
            onBarriers(m_EpilogueBarriers);
    }
}
