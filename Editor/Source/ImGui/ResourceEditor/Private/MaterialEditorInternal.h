#pragma once
﻿#include "MaterialEditor.h"
#include "GraphCanvas.h"
#include "EditorAssetFactory.h"
#include "TextureMapRole.h"
#include "NodeEditorUI.h"
#include "AsyncResourceOpenService.h"
#include "EditorUI.h"
#include "ShortcutManager.h"
#include "Material.h"
#include "MaterialInstance.h"
#include "ResourceManager.h"
#include "AssetPathRelocation.h"
#include "PlatformPath.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "Logger.h"
#include "LocalizationManager.h"
#include "ResourcePicker.h"
#include "AssetCache.h"
#include "NotificationManager.h"
#include "Graph.h"
#include "GraphFile.h"
#include "GraphMessageLocalization.h"
#include "GraphRegistry.h"
#include "ShaderGraphCompiler.h"
#include "ReflectionRegistry.h"
#include "IconsFontAwesome7.h"
#include "AssetPathPicker.h"
#include "ReflectionPropertyDrawer.h"
#include <reflection/Metadata.h>
#include <archive/JsonArchive.h>
#include <functional>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <unordered_set>
#include <fmt/ranges.h>


namespace Editor::MaterialEditorDetail
{
inline const Engine::GraphNode* FindSurfaceOutputNode(const Engine::Graph& graph)
{
	const Engine::GraphNode* fallback = nullptr;
	for (const auto& node : graph.GetNodes())
	{
		if (node.Type != "Shader.MaterialOutput" && node.Type != "Shader.SurfaceOutput") continue;
		const auto value = node.InputValues.find("active");
		const auto* active = value == node.InputValues.end() ? nullptr : std::get_if<bool>(&value->second);
		if (!active || *active) return &node;
		if (!fallback) fallback = &node;
	}
	return fallback;
}

inline std::pair<Engine::EGraphPinType, Engine::GraphValue> ReadGraphParameterDefault(const Engine::MaterialParameter& param)
{
	using Type = Engine::EGraphPinType;
	const auto read = [&]<typename T>(T value)
	{
		if (param.defaultValue.size() >= sizeof(T))
			std::memcpy(&value, param.defaultValue.data(), sizeof(T));
		return value;
	};
	switch (param.type)
	{
	case Engine::EMaterialParameterType::Float: return { Type::Float, read(0.0f) };
	case Engine::EMaterialParameterType::Float2: return { Type::Float2, read(std::array<float, 2>{}) };
	case Engine::EMaterialParameterType::Float3: return { Type::Float3, read(std::array<float, 3>{}) };
	case Engine::EMaterialParameterType::Float4: return { Type::Float4, read(std::array<float, 4>{}) };
	case Engine::EMaterialParameterType::Int: return { Type::Int, static_cast<std::int64_t>(read(int32{})) };
	case Engine::EMaterialParameterType::Bool: return { Type::Bool, read(false) };
	default: return { Type::Execution, {} };
	}
}

template<size_t N>
bool LocalizedCombo(const char* label, int* selected, const char* const (&keys)[N])
{
	std::array<std::optional<Engine::LocalizedText>, N> labels;
	std::array<const char*, N> items{};
	auto& localization = Engine::LocalizationManager::Get();

	for (size_t i = 0; i < N; ++i)
	{
		labels[i].emplace(localization.GetTextForDisplay(keys[i]));
		items[i] = labels[i]->c_str();
	}

	return ImGui::Combo(label, selected, items.data(), static_cast<int>(N));
}

inline bool IsShaderGraphFile(const std::filesystem::path& path)
{
	return Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring())).ends_with(".bamgraph.json");
}

// 셰이더 그래프 연결 피커. 그래프 패널·콘텐츠 브라우저의 그래프 표시와 같은 아이콘을 쓴다.
inline const Editor::AssetPathPickerDesc ShaderGraphPicker{ { ICON_FA_DIAGRAM_PROJECT, ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "GRAPH" }, IsShaderGraphFile };

inline std::string GetResourceDisplayName(const Engine::Resource* res)
{
	if (!res) return LOCAL("MaterialEditor.NoResource");
	const std::wstring& key = res->GetKey();
	if (key.empty()) return LOCAL("MaterialEditor.EmptyResourceKey");
	return std::filesystem::path(key).filename().string();
}
}
using Editor::MaterialEditorDetail::FindSurfaceOutputNode;
using Editor::MaterialEditorDetail::ReadGraphParameterDefault;
using Editor::MaterialEditorDetail::LocalizedCombo;
using Editor::MaterialEditorDetail::IsShaderGraphFile;
using Editor::MaterialEditorDetail::ShaderGraphPicker;
using Editor::MaterialEditorDetail::GetResourceDisplayName;

