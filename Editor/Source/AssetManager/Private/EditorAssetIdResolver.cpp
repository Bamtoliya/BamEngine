#include "EditorAssetIdResolver.h"

#include "AssetIdentityMetadata.h"
#include "PlatformPath.h"

#include <utility>

namespace Editor
{
	namespace
	{
		bool IsWithinRoot(const std::filesystem::path& rootPath, const std::filesystem::path& assetPath)
		{
			if (rootPath.empty() || assetPath.empty() || !rootPath.is_absolute() || !assetPath.is_absolute())
				return false;

			const auto root = Engine::PlatformPath::Normalize(rootPath);
			const auto asset = Engine::PlatformPath::Normalize(assetPath);
			auto rootPart = root.begin();
			auto assetPart = asset.begin();
			for (; rootPart != root.end() && assetPart != asset.end(); ++rootPart, ++assetPart)
			{
				if (!Engine::PlatformPath::IsSamePath(*rootPart, *assetPart))
					return false;
			}
			return rootPart == root.end();
		}
	}

	EditorAssetIdResolver::EditorAssetIdResolver(const AssetIdentityIndex& index,
		std::function<bool(const std::filesystem::path&)> rebuildIndex)
		: m_Index(index), m_RebuildIndex(std::move(rebuildIndex))
	{
	}

	void EditorAssetIdResolver::SetAssetRoot(const std::filesystem::path& root)
	{
		const auto normalizedRoot = Engine::PlatformPath::Normalize(root);
		if (Engine::PlatformPath::IsSamePath(m_AssetRoot, normalizedRoot))
			return;

		m_AssetRoot = normalizedRoot;
		m_PathToId.clear();
		m_IndexReady = false;
		m_HasRebuildAttempt = false;
	}

	void EditorAssetIdResolver::NotifyIndexRebuilt(const std::filesystem::path& root)
	{
		m_AssetRoot = Engine::PlatformPath::Normalize(root);
		m_PathToId.clear();
		m_IndexReady = true;
	}

	void EditorAssetIdResolver::RemapPaths(const std::vector<Engine::FilePathChange>& changes)
	{
		if (changes.empty() || m_PathToId.empty())
			return;
		std::unordered_map<std::wstring, CachedId> updated;
		updated.reserve(m_PathToId.size());
		for (const auto& [key, entry] : m_PathToId)
		{
			const auto remapped = Engine::PlatformPath::RemapFilePath(std::filesystem::path(key), changes);
			updated.insert_or_assign(remapped.generic_wstring(), entry);
		}
		m_PathToId = std::move(updated);
	}

	bool EditorAssetIdResolver::TryRebuildIndex()
	{
		if (m_AssetRoot.empty())
			return false;

		const auto now = std::chrono::steady_clock::now();
		constexpr auto rebuildInterval = std::chrono::seconds(1);
		if (m_HasRebuildAttempt && now - m_LastRebuildAttempt < rebuildInterval)
			return false;

		m_LastRebuildAttempt = now;
		m_HasRebuildAttempt = true;
		if (!m_RebuildIndex || !m_RebuildIndex(m_AssetRoot))
			return false;
		NotifyIndexRebuilt(m_AssetRoot);
		return true;
	}

	bool EditorAssetIdResolver::IsCurrentMetadata(const std::filesystem::path& assetPath,
		const Engine::AssetId& expectedId) const
	{
		Engine::AssetId actualId;
		std::error_code error;
		return Editor::ReadAssetIdentityMetadataFile(m_AssetRoot, assetPath, actualId, error) ==
			Editor::AssetIdentityMetadataResult::Success && actualId == expectedId;
	}

	Engine::AssetIdLookup EditorAssetIdResolver::FindIndexedPath(const Engine::AssetId& id,
		std::wstring& outUri, bool& outStale) const
	{
		outStale = false;
		const auto* paths = m_Index.FindAll(id);
		if (!paths)
			return Engine::AssetIdLookup::NotFound;

		std::size_t currentCount = 0;
		const std::filesystem::path* currentPath = nullptr;
		for (const auto& path : *paths)
		{
			if (!IsCurrentMetadata(path, id))
			{
				outStale = true;
				continue;
			}
			++currentCount;
			currentPath = &path;
		}

		if (outStale)
			return Engine::AssetIdLookup::NotFound;
		if (currentCount > 1)
			return Engine::AssetIdLookup::Ambiguous;
		if (currentCount == 0)
			return Engine::AssetIdLookup::NotFound;

		const auto uri = Engine::PlatformPath::ToVirtualUri(*currentPath);
		if (!Engine::PlatformPath::IsProjectUri(uri))
			return Engine::AssetIdLookup::NotFound;

		outUri = uri;
		return Engine::AssetIdLookup::Found;
	}

	Engine::AssetIdLookup EditorAssetIdResolver::FindPath(const Engine::AssetId& id, std::wstring& outUri)
	{
		if (!m_IndexReady)
		{
			if (!TryRebuildIndex())
				return Engine::AssetIdLookup::NotReady;
		}

		bool stale = false;
		auto result = FindIndexedPath(id, outUri, stale);
		if (result == Engine::AssetIdLookup::Found || result == Engine::AssetIdLookup::Ambiguous)
			return result;

		if (stale || result == Engine::AssetIdLookup::NotFound)
		{
			if (TryRebuildIndex())
			{
				result = FindIndexedPath(id, outUri, stale);
				if (result == Engine::AssetIdLookup::Found || result == Engine::AssetIdLookup::Ambiguous)
					return result;
			}
		}
		return Engine::AssetIdLookup::NotFound;
	}

	bool EditorAssetIdResolver::ResolveProjectAssetPath(const std::wstring& uriOrPath,
		std::filesystem::path& outPath) const
	{
		if (uriOrPath.empty())
			return false;

		const auto path = Engine::PlatformPath::ResolveUri(uriOrPath);
		if (!Engine::PlatformPath::IsProjectUri(Engine::PlatformPath::ToVirtualUri(path)) ||
			!IsWithinRoot(m_AssetRoot, path) || Editor::IsAssetIdentityMetadataPath(path))
			return false;

		outPath = path;
		return true;
	}

	bool EditorAssetIdResolver::FindId(const std::wstring& uriOrPath, Engine::AssetId& outId)
	{
		return LookupId(uriOrPath, outId) == Engine::AssetIdLookup::Found;
	}

	Engine::AssetIdLookup EditorAssetIdResolver::LookupId(const std::wstring& uriOrPath, Engine::AssetId& outId)
	{
		if (m_AssetRoot.empty() || (!m_IndexReady && !TryRebuildIndex()))
			return Engine::AssetIdLookup::NotReady;

		std::filesystem::path assetPath;
		if (!ResolveProjectAssetPath(uriOrPath, assetPath))
			return Engine::AssetIdLookup::NotFound;

		const auto metadataPath = Editor::GetAssetIdentityMetadataPath(assetPath);
		if (!metadataPath)
			return Engine::AssetIdLookup::NotFound;

		std::error_code error;
		const auto writeTime = std::filesystem::last_write_time(*metadataPath, error);
		if (error)
		{
			m_PathToId.erase(assetPath.generic_wstring());
			return Engine::AssetIdLookup::NotFound;
		}

		const auto cacheKey = assetPath.generic_wstring();
		const auto cached = m_PathToId.find(cacheKey);
		if (cached != m_PathToId.end() && cached->second.MetadataWriteTime == writeTime)
		{
			outId = cached->second.Id;
			return Engine::AssetIdLookup::Found;
		}

		Engine::AssetId id;
		if (Editor::ReadAssetIdentityMetadataFile(m_AssetRoot, assetPath, id, error) !=
			Editor::AssetIdentityMetadataResult::Success)
		{
			m_PathToId.erase(cacheKey);
			return Engine::AssetIdLookup::NotFound;
		}

		m_PathToId.insert_or_assign(cacheKey, CachedId{ id, writeTime });
		outId = id;
		return Engine::AssetIdLookup::Found;
	}
}
