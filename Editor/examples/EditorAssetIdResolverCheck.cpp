#include "EditorAssetIdResolver.h"
#include "AssetIdentityMetadata.h"
#include "PlatformPath.h"
#include "ProjectStartupScene.h"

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

	bool CheckStartupScenes(const std::filesystem::path& project, const std::filesystem::path& assets)
	{
		namespace fs = std::filesystem;
		using Editor::StartupScene::ForLaunch;
		using Editor::StartupScene::ForSwitch;
		const auto last = assets / "last.bamscene.json";
		const auto configured = assets / "configured.bamscene.json";
		const auto fallback = assets / "Scenes/Main.bamscene.json";
		const auto projectOnly = project / "project.bamscene.json";
		std::error_code error;
		fs::create_directories(fallback.parent_path(), error);
		if (!Check(!error, "create startup scene directory"))
			return false;
		for (const auto& file : { last, configured, projectOnly, project / last.filename() })
		{
			std::ofstream scene(file);
			if (!Check(bool(scene << "{}"), "create startup scene fixture"))
				return false;
		}

		const std::string configuredUri = "Project://configured.bamscene.json";
		const auto absoluteUtf8 = projectOnly.u8string();
		const std::string absolute(absoluteUtf8.begin(), absoluteUtf8.end());
		if (!Check(ForLaunch("", configuredUri) == configured, "launch configured scene") ||
			!Check(ForLaunch(absolute, configuredUri) == projectOnly, "launch absolute last scene") ||
			!Check(ForSwitch(absolute, configuredUri, project, assets) == projectOnly, "switch absolute last scene") ||
			!Check(ForLaunch("Project://missing.bamscene.json", configuredUri).empty(), "launch missing last scene") ||
			!Check(ForLaunch("Project://last.bamscene.json", configuredUri) == last, "launch last scene") ||
			!Check(ForSwitch("last.bamscene.json", configuredUri, project, assets) == last, "asset root first") ||
			!Check(ForSwitch("missing", configuredUri, project, assets) == configured, "switch configured scene") ||
			!Check(ForSwitch("", "project.bamscene.json", project, assets) == projectOnly, "project root fallback") ||
			!Check(ForSwitch("", "", project, assets).empty(), "switch without scene"))
			return false;

		{
			std::ofstream scene(fallback);
			if (!Check(bool(scene << "{}"), "create default Main scene"))
				return false;
		}
		return Check(ForSwitch("missing", "missing", project, assets) == fallback, "switch default Main scene") &&
			Check(ForLaunch("", "").empty(), "launch without configured scene");
	}

	bool CheckResolver()
	{
		namespace fs = std::filesystem;
		std::error_code error;
		Engine::AssetId id;
		if (!Check(Engine::AssetId::Generate(id, error) && !error, "generate fixture ID"))
			return false;

		const auto token = id.ToString();
		const auto fixture = fs::temp_directory_path(error) / fs::path("EditorAssetIdResolverCheck-" + token);
		const auto root = fixture / L"ProjectA";
		const auto otherRoot = fixture / L"ProjectB";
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
		} cleanup{ fixture, Engine::PlatformPath::GetProjectAssetRoot(), Engine::PlatformPath::GetEngineResourceRoot() };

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

		// Same project URI, different identity. Both cache directions must follow the active root.
		const auto otherAsset = otherRoot / L"sub" / L"moved.bamtex";
		if (!Check(fs::create_directories(otherAsset.parent_path(), error) && !error, "create project B"))
			return false;
		if (!Check(fs::copy_file(moved, otherAsset, error) && !error, "copy asset without its metadata"))
			return false;
		Engine::PlatformPath::SetProjectAssetRoot(otherRoot);
		if (!Check(Editor::CreateAssetIdentityMetadataFile(otherRoot, otherAsset, missingId, error, recoveryPath) ==
			Editor::AssetIdentityMetadataResult::Success && !error, "create project B metadata"))
			return false;
		resolver.SetAssetRoot(otherRoot);
		const std::wstring sharedUri = L"Project://sub/moved.bamtex";
		if (!Check(resolver.FindPath(missingId, uri) == Engine::AssetIdLookup::Found && uri == sharedUri &&
			resolver.FindId(sharedUri, resolvedId) && resolvedId == missingId &&
			resolver.FindPath(id, uri) == Engine::AssetIdLookup::NotFound, "switch A to B without retaining A IDs"))
			return false;

		Engine::PlatformPath::SetProjectAssetRoot(root);
		resolver.SetAssetRoot(root);
		if (!Check(resolver.FindPath(id, uri) == Engine::AssetIdLookup::Ambiguous &&
			resolver.FindPath(missingId, uri) == Engine::AssetIdLookup::NotFound, "restore A without retaining B IDs"))
			return false;

		if (!CheckStartupScenes(fixture, root))
			return false;
		Engine::PlatformPath::SetProjectAssetRoot(otherRoot);
		return Check(Editor::StartupScene::ForSwitch("Project://last.bamscene.json", "", fixture, otherRoot).empty(),
			"switch URI must not reuse the previous asset root");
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
