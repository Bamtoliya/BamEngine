#include "ResourceEditorTarget.h"
#include "Functions.h"
#include "Unicode.h"
#include "PlatformPath.h"

#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

static fs::path FindEditorFile(const fs::path& path)
{
	std::error_code ec;
	const auto direct = Engine::PlatformPath::ResolveProjectRelative(path);
	if (fs::is_regular_file(direct, ec))
		return direct;

	std::vector<fs::path> bases{ direct };
	if (path.is_relative() && !path.generic_wstring().starts_with(L"Resources"))
	{
		const auto withResources = Engine::PlatformPath::ResolveProjectRelative(fs::path("Resources") / path);
		if (fs::is_regular_file(withResources, ec))
			return withResources;
		bases.push_back(withResources);
	}

	for (const auto& base : bases)
	{
		static constexpr const wchar_t* extensions[] = {
			L".json",
			L".bammat.json", L".bammat",
			L".bammatinst.json", L".bammatinst", L".mat",
			L".bammodel.json", L".bammodel",
			L".bamtex.json", L".bamtex",
			L".bamsprite.json", L".bamsprite",
			L".bamshader.json", L".bamshader",
			L".bamprefab.json", L".bamprefab",
			L".png", L".jpg", L".jpeg", L".dds", L".tga", L".bmp", L".hdr",
			L".fbx", L".obj", L".gltf", L".glb"
		};
		for (const wchar_t* ext : extensions)
		{
			auto cand = fs::path(base.wstring() + ext);
			if (fs::is_regular_file(cand, ec))
				return cand;
		}

		// 누락된 메시는 같은 디렉터리에서 원본 모델을 찾는다.
		const auto filename = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(base.filename().wstring()));
		if (!filename.ends_with(".bammesh") && !filename.ends_with(".bammesh.json"))
			continue;

		const auto stem = filename.ends_with(".bammesh.json") ? base.stem().stem().wstring() : base.stem().wstring();
		for (const auto* suffix : { L".bammodel", L".bammodel.json" })
		{
			const auto model = base.parent_path() / (stem + suffix);
			if (fs::is_regular_file(model, ec))
				return model;
		}

		const auto separator = stem.find(L'_');
		if (separator == std::wstring::npos)
			continue;

		const auto modelStem = stem.substr(0, separator);
		for (const auto* suffix : { L".bammodel", L".bammodel.json", L".glb", L".fbx" })
		{
			const auto model = base.parent_path() / (modelStem + suffix);
			if (fs::is_regular_file(model, ec))
				return model;
		}
	}
	return {};
}

fs::path Editor::Detail::ResolveEditorTarget(fs::path path, ResourcePathLookup& lookup)
{
	std::unordered_set<fs::path> visited;
	while (!path.empty())
	{
		if (auto file = FindEditorFile(path); !file.empty())
			return file;
		visited.insert(path);
		path = lookup(path);
		if (visited.contains(path))
			break;
	}
	return {};
}
