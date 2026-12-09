#pragma once

#include "Engine_API.h"

#include <expected>
#include <filesystem>
#include <system_error>
#include <vector>

namespace Engine
{
    enum class ResourceBundleFileErrorCode
    {
        InvalidPath,
        AlreadyLocked,
        OpenFailed,
        ReparsePoint,
        HardLink,
        WrongFileType,
        UnsupportedPlatform
    };

    struct ResourceBundleFileError
    {
        ResourceBundleFileErrorCode Code;
        std::filesystem::path Path;
        std::error_code SystemError;
    };

    class ENGINE_API ResourceBundleFileGuard
    {
    public:
        ResourceBundleFileGuard() = default;
        ~ResourceBundleFileGuard();
        ResourceBundleFileGuard(const ResourceBundleFileGuard&) = delete;
        ResourceBundleFileGuard& operator=(const ResourceBundleFileGuard&) = delete;
        ResourceBundleFileGuard(ResourceBundleFileGuard&&) = delete;
        ResourceBundleFileGuard& operator=(ResourceBundleFileGuard&&) = delete;

        // Existing, normalized disk paths only. Keep the guard alive until the file read finishes.
        [[nodiscard]] std::expected<void, ResourceBundleFileError> Lock(
            const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath,
            const std::filesystem::path& targetPath);

    private:
        void Release() noexcept;
        std::vector<void*> m_Handles;
    };
}
