#pragma once

#include "Engine_API.h"
#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Engine
{
    enum class EUIThemeTokenType : std::uint8_t
    {
        Color = 0,
        Float,
        FontSize
    };

    struct UIThemeValue
    {
        EUIThemeTokenType type = EUIThemeTokenType::Float;
        glm::vec4 colorValue{ 1.0f };
        float floatValue = 0.0f;

        [[nodiscard]] static UIThemeValue MakeColor(const glm::vec4& color) noexcept
        {
            UIThemeValue value;
            value.type = EUIThemeTokenType::Color;
            value.colorValue = color;
            return value;
        }

        [[nodiscard]] static UIThemeValue MakeFloat(float v) noexcept
        {
            UIThemeValue value;
            value.type = EUIThemeTokenType::Float;
            value.floatValue = v;
            return value;
        }

        [[nodiscard]] static UIThemeValue MakeFontSize(float size) noexcept
        {
            UIThemeValue value;
            value.type = EUIThemeTokenType::FontSize;
            value.floatValue = size;
            return value;
        }
    };

    struct UIStyle
    {
        std::string name;
        std::string parentStyleName;
        std::unordered_map<std::string, UIThemeValue> properties;
        std::unordered_map<std::string, std::string> tokenBindings;
    };

    struct UIStyleLocalOverrides
    {
        std::unordered_map<std::string, UIThemeValue> overrides;

        void SetColor(std::string_view key, const glm::vec4& color)
        {
            overrides[std::string(key)] = UIThemeValue::MakeColor(color);
        }

        void SetFloat(std::string_view key, float value)
        {
            overrides[std::string(key)] = UIThemeValue::MakeFloat(value);
        }

        void SetFontSize(std::string_view key, float size)
        {
            overrides[std::string(key)] = UIThemeValue::MakeFontSize(size);
        }

        bool Remove(std::string_view key)
        {
            return overrides.erase(std::string(key)) > 0;
        }

        void Clear() noexcept
        {
            overrides.clear();
        }
    };

    class ENGINE_API UITheme
    {
    public:
        static constexpr std::size_t MaxStyleInheritanceDepth = 16;

        void SetColorToken(std::string_view key, const glm::vec4& color);
        void SetFloatToken(std::string_view key, float value);
        void SetFontSizeToken(std::string_view key, float size);
        bool RemoveToken(std::string_view key);
        [[nodiscard]] std::optional<UIThemeValue> FindToken(std::string_view key) const;

        void RegisterStyle(UIStyle style);
        bool RemoveStyle(std::string_view styleName);
        [[nodiscard]] const UIStyle* FindStyle(std::string_view styleName) const;

        // 우선순위: Local Override > Style (자식 -> 부모 상속 체인) > Theme Token > Default
        [[nodiscard]] glm::vec4 ResolveColor(std::string_view propertyKey, std::string_view styleName = {},
            const UIStyleLocalOverrides* localOverrides = nullptr,
            const glm::vec4& defaultValue = glm::vec4(1.0f)) const;

        [[nodiscard]] float ResolveFloat(std::string_view propertyKey, std::string_view styleName = {},
            const UIStyleLocalOverrides* localOverrides = nullptr, float defaultValue = 0.0f) const;

        [[nodiscard]] float ResolveFontSize(std::string_view propertyKey, std::string_view styleName = {},
            const UIStyleLocalOverrides* localOverrides = nullptr, float defaultValue = 16.0f,
            float accessibilityTextScale = 1.0f) const;

        [[nodiscard]] std::uint64_t GetVersion() const noexcept { return m_Version; }
        void BumpVersion() noexcept { ++m_Version; }

        void ApplyHotReload(const UITheme& replacement);
        void Clear();

    private:
        [[nodiscard]] std::optional<UIThemeValue> ResolveValue(std::string_view propertyKey,
            EUIThemeTokenType expectedType, std::string_view styleName,
            const UIStyleLocalOverrides* localOverrides) const;

        std::unordered_map<std::string, UIThemeValue> m_Tokens;
        std::unordered_map<std::string, UIStyle> m_Styles;
        std::uint64_t m_Version = 1;
    };
}
