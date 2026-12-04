#include "RenderGraph.h"

#include <algorithm>
#include <functional>
#include <queue>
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
        return m_Graph.RegisterTextureAccess(m_PassIndex, handle, true, false, state);
    }

    RGBufferHandle RGPassBuilder::Read(RGBufferHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterBufferAccess(m_PassIndex, handle, true, false, state);
    }

    RGTextureHandle RGPassBuilder::Write(RGTextureHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterTextureAccess(m_PassIndex, handle, false, true, state);
    }

    RGBufferHandle RGPassBuilder::Write(RGBufferHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterBufferAccess(m_PassIndex, handle, false, true, state);
    }

    RGTextureHandle RGPassBuilder::ReadWrite(RGTextureHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterTextureAccess(m_PassIndex, handle, true, true, state);
    }

    RGBufferHandle RGPassBuilder::ReadWrite(RGBufferHandle handle, ERGResourceState state)
    {
        return m_Graph.RegisterBufferAccess(m_PassIndex, handle, true, true, state);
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

    RGTextureHandle RenderGraph::RegisterTextureAccess(std::uint32_t passIndex, RGTextureHandle handle,
        bool isRead, bool isWrite, ERGResourceState state)
    {
        if (!IsResourceValid(handle.Index, m_Textures.size()))
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' referenced an invalid texture handle.";
            return handle;
        }

        auto& res = m_Textures[handle.Index];
        if (handle.Version > res.CurrentVersion)
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' referenced future version of texture '" + res.Name + "'.";
            return handle;
        }
        if (handle.Version < res.CurrentVersion)
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' referenced overwritten version of texture '" + res.Name + "'.";
            return handle;
        }
        if (isRead && !res.Imported && handle.Version == 0)
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' reads transient texture '" + res.Name + "' before any write.";
            return handle;
        }

        ResourceAccess access;
        access.IsTexture = true;
        access.ResourceIndex = handle.Index;
        access.ReadVersion = handle.Version;
        access.WriteVersion = handle.Version;
        access.IsRead = isRead;
        access.IsWrite = isWrite;
        access.RequiredState = state;

        RGTextureHandle resultHandle = handle;
        if (isWrite)
        {
            const std::uint16_t nextVersion = static_cast<std::uint16_t>(res.CurrentVersion + 1);
            res.CurrentVersion = nextVersion;
            res.VersionProducerPass.push_back(static_cast<std::int32_t>(passIndex));
            access.WriteVersion = nextVersion;
            resultHandle.Version = nextVersion;
        }

        m_Passes[passIndex].Accesses.push_back(access);
        return resultHandle;
    }

    RGBufferHandle RenderGraph::RegisterBufferAccess(std::uint32_t passIndex, RGBufferHandle handle,
        bool isRead, bool isWrite, ERGResourceState state)
    {
        if (!IsResourceValid(handle.Index, m_Buffers.size()))
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' referenced an invalid buffer handle.";
            return handle;
        }

        auto& res = m_Buffers[handle.Index];
        if (handle.Version > res.CurrentVersion)
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' referenced future version of buffer '" + res.Name + "'.";
            return handle;
        }
        if (handle.Version < res.CurrentVersion)
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' referenced overwritten version of buffer '" + res.Name + "'.";
            return handle;
        }
        if (isRead && !res.Imported && handle.Version == 0)
        {
            if (m_SetupError.empty())
                m_SetupError = "Pass '" + m_Passes[passIndex].Name + "' reads transient buffer '" + res.Name + "' before any write.";
            return handle;
        }

        ResourceAccess access;
        access.IsTexture = false;
        access.ResourceIndex = handle.Index;
        access.ReadVersion = handle.Version;
        access.WriteVersion = handle.Version;
        access.IsRead = isRead;
        access.IsWrite = isWrite;
        access.RequiredState = state;

        RGBufferHandle resultHandle = handle;
        if (isWrite)
        {
            const std::uint16_t nextVersion = static_cast<std::uint16_t>(res.CurrentVersion + 1);
            res.CurrentVersion = nextVersion;
            res.VersionProducerPass.push_back(static_cast<std::int32_t>(passIndex));
            access.WriteVersion = nextVersion;
            resultHandle.Version = nextVersion;
        }

        m_Passes[passIndex].Accesses.push_back(access);
        return resultHandle;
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

        // Track readers per (isTexture, resourceIndex, version) for WAR edges
        struct ReaderKey
        {
            bool IsTexture;
            std::uint16_t Index;
            std::uint16_t Version;
        };
        auto collectReaders = [&](bool isTexture, std::uint16_t resIdx, std::uint16_t version, std::vector<std::uint32_t>& outReaders)
        {
            outReaders.clear();
            for (std::uint32_t p = 0; p < passCount; ++p)
            {
                for (const auto& acc : m_Passes[p].Accesses)
                {
                    if (acc.IsTexture == isTexture && acc.ResourceIndex == resIdx && acc.IsRead && acc.ReadVersion == version)
                    {
                        outReaders.push_back(p);
                        break;
                    }
                }
            }
        };

        std::vector<std::uint32_t> readers;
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

                // WAR: if this pass overwrites ReadVersion -> WriteVersion, all readers of ReadVersion must finish first
                if (acc.IsWrite)
                {
                    collectReaders(acc.IsTexture, acc.ResourceIndex, acc.ReadVersion, readers);
                    for (std::uint32_t readerPass : readers)
                        addEdge(readerPass, p);
                }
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
        std::vector<ERGResourceState> texState(m_Textures.size());
        std::vector<bool> texLastWasWrite(m_Textures.size(), false);
        std::vector<std::int32_t> texFirstUse(m_Textures.size(), -1);
        std::vector<std::int32_t> texLastUse(m_Textures.size(), -1);
        for (std::size_t i = 0; i < m_Textures.size(); ++i)
            texState[i] = m_Textures[i].InitialState;

        std::vector<ERGResourceState> bufState(m_Buffers.size());
        std::vector<bool> bufLastWasWrite(m_Buffers.size(), false);
        std::vector<std::int32_t> bufFirstUse(m_Buffers.size(), -1);
        std::vector<std::int32_t> bufLastUse(m_Buffers.size(), -1);
        for (std::size_t i = 0; i < m_Buffers.size(); ++i)
            bufState[i] = m_Buffers[i].InitialState;

        for (std::uint32_t execIdx = 0; execIdx < m_ExecutionOrder.size(); ++execIdx)
        {
            auto& pass = m_Passes[m_ExecutionOrder[execIdx]];
            for (const auto& acc : pass.Accesses)
            {
                auto& states = acc.IsTexture ? texState : bufState;
                auto& lastWrite = acc.IsTexture ? texLastWasWrite : bufLastWasWrite;
                auto& firstUse = acc.IsTexture ? texFirstUse : bufFirstUse;
                auto& lastUse = acc.IsTexture ? texLastUse : bufLastUse;

                const std::uint16_t idx = acc.ResourceIndex;
                if (firstUse[idx] == -1)
                    firstUse[idx] = static_cast<std::int32_t>(execIdx);
                lastUse[idx] = static_cast<std::int32_t>(execIdx);

                const ERGResourceState prevState = states[idx];
                if (prevState != acc.RequiredState)
                {
                    pass.PreBarriers.push_back(RGResourceBarrier{
                        acc.IsTexture, idx, prevState, acc.RequiredState, false
                    });
                    states[idx] = acc.RequiredState;
                }
                else if (acc.RequiredState == ERGResourceState::UnorderedAccess && lastWrite[idx])
                {
                    pass.PreBarriers.push_back(RGResourceBarrier{
                        acc.IsTexture, idx, prevState, acc.RequiredState, true
                    });
                }

                lastWrite[idx] = acc.IsWrite;
            }
        }

        // Epilogue barriers for imported resources
        for (std::size_t i = 0; i < m_Textures.size(); ++i)
        {
            if (m_Textures[i].Imported && texState[i] != m_Textures[i].FinalState)
            {
                m_EpilogueBarriers.push_back(RGResourceBarrier{
                    true, static_cast<std::uint16_t>(i), texState[i], m_Textures[i].FinalState, false
                });
            }
        }
        for (std::size_t i = 0; i < m_Buffers.size(); ++i)
        {
            if (m_Buffers[i].Imported && bufState[i] != m_Buffers[i].FinalState)
            {
                m_EpilogueBarriers.push_back(RGResourceBarrier{
                    false, static_cast<std::uint16_t>(i), bufState[i], m_Buffers[i].FinalState, false
                });
            }
        }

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
                texFirstUse[i], texLastUse[i], tex.InitialState, tex.FinalState, tex.TextureDesc, {}
            });
        }

        m_Snapshot.Buffers.reserve(m_Buffers.size());
        for (std::size_t i = 0; i < m_Buffers.size(); ++i)
        {
            const auto& buf = m_Buffers[i];
            m_Snapshot.Buffers.push_back(RGDebugResourceInfo{
                false, static_cast<std::uint16_t>(i), buf.Name, buf.Imported, buf.IsOutput,
                bufFirstUse[i], bufLastUse[i], buf.InitialState, buf.FinalState, {}, buf.BufferDesc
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
