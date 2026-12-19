#pragma once

#include "Engine_API.h"
#include "EnumBit.h"
#include <cstdint>
#include <limits>
#include <string>

namespace Engine
{
    enum class ERGResourceState : std::uint32_t
    {
        Common = 0,
        RenderTarget,
        DepthWrite,
        DepthRead,
        ShaderResource,
        UnorderedAccess,
        CopySource,
        CopyDest,
        IndirectArgument,
        Present
    };

    enum class ERGPassFlags : std::uint32_t
    {
        None = 0,
        Graphics = 1u << 0,
        Compute = 1u << 1,
        Copy = 1u << 2,
        NeverCull = 1u << 3,
        AsyncCompute = 1u << 4,
        PreferAsyncCompute = 1u << 5
    };
    ENABLE_BITMASK_OPERATORS(ERGPassFlags)

    using ERenderGraphPassFlags = ERGPassFlags;

    enum class ERGQueueType : std::uint8_t
    {
        Direct = 0,
        AsyncCompute = 1,
        Copy = 2
    };

    struct RGFenceSync
    {
        ERGQueueType SourceQueue = ERGQueueType::Direct;
        ERGQueueType TargetQueue = ERGQueueType::AsyncCompute;
        std::uint32_t ProducerPassIndex = 0;
        std::uint32_t ConsumerPassIndex = 0;
        std::uint64_t FenceValue = 0;

        bool operator==(const RGFenceSync&) const noexcept = default;
    };

    struct RGCompileOptions
    {
        bool AllowAsyncCompute = true;
    };

    struct RGTextureHandle
    {
        static constexpr std::uint16_t InvalidIndex = std::numeric_limits<std::uint16_t>::max();

        std::uint16_t Index = InvalidIndex;
        std::uint16_t Version = 0;

        [[nodiscard]] constexpr bool IsValid() const noexcept { return Index != InvalidIndex; }
        constexpr bool operator==(const RGTextureHandle&) const noexcept = default;
    };

    struct RGBufferHandle
    {
        static constexpr std::uint16_t InvalidIndex = std::numeric_limits<std::uint16_t>::max();

        std::uint16_t Index = InvalidIndex;
        std::uint16_t Version = 0;

        [[nodiscard]] constexpr bool IsValid() const noexcept { return Index != InvalidIndex; }
        constexpr bool operator==(const RGBufferHandle&) const noexcept = default;
    };

    struct RGTextureDesc
    {
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;
        std::uint32_t Format = 0;
        std::uint16_t MipLevels = 1;
        std::uint16_t ArraySize = 1;

        bool operator==(const RGTextureDesc&) const noexcept = default;
    };

    struct RGBufferDesc
    {
        std::uint64_t SizeBytes = 0;
        std::uint32_t StrideBytes = 0;

        bool operator==(const RGBufferDesc&) const noexcept = default;
    };

    struct RGResourceBarrier
    {
        bool IsTexture = true;
        std::uint16_t ResourceIndex = RGTextureHandle::InvalidIndex;
        ERGResourceState Before = ERGResourceState::Common;
        ERGResourceState After = ERGResourceState::Common;
        bool IsUAV = false;

        bool operator==(const RGResourceBarrier&) const noexcept = default;
    };

    struct RGCompileResult
    {
        bool Success = true;
        std::string ErrorMessage;

        explicit operator bool() const noexcept { return Success; }
    };
}
