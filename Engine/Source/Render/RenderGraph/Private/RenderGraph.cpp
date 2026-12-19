#include "RenderGraph.h"
#include "RGTransientHeapAllocator.h"
#include "RHI.h"

#include <algorithm>
#include <array>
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

        bool IsGraphicsOnlyResourceState(ERGResourceState state) noexcept
        {
            return state == ERGResourceState::RenderTarget ||
                state == ERGResourceState::DepthWrite ||
                state == ERGResourceState::Present;
        }

        bool IsRenderTargetOrDepthState(ERGResourceState state) noexcept
        {
            return state == ERGResourceState::RenderTarget ||
                state == ERGResourceState::DepthWrite ||
                state == ERGResourceState::DepthRead;
        }

        ERHIQueueType ToRHIQueueType(ERGQueueType queue) noexcept
        {
            switch (queue)
            {
            case ERGQueueType::AsyncCompute: return ERHIQueueType::AsyncCompute;
            case ERGQueueType::Copy:         return ERHIQueueType::Copy;
            case ERGQueueType::Direct:
            default:                         return ERHIQueueType::Direct;
            }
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

    void RGPassBuilder::SetAsyncCompute(bool preferOnly)
    {
        if (m_PassIndex < m_Graph.m_Passes.size())
        {
            m_Graph.m_Passes[m_PassIndex].Flags = m_Graph.m_Passes[m_PassIndex].Flags |
                (preferOnly ? ERGPassFlags::PreferAsyncCompute : ERGPassFlags::AsyncCompute);
        }
    }

    void RenderGraph::Reset()
    {
        m_Textures.clear();
        m_Buffers.clear();
        m_Passes.clear();
        m_ExecutionOrder.clear();
        m_EpilogueBarriers.clear();
        m_CrossQueueSyncs.clear();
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
        return Compile(RGCompileOptions{});
    }

    RGCompileResult RenderGraph::Compile(const RGCompileOptions& options)
    {
        m_ExecutionOrder.clear();
        m_EpilogueBarriers.clear();
        m_CrossQueueSyncs.clear();
        m_Snapshot = {};
        m_Compiled = false;

        if (!m_SetupError.empty())
            return { false, m_SetupError };

        const std::size_t passCount = m_Passes.size();
        for (auto& pass : m_Passes)
        {
            pass.PreBarriers.clear();
            pass.PreFenceWaits.clear();
            pass.PostFenceSignals.clear();
            pass.Queue = ERGQueueType::Direct;
            pass.OverlapsWithDirect = false;
            pass.Culled = false;
            pass.CulledReason.clear();
            pass.ExecutionIndex = -1;
        }

        // 0. Validate & assign execution queues (Direct / AsyncCompute)
        for (auto& pass : m_Passes)
        {
            const bool explicitAsync = HasFlag(pass.Flags, ERGPassFlags::AsyncCompute);
            const bool preferAsync = HasFlag(pass.Flags, ERGPassFlags::PreferAsyncCompute);
            bool usesGraphicsOnlyState = false;
            for (const auto& acc : pass.Accesses)
            {
                if (IsGraphicsOnlyResourceState(acc.RequiredState))
                {
                    usesGraphicsOnlyState = true;
                    break;
                }
            }

            if (explicitAsync)
            {
                if (usesGraphicsOnlyState)
                {
                    return { false, "AsyncCompute pass '" + pass.Name +
                        "' cannot use graphics-only resource states (RenderTarget/DepthWrite/Present)." };
                }
                pass.Queue = options.AllowAsyncCompute ? ERGQueueType::AsyncCompute : ERGQueueType::Direct;
            }
            else if (preferAsync)
            {
                pass.Queue = (options.AllowAsyncCompute && !usesGraphicsOnlyState && !HasFlag(pass.Flags, ERGPassFlags::Graphics))
                    ? ERGQueueType::AsyncCompute : ERGQueueType::Direct;
            }
            else
            {
                pass.Queue = ERGQueueType::Direct;
            }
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
            std::int32_t AliasFirst = -1;
            std::int32_t AliasLast = -1;
            bool UsedAsRTOrDepth = false;
            bool UsedAsUAV = false;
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
                if (IsRenderTargetOrDepthState(acc.RequiredState))
                    usage.UsedAsRTOrDepth = true;
                if (acc.RequiredState == ERGResourceState::UnorderedAccess)
                    usage.UsedAsUAV = true;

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

        // 4b. Cross-queue fence Signal/Wait insertion (only at queue-transition edges, FIFO-coalesced)
        const std::size_t liveCount = m_ExecutionOrder.size();
        constexpr std::size_t kQueueCount = 3u;
        std::vector<std::array<std::int32_t, kQueueCount>> knownCompleted(liveCount, { -1, -1, -1 });
        std::array<std::int32_t, kQueueCount> lastExecOnQueue = { -1, -1, -1 };
        std::array<std::uint64_t, kQueueCount> nextFenceValue = { 0ull, 0ull, 0ull };
        std::vector<std::uint64_t> passSignalValue(passCount, 0ull);

        for (std::uint32_t execIdx = 0; execIdx < liveCount; ++execIdx)
        {
            const std::uint32_t passIdx = m_ExecutionOrder[execIdx];
            auto& pass = m_Passes[passIdx];
            const std::size_t dstQ = static_cast<std::size_t>(pass.Queue);

            // Inherit transitive completions from the previous pass on the same queue (FIFO guarantee).
            if (lastExecOnQueue[dstQ] >= 0)
            {
                knownCompleted[execIdx] = knownCompleted[static_cast<std::size_t>(lastExecOnQueue[dstQ])];
                knownCompleted[execIdx][dstQ] = lastExecOnQueue[dstQ];
            }

            // Find the latest direct predecessor on each foreign queue.
            std::array<std::int32_t, kQueueCount> latestForeignPred = { -1, -1, -1 };
            for (std::uint32_t depPassIdx : revAdj[passIdx])
            {
                const std::int32_t depExec = m_Passes[depPassIdx].ExecutionIndex;
                if (depExec < 0)
                    continue;
                const std::size_t srcQ = static_cast<std::size_t>(m_Passes[depPassIdx].Queue);
                if (srcQ == dstQ)
                {
                    for (std::size_t q = 0u; q < kQueueCount; ++q)
                        knownCompleted[execIdx][q] = (std::max)(knownCompleted[execIdx][q], knownCompleted[static_cast<std::size_t>(depExec)][q]);
                }
                else
                {
                    latestForeignPred[srcQ] = (std::max)(latestForeignPred[srcQ], depExec);
                }
            }

            // Insert a Signal/Wait pair ONLY when the foreign predecessor is not already satisfied transitively.
            for (std::size_t srcQ = 0u; srcQ < kQueueCount; ++srcQ)
            {
                if (srcQ == dstQ)
                    continue;
                const std::int32_t predExec = latestForeignPred[srcQ];
                if (predExec < 0 || predExec <= knownCompleted[execIdx][srcQ])
                    continue;

                const std::uint32_t predPassIdx = m_ExecutionOrder[static_cast<std::size_t>(predExec)];
                if (passSignalValue[predPassIdx] == 0ull)
                {
                    passSignalValue[predPassIdx] = ++nextFenceValue[srcQ];
                    m_Passes[predPassIdx].PostFenceSignals.push_back(RGFenceSync{
                        static_cast<ERGQueueType>(srcQ), pass.Queue, predPassIdx, passIdx, passSignalValue[predPassIdx]
                    });
                }

                const RGFenceSync sync{
                    static_cast<ERGQueueType>(srcQ), pass.Queue, predPassIdx, passIdx, passSignalValue[predPassIdx]
                };
                pass.PreFenceWaits.push_back(sync);
                m_CrossQueueSyncs.push_back(sync);

                knownCompleted[execIdx][srcQ] = predExec;
                for (std::size_t q = 0u; q < kQueueCount; ++q)
                    knownCompleted[execIdx][q] = (std::max)(knownCompleted[execIdx][q], knownCompleted[static_cast<std::size_t>(predExec)][q]);
            }

            lastExecOnQueue[dstQ] = static_cast<std::int32_t>(execIdx);
        }

        // 4c. Async Compute overlap analysis & cross-queue-safe aliasing interval widening
        for (auto& u : textureUsage) { u.AliasFirst = u.FirstUse; u.AliasLast = u.LastUse; }
        for (auto& u : bufferUsage)  { u.AliasFirst = u.FirstUse; u.AliasLast = u.LastUse; }

        std::uint32_t asyncComputePassCount = 0u;
        std::uint32_t overlappingAsyncPassCount = 0u;
        for (std::uint32_t execIdx = 0; execIdx < liveCount; ++execIdx)
        {
            if (m_Passes[m_ExecutionOrder[execIdx]].Queue == ERGQueueType::AsyncCompute)
                ++asyncComputePassCount;
        }

        if (asyncComputePassCount > 0u && liveCount > 1u)
        {
            const std::size_t wordCount = (liveCount + 63u) / 64u;
            std::vector<std::uint64_t> reach(liveCount * wordCount, 0ull);
            auto setBit = [&](std::size_t row, std::size_t col) { reach[row * wordCount + (col >> 6u)] |= (1ull << (col & 63u)); };
            auto hasBit = [&](std::size_t row, std::size_t col) -> bool { return (reach[row * wordCount + (col >> 6u)] & (1ull << (col & 63u))) != 0ull; };

            // Transitive closure over live DAG edges (reverse topological sweep).
            for (std::size_t i = liveCount; i-- > 0u;)
            {
                setBit(i, i);
                const std::uint32_t uPass = m_ExecutionOrder[i];
                for (std::uint32_t vPass : adj[uPass])
                {
                    const std::int32_t vExec = m_Passes[vPass].ExecutionIndex;
                    if (vExec < 0)
                        continue;
                    const std::size_t j = static_cast<std::size_t>(vExec);
                    for (std::size_t w = 0u; w < wordCount; ++w)
                        reach[i * wordCount + w] |= reach[j * wordCount + w];
                }
            }

            for (std::size_t c = 0u; c < liveCount; ++c)
            {
                auto& asyncPass = m_Passes[m_ExecutionOrder[c]];
                if (asyncPass.Queue != ERGQueueType::AsyncCompute)
                    continue;

                std::int32_t overlapMin = static_cast<std::int32_t>(c);
                std::int32_t overlapMax = static_cast<std::int32_t>(c);
                bool overlapsDirect = false;
                for (std::size_t d = 0u; d < liveCount; ++d)
                {
                    if (m_Passes[m_ExecutionOrder[d]].Queue != ERGQueueType::Direct)
                        continue;
                    if (!hasBit(c, d) && !hasBit(d, c))
                    {
                        overlapsDirect = true;
                        overlapMin = (std::min)(overlapMin, static_cast<std::int32_t>(d));
                        overlapMax = (std::max)(overlapMax, static_cast<std::int32_t>(d));
                    }
                }

                if (overlapsDirect)
                {
                    asyncPass.OverlapsWithDirect = true;
                    ++overlappingAsyncPassCount;
                    for (const auto& acc : asyncPass.Accesses)
                    {
                        auto& usage = acc.IsTexture ? textureUsage[acc.ResourceIndex] : bufferUsage[acc.ResourceIndex];
                        if (usage.AliasFirst >= 0)
                            usage.AliasFirst = (std::min)(usage.AliasFirst, overlapMin);
                        if (usage.AliasLast >= 0)
                            usage.AliasLast = (std::max)(usage.AliasLast, overlapMax);
                    }
                }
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
        m_Snapshot.CrossQueueSyncs = m_CrossQueueSyncs;
        m_Snapshot.AsyncComputePassCount = asyncComputePassCount;
        m_Snapshot.OverlappingAsyncPassCount = overlappingAsyncPassCount;

        m_Snapshot.Passes.reserve(passCount);
        for (std::uint32_t p = 0; p < passCount; ++p)
        {
            const auto& pass = m_Passes[p];
            m_Snapshot.Passes.push_back(RGDebugPassInfo{
                p, pass.ExecutionIndex, pass.Name, pass.Flags, pass.Culled, pass.CulledReason, pass.PreBarriers,
                pass.Queue, pass.OverlapsWithDirect, pass.PreFenceWaits, pass.PostFenceSignals
            });
        }

        m_Snapshot.Textures.reserve(m_Textures.size());
        for (std::size_t i = 0; i < m_Textures.size(); ++i)
        {
            const auto& tex = m_Textures[i];
            m_Snapshot.Textures.push_back(RGDebugResourceInfo{
                true, static_cast<std::uint16_t>(i), tex.Name, tex.Imported, tex.IsOutput,
                textureUsage[i].FirstUse, textureUsage[i].LastUse, tex.InitialState, tex.FinalState, tex.TextureDesc, {},
                textureUsage[i].AliasFirst, textureUsage[i].AliasLast, textureUsage[i].UsedAsRTOrDepth, textureUsage[i].UsedAsUAV
            });
        }

        m_Snapshot.Buffers.reserve(m_Buffers.size());
        for (std::size_t i = 0; i < m_Buffers.size(); ++i)
        {
            const auto& buf = m_Buffers[i];
            m_Snapshot.Buffers.push_back(RGDebugResourceInfo{
                false, static_cast<std::uint16_t>(i), buf.Name, buf.Imported, buf.IsOutput,
                bufferUsage[i].FirstUse, bufferUsage[i].LastUse, buf.InitialState, buf.FinalState, {}, buf.BufferDesc,
                bufferUsage[i].AliasFirst, bufferUsage[i].AliasLast, bufferUsage[i].UsedAsRTOrDepth, bufferUsage[i].UsedAsUAV
            });
        }

        // Compute deterministic transient heap aliasing reduction stats directly into the snapshot.
        m_Snapshot.TransientHeapStats = RGTransientHeapAllocator::BuildPlan(m_Snapshot).Stats;

        m_Compiled = true;
        return { true, {} };
    }

    void RenderGraph::Execute(const BarrierCallback& onBarriers) const
    {
        Execute(onBarriers, {}, {});
    }

    void RenderGraph::Execute(const BarrierCallback& onBarriers, const FenceWaitCallback& onFenceWait,
        const FenceSignalCallback& onFenceSignal) const
    {
        if (!m_Compiled)
            return;

        for (std::uint32_t execIdx = 0; execIdx < m_ExecutionOrder.size(); ++execIdx)
        {
            const std::uint32_t passIndex = m_ExecutionOrder[execIdx];
            const auto& pass = m_Passes[passIndex];

            if (onFenceWait)
            {
                for (const auto& waitSync : pass.PreFenceWaits)
                    onFenceWait(waitSync);
            }

            if (onBarriers && !pass.PreBarriers.empty())
                onBarriers(pass.PreBarriers);

            if (pass.Execute)
                pass.Execute(RGPassContext{ passIndex, execIdx, pass.Queue });

            if (onFenceSignal)
            {
                for (const auto& signalSync : pass.PostFenceSignals)
                    onFenceSignal(signalSync);
            }
        }

        if (onBarriers && !m_EpilogueBarriers.empty())
            onBarriers(m_EpilogueBarriers);
    }

    void RenderGraph::ExecuteOnRHI(RHI& rhi, RHIFence* directFence, RHIFence* computeFence,
        const BarrierCallback& onBarriers) const
    {
        if (!m_Compiled)
            return;

        const bool useAsyncFences = rhi.SupportsAsyncCompute() && !m_CrossQueueSyncs.empty();
        auto resolveFence = [&](ERGQueueType sourceQueue) -> RHIFence*
        {
            return (sourceQueue == ERGQueueType::AsyncCompute) ? computeFence : directFence;
        };

        Execute(
            onBarriers,
            [&](const RGFenceSync& sync)
            {
                if (!useAsyncFences)
                    return;
                RHIFence* fence = resolveFence(sync.SourceQueue);
                RHIQueue* targetQueue = rhi.GetQueue(ToRHIQueueType(sync.TargetQueue));
                if (fence && targetQueue)
                    (void)targetQueue->Wait(fence, sync.FenceValue);
            },
            [&](const RGFenceSync& sync)
            {
                if (!useAsyncFences)
                    return;
                RHIFence* fence = resolveFence(sync.SourceQueue);
                RHIQueue* sourceQueue = rhi.GetQueue(ToRHIQueueType(sync.SourceQueue));
                if (fence && sourceQueue)
                    (void)sourceQueue->Signal(fence, sync.FenceValue);
            });
    }
}
