#pragma once

#include <filesystem>
#include <string_view>

namespace Editor
{
	// 읽기 전용 위치(Engine://, 읽기 전용 Mount:// 등)의 폴더를 프로젝트 애셋 루트 아래 같은 하위 경로로 돌린다.
	// 쓰기 가능하면 sourceDirectory를 그대로 반환한다. 하위 경로를 알 수 없으면 fallbackSubdir을 쓴다. 반환 경로는 절대 경로다.
	std::filesystem::path ResolveReadOnlyOutputDirectory(const std::filesystem::path& sourceDirectory, std::wstring_view fallbackSubdir, bool* outRedirected = nullptr);
}
