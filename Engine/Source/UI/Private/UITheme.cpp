#include "Engine_Includes.h"
#include "UITheme.h"

#include <cmath>
#include <unordered_set>

namespace Engine
{
    void UITheme::SetColorToken(std::string_view key, const glm::vec4& color)
    {
        if (key.empty())
            return;
        m_Tokens[std::string(key)] = UIThemeValue::MakeColor(color);
        ++m_Version;
    }

    void UITheme::SetFloatToken(std::string_view key, float value)
    {
        if (key.empty())
            return;
        m_Tokens[std::string(key)] = UIThemeValue::MakeFloat(value);
        ++m_Version;
    }

    void UITheme::SetFontSizeToken(std::string_view key, float size)
    {
        if (key.empty())
            return;
        m_Tokens[std::string(key)] = UIThemeValue::MakeFontSize(size);
        ++m_Version;
    }

    bool UITheme::RemoveToken(std::string_view key)
    {
        const bool removed = m_Tokens.erase(std::string(key)) > 0;
        if (removed)
            ++m_Version;
        return removed;
    }

    std::optional<UIThemeValue> UITheme::FindToken(std::string_view key) const
    {
        const auto it = m_Tokens.find(std::string(key));
        if (it == m_Tokens.end())
            return std::nullopt;
        return it->second;
    }

    void UITheme::RegisterStyle(UIStyle style)
    {
        if (style.name.empty())
            return;
        const std::string key = style.name;
        m_Styles[key] = std::move(style);
        ++m_Version;
    }

    bool UITheme::RemoveStyle(std::string_view styleName)
    {
        const bool removed = m_Styles.erase(std::string(styleName)) > 0;
        if (removed)
            ++m_Version;
        return removed;
    }

    const UIStyle* UITheme::FindStyle(std::string_view styleName) const
    {
        if (styleName.empty())
            return nullptr;
        const auto it = m_Styles.find(std::string(styleName));
        return (it != m_Styles.end()) ? &it->second : nullptr;
    }

    std::optional<UIThemeValue> UITheme::ResolveValue(std::string_view propertyKey, EUIThemeTokenType expectedType,
        std::string_view styleName, const UIStyleLocalOverrides* localOverrides) const
    {
        if (propertyKey.empty())
            return std::nullopt;

        const std::string keyStr(propertyKey);

        // 1. Local Override
        if (localOverrides)
        {
            const auto it = localOverrides->overrides.find(keyStr);
            if (it != localOverrides->overrides.end() && it->second.type == expectedType)
                return it->second;
        }

        // 2. Style (자식 -> 부모 상속 체인, 순환 방지)
        if (!styleName.empty())
        {
            std::unordered_set<std::string> visited;
            std::string currentStyleName(styleName);
            for (std::size_t depth = 0; depth < MaxStyleInheritanceDepth && !currentStyleName.empty(); ++depth)
            {
                if (!visited.insert(currentStyleName).second)
                    break;

                const auto styleIt = m_Styles.find(currentStyleName);
                if (styleIt == m_Styles.end())
                    break;

                const UIStyle& style = styleIt->second;

                if (const auto propIt = style.properties.find(keyStr);
                    propIt != style.properties.end() && propIt->second.type == expectedType)
                    return propIt->second;

                if (const auto bindIt = style.tokenBindings.find(keyStr); bindIt != style.tokenBindings.end())
                {
                    const auto tokIt = m_Tokens.find(bindIt->second);
                    if (tokIt != m_Tokens.end() && tokIt->second.type == expectedType)
                        return tokIt->second;
                }

                currentStyleName = style.parentStyleName;
            }
        }

        // 3. Theme Token 직접 조회
        if (const auto tokIt = m_Tokens.find(keyStr);
            tokIt != m_Tokens.end() && tokIt->second.type == expectedType)
            return tokIt->second;

        return std::nullopt;
    }

    glm::vec4 UITheme::ResolveColor(std::string_view propertyKey, std::string_view styleName,
        const UIStyleLocalOverrides* localOverrides, const glm::vec4& defaultValue) const
    {
        const auto resolved = ResolveValue(propertyKey, EUIThemeTokenType::Color, styleName, localOverrides);
        return resolved.has_value() ? resolved->colorValue : defaultValue;
    }

    float UITheme::ResolveFloat(std::string_view propertyKey, std::string_view styleName,
        const UIStyleLocalOverrides* localOverrides, float defaultValue) const
    {
        const auto resolved = ResolveValue(propertyKey, EUIThemeTokenType::Float, styleName, localOverrides);
        return resolved.has_value() ? resolved->floatValue : defaultValue;
    }

    float UITheme::ResolveFontSize(std::string_view propertyKey, std::string_view styleName,
        const UIStyleLocalOverrides* localOverrides, float defaultValue, float accessibilityTextScale) const
    {
        const auto resolved = ResolveValue(propertyKey, EUIThemeTokenType::FontSize, styleName, localOverrides);
        const float baseSize = resolved.has_value() ? resolved->floatValue : defaultValue;
        const float scale = (std::isfinite(accessibilityTextScale) && accessibilityTextScale > 0.0f)
            ? accessibilityTextScale
            : 1.0f;
        return baseSize * scale;
    }

    void UITheme::ApplyHotReload(const UITheme& replacement)
    {
        m_Tokens = replacement.m_Tokens;
        m_Styles = replacement.m_Styles;
        ++m_Version;
    }

    void UITheme::Clear()
    {
        m_Tokens.clear();
        m_Styles.clear();
        ++m_Version;
    }
}
