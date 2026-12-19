#include "RGTransientHeapAllocator.h"

#include "RHI.h"
#include "RHIBuffer.h"
#include "RHITexture.h"
#include "RHITransientHeap.h"
#include "RGTransientResourcePool.h"
#include <algorithm>
#include <utility>

namespace Engine
{
    namespace
    {
        std::uint64_t AlignUp(std::uint64_t value, std::uint64_t alignment) noexcept
        {
            if (alignment <= 1ull)
                return value;
            return ((value + alignment - 1ull) / alignment) * alignment;
        }

        ERHITransientHeapType ToRHIHeapType(ERGAliasingGroup group) noexcept
        {
            switch (group)
            {
            case ERGAliasingGroup::RenderTargetDepth: return ERHITransientHeapType::RenderTargetAndDepth;
            case ERGAliasingGroup::NonRTDSTexture:    return ERHITransientHeapType::NonRTDSTexture;
            case ERGAliasingGroup::Buffer:            return ERHITransientHeapType::Buffer;
            case ERGAliasingGroup::Unified:
            default:                                  return ERHITransientHeapType::Unified;
            }
        }

        RHITextureDesc ToRHITextureDesc(const RGDebugResourceInfo& res) noexcept
        {
            RHITextureDesc out{};
            out.width = res.TextureDesc.Width;
            out.height = res.TextureDesc.Height;
            out.arraySize = res.TextureDesc.ArraySize > 0 ? res.TextureDesc.ArraySize : 1u;
            out.mipLevels = res.TextureDesc.MipLevels > 0 ? res.TextureDesc.MipLevels : 1u;
            out.dimension = (out.arraySize == 6u) ? ETextureDimension::TextureCube : ETextureDimension::Texture2D;

            if (res.TextureDesc.Format == 1u)
            {
                out.format = ETextureFormat::D32_FLOAT;
                out.usage = ETextureUsage::Sampler | ETextureUsage::DepthStencilTarget;
            }
            else if (res.TextureDesc.Format == 3u)
            {
                out.format = ETextureFormat::R16G16B16A16_FLOAT;
                out.usage = ETextureUsage::Sampler | ETextureUsage::RenderTarget;
            }
            else
            {
                out.format = ETextureFormat::R8G8B8A8_UNORM;
                out.usage = ETextureUsage::Sampler | ETextureUsage::RenderTarget;
            }

            if (res.UsedAsUAV && res.TextureDesc.Format != 1u)
            {
                if (!res.UsedAsRenderTargetOrDepth)
                    out.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
                else
                    out.usage = out.usage | ETextureUsage::ComputeReadWrite;
            }
            return out;
        }

        ERGAliasingGroup ClassifyGroup(const RGDebugResourceInfo& res, bool allowUnifiedHeap) noexcept
        {
            if (allowUnifiedHeap)
                return ERGAliasingGroup::Unified;
            if (!res.IsTexture)
                return ERGAliasingGroup::Buffer;
            if (res.UsedAsRenderTargetOrDepth || res.TextureDesc.Format == 1u)
                return ERGAliasingGroup::RenderTargetDepth;
            if (res.UsedAsUAV)
                return ERGAliasingGroup::NonRTDSTexture;
            return ERGAliasingGroup::RenderTargetDepth;
        }

        struct CandidateResource
        {
            bool IsTexture = true;
            std::uint16_t ResourceIndex = 0;
            ERGAliasingGroup Group = ERGAliasingGroup::RenderTargetDepth;
            std::uint64_t SizeBytes = 0;
            std::uint64_t Alignment = RGTransientHeapAllocator::DEFAULT_PLACEMENT_ALIGNMENT;
            std::int32_t FirstPass = -1;
            std::int32_t LastPass = -1;
        };

        struct ByteRange
        {
            std::uint64_t Start = 0;
            std::uint64_t End = 0;
        };

        bool RangesOverlap(std::uint64_t aStart, std::uint64_t aEnd, std::uint64_t bStart, std::uint64_t bEnd) noexcept
        {
            return aStart < bEnd && bStart < aEnd;
        }
    }

    RGTransientHeapAllocator::~RGTransientHeapAllocator()
    {
        ReleaseAll();
    }

    RGTransientHeapPlan RGTransientHeapAllocator::BuildPlan(const RGDebugSnapshot& snapshot,
        const RHI* rhi, bool allowUnifiedHeap)
    {
        RGTransientHeapPlan plan;
        plan.TextureToAllocation.assign(snapshot.Textures.size(), -1);
        plan.BufferToAllocation.assign(snapshot.Buffers.size(), -1);

        std::vector<CandidateResource> candidates;
        candidates.reserve(snapshot.Textures.size() + snapshot.Buffers.size());

        auto appendResource = [&](const RGDebugResourceInfo& res)
        {
            if (res.Imported || res.FirstUseExecutionIndex < 0 || res.LastUseExecutionIndex < res.FirstUseExecutionIndex)
                return;

            const std::int32_t firstPass = (res.AliasFirstExecutionIndex >= 0)
                ? res.AliasFirstExecutionIndex : res.FirstUseExecutionIndex;
            const std::int32_t lastPass = (res.AliasLastExecutionIndex >= firstPass)
                ? res.AliasLastExecutionIndex : res.LastUseExecutionIndex;

            std::uint64_t rawBytes = 0ull;
            std::uint64_t alignment = DEFAULT_PLACEMENT_ALIGNMENT;
            if (res.IsTexture)
            {
                if (rhi != nullptr)
                {
                    const auto reqs = rhi->GetTextureMemoryRequirements(ToRHITextureDesc(res));
                    rawBytes = reqs.sizeBytes;
                    alignment = (std::max)(reqs.alignment, DEFAULT_PLACEMENT_ALIGNMENT);
                }
                else
                {
                    rawBytes = EstimateRGTextureBytes(res.TextureDesc);
                }
            }
            else
            {
                if (rhi != nullptr)
                {
                    const auto reqs = rhi->GetBufferMemoryRequirements(res.BufferDesc.SizeBytes, res.BufferDesc.StrideBytes, ERHIBufferType::Storage);
                    rawBytes = reqs.sizeBytes;
                    alignment = (std::max)(reqs.alignment, DEFAULT_PLACEMENT_ALIGNMENT);
                }
                else
                {
                    rawBytes = res.BufferDesc.SizeBytes;
                }
            }

            if (rawBytes == 0ull)
                return;

            const std::uint64_t alignedSize = AlignUp(rawBytes, alignment);
            CandidateResource cand{};
            cand.IsTexture = res.IsTexture;
            cand.ResourceIndex = res.Index;
            cand.Group = ClassifyGroup(res, allowUnifiedHeap);
            cand.SizeBytes = alignedSize;
            cand.Alignment = alignment;
            cand.FirstPass = firstPass;
            cand.LastPass = lastPass;
            candidates.push_back(cand);
        };

        for (const auto& tex : snapshot.Textures)
            appendResource(tex);
        for (const auto& buf : snapshot.Buffers)
            appendResource(buf);

        // Partition candidates by aliasing group.
        constexpr std::size_t groupCount = 4u;
        std::vector<CandidateResource> grouped[groupCount];
        for (const auto& cand : candidates)
            grouped[static_cast<std::size_t>(cand.Group)].push_back(cand);

        for (std::size_t g = 0u; g < groupCount; ++g)
        {
            auto& items = grouped[g];
            if (items.empty())
                continue;

            // Largest-first strip packing minimizes peak heap fragmentation across mixed sizes/formats.
            std::stable_sort(items.begin(), items.end(),
                [](const CandidateResource& a, const CandidateResource& b)
                {
                    if (a.SizeBytes != b.SizeBytes)
                        return a.SizeBytes > b.SizeBytes;
                    if (a.FirstPass != b.FirstPass)
                        return a.FirstPass < b.FirstPass;
                    return a.LastPass < b.LastPass;
                });

            const std::uint32_t heapIndex = static_cast<std::uint32_t>(plan.Heaps.size());
            RGTransientHeapLayout heap{};
            heap.Group = static_cast<ERGAliasingGroup>(g);
            heap.Alignment = DEFAULT_PLACEMENT_ALIGNMENT;

            std::vector<ByteRange> occupied;
            for (const auto& item : items)
            {
                occupied.clear();
                for (std::size_t existingIdx : heap.AllocationIndices)
                {
                    const auto& existing = plan.Allocations[existingIdx];
                    const bool lifetimesOverlap = (existing.FirstPass <= item.LastPass) && (item.FirstPass <= existing.LastPass);
                    if (lifetimesOverlap)
                        occupied.push_back(ByteRange{ existing.HeapOffset, existing.HeapOffset + existing.SizeBytes });
                }

                std::sort(occupied.begin(), occupied.end(),
                    [](const ByteRange& a, const ByteRange& b) { return a.Start < b.Start; });

                std::uint64_t candidateOffset = 0ull;
                for (const auto& occ : occupied)
                {
                    candidateOffset = AlignUp(candidateOffset, item.Alignment);
                    if (candidateOffset + item.SizeBytes <= occ.Start)
                        break;
                    if (candidateOffset < occ.End)
                        candidateOffset = AlignUp(occ.End, item.Alignment);
                }
                candidateOffset = AlignUp(candidateOffset, item.Alignment);

                const std::uint64_t candidateEnd = candidateOffset + item.SizeBytes;
                RGAliasedAllocation alloc{};
                alloc.IsTexture = item.IsTexture;
                alloc.ResourceIndex = item.ResourceIndex;
                alloc.HeapIndex = heapIndex;
                alloc.Group = item.Group;
                alloc.HeapOffset = candidateOffset;
                alloc.SizeBytes = item.SizeBytes;
                alloc.Alignment = item.Alignment;
                alloc.FirstPass = item.FirstPass;
                alloc.LastPass = item.LastPass;

                // Track aliasing reuse & aliasing barrier pairs against non-overlapping peers sharing byte ranges.
                for (std::size_t existingIdx : heap.AllocationIndices)
                {
                    auto& existing = plan.Allocations[existingIdx];
                    if (!RangesOverlap(existing.HeapOffset, existing.HeapOffset + existing.SizeBytes, candidateOffset, candidateEnd))
                        continue;

                    alloc.ReusesMemory = true;
                    existing.ReusesMemory = true;

                    if (existing.LastPass < alloc.FirstPass)
                    {
                        plan.AliasingBarriers.push_back(RGAliasingBarrier{
                            existing.IsTexture, existing.ResourceIndex,
                            alloc.IsTexture, alloc.ResourceIndex,
                            existing.LastPass, alloc.FirstPass
                        });
                    }
                    else if (alloc.LastPass < existing.FirstPass)
                    {
                        plan.AliasingBarriers.push_back(RGAliasingBarrier{
                            alloc.IsTexture, alloc.ResourceIndex,
                            existing.IsTexture, existing.ResourceIndex,
                            alloc.LastPass, existing.FirstPass
                        });
                    }
                }

                const std::size_t allocIdx = plan.Allocations.size();
                plan.Allocations.push_back(alloc);
                heap.AllocationIndices.push_back(allocIdx);
                heap.Alignment = (std::max)(heap.Alignment, item.Alignment);
                heap.SizeBytes = (std::max)(heap.SizeBytes, AlignUp(candidateEnd, DEFAULT_PLACEMENT_ALIGNMENT));

                if (item.IsTexture)
                {
                    plan.TextureToAllocation[item.ResourceIndex] = static_cast<std::int32_t>(allocIdx);
                    ++plan.Stats.TransientTextureCount;
                    plan.Stats.UnaliasedTextureBytes += item.SizeBytes;
                }
                else
                {
                    plan.BufferToAllocation[item.ResourceIndex] = static_cast<std::int32_t>(allocIdx);
                    ++plan.Stats.TransientBufferCount;
                    plan.Stats.UnaliasedBufferBytes += item.SizeBytes;
                }
                plan.Stats.UnaliasedBytes += item.SizeBytes;
            }

            plan.Stats.PeakAliasedBytes += heap.SizeBytes;
            if (heap.Group == ERGAliasingGroup::Buffer)
                plan.Stats.PeakAliasedBufferBytes += heap.SizeBytes;
            else
                plan.Stats.PeakAliasedTextureBytes += heap.SizeBytes;

            plan.Heaps.push_back(std::move(heap));
        }

        for (const auto& alloc : plan.Allocations)
        {
            if (alloc.ReusesMemory)
                ++plan.Stats.AliasedResourceCount;
        }
        plan.Stats.HeapCount = static_cast<std::uint32_t>(plan.Heaps.size());
        plan.Stats.SavedBytes = (plan.Stats.UnaliasedBytes > plan.Stats.PeakAliasedBytes)
            ? (plan.Stats.UnaliasedBytes - plan.Stats.PeakAliasedBytes) : 0ull;
        plan.Stats.ReductionPercent = (plan.Stats.UnaliasedBytes > 0ull)
            ? (100.0 * static_cast<double>(plan.Stats.SavedBytes) / static_cast<double>(plan.Stats.UnaliasedBytes))
            : 0.0;

        return plan;
    }

    void RGTransientHeapAllocator::BeginFrame(std::uint64_t frameIndex) noexcept
    {
        m_CurrentFrame = frameIndex;
        ReleaseFrameAliasedResources();
        m_FallbackTexturePool.BeginFrame(frameIndex);
        for (auto& heap : m_Heaps)
            heap.InUseThisFrame = false;
        for (auto& buf : m_FallbackBufferPool)
            buf.InUseThisFrame = false;
    }

    bool RGTransientHeapAllocator::Realize(RHI& rhi, const RGDebugSnapshot& snapshot, bool allowUnifiedHeap)
    {
        ReleaseFrameAliasedResources();
        m_LastPlan = BuildPlan(snapshot, &rhi, allowUnifiedHeap);
        m_LogicalTextures.assign(snapshot.Textures.size(), nullptr);
        m_LogicalBuffers.assign(snapshot.Buffers.size(), nullptr);

        if (!rhi.SupportsTransientHeapAliasing() || m_LastPlan.Heaps.empty())
            return RealizeFallbackPool(rhi, snapshot);

        std::vector<RHITransientHeap*> planHeaps(m_LastPlan.Heaps.size(), nullptr);
        for (std::size_t h = 0u; h < m_LastPlan.Heaps.size(); ++h)
        {
            const auto& layout = m_LastPlan.Heaps[h];
            if (layout.SizeBytes == 0ull)
                continue;

            // Reuse an idle physical heap of the same group with sufficient capacity (best-fit).
            PhysicalHeapEntry* selected = nullptr;
            for (auto& entry : m_Heaps)
            {
                if (!entry.InUseThisFrame && entry.Heap && entry.Group == layout.Group && entry.CapacityBytes >= layout.SizeBytes)
                {
                    if (!selected || entry.CapacityBytes < selected->CapacityBytes)
                        selected = &entry;
                }
            }

            if (!selected)
            {
                RHITransientHeapDesc heapDesc{};
                heapDesc.sizeBytes = layout.SizeBytes;
                heapDesc.alignment = layout.Alignment;
                heapDesc.heapType = ToRHIHeapType(layout.Group);
                RHITransientHeap* newHeap = rhi.AllocateTransientHeap(heapDesc);
                if (!newHeap)
                {
                    ReleaseFrameAliasedResources();
                    return RealizeFallbackPool(rhi, snapshot);
                }
                m_Heaps.push_back(PhysicalHeapEntry{ layout.Group, newHeap, layout.SizeBytes, m_CurrentFrame, true });
                selected = &m_Heaps.back();
            }
            else
            {
                selected->InUseThisFrame = true;
                selected->LastUsedFrame = m_CurrentFrame;
            }
            planHeaps[h] = selected->Heap;
        }

        for (const auto& alloc : m_LastPlan.Allocations)
        {
            RHITransientHeap* heap = planHeaps[alloc.HeapIndex];
            if (!heap)
            {
                ReleaseFrameAliasedResources();
                return RealizeFallbackPool(rhi, snapshot);
            }

            if (alloc.IsTexture)
            {
                const auto& res = snapshot.Textures[alloc.ResourceIndex];
                RHITexture* tex = rhi.CreateAliasedTexture(heap, alloc.HeapOffset, ToRHITextureDesc(res));
                if (!tex)
                {
                    ReleaseFrameAliasedResources();
                    return RealizeFallbackPool(rhi, snapshot);
                }
                m_FrameAliasedTextures.push_back(tex);
                m_LogicalTextures[alloc.ResourceIndex] = tex;
            }
            else
            {
                const auto& res = snapshot.Buffers[alloc.ResourceIndex];
                const uint32 size32 = static_cast<uint32>(res.BufferDesc.SizeBytes);
                RHIBuffer* buf = rhi.CreateAliasedBuffer(heap, alloc.HeapOffset, size32, res.BufferDesc.StrideBytes, ERHIBufferType::Storage);
                if (!buf)
                {
                    ReleaseFrameAliasedResources();
                    return RealizeFallbackPool(rhi, snapshot);
                }
                m_FrameAliasedBuffers.push_back(buf);
                m_LogicalBuffers[alloc.ResourceIndex] = buf;
            }
        }

        m_UsingAliasedHeaps = true;
        return true;
    }

    bool RGTransientHeapAllocator::RealizeFallbackPool(RHI& rhi, const RGDebugSnapshot& snapshot)
    {
        m_UsingAliasedHeaps = false;
        m_LogicalTextures.assign(snapshot.Textures.size(), nullptr);
        m_LogicalBuffers.assign(snapshot.Buffers.size(), nullptr);

        const RGTransientAllocationPlan poolPlan = BuildTransientAllocationPlan(snapshot);
        if (!m_FallbackTexturePool.AcquireForPlan(rhi, poolPlan))
            return false;

        for (std::size_t i = 0u; i < snapshot.Textures.size(); ++i)
            m_LogicalTextures[i] = m_FallbackTexturePool.GetTextureForLogicalResource(static_cast<std::uint16_t>(i));

        for (const auto& buf : snapshot.Buffers)
        {
            if (buf.Imported || buf.FirstUseExecutionIndex < 0 || buf.BufferDesc.SizeBytes == 0ull)
                continue;

            RHIBuffer* acquired = nullptr;
            for (auto& entry : m_FallbackBufferPool)
            {
                if (!entry.InUseThisFrame && entry.Buffer && entry.Desc == buf.BufferDesc)
                {
                    entry.InUseThisFrame = true;
                    entry.LastUsedFrame = m_CurrentFrame;
                    acquired = entry.Buffer;
                    break;
                }
            }
            if (!acquired)
            {
                acquired = rhi.CreateBuffer(nullptr, static_cast<uint32>(buf.BufferDesc.SizeBytes),
                    buf.BufferDesc.StrideBytes, ERHIBufferType::Storage);
                if (!acquired)
                    return false;
                m_FallbackBufferPool.push_back(FallbackBufferEntry{ buf.BufferDesc, acquired, m_CurrentFrame, true });
            }
            m_LogicalBuffers[buf.Index] = acquired;
        }
        return true;
    }

    void RGTransientHeapAllocator::EmitAliasingBarriersForPass(RHI& rhi, std::int32_t executionIndex) const
    {
        if (!m_UsingAliasedHeaps)
            return;

        for (const auto& barrier : m_LastPlan.AliasingBarriers)
        {
            if (barrier.AfterFirstPass != executionIndex)
                continue;

            RHIResource* beforeRes = barrier.BeforeIsTexture
                ? static_cast<RHIResource*>(GetTexture(barrier.BeforeResourceIndex))
                : static_cast<RHIResource*>(GetBuffer(barrier.BeforeResourceIndex));
            RHIResource* afterRes = barrier.AfterIsTexture
                ? static_cast<RHIResource*>(GetTexture(barrier.AfterResourceIndex))
                : static_cast<RHIResource*>(GetBuffer(barrier.AfterResourceIndex));

            if (afterRes != nullptr)
                (void)rhi.ResourceBarrierAliasing(beforeRes, afterRes);
        }
    }

    RHITexture* RGTransientHeapAllocator::GetTexture(std::uint16_t logicalIndex) const noexcept
    {
        return (logicalIndex < m_LogicalTextures.size()) ? m_LogicalTextures[logicalIndex] : nullptr;
    }

    RHIBuffer* RGTransientHeapAllocator::GetBuffer(std::uint16_t logicalIndex) const noexcept
    {
        return (logicalIndex < m_LogicalBuffers.size()) ? m_LogicalBuffers[logicalIndex] : nullptr;
    }

    void RGTransientHeapAllocator::TrimUnusedHeaps(std::uint64_t maxIdleFrames)
    {
        m_FallbackTexturePool.TrimUnused(maxIdleFrames);

        for (auto it = m_Heaps.begin(); it != m_Heaps.end();)
        {
            const bool expired = !it->InUseThisFrame && (m_CurrentFrame >= it->LastUsedFrame) &&
                ((m_CurrentFrame - it->LastUsedFrame) > maxIdleFrames);
            if (expired)
            {
                Safe_Release(it->Heap);
                it = m_Heaps.erase(it);
            }
            else
            {
                ++it;
            }
        }

        for (auto it = m_FallbackBufferPool.begin(); it != m_FallbackBufferPool.end();)
        {
            const bool expired = !it->InUseThisFrame && (m_CurrentFrame >= it->LastUsedFrame) &&
                ((m_CurrentFrame - it->LastUsedFrame) > maxIdleFrames);
            if (expired)
            {
                Safe_Release(it->Buffer);
                it = m_FallbackBufferPool.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void RGTransientHeapAllocator::ReleaseFrameAliasedResources()
    {
        for (auto*& tex : m_FrameAliasedTextures)
            Safe_Release(tex);
        m_FrameAliasedTextures.clear();

        for (auto*& buf : m_FrameAliasedBuffers)
            Safe_Release(buf);
        m_FrameAliasedBuffers.clear();

        m_LogicalTextures.clear();
        m_LogicalBuffers.clear();
        m_UsingAliasedHeaps = false;
    }

    void RGTransientHeapAllocator::ReleaseAll()
    {
        ReleaseFrameAliasedResources();
        m_FallbackTexturePool.ReleaseAll();

        for (auto& entry : m_Heaps)
            Safe_Release(entry.Heap);
        m_Heaps.clear();

        for (auto& entry : m_FallbackBufferPool)
            Safe_Release(entry.Buffer);
        m_FallbackBufferPool.clear();

        m_LastPlan = {};
    }
}
