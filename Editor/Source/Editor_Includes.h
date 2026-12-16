#pragma once
#include "Engine_Includes.h"
#include "Runtime.h"
#include "Renderer.h"
#include "TimeManager.h"
#include "InputManager.h"
#include "Resources.h"
#include "ResourceManager.h"
#include "ResourceStreamer.h"
#include "SystemManager.h"
#include "SceneManager.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "PipelineManager.h"
#include "SamplerManager.h"
#include "LightManager.h"
#include "RaytracingSceneManager.h"
#include "LocalizationManager.h"
#include "ReflectionRegistry.h"
#include "PickingManager.h"
#include "AudioManager.h"
#include "ModuleManager.h"

namespace Editor
{
	static uint32 g_WindowWidth = 1920;
	static uint32 g_WindowHeight = 1080;
}

using namespace Editor;

#pragma region ImGui
#include "imgui.h"
#include "ImViewGuizmoCompat.h"
#pragma endregion

#include "IconsFontAwesome7.h"
#include "Editor_Macros.h"
