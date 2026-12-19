#pragma once

#include "Editor_Includes.h"
#include "RendererDesc.h"
#include <cstdint>
#include <filesystem>

BEGIN(Editor)

struct StartupProjectHubOptions
{
	bool HasCliRHIOverride = false;
	Engine::ERHIType CliRHI = Engine::ERHIType::Unknown;
};

struct StartupProjectHubResult
{
	bool Cancelled = false;
	bool UseDefaultProject = false;
	std::filesystem::path SelectedProjectFileOrRoot;
	Engine::ERHIType SelectedRHI = Engine::ERHIType::Unknown;
	std::int32_t StartupWindowWidth = 0;
	std::int32_t StartupWindowHeight = 0;
	std::int32_t StartupWindowMode = 0; // 0: Workspace, 1: Windowed, 2: Maximized, 3: Fullscreen
};

class StartupProjectHub
{
public:
	// 에디터 로딩 스플래쉬 전에 경량 SDL3 + ImGui(SDL_Renderer) 창으로 프로젝트 허브를 실행한다.
	static StartupProjectHubResult Run(const StartupProjectHubOptions& options = {});
};

END
