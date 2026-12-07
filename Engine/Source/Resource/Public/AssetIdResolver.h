#pragma once

#include "AssetId.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Engine
{
    enum class AssetIdLookup
    {
        Found,
        NotFound,
        Ambiguous,
        // 색인이 없거나 준비되지 않은 상태. 구형 경로 폴백을 허용하는 유일한 경우다.
        NotReady
    };

    // 에셋 ID와 가상 URI·파일 경로를 연결한다. 에디터는 메타데이터 색인으로, Client는 배포 매니페스트로 구현한다.
    class ENGINE_API IAssetIdResolver
    {
    public:
        virtual ~IAssetIdResolver() = default;
        // ID가 가리키는 현재 에셋의 가상 URI를 찾는다. Found가 아니면 outUri는 바뀌지 않는다.
        [[nodiscard]] virtual AssetIdLookup FindPath(const AssetId& id, std::wstring& outUri) = 0;
        // 경로의 에셋 ID를 찾는다. ID가 없거나 읽을 수 없으면 false이며 outId는 바뀌지 않는다.
        [[nodiscard]] virtual bool FindId(const std::wstring& uriOrPath, AssetId& outId) = 0;
        // 경로의 에셋 ID 조회 결과(Found, NotFound, Ambiguous, NotReady)를 구분해 반환한다.
        [[nodiscard]] virtual AssetIdLookup LookupId(const std::wstring& uriOrPath, AssetId& outId)
        {
            return FindId(uriOrPath, outId) ? AssetIdLookup::Found : AssetIdLookup::NotFound;
        }
    };

    struct ManifestAssetIdEntry
    {
        std::string AssetId;
        std::string Uri;
    };

    // 배포 패키지(Config/AssetIdManifest.json)의 정적 ID->URI 매핑을 해석하는 Client/런타임용 리졸버.
    class ENGINE_API ManifestAssetIdResolver final : public IAssetIdResolver
    {
    public:
        void Clear() noexcept;
        [[nodiscard]] bool IsLoaded() const noexcept { return m_Loaded; }
        [[nodiscard]] size_t EntryCount() const noexcept { return m_IdToUri.size(); }

        [[nodiscard]] bool LoadFromJson(std::string_view jsonText);
        [[nodiscard]] bool LoadFromFile(const std::filesystem::path& filePath);
        [[nodiscard]] static bool EncodeJson(std::span<const ManifestAssetIdEntry> entries, std::string& outJson);

        [[nodiscard]] AssetIdLookup FindPath(const AssetId& id, std::wstring& outUri) override;
        [[nodiscard]] bool FindId(const std::wstring& uriOrPath, AssetId& outId) override;
        [[nodiscard]] AssetIdLookup LookupId(const std::wstring& uriOrPath, AssetId& outId) override;

    private:
        std::unordered_map<std::string, std::wstring> m_IdToUri;
        std::unordered_set<std::string> m_DuplicateIds;
        std::unordered_map<std::string, AssetId> m_NormalizedUriToId;
        bool m_Loaded = false;
    };

    // 등록은 메인 스레드에서 초기화·종료 때만 한다. nullptr이면 해제한다.
    ENGINE_API void SetAssetIdResolver(IAssetIdResolver* resolver) noexcept;
    [[nodiscard]] ENGINE_API IAssetIdResolver* GetAssetIdResolver() noexcept;

    struct AssetIdentityRuntimeHooks
    {
        bool (*IsIndexCleanFor)(const std::filesystem::path& root) = nullptr;
        bool (*RebuildIndex)(const std::filesystem::path& root) = nullptr;
        bool (*IsMigrationVerifiedFor)(const std::filesystem::path& root) = nullptr;
        void (*SetMigrationVerified)(const std::filesystem::path& root, bool verified) = nullptr;
        bool (*EnsureMetadata)(const std::filesystem::path& root, const std::filesystem::path& target,
            bool& outCreated) = nullptr;
    };

    ENGINE_API void SetAssetIdentityRuntimeHooks(const AssetIdentityRuntimeHooks* hooks) noexcept;
    [[nodiscard]] ENGINE_API AssetIdentityRuntimeHooks GetAssetIdentityRuntimeHooks() noexcept;
}
