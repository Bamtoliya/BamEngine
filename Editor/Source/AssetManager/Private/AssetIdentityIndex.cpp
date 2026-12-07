#include "AssetIdentityIndex.h"

#include <utility>

namespace Editor
{
    AssetIdentityIndex::AddResult AssetIdentityIndex::Add(const Engine::AssetId& id, const std::filesystem::path& assetPath)
    {
        if (!id.IsValid())
            return AddResult::InvalidId;
        auto& paths = m_Paths[id.ToString()];
        paths.push_back(assetPath);
        if (paths.size() == 1)
            return AddResult::Added;
        if (paths.size() == 2)
            ++m_DuplicateCount;
        return AddResult::Duplicate;
    }

    const std::filesystem::path* AssetIdentityIndex::Find(const Engine::AssetId& id) const
    {
        const auto* paths = FindAll(id);
        return paths && paths->size() == 1 ? &paths->front() : nullptr;
    }

    const std::vector<std::filesystem::path>* AssetIdentityIndex::FindAll(const Engine::AssetId& id) const
    {
        if (!id.IsValid())
            return nullptr;
        const auto found = m_Paths.find(id.ToString());
        return found == m_Paths.end() ? nullptr : &found->second;
    }

    void AssetIdentityIndex::RemapPaths(const std::vector<Engine::FilePathChange>& changes)
    {
        if (changes.empty())
            return;
        for (auto& [id, paths] : m_Paths)
        {
            static_cast<void>(id);
            for (auto& path : paths)
                path = Engine::PlatformPath::RemapFilePath(path, changes);
        }
    }

    void AssetIdentityIndex::Clear()
    {
        m_Paths.clear();
        m_DuplicateCount = 0;
    }

    bool RebuildAssetIdentityIndex(const std::filesystem::path& root, AssetIdentityIndex& index,
        std::vector<AssetIdentityIssue>& issues, std::error_code& outError)
    {
        namespace fs = std::filesystem;
        outError.clear();
        issues.clear();
        AssetIdentityIndex rebuilt;

        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, outError);
        if (outError)
            return false;
        for (const fs::recursive_directory_iterator end; it != end; it.increment(outError))
        {
            if (outError)
                return false;
            std::error_code statusError;
            const auto& metadataPath = it->path();
            if (!IsAssetIdentityMetadataPath(metadataPath) || !it->is_regular_file(statusError))
                continue;

            auto assetPath = metadataPath;
            assetPath.replace_extension();
            AssetIdentityIssue issue;
            issue.MetadataPath = metadataPath;
            if (!fs::exists(assetPath, statusError))
            {
                issue.Kind = AssetIdentityIssueKind::OrphanMetadata;
                issues.push_back(std::move(issue));
                continue;
            }

            Engine::AssetId id;
            issue.Result = ReadAssetIdentityMetadataFile(root, assetPath, id, issue.Error);
            if (issue.Result == AssetIdentityMetadataResult::Success)
            {
                rebuilt.Add(id, assetPath);
                continue;
            }
            issue.Kind = issue.Error ? AssetIdentityIssueKind::ReadFailed : AssetIdentityIssueKind::InvalidMetadata;
            issues.push_back(std::move(issue));
        }
        index = std::move(rebuilt);
        return true;
    }
}
