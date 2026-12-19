#pragma once

#include "Base.h"
#include "RHITypes.h"
#include <cstdint>

BEGIN(Engine)

// RenderGraph transient physical memory aliasing heap category.
// Matches DX12 Resource Heap Tier 1/2 separation and Vulkan memory type domains.
enum class ERHITransientHeapType : uint8
{
    RenderTargetAndDepth = 0, // Color RenderTargets and Depth-Stencil textures
    NonRTDSTexture = 1,       // Non-RT/DS textures (UAV / SRV-only textures)
    Buffer = 2,               // Transient GPU buffers (Structured / Storage / Indirect)
    Unified = 3               // Tier 2 / unified heap allowing mixed textures and buffers
};

struct RHITransientHeapDesc
{
    uint64 sizeBytes = 0ull;
    uint64 alignment = 65536ull; // 64KB default GPU placement alignment
    ERHITransientHeapType heapType = ERHITransientHeapType::RenderTargetAndDepth;
};

struct RHIResourceMemoryRequirements
{
    uint64 sizeBytes = 0ull;
    uint64 alignment = 65536ull;
    uint32 memoryTypeBits = 0xFFFFFFFFu;
};

class ENGINE_API RHITransientHeap : public Base
{
protected:
    RHITransientHeap(uint64 sizeBytes, uint64 alignment, ERHITransientHeapType heapType)
        : m_SizeBytes(sizeBytes)
        , m_Alignment(alignment)
        , m_HeapType(heapType)
    {
    }
    virtual ~RHITransientHeap() = default;

public:
    uint64 GetSizeBytes() const noexcept { return m_SizeBytes; }
    uint64 GetAlignment() const noexcept { return m_Alignment; }
    ERHITransientHeapType GetHeapType() const noexcept { return m_HeapType; }
    virtual void* GetNativeHandle() const { return nullptr; }

protected:
    uint64 m_SizeBytes = 0ull;
    uint64 m_Alignment = 65536ull;
    ERHITransientHeapType m_HeapType = ERHITransientHeapType::RenderTargetAndDepth;
};

END
