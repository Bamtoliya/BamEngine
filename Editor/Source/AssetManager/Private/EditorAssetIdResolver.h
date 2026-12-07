#pragma once

#include "AssetIdResolver.h"
#include "AssetIdentityIndex.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <unordered_map>

namespace Editor
{
	class EditorAssetIdResolver final : public Engine::IAssetIdResolver
	{
	public:
		EditorAssetIdResolver(const AssetIdentityIndex& index,
			std::function<bool(const std::filesystem::path&)> rebuildIndex);

		[[nodiscard]] Engine::AssetIdLookup FindPath(const Engine::AssetId& id, std::wstring& outUri) override;
		[[nodiscard]] bool FindId(const std::wstring& uriOrPath, Engine::AssetId& outId) override;
		[[nodiscard]] Engine::AssetIdLookup LookupId(const std::wstring& uriOrPath, Engine::AssetId& outId) override;
		[[nodiscard]] bool IsIndexReady() const noexcept { return m_IndexReady; }
		void SetAssetRoot(const std::filesystem::path& root);
		void NotifyIndexRebuilt(const std::filesystem::path& root);
		void RemapPaths(const std::vector<Engine::FilePathChange>& changes);

	private:
		struct CachedId
		{
			Engine::AssetId Id;
			std::filesystem::file_time_type MetadataWriteTime;
		};

		[[nodiscard]] bool TryRebuildIndex();
		[[nodiscard]] Engine::AssetIdLookup FindIndexedPath(const Engine::AssetId& id,
			std::wstring& outUri, bool& outStale) const;
		[[nodiscard]] bool IsCurrentMetadata(const std::filesystem::path& assetPath,
			const Engine::AssetId& expectedId) const;
		[[nodiscard]] bool ResolveProjectAssetPath(const std::wstring& uriOrPath,
			std::filesystem::path& outPath) const;

		const AssetIdentityIndex& m_Index;
		std::function<bool(const std::filesystem::path&)> m_RebuildIndex;
		std::filesystem::path m_AssetRoot;
		std::unordered_map<std::wstring, CachedId> m_PathToId;
		std::chrono::steady_clock::time_point m_LastRebuildAttempt{};
		bool m_HasRebuildAttempt = false;
		bool m_IndexReady = false;
	};
}
