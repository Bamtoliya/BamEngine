#pragma once

#include "AssetId.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace Editor
{
    enum class AssetIdentityMetadataResult
    {
        Success,
        InvalidFormat,
        UnsupportedVersion,
        InvalidId,
        InvalidPath,
        AlreadyExists,
        IoError,
        CleanupFailed,
        UnsupportedPlatform
    };

    [[nodiscard]] bool IsAssetIdentityMetadataPath(const std::filesystem::path& path);
    [[nodiscard]] std::optional<std::filesystem::path> GetAssetIdentityMetadataPath(const std::filesystem::path& assetPath);
    [[nodiscard]] AssetIdentityMetadataResult EncodeAssetIdentityMetadata(const Engine::AssetId& id, std::string& outText);
    [[nodiscard]] AssetIdentityMetadataResult DecodeAssetIdentityMetadata(std::string_view text, Engine::AssetId& outId);
    [[nodiscard]] AssetIdentityMetadataResult ReadAssetIdentityMetadataFile(const std::filesystem::path& root,
        const std::filesystem::path& assetPath, Engine::AssetId& outId, std::error_code& outError);
    [[nodiscard]] AssetIdentityMetadataResult CreateAssetIdentityMetadataFile(const std::filesystem::path& root,
        const std::filesystem::path& assetPath, const Engine::AssetId& id, std::error_code& outError,
        std::filesystem::path& outRecoveryPath);

    // 메타데이터가 없을 때만 새 ID를 발급한다. 기존 파일이 손상됐으면 덮어쓰지 않고 오류를 반환한다.
    [[nodiscard]] AssetIdentityMetadataResult EnsureAssetIdentityMetadataFile(const std::filesystem::path& root,
        const std::filesystem::path& assetPath, Engine::AssetId& outId, bool& outCreated, std::error_code& outError);

    struct AssetIdentityIssueSummary
    {
        std::size_t Issued = 0;
        std::size_t Existing = 0;
        std::size_t Failed = 0;
    };

    // 파일이면 그 파일을, 폴더면 하위의 `.bam*` 확장자 파일을 순회해 ID가 없는 항목에만 발급한다.
    // 심볼릭 링크와 재분석 지점은 따라가지 않는다.
    AssetIdentityIssueSummary IssueAssetIdentities(const std::filesystem::path& root, const std::filesystem::path& path);
}
