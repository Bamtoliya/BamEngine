#pragma once

#include <filesystem>

namespace Editor::Detail
{
	using ResourcePathLookup = std::filesystem::path(const std::filesystem::path&);
	std::filesystem::path ResolveEditorTarget(std::filesystem::path path, ResourcePathLookup& lookup);
}
