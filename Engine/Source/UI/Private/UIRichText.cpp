#include "Engine_Includes.h"
#include "UIRichText.h"

#include <cctype>
#include <cstdint>

namespace Engine
{
    namespace
    {
        int HexDigitValue(char ch) noexcept
        {
            if (ch >= '0' && ch <= '9')
                return ch - '0';
            if (ch >= 'a' && ch <= 'f')
                return 10 + (ch - 'a');
            if (ch >= 'A' && ch <= 'F')
                return 10 + (ch - 'A');
            return -1;
        }

        bool IsValidIconName(std::string_view name) noexcept
        {
            if (name.empty())
                return false;
            for (const char ch : name)
            {
                const unsigned char uch = static_cast<unsigned char>(ch);
                const bool ok = std::isalnum(uch) != 0 || ch == '_' || ch == '-' || ch == '.' || ch == '/';
                if (!ok)
                    return false;
            }
            return true;
        }

        void AppendTextChar(std::vector<RichTextSpan>& spans, char ch, const glm::vec4& color, bool bold)
        {
            if (!spans.empty() && !spans.back().isIcon && spans.back().color == color && spans.back().bold == bold)
            {
                spans.back().text.push_back(ch);
                return;
            }

            RichTextSpan span;
            span.text.push_back(ch);
            span.color = color;
            span.bold = bold;
            spans.push_back(std::move(span));
        }

        void AppendTextString(std::vector<RichTextSpan>& spans, std::string_view text, const glm::vec4& color, bool bold)
        {
            if (text.empty())
                return;
            if (!spans.empty() && !spans.back().isIcon && spans.back().color == color && spans.back().bold == bold)
            {
                spans.back().text.append(text);
                return;
            }

            RichTextSpan span;
            span.text.assign(text);
            span.color = color;
            span.bold = bold;
            spans.push_back(std::move(span));
        }
    }

    bool UIRichTextParser::TryParseHexColor(std::string_view hex, glm::vec4& outColor) noexcept
    {
        if (hex.empty() || hex[0] != '#')
            return false;
        const std::size_t digits = hex.size() - 1;
        if (digits != 6 && digits != 8)
            return false;

        auto parseByte = [&](std::size_t offset, float& outChannel) -> bool {
            const int hi = HexDigitValue(hex[offset]);
            const int lo = HexDigitValue(hex[offset + 1]);
            if (hi < 0 || lo < 0)
                return false;
            outChannel = static_cast<float>((hi << 4) | lo) / 255.0f;
            return true;
        };

        glm::vec4 parsed{ 1.0f };
        if (!parseByte(1, parsed.r) || !parseByte(3, parsed.g) || !parseByte(5, parsed.b))
            return false;
        if (digits == 8)
        {
            if (!parseByte(7, parsed.a))
                return false;
        }
        else
        {
            parsed.a = 1.0f;
        }

        outColor = parsed;
        return true;
    }

    RichTextParseResult UIRichTextParser::Parse(std::string_view markup, const glm::vec4& defaultColor)
    {
        RichTextParseResult result{};
        std::vector<glm::vec4> colorStack;
        colorStack.reserve(8);
        std::size_t boldDepth = 0;

        auto currentColor = [&]() -> const glm::vec4& {
            return colorStack.empty() ? defaultColor : colorStack.back();
        };

        std::size_t i = 0;
        const std::size_t len = markup.size();
        while (i < len)
        {
            const char ch = markup[i];

            // 이스케이프 처리: \<, \>, \\ .
            if (ch == '\\' && i + 1 < len)
            {
                const char next = markup[i + 1];
                if (next == '<' || next == '>' || next == '\\')
                {
                    AppendTextChar(result.spans, next, currentColor(), boldDepth > 0);
                    i += 2;
                    continue;
                }
            }

            if (ch != '<')
            {
                AppendTextChar(result.spans, ch, currentColor(), boldDepth > 0);
                ++i;
                continue;
            }

            // 닫는 '>' 탐색. 중간에 '<'가 먼저 나오면 현재 '<'만 literal 폴백한다.
            const std::size_t closePos = markup.find('>', i + 1);
            const std::size_t nextOpenPos = markup.find('<', i + 1);
            if (closePos == std::string_view::npos ||
                (nextOpenPos != std::string_view::npos && nextOpenPos < closePos))
            {
                result.hadFallback = true;
                AppendTextChar(result.spans, '<', currentColor(), boldDepth > 0);
                ++i;
                continue;
            }

            const std::string_view tagContent = markup.substr(i + 1, closePos - (i + 1));
            const std::string_view rawTag = markup.substr(i, closePos - i + 1);

            if (tagContent == "b")
            {
                if (boldDepth < MaxNestingDepth)
                {
                    ++boldDepth;
                    i = closePos + 1;
                    continue;
                }
            }
            else if (tagContent == "/b")
            {
                if (boldDepth > 0)
                {
                    --boldDepth;
                    i = closePos + 1;
                    continue;
                }
            }
            else if (tagContent.starts_with("color="))
            {
                glm::vec4 parsedColor{ 1.0f };
                if (colorStack.size() < MaxNestingDepth && TryParseHexColor(tagContent.substr(6), parsedColor))
                {
                    colorStack.push_back(parsedColor);
                    i = closePos + 1;
                    continue;
                }
            }
            else if (tagContent == "/color")
            {
                if (!colorStack.empty())
                {
                    colorStack.pop_back();
                    i = closePos + 1;
                    continue;
                }
            }
            else if (tagContent.starts_with("icon=") && tagContent.ends_with("/") && tagContent.size() > 6)
            {
                const std::string_view iconName = tagContent.substr(5, tagContent.size() - 6);
                if (IsValidIconName(iconName))
                {
                    RichTextSpan iconSpan;
                    iconSpan.color = currentColor();
                    iconSpan.bold = boldDepth > 0;
                    iconSpan.isIcon = true;
                    iconSpan.iconName.assign(iconName);
                    result.spans.push_back(std::move(iconSpan));
                    i = closePos + 1;
                    continue;
                }
            }

            // 잘못되거나 지원하지 않는 태그는 literal 폴백
            result.hadFallback = true;
            AppendTextString(result.spans, rawTag, currentColor(), boldDepth > 0);
            i = closePos + 1;
        }

        return result;
    }

    std::string UIRichTextParser::StripMarkup(std::string_view markup)
    {
        const RichTextParseResult parsed = Parse(markup);
        std::string plain;
        for (const auto& span : parsed.spans)
        {
            if (!span.isIcon)
                plain.append(span.text);
        }
        return plain;
    }
}
