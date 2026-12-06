#include "AssetOutputRedirect.h"
#include "PlatformPath.h"

namespace Editor
{
	std::filesystem::path ResolveReadOnlyOutputDirectory(const std::filesystem::path& sourceDirectory, std::wstring_view fallbackSubdir, bool* outRedirected)
	{
		using Engine::PlatformPath;
		if (outRedirected) *outRedirected = false;
		if (sourceDirectory.empty() || !PlatformPath::IsReadOnlyTarget(sourceDirectory))
			return sourceDirectory;
		if (outRedirected) *outRedirected = true;

		// 스키마만 떼어 하위 경로를 재현한다: "Engine://A/B" -> "A/B", "Mount://Quixel/A" -> "Quixel/A"(마운트 이름 포함)
		std::wstring subPath;
		const std::wstring virtualUri = PlatformPath::ToVirtualUri(sourceDirectory);
		const size_t schemeEnd = virtualUri.find(L"://");
		if (schemeEnd != std::wstring::npos && !PlatformPath::IsProjectUri(virtualUri))
			subPath = virtualUri.substr(schemeEnd + 3);

		while (!subPath.empty() && (subPath.front() == L'/' || subPath.front() == L'\\'))
			subPath.erase(subPath.begin());
		if (subPath.empty() || subPath == L".")
			subPath = fallbackSubdir;

		const auto& projectRoot = PlatformPath::GetProjectAssetRoot();
		std::filesystem::path redirected = (projectRoot / subPath).lexically_normal();
		if (PlatformPath::IsReadOnlyTarget(redirected))
			redirected = projectRoot / fallbackSubdir;
		return redirected;
	}
}
