#pragma once

#include "Engine_API.h"
#include <glm/glm.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
    struct RichTextSpan
    {
        std::string text;
        glm::vec4 color{ 1.0f };
        bool bold = false;
        bool isIcon = false;
        std::string iconName;

        bool operator==(const RichTextSpan&) const = default;
    };

    struct RichTextParseResult
    {
        std::vector<RichTextSpan> spans;
        bool hadFallback = false;
    };

    class ENGINE_API UIRichTextParser
    {
    public:
        static constexpr std::size_t MaxNestingDepth = 32;

        // 지원 마크업: <color=#RRGGBB>...</color>, <color=#RRGGBBAA>...</color>, <b>...</b>, <icon=name/>, 이스케이프 \< \> \\.
        // 잘못되거나 지원하지 않는 태그는 크래시 없이 literal 텍스트로 폴백한다.
        [[nodiscard]] static RichTextParseResult Parse(std::string_view markup,
            const glm::vec4& defaultColor = glm::vec4(1.0f));

        [[nodiscard]] static std::string StripMarkup(std::string_view markup);
        [[nodiscard]] static bool TryParseHexColor(std::string_view hex, glm::vec4& outColor) noexcept;
    };
}
