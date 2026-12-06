#pragma once

#include "Engine_API.h"

#include <array>
#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

namespace Engine
{
    class ENGINE_API AssetId
    {
    public:
        [[nodiscard]] bool IsValid() const noexcept;
        [[nodiscard]] std::string ToString() const;

        static bool TryParse(std::string_view text, AssetId& outId) noexcept;
        static bool Generate(AssetId& outId, std::error_code& outError) noexcept;

        bool operator==(const AssetId&) const = default;
        auto operator<=>(const AssetId&) const = default;

    private:
        std::array<std::uint8_t, 16> m_Bytes{};
    };
}
