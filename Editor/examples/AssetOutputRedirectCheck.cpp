#include "AssetOutputRedirect.h"
#include "PlatformPath.h"

#include <filesystem>
#include <iostream>

namespace
{
	int g_Failures = 0;

	void ExpectPath(const char* name, const std::filesystem::path& actual, const std::filesystem::path& expected, bool redirected, bool expectedRedirected)
	{
		const bool ok = redirected == expectedRedirected && Engine::PlatformPath::IsSamePath(actual, expected);
		std::cout << (ok ? "[PASS] " : "[FAIL] ") << name << ": " << actual.generic_string() << std::endl;
		if (!ok) ++g_Failures;
	}
}

// 읽기 전용 출력 재지정 규칙 검사: 경로 계산만 하며 파일을 만들지 않는다.
int main()
{
	using Engine::PlatformPath;
	const std::filesystem::path root = PlatformPath::Normalize(std::filesystem::temp_directory_path() / "AssetOutputRedirectCheck");
	const std::filesystem::path engineRoot = root / "Engine/Resources";
	const std::filesystem::path assetRoot = root / "Project/Assets";
	PlatformPath::SetProjectRoot(root / "Project");
	PlatformPath::SetEngineResourceRoot(engineRoot);
	PlatformPath::SetProjectAssetRoot(assetRoot);
	PlatformPath::RegisterContentMount({ "Quixel", root / "Quixel", true, false });
	PlatformPath::RegisterContentMount({ "Shared", root / "Shared", false, false });

	bool redirected = false;
	auto result = Editor::ResolveReadOnlyOutputDirectory(engineRoot / "Texture/Rock", L"Texture", &redirected);
	ExpectPath("Engine subpath", result, assetRoot / "Texture/Rock", redirected, true);

	result = Editor::ResolveReadOnlyOutputDirectory(engineRoot, L"Texture", &redirected);
	ExpectPath("Engine root fallback", result, assetRoot / "Texture", redirected, true);

	result = Editor::ResolveReadOnlyOutputDirectory(root / "Quixel/Surfaces/Rock_01", L"Texture", &redirected);
	ExpectPath("Read-only mount keeps name", result, assetRoot / "Quixel/Surfaces/Rock_01", redirected, true);

	result = Editor::ResolveReadOnlyOutputDirectory(L"Mount://Quixel/Surfaces/Rock_01", L"Texture", &redirected);
	ExpectPath("Read-only mount URI", result, assetRoot / "Quixel/Surfaces/Rock_01", redirected, true);

	result = Editor::ResolveReadOnlyOutputDirectory(root / "Shared/Rock", L"Texture", &redirected);
	ExpectPath("Writable mount unchanged", result, root / "Shared/Rock", redirected, false);

	result = Editor::ResolveReadOnlyOutputDirectory(assetRoot / "Textures", L"Texture", &redirected);
	ExpectPath("Project unchanged", result, assetRoot / "Textures", redirected, false);

	PlatformPath::ClearContentMounts();
	PlatformPath::SetProjectRoot({});
	PlatformPath::SetEngineResourceRoot({});
	PlatformPath::SetProjectAssetRoot({});
	return g_Failures == 0 ? 0 : 1;
}
