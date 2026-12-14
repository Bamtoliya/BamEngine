#pragma once

#include "Engine_API.h"
#include "Types.h"

namespace Engine
{
    // RGBA8 2D 텍스처의 밉 구성. 큰 밉부터 순서대로 센다.
    struct ENGINE_API TextureMipLayout
    {
        uint32 Width = 0;
        uint32 Height = 0;
        uint32 MipLevels = 0;

        bool operator==(const TextureMipLayout&) const = default;
        [[nodiscard]] bool IsValid() const;
        [[nodiscard]] uint32 GetWidth(uint32 mip) const { return Width >> mip > 1u ? Width >> mip : 1u; }
        [[nodiscard]] uint32 GetHeight(uint32 mip) const { return Height >> mip > 1u ? Height >> mip : 1u; }
        // firstMip부터 끝까지의 바이트 수
        [[nodiscard]] uint64 GetTailBytes(uint32 firstMip) const;
        // 긴 변이 size 이하인 첫 밉. 없으면 가장 작은 밉.
        [[nodiscard]] uint32 FindMipForSize(uint32 size) const;
    };
}
