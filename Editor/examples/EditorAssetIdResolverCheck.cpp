#include "EditorAssetIdResolver.h"
#include "AssetIdentityMetadata.h"
#include "PlatformPath.h"

#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
namespace
{
	bool Check(bool condition, const char* stage)
	{
		if (!condition)
			std::cerr << "[FAIL] " << stage << '\n';
		return condition;
	}

	bool CheckResolver()
	{
		namespace fs = std::filesystem;
		std::error_code error;
		Engine::AssetId id;
		if (!Check(Engine::AssetId::Generate(id, error) && !error, "generate fixture ID"))
			return false;

		const auto token = id.ToString();
		const auto root = fs::temp_directory_path(error) / fs::path("EditorAssetIdResolverCheck-" + token);
		if (!Check(!error && fs::create_directories(root / L"sub", error) && !error, "create fixture directory"))
			return false;

		struct Cleanup
		{
			fs::path Root;
			fs::path PreviousAssetRoot;
			fs::path PreviousEngineRoot;
			~Cleanup()
			{
				Engine::PlatformPath::SetProjectAssetRoot(PreviousAssetRoot);
				Engine::PlatformPath::SetEngineResourceRoot(PreviousEngineRoot);
				std::error_code ignored;
				fs::remove_all(Root, ignored);
			}
		} cleanup{ root, Engine::PlatformPath::GetProjectAssetRoot(), Engine::PlatformPath::GetEngineResourceRoot() };

		Engine::PlatformPath::SetProjectAssetRoot(root);
		Engine::PlatformPath::SetEngineResourceRoot(root / L"EngineResources");

		const auto original = root / L"sub" / L"original.bamtex";
		const auto moved = root / L"sub" / L"moved.bamtex";
		{
			std::ofstream asset(original, std::ios::binary);
			if (!Check(asset.good(), "create asset fixture"))
				return false;
			asset << "asset";
		}

		fs::path recoveryPath;
		if (!Check(Editor::CreateAssetIdentityMetadataFile(root, original, id, error, recoveryPath) ==
			Editor::AssetIdentityMetadataResult::Success && !error, "create identity metadata"))
			return false;

		Editor::AssetIdentityIndex index;
		std::vector<Editor::AssetIdentityIssue> issues;
		if (!Check(Editor::RebuildAssetIdentityIndex(root, index, issues, error) && !error, "build initial index"))
			return false;

		std::size_t rebuildCount = 0;
		Editor::EditorAssetIdResolver resolver(index, [&](const fs::path& rebuildRoot)
			{
				++rebuildCount;
				return Editor::RebuildAssetIdentityIndex(rebuildRoot, index, issues, error) && !error;
			});
		resolver.SetAssetRoot(root);
		resolver.NotifyIndexRebuilt(root);

		std::wstring uri;
		if (!Check(resolver.FindPath(id, uri) == Engine::AssetIdLookup::Found &&
			uri == Engine::PlatformPath::ToVirtualUri(original), "resolve indexed asset path"))
			return false;

		Engine::AssetId resolvedId;
		if (!Check(resolver.FindId(uri, resolvedId) && resolvedId == id, "resolve ID from virtual URI"))
			return false;

		const auto metadata = *Editor::GetAssetIdentityMetadataPath(original);
		const auto movedMetadata = *Editor::GetAssetIdentityMetadataPath(moved);
		fs::rename(original, moved, error);
		if (!Check(!error, "move asset fixture"))
			return false;
		fs::rename(metadata, movedMetadata, error);
		if (!Check(!error, "move metadata fixture"))
			return false;

		if (!Check(resolver.FindPath(id, uri) == Engine::AssetIdLookup::Found &&
			uri == Engine::PlatformPath::ToVirtualUri(moved) && rebuildCount == 1, "rebuild stale index after move"))
			return false;
		if (!Check(resolver.FindId(uri, resolvedId) && resolvedId == id, "resolve ID after move"))
			return false;

		Engine::AssetId missingId;
		if (!Check(Engine::AssetId::Generate(missingId, error) && !error, "generate missing fixture ID"))
			return false;
		if (!Check(resolver.FindPath(missingId, uri) == Engine::AssetIdLookup::NotFound, "report missing ID"))
			return false;

		const auto duplicate = root / L"duplicate.bamtex";
		{
			std::ofstream asset(duplicate, std::ios::binary);
			if (!Check(asset.good(), "create duplicate asset fixture"))
				return false;
			asset << "duplicate";
		}
		if (!Check(Editor::CreateAssetIdentityMetadataFile(root, duplicate, id, error, recoveryPath) ==
			Editor::AssetIdentityMetadataResult::Success && !error, "create duplicate metadata"))
			return false;
		if (!Check(Editor::RebuildAssetIdentityIndex(root, index, issues, error) && !error, "rebuild duplicate index"))
			return false;
		resolver.NotifyIndexRebuilt(root);
		if (!Check(resolver.FindPath(id, uri) == Engine::AssetIdLookup::Ambiguous, "reject ambiguous ID"))
			return false;

		return true;
	}
}
#endif

int main()
{
#ifdef _WIN32
	return CheckResolver() ? 0 : 1;
#else
	return 0;
#endif
}
