#include "ResourceBundlePath.h"

#include "PlatformPath.h"
#include "ResourceReference.h"

namespace Engine
{
    namespace
    {
        using Path = std::filesystem::path;
        using PathResult = std::expected<Path, ResourceBundlePathError>;

        Path NormalizeAbsolutePath(const Path& path)
        {
            if (path.empty() || !path.is_absolute())
                return {};

            auto normalized = PlatformPath::Normalize(path);
            while (normalized != normalized.root_path() && normalized.filename().empty())
                normalized = normalized.parent_path();
            return normalized;
        }

        bool IsDescendant(const Path& path, const Path& root)
        {
            auto pathIt = path.begin();
            auto rootIt = root.begin();
            while (pathIt != path.end() && rootIt != root.end() && PlatformPath::IsSamePath(*pathIt, *rootIt))
            {
                ++pathIt;
                ++rootIt;
            }
            return rootIt == root.end() && pathIt != path.end();
        }

        bool HasInvalidRelativeCharacters(const Path& path)
        {
            const auto& text = path.native();
            return text.find(Path::value_type(':')) != text.npos || text.find(Path::value_type('\0')) != text.npos;
        }

        PathResult ValidateDocument(const Path& bundleRoot, const Path& documentPath)
        {
            const auto root = NormalizeAbsolutePath(bundleRoot);
            const auto document = NormalizeAbsolutePath(documentPath);
            if (root.empty() || document.empty() || !document.has_filename())
                return std::unexpected(ResourceBundlePathError::InvalidPath);
            if (!IsDescendant(document, root))
                return std::unexpected(ResourceBundlePathError::OutsideBundle);
            return document;
        }
    }

    std::expected<void, ResourceBundlePathError> ValidateResourceBundleRelativePath(
        const std::filesystem::path& relativePath)
    {
        if (relativePath.empty() || !relativePath.has_filename() ||
            relativePath.filename() == "." || relativePath.filename() == "..")
            return std::unexpected(ResourceBundlePathError::InvalidPath);
        const auto normalized = PlatformPath::Normalize(relativePath);
        if (normalized.has_root_name() || normalized.has_root_directory())
            return std::unexpected(ResourceBundlePathError::NotRelative);
        if (!normalized.has_filename() || normalized.filename() == "." || normalized.filename() == "..")
            return std::unexpected(ResourceBundlePathError::InvalidPath);
        if (HasInvalidRelativeCharacters(relativePath))
            return std::unexpected(ResourceBundlePathError::InvalidPath);
        return {};
    }

    std::expected<std::filesystem::path, ResourceBundlePathError> MakeResourceBundlePath(
        const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath,
        const std::filesystem::path& targetPath)
    {
        const auto document = ValidateDocument(bundleRoot, documentPath);
        if (!document)
            return std::unexpected(document.error());

        const auto root = NormalizeAbsolutePath(bundleRoot);
        const auto target = NormalizeAbsolutePath(targetPath);
        if (target.empty() || !target.has_filename())
            return std::unexpected(ResourceBundlePathError::InvalidPath);
        if (!IsDescendant(target, root))
            return std::unexpected(ResourceBundlePathError::OutsideBundle);

        const auto directory = document->parent_path();
        auto sourceIt = directory.begin();
        auto targetIt = target.begin();
        while (sourceIt != directory.end() && targetIt != target.end() && PlatformPath::IsSamePath(*sourceIt, *targetIt))
        {
            ++sourceIt;
            ++targetIt;
        }

        Path relative;
        for (; sourceIt != directory.end(); ++sourceIt)
            relative /= "..";
        for (; targetIt != target.end(); ++targetIt)
            relative /= *targetIt;
        if (const auto valid = ValidateResourceBundleRelativePath(relative); !valid)
            return std::unexpected(valid.error());
        return relative;
    }

    std::expected<std::filesystem::path, ResourceBundlePathError> ResolveResourceBundlePath(
        const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath,
        const std::filesystem::path& relativePath)
    {
        const auto document = ValidateDocument(bundleRoot, documentPath);
        if (!document)
            return std::unexpected(document.error());
        if (const auto valid = ValidateResourceBundleRelativePath(relativePath); !valid)
            return std::unexpected(valid.error());
        const auto normalizedRelative = PlatformPath::Normalize(relativePath);

        const auto root = NormalizeAbsolutePath(bundleRoot);
        const auto target = PlatformPath::Normalize(document->parent_path() / normalizedRelative);
        if (!target.has_filename())
            return std::unexpected(ResourceBundlePathError::InvalidPath);
        if (!IsDescendant(target, root))
            return std::unexpected(ResourceBundlePathError::OutsideBundle);
        return target;
    }

    std::expected<std::size_t, ResourceBundlePathError> GetResourceBundleRootDepth(
        const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath)
    {
        const auto document = ValidateDocument(bundleRoot, documentPath);
        if (!document)
            return std::unexpected(document.error());

        const auto root = NormalizeAbsolutePath(bundleRoot);
        auto current = document->parent_path();
        std::size_t depth = 0;
        while (!PlatformPath::IsSamePath(current, root))
        {
            current = current.parent_path();
            ++depth;
        }
        return depth;
    }

    std::expected<std::filesystem::path, ResourceBundlePathError> ResolveResourceBundleRoot(
        const std::filesystem::path& allowedRoot, const std::filesystem::path& documentPath, std::size_t depth)
    {
        const auto document = ValidateDocument(allowedRoot, documentPath);
        if (!document)
            return std::unexpected(document.error());

        const auto limit = NormalizeAbsolutePath(allowedRoot);
        auto root = document->parent_path();
        while (depth > 0)
        {
            if (PlatformPath::IsSamePath(root, limit))
                return std::unexpected(ResourceBundlePathError::OutsideBundle);
            root = root.parent_path();
            --depth;
        }
        return root;
    }

    std::expected<bool, ResourceBundlePathError> DoesResourceBundleReferenceSurviveMove(
        const std::filesystem::path& allowedRoot, const std::filesystem::path& documentPath, std::size_t rootDepth,
        const std::filesystem::path& relativePath, const std::vector<FilePathChange>& moves)
    {
        const auto root = ResolveResourceBundleRoot(allowedRoot, documentPath, rootDepth);
        if (!root) return std::unexpected(root.error());
        const auto target = ResolveResourceBundlePath(*root, documentPath, relativePath);
        if (!target) return std::unexpected(target.error());

        const auto movedDocument = PlatformPath::RemapFilePath(documentPath, moves);
        const auto movedTarget = PlatformPath::RemapFilePath(*target, moves);
        const auto movedRoot = ResolveResourceBundleRoot(allowedRoot, movedDocument, rootDepth);
        if (!movedRoot) return false;
        const auto resolvedTarget = ResolveResourceBundlePath(*movedRoot, movedDocument, relativePath);
        return resolvedTarget && PlatformPath::IsSamePath(*resolvedTarget, movedTarget);
    }

    ResourceArchiveContext MakeResourceReadContext(const std::filesystem::path& documentPath)
    {
        if (documentPath.empty())
            return {};
        std::error_code error;
        auto document = documentPath.is_absolute() ? documentPath : std::filesystem::absolute(documentPath, error);
        if (error || document.empty())
            return { documentPath, {} };

        for (const auto& root : { PlatformPath::GetProjectAssetRoot(), PlatformPath::GetEngineResourceRoot() })
        {
            if (GetResourceBundleRootDepth(root, document))
                return { document, PlatformPath::Normalize(root) };
        }
        std::filesystem::path bestMount;
        std::size_t bestDepth = 0;
        for (const auto& mount : PlatformPath::GetContentMounts())
        {
            const auto depth = GetResourceBundleRootDepth(mount.RootPath, document);
            if (depth && (bestMount.empty() || *depth < bestDepth))
            {
                bestMount = PlatformPath::Normalize(mount.RootPath);
                bestDepth = *depth;
            }
        }
        return { document, bestMount };
    }
}
