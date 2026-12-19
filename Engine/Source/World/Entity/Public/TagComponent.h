#pragma once

#include "GameplayTag.h"
#include "Unicode.h"

#include <reflection/Annotations.h>

#include <string>
#include <string_view>
#include <unordered_set>

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_TAG"), CATEGORY("CATEGORY_CORE"))
    struct TagComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_TAGS"))
        std::unordered_set<std::wstring> tags;

        // 기존 평탄 태그와 계층 태그("State.Debuff.Stun" -> "State.Debuff", "State")를 모두 매칭한다.
        // exact=true이면 정확 일치만 허용한다.
        [[nodiscard]] bool HasTag(std::wstring_view canonicalTag, bool exact = false) const
        {
            if (canonicalTag.empty())
                return false;

            if (tags.contains(std::wstring(canonicalTag)))
                return true;

            if (exact)
                return false;

            for (const std::wstring& storedTag : tags)
            {
                if (storedTag.size() > canonicalTag.size()
                    && storedTag.starts_with(canonicalTag)
                    && storedTag[canonicalTag.size()] == L'.')
                {
                    return true;
                }
            }

            return false;
        }

        [[nodiscard]] bool HasTag(std::string_view canonicalTag, bool exact = false) const
        {
            if (canonicalTag.empty())
                return false;

            std::wstring wideTag;
            if (!Unicode::TryUtf8ToWide(canonicalTag, wideTag))
                return false;

            return HasTag(std::wstring_view(wideTag), exact);
        }

        [[nodiscard]] bool HasTag(const GameplayTag& tag, bool exact = false) const
        {
            if (!tag.IsValid())
                return false;

            return HasTag(tag.GetName(), exact);
        }
    };
}