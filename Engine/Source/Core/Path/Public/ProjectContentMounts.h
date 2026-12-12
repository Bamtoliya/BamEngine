#pragma once

#include "PlatformPath.h"
#include <string_view>

namespace Engine
{
    // The address identifies one project session. A newer registration can temporarily hide an alias.
    class ProjectContentMounts final
    {
    public:
        ProjectContentMounts() = default;
        ~ProjectContentMounts() { Clear(); }
        ProjectContentMounts(const ProjectContentMounts&) = delete;
        ProjectContentMounts& operator=(const ProjectContentMounts&) = delete;

        static ENGINE_API bool IsValidAlias(std::string_view name);
        ENGINE_API void Replace(const std::vector<ContentMountDesc>& mounts);
        ENGINE_API void Clear();
    };
}
