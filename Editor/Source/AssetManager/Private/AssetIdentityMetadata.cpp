#include "AssetIdentityMetadata.h"
#include "PlatformPath.h"

#include <utility>

namespace Editor
{
    namespace
    {
        constexpr std::string_view metadataPrefix = "BamAssetId ";
        constexpr std::string_view metadataHeader = "BamAssetId 1\n";
    }

    bool IsAssetIdentityMetadataPath(const std::filesystem::path& path)
    {
        return Engine::PlatformPath::IsSamePath(path.extension(), ".bamassetid");
    }

    std::optional<std::filesystem::path> GetAssetIdentityMetadataPath(const std::filesystem::path& assetPath)
    {
        const auto filename = assetPath.filename();
        if (assetPath.empty() || filename.empty() || filename == "." || filename == ".." ||
            IsAssetIdentityMetadataPath(assetPath))
            return std::nullopt;
        auto result = assetPath;
        result += ".bamassetid";
        return result;
    }

    AssetIdentityMetadataResult EnsureAssetIdentityMetadataFile(const std::filesystem::path& root,
        const std::filesystem::path& assetPath, Engine::AssetId& outId, bool& outCreated, std::error_code& outError)
    {
        outCreated = false;
        const auto read = ReadAssetIdentityMetadataFile(root, assetPath, outId, outError);
        if (read == AssetIdentityMetadataResult::Success)
            return read;
        // 2·3은 Windows의 FILE_NOT_FOUND·PATH_NOT_FOUND. 메타데이터 자체가 없을 때만 발급한다.
        const bool missing = read == AssetIdentityMetadataResult::IoError &&
            outError.category() == std::system_category() && (outError.value() == 2 || outError.value() == 3);
        if (!missing)
            return read;

        Engine::AssetId id;
        if (!Engine::AssetId::Generate(id, outError))
            return AssetIdentityMetadataResult::IoError;
        std::filesystem::path recovery;
        const auto created = CreateAssetIdentityMetadataFile(root, assetPath, id, outError, recovery);
        if (created == AssetIdentityMetadataResult::AlreadyExists)
            return ReadAssetIdentityMetadataFile(root, assetPath, outId, outError);
        if (created != AssetIdentityMetadataResult::Success)
            return created;
        outId = id;
        outCreated = true;
        return created;
    }

    AssetIdentityIssueSummary IssueAssetIdentities(const std::filesystem::path& root, const std::filesystem::path& path)
    {
        namespace fs = std::filesystem;
        AssetIdentityIssueSummary summary;
        const auto issue = [&](const fs::path& file)
        {
            Engine::AssetId id;
            bool created = false;
            std::error_code error;
            if (EnsureAssetIdentityMetadataFile(root, file, id, created, error) != AssetIdentityMetadataResult::Success)
                ++summary.Failed;
            else if (created)
                ++summary.Issued;
            else
                ++summary.Existing;
        };
        const auto isAssetFile = [](const fs::path& file)
        {
            if (IsAssetIdentityMetadataPath(file))
                return false;
            const auto extension = file.extension().string();
            return extension.size() > 4 && Engine::PlatformPath::IsSamePath(extension.substr(0, 4), ".bam");
        };

        std::error_code error;
        const auto status = fs::symlink_status(path, error);
        if (error)
        {
            ++summary.Failed;
            return summary;
        }
        if (fs::is_regular_file(status))
        {
            if (!IsAssetIdentityMetadataPath(path))
                issue(path);
        }
        else if (fs::is_directory(status))
        {
            fs::recursive_directory_iterator iterator(path, fs::directory_options::skip_permission_denied, error);
            const fs::recursive_directory_iterator end;
            for (; !error && iterator != end; iterator.increment(error))
            {
                if (iterator->is_regular_file(error) && !error && isAssetFile(iterator->path()))
                    issue(iterator->path());
                error.clear();
            }
            if (error)
                ++summary.Failed;
        }
        return summary;
    }

    AssetIdentityMetadataResult EncodeAssetIdentityMetadata(const Engine::AssetId& id, std::string& outText)
    {
        if (!id.IsValid())
            return AssetIdentityMetadataResult::InvalidId;
        std::string result(metadataHeader);
        result += id.ToString();
        result += '\n';
        outText = std::move(result);
        return AssetIdentityMetadataResult::Success;
    }

    AssetIdentityMetadataResult DecodeAssetIdentityMetadata(std::string_view text, Engine::AssetId& outId)
    {
        const auto headerEnd = text.find('\n');
        if (headerEnd == std::string_view::npos || !text.starts_with(metadataPrefix))
            return AssetIdentityMetadataResult::InvalidFormat;
        const auto version = text.substr(metadataPrefix.size(), headerEnd - metadataPrefix.size());
        if (version.empty() || version.find_first_not_of("0123456789") != std::string_view::npos)
            return AssetIdentityMetadataResult::InvalidFormat;
        if (version != "1")
            return AssetIdentityMetadataResult::UnsupportedVersion;

        text.remove_prefix(headerEnd + 1);
        if (text.size() != 37 || text.back() != '\n')
            return AssetIdentityMetadataResult::InvalidFormat;
        Engine::AssetId candidate;
        if (!Engine::AssetId::TryParse(text.substr(0, 36), candidate))
            return AssetIdentityMetadataResult::InvalidId;
        outId = candidate;
        return AssetIdentityMetadataResult::Success;
    }
}
