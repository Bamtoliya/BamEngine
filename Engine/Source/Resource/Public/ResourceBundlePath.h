#pragma once

#include "Engine_API.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <vector>

namespace Engine
{
    struct FilePathChange;
    enum class ResourceBundlePathError
    {
        InvalidPath,
        NotRelative,
        OutsideBundle
    };

    ENGINE_API std::expected<void, ResourceBundlePathError> ValidateResourceBundleRelativePath(
        const std::filesystem::path& relativePath);

    // Lexical paths only; callers must separately validate filesystem links and the bundle root.
    ENGINE_API std::expected<std::filesystem::path, ResourceBundlePathError> MakeResourceBundlePath(
        const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath,
        const std::filesystem::path& targetPath);

    ENGINE_API std::expected<std::filesystem::path, ResourceBundlePathError> ResolveResourceBundlePath(
        const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath,
        const std::filesystem::path& relativePath);

    // The allowed root must come from the caller, not from the serialized reference.
    ENGINE_API std::expected<std::size_t, ResourceBundlePathError> GetResourceBundleRootDepth(
        const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath);

    ENGINE_API std::expected<std::filesystem::path, ResourceBundlePathError> ResolveResourceBundleRoot(
        const std::filesystem::path& allowedRoot, const std::filesystem::path& documentPath, std::size_t depth);

    // Checks lexical reference preservation only; callers must separately validate file identity and links.
    ENGINE_API std::expected<bool, ResourceBundlePathError> DoesResourceBundleReferenceSurviveMove(
        const std::filesystem::path& allowedRoot, const std::filesystem::path& documentPath, std::size_t rootDepth,
        const std::filesystem::path& relativePath, const std::vector<FilePathChange>& moves);
}
