#include "AssetId.h"

#ifdef _WIN32
#include <objbase.h>
#endif

namespace Engine
{
    namespace
    {
        int AssetIdHexValue(char value) noexcept
        {
            if (value >= '0' && value <= '9') return value - '0';
            if (value >= 'a' && value <= 'f') return value - 'a' + 10;
            if (value >= 'A' && value <= 'F') return value - 'A' + 10;
            return -1;
        }
    }

    bool AssetId::IsValid() const noexcept
    {
        for (const auto byte : m_Bytes)
        {
            if (byte != 0)
                return true;
        }
        return false;
    }

    std::string AssetId::ToString() const
    {
        if (!IsValid())
            return {};

        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        result.reserve(36);
        for (std::size_t index = 0; index < m_Bytes.size(); ++index)
        {
            if (index == 4 || index == 6 || index == 8 || index == 10)
                result.push_back('-');
            result.push_back(hex[m_Bytes[index] >> 4]);
            result.push_back(hex[m_Bytes[index] & 0x0f]);
        }
        return result;
    }

    bool AssetId::TryParse(std::string_view text, AssetId& outId) noexcept
    {
        if (text.size() != 36)
            return false;

        AssetId candidate;
        std::size_t position = 0;
        for (std::size_t index = 0; index < candidate.m_Bytes.size(); ++index)
        {
            if (index == 4 || index == 6 || index == 8 || index == 10)
            {
                if (text[position++] != '-')
                    return false;
            }
            const int high = AssetIdHexValue(text[position++]);
            const int low = AssetIdHexValue(text[position++]);
            if (high < 0 || low < 0)
                return false;
            candidate.m_Bytes[index] = static_cast<std::uint8_t>((high << 4) | low);
        }
        if (!candidate.IsValid())
            return false;

        outId = candidate;
        return true;
    }

    bool AssetId::Generate(AssetId& outId, std::error_code& outError) noexcept
    {
#ifdef _WIN32
        GUID guid{};
        const HRESULT result = CoCreateGuid(&guid);
        if (FAILED(result))
        {
            outError = { static_cast<int>(result), std::system_category() };
            return false;
        }

        AssetId candidate;
        candidate.m_Bytes = {
            static_cast<std::uint8_t>(guid.Data1 >> 24), static_cast<std::uint8_t>(guid.Data1 >> 16),
            static_cast<std::uint8_t>(guid.Data1 >> 8), static_cast<std::uint8_t>(guid.Data1),
            static_cast<std::uint8_t>(guid.Data2 >> 8), static_cast<std::uint8_t>(guid.Data2),
            static_cast<std::uint8_t>(guid.Data3 >> 8), static_cast<std::uint8_t>(guid.Data3),
            guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
            guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]
        };
        if (!candidate.IsValid())
        {
            outError = std::make_error_code(std::errc::state_not_recoverable);
            return false;
        }
        outId = candidate;
        outError.clear();
        return true;
#else
        outError = std::make_error_code(std::errc::operation_not_supported);
        return false;
#endif
    }
}
