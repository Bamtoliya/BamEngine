#pragma once

#include "AssetIdentityMetadata.h"
#include "PlatformPath.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace Editor
{
    enum class AssetIdentityIssueKind
    {
        ReadFailed,
        InvalidMetadata,
        OrphanMetadata
    };

    struct AssetIdentityIssue
    {
        AssetIdentityIssueKind Kind = AssetIdentityIssueKind::ReadFailed;
        std::filesystem::path MetadataPath;
        AssetIdentityMetadataResult Result = AssetIdentityMetadataResult::Success;
        std::error_code Error;
    };

    // ID -> 에셋 경로 색인. 같은 ID가 둘 이상이면 한쪽을 고르지 않고 모호한 상태로 유지한다.
    class AssetIdentityIndex
    {
    public:
        enum class AddResult { Added, Duplicate, InvalidId };

        AddResult Add(const Engine::AssetId& id, const std::filesystem::path& assetPath);
        // ID가 없거나 중복이면 nullptr.
        [[nodiscard]] const std::filesystem::path* Find(const Engine::AssetId& id) const;
        [[nodiscard]] const std::vector<std::filesystem::path>* FindAll(const Engine::AssetId& id) const;
        [[nodiscard]] std::size_t Size() const noexcept { return m_Paths.size(); }
        [[nodiscard]] std::size_t DuplicateCount() const noexcept { return m_DuplicateCount; }
        void RemapPaths(const std::vector<Engine::FilePathChange>& changes);
        void Clear();

    private:
        std::unordered_map<std::string, std::vector<std::filesystem::path>> m_Paths;
        std::size_t m_DuplicateCount = 0;
    };

    // root 아래의 .bamassetid 파일을 읽어 색인을 다시 만든다. 개별 파일의 문제는 issues에 모으고 계속 진행한다.
    // 순회 자체가 실패하면 false와 outError를 반환한다.
    [[nodiscard]] bool RebuildAssetIdentityIndex(const std::filesystem::path& root, AssetIdentityIndex& index,
        std::vector<AssetIdentityIssue>& issues, std::error_code& outError);
}
