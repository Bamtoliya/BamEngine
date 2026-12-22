#pragma once
#include "InspectorPanel.h"
#include "ComponentPresetService.h"
#include "EditorUI.h"
#include "Application.h"
#include "SelectionManager.h"
#include "LocalizationManager.h"
#include "Entity.h"
#include "Scene.h"
#include "ReflectionPropertyDrawer.h"
#include "ReflectionInspectorSupport.h"
#include "TransformSystem.h"
#include "TransformPropertyEditor.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "PhysicsComponent.h"
#include "AudioComponents.h"
#include "ResourceManager.h"
#include "Texture.h"
#include "UILayout.h"
#include "ReflectionRegistry.h"
#include "PrefabInstanceComponent.h"
#include "PlatformPath.h"
#include "PrefabModeManager.h"
#include "PrefabOverrideDiff.h"
#include "PropertyDiffTransaction.h"
#include "AnimationEvaluator.h"
#include "NotificationManager.h"
#include "SceneManager.h"
#include <imgui_internal.h>
#include "FileDialogs.h"
#include "ActionTimelineComponent.h"
#include "BoneNamePicker.h"
#include "AnimationSceneQuery.h"
#if BAM_WITH_TIMELINE_MODULE
#include "AnimationTimelinePanel.h"
#endif
#include "PIEManager.h"
#include "SplineComponent.h"
#include "SceneViewportPanel.h"
#include "SplineCurve.h"
#include "AssetPathPicker.h"
#include "GraphBindingComponent.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#if BAM_WITH_AI_MODULE
#include "AIControllerComponent.h"
#include "AIStateMachineAsset.h"
#include "AIBehaviorTreeAsset.h"
#endif
#include "EventBindingSystem.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <unordered_map>
#include <cfloat>

namespace Editor
{
	struct ComponentPresetModalState
	{
		Engine::Scene* Scene = nullptr;
		uint64 EntityId = 0;
		std::string ComponentType;
		std::string ComponentDisplayName;
		std::filesystem::path PresetPath;
		ComponentPresetAsset Preset;
		std::vector<ComponentPresetPropertyDiff> Diffs;
		bool ChangedOnly = false;
		bool OpenRequested = false;
		bool Active = false;
	};
}

namespace Editor::InspectorPanelDetail
{
	inline bool IsAnimatorControllerFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".animator") || name.ends_with(".animator.json") || name.ends_with(".bamanimator") || name.ends_with(".bamanimator.json");
	}

	// 엔티티와 자손에서 처음 만나는 스키닝 렌더러의 스켈레톤. 본 이름 프로퍼티를 목록에서 고를 때 쓴다.
	// 애니메이터가 모델 루트가 아닌 노드에 붙어 있어도 찾도록, 자손에서 못 찾으면 조상으로 올라가며 그 하위를 찾는다.
	inline const Engine::Skeleton* FindEntitySkeleton(entt::registry& world, entt::entity entity)
	{
		while (entity != entt::null && world.valid(entity))
		{
			if (const auto* skeleton = Engine::FindSkeletonInHierarchy(world, entity)) return skeleton;
			const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(entity);
			entity = hierarchy ? hierarchy->parent : entt::null;
		}
		return nullptr;
	}

	inline bool IsActionTimelineFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".bamtimeline.json") || name.ends_with(".actiontimeline.json") || name.ends_with(".bamtimeline") || name.ends_with(".actiontimeline");
	}

	// 로직 그래프만 받는다. 셰이더 그래프도 같은 .bamgraph.json 확장자를 쓰므로 파일의 최상위 "Domain" 값을 읽는다.
	// 피커가 목록의 파일마다 매 프레임 물어볼 수 있어 수정 시각 기준으로 결과를 보관한다. 읽지 못한 파일은 받지 않는다.
	inline bool IsLogicGraphFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		if (!name.ends_with(".bamgraph.json") && !name.ends_with(".bamgraph")) return false;

		struct CachedDomain { std::filesystem::file_time_type WriteTime; bool IsLogic = false; };
		static std::unordered_map<std::wstring, CachedDomain> cache;

		const auto resolved = Engine::PlatformPath::ResolveUri(path);
		std::error_code ec;
		const auto writeTime = std::filesystem::last_write_time(resolved, ec);
		if (ec) return false;
		const auto key = resolved.generic_wstring();
		if (const auto found = cache.find(key); found != cache.end() && found->second.WriteTime == writeTime)
			return found->second.IsLogic;

		bool isLogic = false;
		if (std::ifstream file(resolved, std::ios::binary); file)
		{
			const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			if (const auto keyPos = text.find("\"Domain\""); keyPos != std::string::npos)
			{
				const auto valuePos = text.find_first_not_of(" \t\r\n:", keyPos + 8);
				isLogic = valuePos != std::string::npos && text[valuePos] == '0' &&
					(valuePos + 1 >= text.size() || !std::isdigit(static_cast<unsigned char>(text[valuePos + 1])));
			}
		}
		cache[key] = { writeTime, isLogic };
		return isLogic;
	}

#if BAM_WITH_AI_MODULE
	inline bool IsAIDecisionFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".bamaifsm.json") || Engine::IsAIBehaviorTreeAssetPath(name);
	}

	// 고른 에셋(상태 머신·Behavior Tree)이 실제로 읽히고 런타임 인스턴스를 만들 수 있을 때만 받는다. 거부 사유는 로그에 남긴다.
	inline bool CanInstantiateAIDecisionAsset(const std::string& path)
	{
		const auto check = [&](auto asset)
		{
			if (!asset.LoadFromFile(path)) return false;
			Engine::AIBlackboard blackboard;
			std::string error;
			if (asset.Instantiate(blackboard, error)) return true;
			BAM_LOG(Warn, "Editor", "AI", "AI decision asset '{}' rejected: {}", path, error);
			return false;
		};
		return Engine::IsAIBehaviorTreeAssetPath(path) ? check(Engine::AIBehaviorTreeAsset()) : check(Engine::AIStateMachineAsset());
	}

	// 루트부터 실행 중 Task까지의 노드 이름. 실행 중 Task가 없으면 빈 문자열.
	inline std::string FormatAIBehaviorTreePath(const Engine::AIBehaviorTree& tree)
	{
		std::string path;
		for (Engine::AIBTNodeIndex node = tree.GetRunningTask(); node != Engine::AIInvalidBTNode; node = tree.GetParent(node))
		{
			path = path.empty() ? std::string(tree.GetNodeName(node)) : fmt::format("{} > {}", tree.GetNodeName(node), path);
		}
		return path;
	}

	inline std::string FormatAIBlackboardValue(const Engine::AIBlackboardValue& value)
	{
		return std::visit([](const auto& v) -> std::string
		{
			using T = std::decay_t<decltype(v)>;
			if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
			else if constexpr (std::is_same_v<T, Engine::int32>) return std::to_string(v);
			else if constexpr (std::is_same_v<T, Engine::f32>) return fmt::format("{:.2f}", v);
			else if constexpr (std::is_same_v<T, Engine::vec3>) return fmt::format("({:.2f}, {:.2f}, {:.2f})", v.x, v.y, v.z);
			else return v == entt::null ? LOCAL("AIController.NoEntity") : fmt::format("#{}", entt::to_integral(v));
		}, value);
	}

	// PIE 중 실행 상태를 읽기 전용으로 표시한다. 편집 모드에서는 시스템이 돌지 않으므로 안내 문구만 보인다.
	inline void DrawAIControllerRuntime(const Engine::AIControllerRuntime& runtime)
	{
		ImGui::Spacing();
		ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_CSTR("AIController.Runtime"));
		const Engine::AIStateIndex state = runtime.machine ? runtime.machine->GetCurrentState() : Engine::AIInvalidState;
		if (!runtime.started || (!runtime.tree && state == Engine::AIInvalidState))
		{
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIController.NotRunning"));
			return;
		}

		if (runtime.tree)
		{
			const std::string path = FormatAIBehaviorTreePath(*runtime.tree);
			const std::string pathText = fmt::format("{}: {}", LOCAL("AIController.ExecutionPath"), path.empty() ? LOCAL("AIController.NoEntity") : path);
			EditorUI::TextEllipsis(pathText.c_str());
		}
		else
		{
			const std::string stateText = fmt::format("{}: {}", LOCAL("AIController.CurrentState"), runtime.machine->GetStateName(state));
			EditorUI::TextEllipsis(stateText.c_str());
		}

		std::vector<const std::pair<const std::string, Engine::AIBlackboardValue>*> entries;
		for (const auto& entry : runtime.blackboard.GetValues()) entries.push_back(&entry);
		std::ranges::sort(entries, {}, [](const auto* entry) { return entry->first; });

		ImGui::TextDisabled("%s", LOCAL_CSTR("AIController.Blackboard"));
		if (EditorUI::BeginPropertyTable("AIControllerBlackboard", EditorUI::InspectorPropertyTableStyle()))
		{
			for (const auto* entry : entries)
			{
				ImGui::PushID(entry->first.c_str());
				EditorUI::PropertyLabel(entry->first.c_str());
				EditorUI::PropertyValue();
				EditorUI::TextEllipsis(FormatAIBlackboardValue(entry->second).c_str());
				ImGui::PopID();
			}
			EditorUI::EndPropertyTable();
		}
	}
#endif

	// 아이콘과 색은 콘텐츠 브라우저의 Animator·Timeline 표시와 맞춘다.
	inline const Editor::AssetPathPickerDesc AnimatorControllerPicker{ { ICON_FA_DIAGRAM_PROJECT, ImVec4(0.95f, 0.50f, 0.85f, 1.0f), "ANIMATOR" }, IsAnimatorControllerFile };
	inline const Editor::AssetPathPickerDesc ActionTimelinePicker{ { ICON_FA_STOPWATCH, ImVec4(1.00f, 0.82f, 0.25f, 1.0f), "TIMELINE" }, IsActionTimelineFile };
	inline const Editor::AssetPathPickerDesc LogicGraphPicker{ { ICON_FA_CIRCLE_NODES, ImVec4(0.60f, 0.55f, 1.00f, 1.0f), "GRAPH" }, IsLogicGraphFile };
#if BAM_WITH_AI_MODULE
	inline const Editor::AssetPathPickerDesc AIDecisionPicker{ { ICON_FA_BRAIN, ImVec4(0.45f, 0.85f, 0.95f, 1.0f), "AI" }, IsAIDecisionFile };
#endif
}
using Editor::InspectorPanelDetail::IsAnimatorControllerFile;
using Editor::InspectorPanelDetail::FindEntitySkeleton;
using Editor::InspectorPanelDetail::IsActionTimelineFile;
using Editor::InspectorPanelDetail::IsLogicGraphFile;
using Editor::InspectorPanelDetail::AnimatorControllerPicker;
using Editor::InspectorPanelDetail::ActionTimelinePicker;
using Editor::InspectorPanelDetail::LogicGraphPicker;
#if BAM_WITH_AI_MODULE
using Editor::InspectorPanelDetail::IsAIDecisionFile;
using Editor::InspectorPanelDetail::CanInstantiateAIDecisionAsset;
using Editor::InspectorPanelDetail::FormatAIBehaviorTreePath;
using Editor::InspectorPanelDetail::FormatAIBlackboardValue;
using Editor::InspectorPanelDetail::DrawAIControllerRuntime;
using Editor::InspectorPanelDetail::AIDecisionPicker;
#endif

