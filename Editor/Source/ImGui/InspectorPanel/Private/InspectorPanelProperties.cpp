#include "InspectorPanelInternal.h"
#include "InspectorListRegion.h"
#include "ImGuiManager.h"
#include "ProjectSessionManager.h"
#include "UnknownComponentsComponent.h"
#include "ModelRendererComponent.h"
#include "ComponentEnable.h"
#include "MaterialInstance.h"
#include "ResourcePicker.h"
#include "EditorAssetFactory.h"
#include "AssetCache.h"
#include "AssetFileActions.h"
#if BAM_WITH_SIMULATION_MODULE
#include "ArticulatedPolicyPlayerComponent.h"
#endif
#if BAM_WITH_AVATAR_MODULE
#include "Avatar2DComponent.h"
#include "Avatar2DDeformer.h"
#include "AvatarControllerComponent.h"
#include "BlendshapePresetMap.h"
#include "MicrophoneAudioCapture.h"
#endif
#include <cstdio>

static bool DrawModelRendererMaterialSlots(Engine::ModelRendererComponent& renderer)
{
    const auto* model = renderer.modelHandle.Get();
    if (!model || !model->IsResident()) return false;
    const auto& sources = model->GetMaterialHandles();
    const auto header = fmt::format("{} ({})", LOCAL("Inspector.ModelMaterialSlots"), sources.size());
    if (!ImGui::TreeNodeEx((header + "###ModelMaterialSlots").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return false;

    bool changed = false;
    if (sources.empty()) EditorUI::TextWrappedDisabled(LOCAL_CSTR("ResourcePicker.None"));
    if (Editor::ScopedInspectorListRegion list("ModelMaterialSlotsList", sources.size() > 4u); list)
    {
        if (!sources.empty() && EditorUI::BeginPropertyTable("ModelMaterialSlotTable", EditorUI::InspectorPropertyTableStyle()))
        {
            for (Engine::uint32 slot = 0; slot < sources.size(); ++slot)
            {
                ImGui::PushID(static_cast<int>(slot));
                const auto* source = sources[slot].Get();
                const auto sourceName = source
                    ? Engine::Unicode::WideToUtf8(Editor::AssetFactory::StripCompoundExtension(std::filesystem::path(source->GetKey())))
                    : LOCAL("ResourcePicker.None");
                const bool isOverridden = renderer.GetMaterialOverride(slot).IsValid();
                const auto label = sourceName + (isOverridden ? " *" : "");
                const auto status = LOCAL(isOverridden ? "Inspector.ModelMaterialOverride" : "Inspector.ModelMaterialInherited");

                auto drawContextMenu = [&]()
                {
                    const auto current = renderer.ResolveMaterialSlot(slot);
                    auto* material = current.Get();
                    if (ImGui::MenuItem(LOCAL_CSTR("Inspector.ModelMaterialReset"), nullptr, false,
                        renderer.GetMaterialOverride(slot).IsValid()))
                        changed |= renderer.SetMaterialOverride(slot, {});

                    if (ImGui::MenuItem(LOCAL_CSTR("Inspector.ModelMaterialOpen"), nullptr, false, material != nullptr))
                        Editor::Detail::RequestOpenResourceEditor(std::filesystem::path(material->GetPath().empty() ? material->GetKey() : material->GetPath()));

                    if (ImGui::MenuItem(LOCAL_CSTR("Inspector.ModelMaterialUnique"), nullptr, false, material != nullptr))
                    {
                        using namespace Engine;
                        auto& rm = ResourceManager::Get();
                        const auto sourcePath = std::filesystem::path(material->GetPath().empty() ? material->GetKey() : material->GetPath());
                        const auto directory = Editor::AssetFactory::ResolveWritableDirectory(sourcePath, L"Material");
                        const auto stem = Editor::AssetFactory::StripCompoundExtension(sourcePath) + L"_Inst";
                        std::optional<std::filesystem::path> output;
                        if (auto* original = dynamic_cast<MaterialInstance*>(material))
                        {
                            const auto target = Editor::AssetFactory::GenerateUniquePath(directory, stem, L".bammatinst.json");
                            // Duplicate the authored overrides, not just the base material.
                            if (auto* copy = original->Clone())
                            {
                                Editor::AssetFactory::AssignAssetIdentity(*copy, target);
                                const auto result = rm.SaveToJsonFile(copy, target.wstring());
                                ResourceManager::DestroyUnregisteredResource(copy);
                                if (result == EResult::Success) output = target;
                            }
                        }
                        else if (dynamic_cast<Material*>(material))
                            output = Editor::AssetFactory::CreateMaterialInstanceFile(directory, material->GetKey(), stem);

                        if (output)
                        {
                            if (Editor::AssetCache::IsCreated()) Editor::AssetCache::Get().RequestInvalidate(*output);
                            const auto key = PlatformPath::ToProjectRelative(*output).wstring();
                            auto instance = ResourceHandle<MaterialInterface>(rm.LoadFile(key));
                            if (instance.IsValid() && renderer.SetMaterialOverride(slot, instance))
                            {
                                changed = true;
                                Editor::Detail::RequestOpenResourceEditor(*output);
                            }
                            else NotificationManager::Get().AddNotification(header, LOCAL("Inspector.ModelMaterialAmbiguous"), ELogLevel::Warn);
                        }
                        else NotificationManager::Get().AddNotification(header, LOCAL("MaterialEditor.CreateInstanceFailed"), ELogLevel::Warn);
                    }

                    if (material)
                    {
                        ImGui::Separator();
                        const auto path = std::filesystem::path(material->GetPath().empty() ? material->GetKey() : material->GetPath());
                        if (ImGui::MenuItem(LOCAL_CSTR("EditorCommon.RevealInContentBrowser")))
                            Editor::AssetFileActions::RevealInContentBrowser(Engine::PlatformPath::ResolveUri(path.wstring()));
                        if (ImGui::MenuItem(LOCAL_CSTR("EditorCommon.CopyPath")))
                            ImGui::SetClipboardText(Engine::Unicode::WideToUtf8(path.wstring()).c_str());
                    }
                };

                EditorUI::PropertyLabel(label.c_str(), status.c_str());
                if (ImGui::BeginPopupContextItem("##ModelSlotLabelContext"))
                {
                    drawContextMenu();
                    ImGui::EndPopup();
                }

                EditorUI::PropertyValue();
                auto effective = renderer.ResolveMaterialSlot(slot);
                static constexpr char kSlotPickerId[] = "ModelSlotPicker";
                if (Editor::DrawInspectorResourcePicker(effective, true, true, nullptr, nullptr,
                    &kSlotPickerId, drawContextMenu))
                {
                    if (renderer.SetMaterialOverride(slot, effective)) changed = true;
                    else NotificationManager::Get().AddNotification(header, LOCAL("Inspector.ModelMaterialAmbiguous"), ELogLevel::Warn);
                }
                ImGui::PopID();
            }
            EditorUI::EndPropertyTable();
        }
    }
    size_t unresolved = 0;
    for (const auto& value : renderer.materialOverrides)
        if (renderer.FindOverrideSlot(value) == UINT32_MAX || !value.material.IsValid()) ++unresolved;
    if (unresolved)
    {
        ImGui::TextWrapped("%s (%zu)", LOCAL_CSTR("Inspector.ModelMaterialUnresolved"), unresolved);
        if (ImGui::BeginPopupContextItem("##UnresolvedModelSlotsContext"))
        {
            if (ImGui::MenuItem(LOCAL_CSTR("Inspector.ModelMaterialClearUnresolved")))
            {
                std::erase_if(renderer.materialOverrides, [&](const auto& value)
                    { return renderer.FindOverrideSlot(value) == UINT32_MAX || !value.material.IsValid(); });
                changed = true;
            }
            ImGui::EndPopup();
        }
    }
    ImGui::TreePop();
    return changed;
}

static bool DrawMorphTargetSlidersForTargets(
	const std::vector<Engine::SkinnedMeshRendererComponent*>& targets,
	const std::string& headerLabel,
	const char* tableId,
	const std::vector<Engine::ModelRendererComponent*>& compactTargets = {})
{
	std::vector<std::string> uniqueNames;
	std::unordered_set<std::string> seen;
	for (auto* skinned : targets)
	{
		if (!skinned) continue;
		const Engine::Mesh* mesh = skinned->meshHandle.Get();
		if (!mesh || !mesh->HasMorphTargets()) continue;
		for (const auto& t : mesh->GetMorphTargets())
		{
			if (seen.insert(t.name).second)
				uniqueNames.push_back(t.name);
		}
	}
	std::vector<std::vector<std::string>> compactNames;
	compactNames.reserve(compactTargets.size());
	for (auto* compact : compactTargets)
	{
		compactNames.push_back(compact->GetMorphTargetNames());
		for (const auto& name : compactNames.back())
			if (seen.insert(name).second) uniqueNames.push_back(name);
	}
	if (uniqueNames.empty())
		return false;

	bool modified = false;
	ImGui::Spacing();
	ImGui::Separator();
	if (!ImGui::TreeNodeEx(headerLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return false;

	static std::string s_MorphFilter;
	if (uniqueNames.size() > 6u)
	{
		char filterBuf[128] = {};
		std::snprintf(filterBuf, sizeof(filterBuf), "%s", s_MorphFilter.c_str());
		if (EditorUI::SearchBar("MorphTargetSearch", filterBuf, sizeof(filterBuf), "Inspector.MorphTargetsSearchHint"))
			s_MorphFilter = filterBuf;
	}

	if (ImGui::SmallButton(LOCAL_CSTR("Inspector.MorphTargetsResetAll")))
	{
		for (auto* skinned : targets)
			if (skinned) skinned->ClearMorphWeights();
		for (auto* compact : compactTargets) compact->ClearMorphWeights();
		modified = true;
	}

	auto matchesFilter = [](const std::string& name, const std::string& filter) -> bool
	{
		if (filter.empty()) return true;
		auto toLower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
		std::string lowerName(name.size(), '\0'), lowerFilter(filter.size(), '\0');
		std::transform(name.begin(), name.end(), lowerName.begin(), toLower);
		std::transform(filter.begin(), filter.end(), lowerFilter.begin(), toLower);
		return lowerName.find(lowerFilter) != std::string::npos;
	};

	if (Editor::ScopedInspectorListRegion list("MorphTargetList", uniqueNames.size() > 8u); list)
	{
		if (EditorUI::BeginPropertyTable(tableId, EditorUI::InspectorPropertyTableStyle()))
		{
			for (std::size_t i = 0; i < uniqueNames.size(); ++i)
			{
				const std::string& name = uniqueNames[i];
				if (uniqueNames.size() > 6u && !matchesFilter(name, s_MorphFilter))
					continue;

				float weight = 0.0f;
				for (auto* skinned : targets)
				{
					if (skinned && skinned->meshHandle.Get() && skinned->meshHandle.Get()->FindMorphTargetIndex(name) >= 0)
					{
						weight = skinned->GetMorphWeight(name);
						break;
					}
				}

				for (std::size_t j = 0; j < compactTargets.size(); ++j)
					if (std::binary_search(compactNames[j].begin(), compactNames[j].end(), name))
					{
						weight = compactTargets[j]->GetMorphWeight(name);
						break;
					}

				ImGui::PushID(static_cast<int>(i));
				EditorUI::PropertyLabel(name.c_str());
				EditorUI::PropertyValue();
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::SliderFloat("##MorphWeight", &weight, 0.0f, 1.0f, "%.3f"))
				{
					for (auto* skinned : targets)
					{
						if (skinned && skinned->meshHandle.Get() && skinned->meshHandle.Get()->FindMorphTargetIndex(name) >= 0)
							skinned->SetMorphWeight(name, weight);
					}
					for (std::size_t j = 0; j < compactTargets.size(); ++j)
						if (std::binary_search(compactNames[j].begin(), compactNames[j].end(), name))
							compactTargets[j]->SetMorphWeight(name, weight);
					modified = true;
				}
				ImGui::PopID();
			}
			EditorUI::EndPropertyTable();
		}
	}

	ImGui::TreePop();
	return modified;
}

static bool DrawSkinnedMeshMorphTargetsUI(Engine::SkinnedMeshRendererComponent& skinned)
{
	const Engine::Mesh* mesh = skinned.meshHandle.Get();
	if (!mesh || !mesh->HasMorphTargets())
		return false;

	std::string header = fmt::format(fmt::runtime(LOCAL("Inspector.MorphTargetsHeader")), mesh->GetMorphTargetCount());
	if (const auto* mat = skinned.materialHandle.Get())
	{
		const std::string matName = std::filesystem::path(mat->GetKey()).stem().string();
		if (!matName.empty())
			header += " [" + matName + "]";
	}
	std::vector<Engine::SkinnedMeshRendererComponent*> single = { &skinned };
	return DrawMorphTargetSlidersForTargets(single, header, "SkinnedMeshMorphTargetSliders");
}

static bool DrawSubtreeMorphTargetsUI(entt::registry& world, entt::entity root)
{
	std::vector<Engine::SkinnedMeshRendererComponent*> submeshes;
	std::vector<Engine::ModelRendererComponent*> compactModels;
	auto collect = [&](auto& self, entt::entity cur) -> void
	{
		if (!world.valid(cur)) return;
		if (auto* sr = world.try_get<Engine::SkinnedMeshRendererComponent>(cur))
		{
			if (const auto* mesh = sr->meshHandle.Get(); mesh && mesh->HasMorphTargets())
				submeshes.push_back(sr);
		}
		if (auto* compact = world.try_get<Engine::ModelRendererComponent>(cur))
			compactModels.push_back(compact);
		if (const auto* hier = world.try_get<Engine::HierarchyComponent>(cur))
		{
			for (entt::entity child : hier->children)
				self(self, child);
		}
	};
	collect(collect, root);
	if (submeshes.empty() && compactModels.empty())
		return false;

	std::unordered_set<std::string> uniqueNames;
	for (auto* sr : submeshes)
		for (const auto& t : sr->meshHandle.Get()->GetMorphTargets())
			uniqueNames.insert(t.name);

	for (auto* compact : compactModels)
		for (const auto& name : compact->GetMorphTargetNames()) uniqueNames.insert(name);
	const std::string header = fmt::format("{} ({} parts)##UnifiedMorphTargets",
		fmt::format(fmt::runtime(LOCAL("Inspector.MorphTargetsHeader")), uniqueNames.size()),
		submeshes.size() + compactModels.size());
	return DrawMorphTargetSlidersForTargets(submeshes, header, "UnifiedSubtreeMorphTargetSliders", compactModels);
}

#if BAM_WITH_AVATAR_MODULE
static bool DrawAvatarMicrophoneInspectorUI(
	const char* widgetId,
	bool enableMic,
	Engine::int32& inOutDeviceId,
	bool runtimeCapturing,
	const std::string& runtimeDeviceName,
	Engine::f32 runtimeRms,
	Engine::f32 runtimeJawOpen,
	const Engine::f32* vowels5)
{
	if (!enableMic) return false;

	bool modified = false;
	static std::vector<Engine::Avatar::MicDeviceInfo> s_CachedMicDevices;
	static bool s_MicDevicesQueried = false;
	if (!s_MicDevicesQueried)
	{
		s_CachedMicDevices = Engine::Avatar::MicrophoneAudioCapture::EnumerateDevices();
		s_MicDevicesQueried = true;
	}

	std::string currentLabel = LOCAL("Inspector.AvatarMicSystemDefault");
	if (inOutDeviceId >= 0)
	{
		currentLabel = fmt::format("[{}] {}", inOutDeviceId, runtimeDeviceName.empty() ? "Microphone" : runtimeDeviceName);
		for (const auto& dev : s_CachedMicDevices)
		{
			if (dev.deviceId == inOutDeviceId)
			{
				currentLabel = fmt::format("[{}] {}", dev.deviceId, dev.name);
				break;
			}
		}
	}

	ImGui::PushID(widgetId);
	if (EditorUI::BeginPropertyTable("AvatarMicDeviceTable", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyLabel(LOCAL_CSTR("Inspector.AvatarMicDeviceLabel"));
		EditorUI::PropertyValue();
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo("##MicDeviceCombo", currentLabel.c_str()))
		{
			if (ImGui::IsWindowAppearing())
				s_CachedMicDevices = Engine::Avatar::MicrophoneAudioCapture::EnumerateDevices();

			if (ImGui::Selectable(LOCAL_CSTR("Inspector.AvatarMicSystemDefault"), inOutDeviceId < 0))
			{
				inOutDeviceId = -1;
				modified = true;
			}
			for (const auto& dev : s_CachedMicDevices)
			{
				const std::string itemLabel = fmt::format("[{}] {}{}", dev.deviceId, dev.name, dev.isDefault ? " *" : "");
				if (ImGui::Selectable(itemLabel.c_str(), inOutDeviceId == dev.deviceId))
				{
					inOutDeviceId = dev.deviceId;
					modified = true;
				}
			}
			ImGui::EndCombo();
		}
		EditorUI::EndPropertyTable();
	}

	if (runtimeCapturing)
	{
		const std::string capStr = fmt::format(fmt::runtime(LOCAL("Inspector.AvatarMicStatusCapturing")),
			runtimeDeviceName.empty() ? LOCAL("Inspector.AvatarMicSystemDefault") : runtimeDeviceName);
		ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", capStr.c_str());
	}
	else
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.AvatarMicStatusIdle"));
	}

	const std::string meterOverlay = fmt::format(fmt::runtime(LOCAL("Inspector.AvatarMicVolumeMeter")), runtimeRms, runtimeJawOpen);
	ImGui::ProgressBar(std::clamp(runtimeJawOpen, 0.0f, 1.0f), ImVec2(-FLT_MIN, 0.0f), meterOverlay.c_str());

	if (vowels5)
	{
		const std::string vowelStr = fmt::format(fmt::runtime(LOCAL("Inspector.AvatarMicVowels")),
			vowels5[0], vowels5[1], vowels5[2], vowels5[3], vowels5[4]);
		ImGui::TextDisabled("%s", vowelStr.c_str());
	}
	ImGui::PopID();
	return modified;
}
#endif

static bool IsInvalidSplineClose(const Engine::SplineComponent& spline, bool wasClosed)
{
	return !wasClosed && spline.Closed && !spline.IsValid();
}

static bool TryInitializeAppendedSplinePoint(Engine::SplineComponent& spline)
{
	auto& points = spline.Points;
	if (points.empty() || points.size() > Engine::SplineComponent::MaxControlPoints)
		return false;

	const size_t oldCount = points.size() - 1;
	if (oldCount == 0)
		return true;

	auto& added = points.back();
	const auto& last = points[oldCount - 1];

	if (spline.Closed && oldCount >= 3)
	{
		std::array<glm::vec3, Engine::SplineComponent::MaxControlPoints> positions{};
		for (size_t i = 0; i < oldCount; ++i)
			positions[i] = points[i].Position;

		const double parameter = 1.0 - 0.5 / static_cast<double>(oldCount);
		const auto previousPositions = std::span<const glm::vec3>(positions.data(), oldCount);
		Engine::SplineSample sample;
		if (!Engine::SplineCurve::Evaluate(previousPositions, true, parameter, sample))
			return false;

		added.Position = sample.Position;
		added.RollDegrees = std::lerp(last.RollDegrees, points.front().RollDegrees, 0.5f);
		return std::isfinite(added.RollDegrees);
	}

	glm::dvec3 step(0.0, 0.0, 1.0);
	if (oldCount >= 2 && last.Position != points[oldCount - 2].Position)
		step = glm::dvec3(last.Position) - glm::dvec3(points[oldCount - 2].Position);

	const glm::dvec3 position = glm::dvec3(last.Position) + step;
	const double limit = (std::numeric_limits<float>::max)();
	for (int axis = 0; axis < 3; ++axis)
	{
		if (!std::isfinite(position[axis]) || std::abs(position[axis]) > limit)
			return false;
	}

	added.Position = glm::vec3(position);
	added.RollDegrees = last.RollDegrees;
	return added.Position != last.Position && std::isfinite(added.RollDegrees);
}

void InspectorPanel::DrawEntityProperties(Engine::Entity entity)
{
	Engine::Scene* scene = entity.GetScene();

	if (scene == nullptr)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.NoScene"));
		return;
	}

	auto& world = scene->GetRegistry();
	const entt::entity handle = entity.GetEntityHandle();

	if (!world.valid(handle))
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.EntityUnavailable"));
		return;
	}

	auto& entityEditState = GetReflectionEntityEditState(world, handle);

	const auto* registry = Engine::ReflectionRegistry::IsCreated() ?
		&Engine::ReflectionRegistry::Get().GetRegistry() : nullptr;

	ImGui::TextUnformatted(LOCAL_CSTR("Inspector.Components"));
	ImGui::Separator();
	const std::string entityId = std::to_string(entt::to_integral(entity.GetEntityHandle()));

	ImGui::PushID(static_cast<const void*>(scene));
	ImGui::PushID(entityId.c_str());

	std::size_t componentCount = 0;
	bool refreshWorldMatrices = false;
	bool anyChanged = false;
	bool componentEnableChanged = false;
	const std::array targets{ handle };
	auto& history = Application::Get().GetEditHistory();

	const bool cacheValid = m_CachedSnapshot && m_CachedEntity == handle &&
		m_CachedScene == scene && m_CachedRevision == history.Revision();

	if (!cacheValid && history.Enabled())
	{
		m_CachedSnapshot = SceneEditSnapshot::Capture(*scene, targets);
		m_CachedEntity = handle;
		m_CachedScene = scene;
		m_CachedRevision = history.Revision();
		m_LastPropertyJsonCache.clear();
	}
	else if (!history.Enabled())
	{
		m_CachedSnapshot = {};
		m_CachedEntity = entt::null;
		m_CachedScene = nullptr;
		m_CachedRevision = 0;
		m_LastPropertyJsonCache.clear();
	}

	SceneEditSnapshot before = m_CachedSnapshot;
	ImGui::BeginDisabled(!history.Enabled() || !before);

	// Resolve prefab override baseline once per selected entity frame (cached by path + mtime).
	entt::entity prefabRootHandle = entt::null;
	std::wstring prefabAssetPath;
	uint64 prefabLocalId = 0;
	const bool isPrefabInstance = PrefabOverrideDiffCache::ResolvePrefabLocalId(
		*scene, handle, prefabRootHandle, prefabAssetPath, prefabLocalId);
	std::vector<PrefabPropertyOverride> entityOverrides;
	if (isPrefabInstance)
		GetPrefabOverrideDiffCache().CollectEntityOverrides(*scene, handle, prefabAssetPath, entityOverrides, prefabLocalId);
	std::string lastDiffProperty;
	entt::id_type lastDiffComponentId = 0;
	std::string lastDiffBeforeJson;
	std::string lastDiffAfterJson;
	bool multipleDiffProperties = false;

	struct ReflectedItem
	{
		const reflection::TypeInfo* type = nullptr;
		reflection::ObjectView object;
	};
	std::vector<ReflectedItem> items;

	const auto result = scene->ForEachReflectedComponent(entity,
		[&](const reflection::TypeInfo& type, const reflection::ObjectView& object)
		{
			if (!ReflectionPropertyDrawer::IsVisible(type)) return true;
			if (object.Is<Engine::NameComponent>() || object.Is<Engine::IDComponent>()) return true;
			items.push_back({ &type, object });
			return true;
		});

	// 엔티티의 컴포넌트 표시 순서(ComponentOrder) 동기화 및 정렬
	auto& order = entityEditState.ComponentOrder;
	std::erase_if(order, [&](const std::string& name)
		{
			return std::ranges::none_of(items, [&](const auto& item) { return item.type->QualifiedName == name; });
		});
	for (const auto& item : items)
	{
		if (std::ranges::find(order, item.type->QualifiedName) == order.end())
			order.push_back(item.type->QualifiedName);
	}
	std::ranges::sort(items, [&](const auto& a, const auto& b)
		{
			const auto itA = std::ranges::find(order, a.type->QualifiedName);
			const auto itB = std::ranges::find(order, b.type->QualifiedName);
			return itA < itB;
		});

	std::string componentToRemove;
	std::string componentToSavePreset;
	std::string componentToApplyPreset;
	for (std::size_t i = 0; i < items.size(); ++i)
	{
		const auto& [typePtr, object] = items[i];
		const auto& type = *typePtr;
		++componentCount;

		const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(std::string_view(type.QualifiedName));
		const bool isPresettable = entry != nullptr && ComponentPresetService::IsComponentPresettable(*entry);

		// 헤더바에서만 띄울 컨텍스트 메뉴 람다 정의
		auto drawHeaderMenu = [&]()
			{
				const bool isRemovable = !object.Is<Engine::TransformComponent>();
				if (ImGui::MenuItem(LOCAL_LABEL("Inspector.MoveUp").c_str(), nullptr, false, i > 0))
				{
					std::swap(order[i], order[i - 1]);
				}
				if (ImGui::MenuItem(LOCAL_LABEL("Inspector.MoveDown").c_str(), nullptr, false, i + 1 < items.size()))
				{
					std::swap(order[i], order[i + 1]);
				}
				ImGui::Separator();
				if (ImGui::MenuItem(LOCAL_LABEL("Preset.SaveMenu").c_str(), nullptr, false, isPresettable))
				{
					componentToSavePreset = type.QualifiedName;
				}
				if (ImGui::MenuItem(LOCAL_LABEL("Preset.ApplyMenu").c_str(), nullptr, false, isPresettable))
				{
					componentToApplyPreset = type.QualifiedName;
				}
				ImGui::Separator();
				if (ImGui::MenuItem(LOCAL_LABEL("Inspector.RemoveComponent").c_str(), nullptr, false, isRemovable))
				{
					componentToRemove = type.QualifiedName;
				}
			};

		Engine::TransformComponent* transform = nullptr;
		if (object.Is<Engine::TransformComponent>() && !object.IsReadOnly())
			transform = scene->GetRegistry().try_get<Engine::TransformComponent>(handle);

		if (transform != nullptr)
		{
			const glm::quat previousRotation = transform->rotation;
			const glm::vec3 previousEuler = transform->eulerRotation;
			if (!transform->SynchronizeRotation())
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.RotationRestored"));
			refreshWorldMatrices |= transform->rotation != previousRotation || transform->eulerRotation != previousEuler;
		}

		auto& componentSettings = entityEditState.Components[type.QualifiedName];
		componentSettings.LastEditedProperty.clear();
		componentSettings.OverriddenProperties.clear();
		componentSettings.OnRevertOverride = {};
		componentSettings.OnApplyOverride = {};
		if (isPrefabInstance)
		{
			for (const auto& ov : entityOverrides)
			{
				if (ov.ComponentTypeId == entry->StorageId)
					componentSettings.OverriddenProperties.insert(ov.PropertyPath);
			}
			componentSettings.OnRevertOverride = [scene, handle, prefabAssetPath, compId = entry->StorageId, prefabLocalId](const std::string& propName)
			{
				if (GetPrefabOverrideDiffCache().RevertProperty(*scene, handle, prefabAssetPath, compId, propName,
						&Application::Get().GetEditHistory(), prefabLocalId))
				{
					NotificationManager::Get().AddNotification(
						LOCAL("ResourceType.Prefab"), LOCAL_FMT("Prefab.PropertyReverted", propName), ELogLevel::Info, 3.0f);
				}
			};
			componentSettings.OnApplyOverride = [scene, handle, prefabAssetPath, compId = entry->StorageId, prefabLocalId](const std::string& propName)
			{
				if (GetPrefabOverrideDiffCache().ApplyPropertyToPrefab(*scene, handle, prefabAssetPath, compId, propName, prefabLocalId))
				{
					NotificationManager::Get().AddNotification(
						LOCAL("ResourceType.Prefab"), LOCAL_FMT("Prefab.PropertyApplied", propName), ELogLevel::Info, 3.0f);
				}
				else
				{
					NotificationManager::Get().AddNotification(
						LOCAL("ResourceType.Prefab"), LOCAL_FMT("Prefab.PropertyApplyFailed", propName), ELogLevel::Error, 4.0f);
				}
			};
		}
		bool changed = false;
		std::optional<bool> requestedEnable;
		ComponentHeaderActions headerActions;
		headerActions.DrawMenu = drawHeaderMenu;

		// 본 이름 프로퍼티는 이 컴포넌트가 묶인 모델의 스켈레톤에서 고른다. 소켓 부착은 대상 엔티티의 스켈레톤을 쓴다.
		const Engine::Skeleton* boneSkeleton = nullptr;
		if (object.Is<Engine::AnimatorComponent>() || type.QualifiedName == "Engine::AnimationIKComponent")
			boneSkeleton = FindEntitySkeleton(world, handle);
		else if (const auto* socket = world.try_get<Engine::SocketAttachmentComponent>(handle); socket && object.Is<Engine::SocketAttachmentComponent>())
			boneSkeleton = FindEntitySkeleton(world, socket->targetEntity);
		const BoneNameSkeletonScope boneNameScope(boneSkeleton);
		// 이벤트 바인딩의 Graph·Script 대상 후보는 대상 엔티티(targetEntity, 0이면 이 엔티티)의 그래프·스크립트에서 고른다.
		std::function<std::vector<std::string>(Engine::EEventBindingKind, std::uint64_t)> eventGraphTags;
		if (object.Is<Engine::EventBindingComponent>())
			eventGraphTags = [scene, &world, handle](Engine::EEventBindingKind kind, std::uint64_t targetId)
			{
				const auto target = targetId != 0 ? scene->FindEntityById(targetId) : Engine::Entity::Null();
				const auto entity = targetId == 0 ? handle : target ? target.GetEntityHandle() : entt::null;
				return Engine::EventBindingSystem::GetTargetCandidates(kind, &world, entity);
			};
		const EventBindingGraphTagsScope eventGraphTagsScope(eventGraphTags ? &eventGraphTags : nullptr);
		if (entry)
		{
			headerActions.Enabled = entry->IsEnabled(world, handle);
			if (!entry->CanDisable()) headerActions.EnableTooltipKey = "Inspector.ComponentAlwaysEnabled";
			headerActions.EnableProperty = entry->FindEnableProperty();
			if (entry->CanDisable() && !object.IsReadOnly() &&
				(!headerActions.EnableProperty ||
					!componentSettings.ReadOnlyProperties.contains(headerActions.EnableProperty->Name)))
				headerActions.SetEnabled = [&](bool enabled) { requestedEnable = enabled; };
		}

		const auto drawCollider = [&]<typename T>()
		{
			auto& current = world.get<T>(handle);
			T candidate = current;
			if (!ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, &componentSettings, &headerActions)) return false;
			if (!TryCommitInspectorCollider(current, std::move(candidate)))
			{
				EditorUI::TextWrappedDisabled(LocalizeInspectorText("Inspector.InvalidValue").c_str());
				return false;
			}
			return true;
		};
		const auto drawUI = [&]<typename T>()
		{
			auto& current = world.get<T>(handle);
			T candidate = current;
			if (!ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, &componentSettings, &headerActions)) return false;
			if (!Engine::UILayout::IsValid(candidate))
			{
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.LayoutRejected"));
				return false;
			}
			const T previous = current;
			current = candidate;
			const auto canvas = Engine::UILayout::FindCanvas(world, handle);
			std::vector<Engine::UIElementLayout> layouts;
			if (canvas != entt::null && !Engine::UILayout::Build(world, canvas, layouts))
			{
				current = previous;
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.CanvasInvalidated"));
				return false;
			}
			return true;
		};

		if (transform)
		{
			auto candidate = *transform;
			// 랜드스케이프 타일 Transform은 격자에서 계산되므로 읽기 전용으로 보인다(R1-2). 저장되는 편집 상태는 건드리지 않는다.
			auto tileSettings = componentSettings;
			const bool landscapeTile = Engine::TerrainUtility::IsLandscapeTile(world, handle);
			if (landscapeTile) tileSettings.ReadOnlyProperties.insert({ "position", "eulerRotation", "scale", "absolute" });
			if (ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, landscapeTile ? &tileSettings : &componentSettings, &headerActions))
			{
				changed = TransformPropertyEditor::ApplyCandidate(world, handle, candidate);
				if (!changed) EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.TransformRejected"));
			}
		}
		else if (object.Is<Engine::CanvasComponent>()) changed = drawUI.operator() < Engine::CanvasComponent > ();
		else if (object.Is<Engine::RectTransformComponent>()) changed = drawUI.operator() < Engine::RectTransformComponent > ();
		else if (object.Is<Engine::UIImageComponent>()) changed = drawUI.operator() < Engine::UIImageComponent > ();
		else if (object.Is<Engine::UIButtonComponent>()) changed = drawUI.operator() < Engine::UIButtonComponent > ();
		else if (object.Is<Engine::UITextComponent>()) changed = drawUI.operator() < Engine::UITextComponent > ();
		else if (object.Is<Engine::ColliderComponent>()) changed = drawCollider.operator() < Engine::ColliderComponent > ();
		else if (object.Is<Engine::Collider2DComponent>()) changed = drawCollider.operator() < Engine::Collider2DComponent > ();
		else if (object.Is<Engine::AudioSourceComponent>())
		{
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				auto& audioSource = world.get<Engine::AudioSourceComponent>(handle);
				ImGui::Spacing();
				if (audioSource.IsPlaying())
				{
					ImGui::TextColored(ImVec4(0.2f, 0.9f, 0.2f, 1.f), "%s", LOCAL_CSTR("AudioPreview.Playing"));
					ImGui::SameLine();
					if (ImGui::Button(LOCAL_LABEL("EditorCommon.Stop").c_str())) audioSource.Stop();
					ImGui::SameLine();
					if (ImGui::Button(LOCAL_LABEL("EditorCommon.Pause").c_str())) audioSource.Pause();
				}
				else
				{
					ImGui::TextDisabled("%s", LOCAL_CSTR("AudioPreview.Stopped"));
					ImGui::SameLine();
					if (ImGui::Button(LOCAL_LABEL("EditorCommon.Play").c_str())) audioSource.Play();
				}
			}
		}
		else if (object.Is<Engine::SpriteAnimationComponent>())
		{
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			auto& anim = world.get<Engine::SpriteAnimationComponent>(handle);
			auto* renderer = world.try_get<Engine::SpriteRendererComponent>(handle);
			ImGui::Spacing();
			ImGui::Separator();
			const int frameCount = static_cast<int>(anim.frames.size());
			if (frameCount <= 0)
			{
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("SpriteAnimation.NoFrames"));
			}
			else
			{
				// 1. 타임라인 프레임 슬라이더
				int currentFrame = anim.currentFrameIndex;
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%s", LOCAL_CSTR("SpriteAnimation.Timeline"));
				ImGui::SameLine();
				ImGui::SetNextItemWidth(-FLT_MIN); // 남은 가용 폭을 100% 꽉 채움
				const std::string sliderLabel = fmt::format("{} / {}", currentFrame + 1, frameCount);
				if (ImGui::SliderInt("##AnimTimelineSlider", &currentFrame, 0, frameCount - 1, sliderLabel.c_str()))
				{
					anim.SetFrame(currentFrame);
					if (renderer&& currentFrame >= 0 && currentFrame < frameCount)
						renderer->spriteHandle = anim.frames[currentFrame];
					changed = true;
				}
				// 2. 에디터 뷰포트 실시간 미리보기 재생 컨트롤
				static bool s_EditorPreviewActive = false;
				static entt::entity s_PreviewEntity = entt::null;
				const bool isPreviewing = (s_EditorPreviewActive && s_PreviewEntity == handle);
				EditorUI::ToolbarLayout playbackToolbar;
				if (isPreviewing)
				{
					const float dt = ImGui::GetIO().DeltaTime;
					const float fps = anim.framesPerSecond > 0.0f ? anim.framesPerSecond : 12.0f;
					const float frameDuration = std::max(1.0f / fps, 0.001f);
					anim.elapsedTime += dt * std::abs(anim.playRate);
					while (anim.elapsedTime >= frameDuration)
					{
						anim.elapsedTime -= frameDuration;
						anim.currentFrameIndex = (anim.currentFrameIndex + 1) % frameCount;
						if (renderer) renderer->spriteHandle = anim.frames[anim.currentFrameIndex];
					}
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.2f, 0.9f, 0.2f, 1.0f));
					playbackToolbar.Text(LOCAL_CSTR("SpriteAnimation.Previewing"), false);
					ImGui::PopStyleColor();

					if (playbackToolbar.Button("SpriteAnimation.Pause", ICON_FA_PAUSE, "SpriteAnimation.Pause"))
						s_EditorPreviewActive = false;

					if (playbackToolbar.Button("SpriteAnimation.Stop", ICON_FA_STOP, "SpriteAnimation.Stop"))
					{
						s_EditorPreviewActive = false;
						anim.SetFrame(0);
						if (renderer && !anim.frames.empty()) renderer->spriteHandle = anim.frames[0];
					}
				}
				else
				{
					playbackToolbar.Text(LOCAL_CSTR("SpriteAnimation.Stopped"));

					if (playbackToolbar.Button("SpriteAnimation.Preview", ICON_FA_PLAY, "SpriteAnimation.Preview"))
					{
						s_EditorPreviewActive = true;
						s_PreviewEntity = handle;
					}

					if (playbackToolbar.Button("SpriteAnimation.Reset", ICON_FA_ROTATE_LEFT, "SpriteAnimation.Reset"))
					{
						anim.SetFrame(0);
						if (renderer && !anim.frames.empty()) renderer->spriteHandle = anim.frames[0];
					}
				}
				if (!renderer)
				{
					ImGui::Spacing();
					EditorUI::TextWrappedColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f), LOCAL_CSTR("SpriteAnimation.MissingRendererWarning"));
				}
			}
			}
		}
		else if (object.Is<Engine::AnimatorComponent>())
		{
			componentSettings.HiddenProperties.insert("controllerPath");
            auto& animator = world.get<Engine::AnimatorComponent>(handle);
            const auto previousClip = animator.currentClip;
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			const auto* compactRenderer = Engine::TryGetEnabledComponent<Engine::ModelRendererComponent>(world, handle);
            const auto* compactModel = compactRenderer ? compactRenderer->modelHandle.Get() : nullptr;
            const auto compactSkeleton = compactModel ? compactModel->GetSkeleton() : Engine::ResourceHandle<Engine::Skeleton>{};
            const auto* skeleton = compactModel ? compactSkeleton.Get() : Engine::FindEnabledSkeletonInHierarchy(world, handle);
            auto* clip = animator.currentClip.Get();
            auto evaluatePreview = [&]()
            {
                if (skeleton && clip)
                {
                    animator.compactPoseSkeleton = compactSkeleton;
                    Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skeleton,
                        animator.currentTime, animator.finalBoneMatrices, animator.isLooping);
                }
            };
            if (compactModel && previousClip != animator.currentClip)
            {
                animator.currentTime = 0.f;
                animator.finalBoneMatrices.clear();
                animator.localBonePose.clear();
                animator.blendFromPose.clear();
                evaluatePreview();
            }
            if (compactModel && !animator.runtimeState.HasStateMachine())
            {
                const auto animations = compactModel->GetAnimations();
                if (!animations.empty())
                {
                    const auto selected = clip ? Engine::Unicode::WideToUtf8(clip->GetKey()) : LOCAL("ResourcePicker.None");
                    ImGui::Text("%s", LOCAL_CSTR("Animator.ModelClips"));
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (ImGui::BeginCombo("##CompactModelClips", selected.c_str()))
                    {
                        for (const auto& animation : animations)
                        {
                            const auto* candidate = animation.Get();
                            if (!candidate) continue;
                            const auto name = Engine::Unicode::WideToUtf8(candidate->GetKey());
                            if (ImGui::Selectable(name.c_str(), animation == animator.currentClip))
                            {
                                animator.currentClip = animation;
                                animator.currentTime = 0.0f;
                                clip = animator.currentClip.Get();
                                evaluatePreview();
                                changed = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                }
            }
            ImGui::Spacing();
			ImGui::Separator();

			// ── Animator Controller 에셋 선택 UI ──
			ImGui::Text("%s", LOCAL_CSTR("Animator.ControllerPath"));
			std::string pickedController;
			if (Editor::DrawInspectorAssetPathPicker(animator.controllerPath, pickedController, AnimatorControllerPicker))
			{
				if (pickedController.empty())
				{
					animator.ClearController();
					changed = true;
				}
				else if (animator.LoadController(pickedController))
				{
					changed = true;
				}
				else
				{
					NotificationManager::Get().AddNotification(LOCAL("Animator.ControllerPath"), LOCAL("ResourcePicker.Rejected"), ELogLevel::Warn);
				}
			}
			ImGui::Spacing();

			// ▼▼▼ 여기에 삽입 (1004번 라인) ▼▼▼
			if (animator.runtimeState.HasStateMachine())
			{
				ImGui::Spacing();
				ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_CSTR("Animator.StateMachine"));
				const std::string curStateText = std::string(LOCAL_CSTR("Animator.CurrentState")) + ": " + animator.runtimeState.GetCurrentStateName();
				EditorUI::TextEllipsis(curStateText.c_str());

				if (animator.runtimeState.IsTransitioning())
				{
					const float progress = animator.runtimeState.GetTransitionProgress();
					ImGui::ProgressBar(progress, ImVec2(-1.0f, 0.0f), fmt::format("{:.1f}%", progress * 100.0f).c_str());
				}

				ImGui::Spacing();
				ImGui::TextDisabled("%s", LOCAL_CSTR("Animator.Parameters"));
				auto& params = animator.runtimeState.GetParameters().GetAll();
				if (Editor::ScopedInspectorListRegion list("AnimatorParameterList", params.size() > 8u); list)
				{
					if (EditorUI::BeginPropertyTable("AnimatorRuntimeParameterFields", EditorUI::InspectorPropertyTableStyle()))
					{
						for (auto& [paramName, paramData] : params)
						{
							ImGui::PushID(paramName.c_str());
							EditorUI::PropertyLabel(paramName.c_str());
							EditorUI::PropertyValue();
							ImGui::SetNextItemWidth(-FLT_MIN);
							switch (paramData.type)
							{
							case Engine::EAnimatorParamType::Float:
								if (ImGui::DragFloat("##Value", &paramData.floatValue, 0.05f)) changed = true;
								break;
							case Engine::EAnimatorParamType::Int:
								if (ImGui::DragInt("##Value", &paramData.intValue)) changed = true;
								break;
							case Engine::EAnimatorParamType::Bool:
								if (ImGui::Checkbox("##Value", &paramData.boolValue)) changed = true;
								break;
							case Engine::EAnimatorParamType::Trigger:
							{
								EditorUI::TextButtonOptions triggerOptions;
								triggerOptions.FullWidth = true;
								if (EditorUI::TextButton("AnimatorTrigger", "Animator.Trigger", triggerOptions))
								{
									animator.SetTrigger(paramName);
									changed = true;
								}
								break;
							}
							}
							ImGui::PopID();
						}
						EditorUI::EndPropertyTable();
					}
				}
				ImGui::Separator();
			}

			if (!clip)
			{
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Animator.NoClipAssigned"));
			}
			else
			{
				const float tps = clip->GetTicksPerSecond() > 0.0 ? static_cast<float>(clip->GetTicksPerSecond()) : 25.0f;
				const float durationSec = static_cast<float>(clip->GetDuration() / tps);
				// 1. 타임라인 시간 슬라이더
				float currentTime = animator.currentTime;
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%s", LOCAL_CSTR("Animator.Timeline"));
				ImGui::SameLine();
				ImGui::SetNextItemWidth(-FLT_MIN); // 남은 가용 폭을 100% 꽉 채움
				const std::string sliderLabel = fmt::format("{:.2f}s / {:.2f}s", currentTime, durationSec);
				if (ImGui::SliderFloat("##AnimTimeSlider", &currentTime, 0.0f, durationSec, sliderLabel.c_str()))
				{
					animator.currentTime = currentTime;
					evaluatePreview();
					changed = true;
				}
				// 2. 에디터 뷰포트 실시간 미리보기 재생 컨트롤
				static bool s_AnimatorPreviewActive = false;
				static entt::entity s_AnimatorPreviewEntity = entt::null;
				const bool isPreviewing = (s_AnimatorPreviewActive && s_AnimatorPreviewEntity == handle);
				EditorUI::ToolbarLayout playbackToolbar;
				if (isPreviewing)
				{
					const float dt = ImGui::GetIO().DeltaTime;
					animator.currentTime += dt * animator.playRate;
					if (durationSec > 0.0f && animator.isLooping)
						animator.currentTime = std::fmod(animator.currentTime, durationSec);
                    else if (durationSec > 0.0f) animator.currentTime = std::clamp(animator.currentTime, 0.0f, durationSec);
					evaluatePreview();
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.2f, 0.9f, 0.2f, 1.0f));
					playbackToolbar.Text(LOCAL_CSTR("Animator.Previewing"), false);
					ImGui::PopStyleColor();

					if (playbackToolbar.Button("Animator.Pause", ICON_FA_PAUSE, "Animator.Pause"))
						s_AnimatorPreviewActive = false;

					if (playbackToolbar.Button("Animator.Stop", ICON_FA_STOP, "Animator.Stop"))
					{
						s_AnimatorPreviewActive = false;
						animator.currentTime = 0.0f;
						evaluatePreview();
					}
				}
				else
				{
					playbackToolbar.Text(LOCAL_CSTR("Animator.Stopped"));

					if (playbackToolbar.Button("Animator.Preview", ICON_FA_PLAY, "Animator.Preview"))
					{
						s_AnimatorPreviewActive = true;
						s_AnimatorPreviewEntity = handle;
					}

					if (playbackToolbar.Button("Animator.Reset", ICON_FA_ROTATE_LEFT, "Animator.Reset"))
					{
						animator.currentTime = 0.0f;
						evaluatePreview();
					}
				}
				if (!compactModel && !skeleton)
				{
					ImGui::Spacing();
					EditorUI::TextWrappedColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f), LOCAL_CSTR("Animator.MissingRendererWarning"));
				}
			}
			// AvatarController가 없을 때 루트 Animator에서도 하위 모든 서브메시(Face-0..6 등)의 모프를 한 번에 조작
#if BAM_WITH_AVATAR_MODULE
			if (!world.all_of<Engine::AvatarControllerComponent>(handle) && DrawSubtreeMorphTargetsUI(world, handle))
#else
			if (DrawSubtreeMorphTargetsUI(world, handle))
#endif
				changed = true;
			}
		}
		else if (object.Is<Engine::ParticleEmitterComponent>())
		{
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			auto& emitter = world.get<Engine::ParticleEmitterComponent>(handle);
			ImGui::Spacing();
			ImGui::Separator();

			// 실시간 활성 파티클 수 표시
			ImGui::Text("%s: %zu / %u", LOCAL_CSTR("Particle.ActiveCount"), emitter.particles.size(), emitter.maxParticles);

			// 재생 제어 툴바
			EditorUI::ToolbarLayout playbackToolbar;
			if (playbackToolbar.Button("Particle.Play", ICON_FA_PLAY, "Particle.Play"))
			{
				emitter.Play();
			}

			if (playbackToolbar.Button("Particle.Pause", ICON_FA_PAUSE, "Particle.Pause"))
			{
				emitter.Pause();
			}

			if (playbackToolbar.Button("Particle.Stop", ICON_FA_STOP, "Particle.Stop"))
			{
				emitter.Stop();
			}

			if (playbackToolbar.Button("Particle.Reset", ICON_FA_ROTATE_LEFT, "Particle.Reset"))
			{
				emitter.Reset();
			}
			}
		}
		else if (object.Is<Engine::ActionTimelineComponent>())
		{
			componentSettings.HiddenProperties.insert("timelineAsset");
			componentSettings.HiddenProperties.insert("timelinePath");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			auto& timeline = world.get<Engine::ActionTimelineComponent>(handle);
			ImGui::Spacing();
			ImGui::Separator();

			// 1. 에셋 파일 브라우저 UI
			ImGui::Text("%s", LOCAL_CSTR("Timeline.AssetFile"));
			std::string pickedTimeline;
			if (Editor::DrawInspectorAssetPathPicker(timeline.timelinePath, pickedTimeline, ActionTimelinePicker))
			{
				timeline.timelinePath = std::move(pickedTimeline);
				changed = true;
			}

			// 2. 재생 / 프리뷰 제어 툴바
			ImGui::Spacing();
			EditorUI::ToolbarLayout playbackToolbar;
			const bool isEditing = !PIEManager::IsCreated() || PIEManager::Get().IsEditing();
			if (isEditing)
			{
#if BAM_WITH_TIMELINE_MODULE
				const bool canPreview = !timeline.timelinePath.empty() && AnimationTimelinePanel::GetActivePanel() != nullptr;
				ImGui::BeginDisabled(!canPreview);
				if (playbackToolbar.Button("Timeline.PreviewPlay", ICON_FA_PLAY, "Timeline.PreviewPlay"))
				{
					if (auto* panel = AnimationTimelinePanel::GetActivePanel())
						panel->RequestPreviewPlayback(Engine::Utf8ToPath(timeline.timelinePath));
				}
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("%s", LOCAL_CSTR(canPreview ? "Timeline.PreviewPlayTooltip" : "Timeline.PreviewNoAssetTooltip"));
#else
				(void)playbackToolbar;
#endif
			}
			else
			{
				if (playbackToolbar.Button("Particle.Play", ICON_FA_PLAY, "Particle.Play"))
				{
					timeline.Play();
				}

				if (playbackToolbar.Button("Particle.Pause", ICON_FA_PAUSE, "Particle.Pause"))
				{
					timeline.Pause();
				}

				// 끝까지 재생한 세션은 이어서 재생할 구간이 없다. 길이는 종료 정책에 따라 달라지므로 시간 대신 완료 표시로 판정한다.
				const bool canResume = !timeline.isPlaying && (timeline.isLooping || !timeline.playbackCompleted);
				ImGui::BeginDisabled(!canResume);
				if (playbackToolbar.Button("Timeline.Resume", ICON_FA_PLAY, "EditorCommon.Resume"))
				{
					timeline.Resume();
				}
				ImGui::EndDisabled();

				if (playbackToolbar.Button("Particle.Stop", ICON_FA_STOP, "Particle.Stop"))
				{
					timeline.Stop();
				}

				ImGuiTextBuffer elapsedText;
				elapsedText.appendf(LOCAL_CSTR("Inspector.ElapsedSeconds"), timeline.currentTime);
				playbackToolbar.Text(elapsedText.c_str());
			}

			// 타임라인 편집기는 경로 필드 더블클릭으로 연다(미저장 확인을 거치는 공용 리소스 편집기 경로).
			}
		}
		else if (object.Is<Engine::GraphBindingComponent>())
		{
			// 경로 문자열 입력 대신 로직 그래프만 보여주는 피커를 쓴다. 고른 경로는 가상 URI로 저장되어 이동·이름 변경 시 참조 갱신 대상이 된다.
			componentSettings.HiddenProperties.insert("graphFile");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				auto& binding = world.get<Engine::GraphBindingComponent>(handle);
				ImGui::Text("%s", LOCAL_CSTR("PROP_GRAPH_FILE"));
				std::string pickedGraph;
				if (Editor::DrawInspectorAssetPathPicker(Engine::Unicode::WideToUtf8(binding.graphFile), pickedGraph, LogicGraphPicker))
				{
					binding.graphFile = Engine::Unicode::Utf8ToWide(pickedGraph);
					changed = true;
				}
			}
		}
#if BAM_WITH_AI_MODULE
		else if (object.Is<Engine::AIControllerComponent>())
		{
			// 경로 문자열 대신 상태 머신·Behavior Tree 에셋만 보여주는 피커를 쓴다. 인스턴스를 만들 수 없는 에셋은 받지 않는다.
			componentSettings.HiddenProperties.insert("decisionAssetPath");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				auto& controller = world.get<Engine::AIControllerComponent>(handle);
				ImGui::Text("%s", LOCAL_CSTR("PROP_AI_DECISION_ASSET"));
				std::string pickedAsset;
				if (Editor::DrawInspectorAssetPathPicker(controller.decisionAssetPath, pickedAsset, AIDecisionPicker))
				{
					if (pickedAsset.empty() || CanInstantiateAIDecisionAsset(pickedAsset))
					{
						controller.decisionAssetPath = pickedAsset;
						changed = true;
					}
					else
					{
						NotificationManager::Get().AddNotification(LOCAL("PROP_AI_DECISION_ASSET"), LOCAL("ResourcePicker.Rejected"), ELogLevel::Warn);
					}
				}
				DrawAIControllerRuntime(controller.runtime);
			}
		}
#endif
		else if (object.Is<Engine::SplineComponent>())
		{
			auto& spline = world.get<Engine::SplineComponent>(handle);
			const auto previousPoints = spline.Points;
			const bool previousClosed = spline.Closed;
			const bool wasValid = spline.IsValid();

			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions);

			int addedIndex = -1;
			if (spline.Points.size() == previousPoints.size() + 1)
			{
				if (TryInitializeAppendedSplinePoint(spline))
				{
					addedIndex = static_cast<int>(spline.Points.size() - 1);
				}
				else
				{
					spline.Points.pop_back();
					changed = spline.Points != previousPoints || spline.Closed != previousClosed;
					NotificationManager::Get().AddNotification(
						LOCAL("STRUCT_SPLINE"), LOCAL("Spline.PointEditRejected"), ELogLevel::Warn);
				}
			}
			if (IsInvalidSplineClose(spline, previousClosed))
			{
				spline.Closed = previousClosed;
				changed = spline.Points != previousPoints;
				NotificationManager::Get().AddNotification(
					LOCAL("STRUCT_SPLINE"), LOCAL("Spline.InvalidData"), ELogLevel::Warn);
			}
			if (wasValid && spline.Points.size() < previousPoints.size() && !spline.IsValid())
			{
				spline.Points = previousPoints;
				changed = spline.Closed != previousClosed;
				NotificationManager::Get().AddNotification(
					LOCAL("STRUCT_SPLINE"), LOCAL("Spline.InvalidData"), ELogLevel::Warn);
			}
			if (changed)
			{
				int editedIndex = -1;
				bool structureChanged = previousPoints.size() != spline.Points.size();

				if (!structureChanged)
				{
					for (size_t i = 0; i < spline.Points.size(); ++i)
					{
						if (previousPoints[i] == spline.Points[i])
							continue;

						if (editedIndex >= 0)
						{
							structureChanged = true;
							break;
						}

						editedIndex = static_cast<int>(i);
					}
				}

				if (auto* viewport = SceneViewportPanel::GetActiveSceneViewport())
				{
					if (addedIndex >= 0)
						viewport->SelectSplinePoint(scene, handle, addedIndex);
					else if (structureChanged)
						viewport->SelectSplinePoint(scene, handle, -1);
					else if (editedIndex >= 0)
						viewport->SelectSplinePoint(scene, handle, editedIndex);
				}
			}

			if (!spline.IsValid())
				ImGui::TextWrapped("%s", LOCAL_CSTR("Spline.InvalidData"));
		}
		else if (auto* source = world.try_get<Engine::ModelSourceComponent>(handle);
			source && source->isMeshAttachment && object.Is<Engine::SkinnedMeshRendererComponent>())
		{
			auto& current = world.get<Engine::SkinnedMeshRendererComponent>(handle);
			auto candidate = current;
			auto settings = componentSettings;
			settings.ReadOnlyProperties.insert("skeletonHandle");
			if (const auto* mesh = current.meshHandle.Get(); mesh && mesh->HasMorphTargets())
				settings.HiddenProperties.insert("morphWeights");

			bool isOpen = false;
			if (ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, &settings, &headerActions, &isOpen))
			{
				if (candidate.meshHandle != current.meshHandle &&
					scene->ReplaceLinkedSkinnedPartMesh(entity, candidate.meshHandle) != Engine::EResult::Success)
				{
					EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.SkinnedPartMeshRejected"));
				}
				else
				{
					if (candidate.materialHandle != current.materialHandle)
						source->useModelMaterial = false;
					current.materialHandle = std::move(candidate.materialHandle);
					current.castShadow = candidate.castShadow;
					current.receiveDecals = candidate.receiveDecals;
					if (!settings.HiddenProperties.contains("morphWeights"))
						current.morphWeights = std::move(candidate.morphWeights);
					changed = true;
				}
			}
			if (isOpen && DrawSkinnedMeshMorphTargetsUI(current))
				changed = true;
		}
        else if (object.Is<Engine::SocketAttachmentComponent>())
        {
            auto& socket = world.get<Engine::SocketAttachmentComponent>(handle);
            auto settings = componentSettings;
            const auto getModel = [&]() -> const Engine::Model*
            {
                const auto* target = world.valid(socket.targetEntity) ?
                    Engine::TryGetEnabledComponent<Engine::ModelRendererComponent>(world, socket.targetEntity) : nullptr;
                const auto* model = target ? target->modelHandle.Get() : nullptr;
                return model && model->IsResident() ? model : nullptr;
            };
            const auto previousTarget = socket.targetEntity;
            if (getModel())
            {
                settings.HiddenProperties.insert("modelNodeKey");
                settings.HiddenProperties.insert("boneName");
            }
            else settings.HiddenProperties.insert("modelNodeKey");
            bool isOpen = false;
            changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &settings, &headerActions, &isOpen);
            if (previousTarget != socket.targetEntity)
            {
                socket.modelNodeKey.clear();
                socket.boneName.clear();
                changed = multipleDiffProperties = true;
            }
            const auto* targetModel = getModel();
            if (isOpen && targetModel && EditorUI::BeginPropertyTable("CompactSocketTarget", EditorUI::InspectorPropertyTableStyle()))
            {
                const auto& nodes = targetModel->GetNodes();
                auto path = [&](size_t i)
                {
                    std::string label;
                    for (size_t depth = 0; i < nodes.size() && depth < nodes.size(); ++depth)
                    {
                        const auto name = Engine::Unicode::WideToUtf8(nodes[i].Name);
                        label = label.empty() ? name : name + " / " + label;
                        const auto parent = nodes[i].ParentIndex;
                        if (parent < 0 || static_cast<size_t>(parent) >= i) break;
                        i = static_cast<size_t>(parent);
                    }
                    return label;
                };
                std::string selected = socket.boneName.empty() ? LOCAL("Inspector.ModelBoneRoot") : socket.boneName;
                if (!socket.modelNodeKey.empty())
                {
                    selected = socket.modelNodeKey; // Missing key remains visible; never silently retarget.
                    for (size_t i = 0; i < nodes.size(); ++i)
                        if (Engine::Unicode::WideToUtf8(nodes[i].SourceNodeKey) == socket.modelNodeKey)
                        { selected = Engine::Unicode::WideToUtf8(nodes[i].Name); break; }
                }
                EditorUI::PropertyLabel(LOCAL_CSTR("Inspector.ModelNode"));
                EditorUI::PropertyValue();
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##CompactSocketTarget", selected.c_str(), ImGuiComboFlags_HeightLarge))
                {
                    static char search[128]{};
                    const bool appearing = ImGui::IsWindowAppearing();
                    if (appearing) search[0] = '\0';
                    EditorUI::DrawSearchBar("SocketNodeSearch", search, sizeof(search), "Timeline.SearchBones", EditorUI::SearchBarOptions{0.f, appearing});
                    const std::string filter = Engine::ToLowerStr(search);
                    if (filter.empty() && ImGui::Selectable(LOCAL_CSTR("Inspector.ModelBoneRoot"), socket.modelNodeKey.empty() && socket.boneName.empty()))
                    {
                        socket.modelNodeKey.clear(); socket.boneName.clear();
                        changed = multipleDiffProperties = true;
                    }
                    for (size_t i = 0; i < nodes.size(); ++i)
                    {
                        if (nodes[i].SourceNodeKey.empty() || std::count_if(nodes.begin(), nodes.end(),
                            [&](const auto& n) { return n.SourceNodeKey == nodes[i].SourceNodeKey; }) != 1) continue;
                        const auto key = Engine::Unicode::WideToUtf8(nodes[i].SourceNodeKey);
                        const auto label = path(i);
                        if (!filter.empty() && Engine::ToLowerStr(label).find(filter) == std::string::npos) continue;
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Selectable(label.c_str(), socket.modelNodeKey == key))
                        {
                            socket.modelNodeKey = key; socket.boneName.clear();
                            changed = multipleDiffProperties = true;
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", key.c_str());
                        ImGui::PopID();
                    }
                    // Preserve old bone-name attachments; bone-only entries cover skeletons
                    // whose imported model has no corresponding stable node key.
                    if (const auto* skeleton = targetModel->GetSkeleton().Get())
                    {
                        const auto& bones = skeleton->GetBones();
                        ImGui::PushID("LegacyBone");
                        for (size_t i = 0; i < bones.size(); ++i)
                        {
                            const auto& bone = bones[i];
                            if (std::count_if(bones.begin(), bones.end(), [&](const auto& b) { return b.Name == bone.Name; }) != 1) continue;
                            if (std::count_if(nodes.begin(), nodes.end(), [&](const auto& n) { return n.Name == bone.Name && !n.SourceNodeKey.empty(); }) == 1) continue;
                            const auto name = Engine::Unicode::WideToUtf8(bone.Name);
                            if (!filter.empty() && Engine::ToLowerStr(name).find(filter) == std::string::npos) continue;
                            ImGui::PushID(static_cast<int>(i));
                            if (ImGui::Selectable(name.c_str(), socket.modelNodeKey.empty() && socket.boneName == name))
                            {
                                socket.modelNodeKey.clear(); socket.boneName = name;
                                changed = multipleDiffProperties = true;
                            }
                            ImGui::PopID();
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                EditorUI::EndPropertyTable();
            }
        }
        else if (object.Is<Engine::ModelRendererComponent>())
        {
            auto& modelRenderer = world.get<Engine::ModelRendererComponent>(handle);
            const auto previousModel = modelRenderer.modelHandle;
            auto settings = componentSettings;
            settings.HiddenProperties.insert("partEquipmentOverrides");
            if (!modelRenderer.GetMorphTargetNames().empty()) settings.HiddenProperties.insert("morphWeights");
            bool isOpen = false;
            changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &settings, &headerActions, &isOpen);
            if (previousModel != modelRenderer.modelHandle)
            {
                modelRenderer.materialOverrides.clear();
                modelRenderer.partEquipmentOverrides.clear();
                modelRenderer.morphWeights.clear();
                modelRenderer.morphRuntime.clear();
                modelRenderer.modelViewLODs = {};
                modelRenderer.lodStateModel.Reset();
                multipleDiffProperties = true;
            }
            if (isOpen && !world.all_of<Engine::AnimatorComponent>(handle)
#if BAM_WITH_AVATAR_MODULE
                && !world.all_of<Engine::AvatarControllerComponent>(handle)
#endif
                )
            {
                const auto names = modelRenderer.GetMorphTargetNames();
                const auto morphHeader = fmt::format(fmt::runtime(LOCAL("Inspector.MorphTargetsHeader")), names.size());
                if (DrawMorphTargetSlidersForTargets({}, morphHeader, "CompactModelMorphTargets", { &modelRenderer }))
                    changed = multipleDiffProperties = true;
            }
            if (isOpen && DrawModelRendererMaterialSlots(modelRenderer))
            {
                changed = true;
                multipleDiffProperties = true; // snapshot includes the sparse override list
            }
            const auto* model = modelRenderer.modelHandle.Get();
            if (isOpen && model && model->IsResident() && ImGui::TreeNodeEx("##ModelNodesEquipment",
                ImGuiTreeNodeFlags_SpanAvailWidth, "%s (%zu)", LOCAL_CSTR("Inspector.ModelNodesEquipment"), model->GetNodes().size()))
            {
                const auto& nodes = model->GetNodes();
                // Keep the section header outside the scroll area. Small trees fit their
                // content; expanded character rigs stop growing after twelve rows.
                if (Editor::ScopedInspectorListRegion list("ModelNodeTree", true); list)
                {
                    std::vector<std::vector<size_t>> children(nodes.size());
                    std::vector<size_t> roots;
                    for (size_t i = 0; i < nodes.size(); ++i)
                    {
                        const auto parent = nodes[i].ParentIndex;
                        if (parent < 0 || static_cast<size_t>(parent) >= i) roots.push_back(i);
                        else children[static_cast<size_t>(parent)].push_back(i);
                    }
                    const auto drawNode = [&](auto&& self, size_t i) -> void
                    {
                        const auto& node = nodes[i];
                        ImGui::PushID(static_cast<int>(i));
                        const auto name = Engine::Unicode::WideToUtf8(node.Name);
                        const bool leaf = children[i].empty() && node.MeshIndices.empty();
                        const bool root = node.ParentIndex < 0 || static_cast<size_t>(node.ParentIndex) >= i;
                        const auto flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DrawLinesToNodes |
                            (root ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None) |
                            (leaf ? ImGuiTreeNodeFlags_Leaf : ImGuiTreeNodeFlags_None);
                        const bool open = ImGui::TreeNodeEx("##Node", flags, "%s", name.c_str());
                        if (!node.SourceNodeKey.empty() && ImGui::BeginPopupContextItem("NodeContext"))
                        {
                            if (ImGui::MenuItem(LOCAL_CSTR("Inspector.CopyModelNodeKey")))
                                ImGui::SetClipboardText(Engine::Unicode::WideToUtf8(node.SourceNodeKey).c_str());
                            ImGui::EndPopup();
                        }
                        if (open)
                        {
                            for (size_t j = 0; j < node.MeshAttachmentKeys.size() && j < node.MeshIndices.size(); ++j)
                            {
                                if (node.MeshAttachmentKeys[j].empty() || node.MeshIndices[j] >= model->GetMeshHandles().size()) continue;
                                ImGui::PushID(static_cast<int>(j));
                                const auto& attachment = node.MeshAttachmentKeys[j];
                                auto& overrides = modelRenderer.partEquipmentOverrides;
                                auto match = [&](const auto& value) { return value.model == modelRenderer.modelHandle &&
                                    value.nodeKey == node.SourceNodeKey && value.attachmentKey == attachment; };
                                auto it = std::find_if(overrides.begin(), overrides.end(), match);
                                auto mesh = it != overrides.end() ? it->mesh : model->GetMeshHandles()[node.MeshIndices[j]];
                                ImGui::TextUnformatted(Engine::Unicode::WideToUtf8(attachment).c_str());
                                static constexpr char meshPicker[] = "PartEquipmentMesh";
                                if (Editor::DrawInspectorResourcePicker(mesh, true, true, nullptr, nullptr, &meshPicker))
                                {
                                    if (!mesh.IsValid() || mesh == model->GetMeshHandles()[node.MeshIndices[j]])
                                        std::erase_if(overrides, match);
                                    else if (it != overrides.end()) it->mesh = mesh;
                                    else
                                    {
                                        Engine::ModelPartEquipmentOverride value;
                                        value.model = modelRenderer.modelHandle;
                                        value.nodeKey = node.SourceNodeKey;
                                        value.attachmentKey = attachment;
                                        value.mesh = mesh;
                                        overrides.push_back(std::move(value));
                                    }
                                    changed = multipleDiffProperties = true;
                                }
                                it = std::find_if(overrides.begin(), overrides.end(), match);
                                if (it != overrides.end())
                                {
                                    auto material = it->material;
                                    static constexpr char materialPicker[] = "PartEquipmentMaterial";
                                    if (Editor::DrawInspectorResourcePicker(material, true, true, nullptr, nullptr, &materialPicker))
                                    {
                                        it->material = material;
                                        changed = multipleDiffProperties = true;
                                    }
                                    if (ImGui::SmallButton(LOCAL_CSTR("Inspector.ResetModelEquipment")))
                                    {
                                        std::erase_if(overrides, match);
                                        changed = multipleDiffProperties = true;
                                    }
                                }
                                ImGui::PopID();
                            }
                            for (const size_t child : children[i]) self(self, child);
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    };
                    for (const size_t root : roots) drawNode(drawNode, root);
                }
                ImGui::TreePop();
            }
        }
		else if (object.Is<Engine::SkinnedMeshRendererComponent>())
		{
			auto& skinned = world.get<Engine::SkinnedMeshRendererComponent>(handle);
			auto settings = componentSettings;
			if (const auto* mesh = skinned.meshHandle.Get(); mesh && mesh->HasMorphTargets())
				settings.HiddenProperties.insert("morphWeights");

			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &settings, &headerActions, &isOpen);
			if (isOpen && DrawSkinnedMeshMorphTargetsUI(skinned))
				changed = true;
		}
#if BAM_WITH_AVATAR_MODULE
		else if (object.Is<Engine::AvatarControllerComponent>())
		{
			auto avatarSettings = componentSettings;
			avatarSettings.HiddenProperties.insert("micDeviceId");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &avatarSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				auto& avatar = world.get<Engine::AvatarControllerComponent>(handle);
				ImGui::Spacing();
				ImGui::Separator();
				if (avatar.runtimeVmcListening)
				{
					const std::string listenStr = fmt::format(fmt::runtime(LOCAL("Inspector.AvatarStatusListening")), avatar.runtimeBoundPort);
					ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f), "%s", listenStr.c_str());
				}
				else
				{
					ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.AvatarStatusStopped"));
				}
				ImGui::SameLine();
				ImGui::TextDisabled("|");
				ImGui::SameLine();
				if (avatar.runtimeTrackingActive)
					ImGui::TextColored(ImVec4(0.40f, 0.80f, 1.0f, 1.0f), "%s", LOCAL_CSTR("Inspector.AvatarTrackingActive"));
				else
					ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.AvatarTrackingIdle"));

				const std::string statsStr = fmt::format("{}  |  {}  |  {}",
					fmt::format(fmt::runtime(LOCAL("Inspector.AvatarMappedBones")), avatar.runtimeMappedHumanoidBones),
					fmt::format(fmt::runtime(LOCAL("Inspector.AvatarMappedBlendshapes")), avatar.runtimeMappedBlendshapes),
					fmt::format(fmt::runtime(LOCAL("Inspector.AvatarPacketsReceived")), avatar.runtimePacketsReceived));
				ImGui::TextDisabled("%s", statsStr.c_str());

				if (avatar.enableSpringBone)
				{
					const char* srcLabel = avatar.runtimeSpringBoneFromVrm
						? LOCAL_CSTR("Inspector.AvatarSpringSourceVrm")
						: LOCAL_CSTR("Inspector.AvatarSpringSourceAuto");
					const std::string springStr = fmt::format(fmt::runtime(LOCAL("Inspector.AvatarSpringBones")),
						avatar.runtimeSpringBoneJoints, avatar.runtimeSpringBoneColliders, srcLabel);
					if (avatar.runtimeSpringBoneJoints > 0u)
						ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.95f, 1.0f), "%s", springStr.c_str());
					else
						ImGui::TextDisabled("%s", springStr.c_str());
				}

				const Engine::f32 vowels5[5] = {
					avatar.runtimeMicAa, avatar.runtimeMicIh, avatar.runtimeMicOu, avatar.runtimeMicEe, avatar.runtimeMicOh
				};
				if (DrawAvatarMicrophoneInspectorUI("Avatar3DMic", avatar.enableMicLipSync, avatar.micDeviceId,
					avatar.runtimeMicCapturing, avatar.runtimeMicDeviceName, avatar.runtimeMicRms, avatar.runtimeMicJawOpen, vowels5))
				{
					changed = true;
				}

				if (ImGui::SmallButton(LOCAL_CSTR("Inspector.AvatarAutoMapBlendshapes")))
				{
					auto& mutableAvatar = world.get<Engine::AvatarControllerComponent>(handle);
					std::vector<std::string> morphNames;
					auto collectMorphs = [&](auto& self, entt::entity cur) -> void
					{
						if (!world.valid(cur)) return;
						if (const auto* sr = world.try_get<Engine::SkinnedMeshRendererComponent>(cur))
						{
							if (const auto* mesh = sr->meshHandle.Get(); mesh && mesh->HasMorphTargets())
								for (const auto& t : mesh->GetMorphTargets()) morphNames.push_back(t.name);
						}
						if (const auto* compact = world.try_get<Engine::ModelRendererComponent>(cur))
						{
							const auto names = compact->GetMorphTargetNames();
							morphNames.insert(morphNames.end(), names.begin(), names.end());
						}
						if (const auto* hier = world.try_get<Engine::HierarchyComponent>(cur))
							for (entt::entity child : hier->children) self(self, child);
					};
					collectMorphs(collectMorphs, handle);
					const auto autoMap = Engine::Avatar::BlendshapePresetMap::BuildAutoAliases(morphNames);
					for (const auto& [k, v] : autoMap)
						mutableAvatar.blendshapeAliases[k] = v;
					changed = true;
				}

				if (DrawSubtreeMorphTargetsUI(world, handle))
					changed = true;
			}
		}
#endif
#if BAM_WITH_SIMULATION_MODULE
		else if (object.Is<Engine::ArticulatedPolicyPlayerComponent>())
		{
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				const auto& player = world.get<Engine::ArticulatedPolicyPlayerComponent>(handle);
				ImGui::Spacing();
				ImGui::Separator();
				if (player.runtimePolicyLoaded)
				{
					const std::string activeStr = fmt::format(fmt::runtime(LOCAL("Inspector.RLPolicyLoaded")),
						player.runtimeBackendName.empty() ? "NativeMLP" : player.runtimeBackendName);
					ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f), "%s", activeStr.c_str());
					const std::string statsStr = fmt::format(fmt::runtime(LOCAL("Inspector.RLPolicyStats")),
						player.runtimePhase, player.runtimeLastPoseError, player.runtimeLastInferMs);
					ImGui::TextDisabled("%s", statsStr.c_str());
				}
				else
				{
					ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.RLPolicyUnloaded"));
				}
			}
		}
#endif
#if BAM_WITH_AVATAR_MODULE
		else if (object.Is<Engine::Avatar2DComponent>())
		{
			auto& av2d = world.get<Engine::Avatar2DComponent>(handle);
			auto settings = componentSettings;
			settings.HiddenProperties.insert("micDeviceId");
			if (av2d.runtimeLoaded)
				settings.HiddenProperties.insert("parameterOverrides");

			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &settings, &headerActions, &isOpen);
			if (isOpen)
			{
				ImGui::Spacing();
				ImGui::Separator();
				if (av2d.runtimeLoaded)
				{
					const std::string loadStr = fmt::format(fmt::runtime(LOCAL("Inspector.Avatar2DLoaded")), av2d.runtimeVisibleParts);
					ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f), "%s", loadStr.c_str());
				}
				else
				{
					ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.Avatar2DUnloaded"));
				}
				if (av2d.runtimeVmcListening)
				{
					ImGui::SameLine();
					ImGui::TextDisabled("|");
					ImGui::SameLine();
					const std::string listenStr = fmt::format(fmt::runtime(LOCAL("Inspector.AvatarStatusListening")), av2d.runtimeBoundPort);
					ImGui::TextColored(ImVec4(0.40f, 0.80f, 1.0f, 1.0f), "%s", listenStr.c_str());
				}

				if (DrawAvatarMicrophoneInspectorUI("Avatar2DMic", av2d.enableMicLipSync, av2d.micDeviceId,
					av2d.runtimeMicCapturing, av2d.runtimeMicDeviceName, av2d.runtimeMicRms, av2d.runtimeMicJawOpen, nullptr))
				{
					changed = true;
				}

				// 캐시된 .bamavatar2d.json 파라미터 메타데이터 기반 실시간 슬라이더 UI
				static std::string s_Cached2DPath;
				static std::vector<Engine::Avatar::Avatar2DParameterDesc> s_Cached2DParams;
				if (s_Cached2DPath != av2d.assetPath)
				{
					s_Cached2DPath = av2d.assetPath;
					s_Cached2DParams.clear();
					if (!av2d.assetPath.empty())
					{
						Engine::Avatar::Avatar2DModelAsset parsed{};
						std::string err;
						if (parsed.LoadFromFile(av2d.assetPath, err))
							s_Cached2DParams = std::move(parsed.parameters);
					}
				}

				if (!s_Cached2DParams.empty())
				{
					ImGui::Spacing();
					const std::string paramHeader = fmt::format(fmt::runtime(LOCAL("Inspector.Avatar2DParametersHeader")), s_Cached2DParams.size());
					if (ImGui::TreeNodeEx(paramHeader.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
					{
						if (ImGui::SmallButton(LOCAL_CSTR("Inspector.Avatar2DResetParams")))
						{
							av2d.parameterOverrides.clear();
							changed = true;
						}
						if (EditorUI::BeginPropertyTable("Avatar2DParamSliders", EditorUI::InspectorPropertyTableStyle()))
						{
							for (std::size_t i = 0; i < s_Cached2DParams.size(); ++i)
							{
								const auto& p = s_Cached2DParams[i];
								float val = av2d.parameterOverrides.contains(p.id) ? av2d.parameterOverrides[p.id] : p.defaultVal;
								ImGui::PushID(static_cast<int>(i));
								EditorUI::PropertyLabel(p.id.c_str());
								EditorUI::PropertyValue();
								ImGui::SetNextItemWidth(-FLT_MIN);
								if (ImGui::SliderFloat("##ParamVal", &val, p.minVal, p.maxVal, "%.3f"))
								{
									av2d.parameterOverrides[p.id] = val;
									changed = true;
								}
								ImGui::PopID();
							}
							EditorUI::EndPropertyTable();
						}
						ImGui::TreePop();
					}
				}
			}
		}
#endif
		else if (auto* source = world.try_get<Engine::ModelSourceComponent>(handle);
			source && source->isMeshAttachment &&
			(object.Is<Engine::SkinnedMeshRendererComponent>() || object.Is<Engine::StaticMeshRendererComponent>()))
			{
				auto& material = object.Is<Engine::SkinnedMeshRendererComponent>()
					? world.get<Engine::SkinnedMeshRendererComponent>(handle).materialHandle
					: world.get<Engine::StaticMeshRendererComponent>(handle).materialHandle;

				const auto previousMaterial = material;
				changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions);
				if (changed && material != previousMaterial)
					source->useModelMaterial = false;
}
		else if (object.Is<Engine::TerrainComponent>() && Engine::TerrainUtility::IsLandscapeTile(world, handle))
		{
			// 공유 설정은 부모 랜드스케이프가 소유한다. 타일에서는 TileX·TileZ 등 타일 고유 값만 편집한다(R1-2).
			auto settings = componentSettings;
			for (const char* name : Engine::TerrainUtility::GetLandscapeOwnedTerrainProperties()) settings.ReadOnlyProperties.insert(name);
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &settings, &headerActions);
		}
		else
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions);

		if (requestedEnable && entry->SetEnabled(world, handle, *requestedEnable))
		{
			componentEnableChanged = true;
			changed = true;
		}
		if (changed && object.Is<Engine::CameraComponent>()) world.get<Engine::CameraComponent>(handle).InvalidateCache();
		if (changed && object.Is<Engine::LightComponent>()) world.get<Engine::LightComponent>(handle).InvalidateCache();
		anyChanged |= changed;
		if (changed && !componentSettings.LastEditedProperty.empty() && !componentEnableChanged && componentToRemove.empty())
		{
			std::string afterJson;
			if (PropertyDiffCommand::CapturePropertyJson(*scene, handle, entry->StorageId, componentSettings.LastEditedProperty, afterJson))
			{
				if (lastDiffProperty.empty())
				{
					lastDiffComponentId = entry->StorageId;
					lastDiffProperty = componentSettings.LastEditedProperty;
					lastDiffAfterJson = std::move(afterJson);
				}
				else if (lastDiffComponentId != entry->StorageId || lastDiffProperty != componentSettings.LastEditedProperty)
				{
					multipleDiffProperties = true;
				}
			}
		}

		if (changed && transform != nullptr)
		{
			if (!transform->SynchronizeRotation()) EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.RotationRejected"));
			refreshWorldMatrices = true;
		}
	}

	// 컴포넌트 삭제 실행 (Undo/Redo 지원)
	if (!componentToRemove.empty())
	{
		const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(componentToRemove);
		if (entry && entry->Remove)
		{
			entry->Remove(world, handle);
			anyChanged = true;
		}
	}
	if (!componentToSavePreset.empty())
	{
		if (const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(componentToSavePreset))
			SaveComponentPreset(entity, *entry);
	}
	if (!componentToApplyPreset.empty())
	{
		if (const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(componentToApplyPreset))
			OpenApplyComponentPreset(entity, *entry);
	}

	// 현재 프로젝트에서 비활성화된 플러그인·모듈 소속 컴포넌트 안내 및 원클릭 활성화 배너
	if (ProjectSessionManager::IsCreated())
	{
		std::vector<std::string> disabledPluginIds;
		for (const auto& item : items)
		{
			if (!item.type)
				continue;
			const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(std::string_view(item.type->QualifiedName));
			if (!entry)
				continue;
			if (ProjectSessionManager::Get().IsComponentEnabledByProject(entry->StorageTypeName, entry->Name))
				continue;
			const std::string ownerId = ProjectSessionManager::FindOwningPluginIdForComponent(
				entry->StorageTypeName, entry->Name);
			if (ownerId.empty())
				continue;
			std::string ownerStr(ownerId);
			if (std::ranges::find(disabledPluginIds, ownerStr) == disabledPluginIds.end())
				disabledPluginIds.push_back(std::move(ownerStr));
		}

		if (!disabledPluginIds.empty())
		{
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.28f, 1.0f), "%s", LOCAL_CSTR("Inspector.DisabledPluginComponentsHeader"));
			for (const auto& pluginId : disabledPluginIds)
			{
				ImGui::PushID(pluginId.c_str());
				ImGui::TextWrapped("%s", LOCAL_FMT("Inspector.DisabledPluginComponentNotice", pluginId).c_str());
				const std::string enableLabel = LOCAL_FMT("Inspector.EnableOwningPlugin", pluginId);
				if (ImGui::Button(enableLabel.c_str()))
				{
					std::string err;
					if (ProjectSessionManager::Get().SetPluginEnabled(pluginId, true, &err))
					{
						NotificationManager::Get().AddNotification(
							LOCAL("EditorDocument.MissingPluginsTitle"),
							LOCAL_FMT("EditorDocument.MissingPluginsEnabledToast", 1),
							ELogLevel::Info);
					}
				}
				ImGui::PopID();
			}
		}
	}

	// 미등록 상태로 UnknownComponentsComponent에 무손실 보존된 컴포넌트 카드 표시
	if (const auto* unknown = world.try_get<Engine::UnknownComponentsComponent>(handle); unknown && !unknown->Components.empty())
	{
		ImGui::Spacing();
		ImGui::Separator();
		for (std::size_t idx = 0; idx < unknown->Components.size(); ++idx)
		{
			const auto& rec = unknown->Components[idx];
			ImGui::PushID(static_cast<int>(idx));
			ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.42f, 0.28f, 0.10f, 0.70f));
			ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.52f, 0.35f, 0.12f, 0.85f));
			ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.58f, 0.39f, 0.14f, 0.95f));
			const std::string headerTitle = LOCAL_FMT("Inspector.MissingComponentTitle", rec.Type) + "###UnknownComp";
			const bool opened = ImGui::CollapsingHeader(headerTitle.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
			ImGui::PopStyleColor(3);
			if (opened)
			{
				ImGui::Indent(8.0f);
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MissingComponentPreservedNote"));
				const std::string ownerId = ProjectSessionManager::FindOwningPluginIdForComponent(rec.Type);
				if (!ownerId.empty() && ProjectSessionManager::IsCreated() &&
					!ProjectSessionManager::Get().IsPluginEnabled(ownerId))
				{
					const std::string ownerStr(ownerId);
					const std::string enableLabel = LOCAL_FMT("Inspector.EnableOwningPlugin", ownerStr);
					if (ImGui::Button(enableLabel.c_str()))
					{
						std::string err;
						if (ProjectSessionManager::Get().SetPluginEnabled(ownerStr, true, &err))
						{
							NotificationManager::Get().AddNotification(
								LOCAL("EditorDocument.MissingPluginsTitle"),
								LOCAL_FMT("EditorDocument.MissingPluginsEnabledToast", 1),
								ELogLevel::Info);
						}
					}
					ImGui::SameLine();
				}
				if (ImGui::Button(LOCAL_CSTR("Inspector.OpenPluginManager")))
				{
					if (ImGuiManager::IsCreated())
					{
						if (auto* panel = ImGuiManager::Get().FindRegisteredPanel(L"PluginManager"))
							panel->SetOpen(true);
					}
				}
				ImGui::Unindent(8.0f);
				ImGui::Spacing();
			}
			ImGui::PopID();
		}
	}

	DrawAddComponentButton(entity);
	ImGui::EndDisabled();

	ImGui::PopID();
	ImGui::PopID();

	if (refreshWorldMatrices)
	{
		Engine::TransformSystem::UpdateHierarchy(scene->GetRegistry());
	}
	if (anyChanged)
	{
		const auto* idComp = world.try_get<Engine::IDComponent>(handle);
		const bool canUsePropertyDiff = !componentEnableChanged && componentToRemove.empty() &&
			!multipleDiffProperties && !lastDiffProperty.empty() && lastDiffComponentId != 0 &&
			idComp && idComp->id != 0 && !lastDiffAfterJson.empty();
		if (canUsePropertyDiff)
		{
			// Single-property edit path: record compact PropertyDiff instead of a full scene snapshot.
			// Fall back to snapshot only if we have no baseline cached value to diff against.
			const std::string cacheKey = std::to_string(lastDiffComponentId) + ":" + lastDiffProperty;
			auto& cachedBeforeJson = m_LastPropertyJsonCache[cacheKey];
			if (!cachedBeforeJson.empty() && cachedBeforeJson != lastDiffAfterJson)
			{
				history.RecordPropertyDiff(*scene, idComp->id, lastDiffComponentId, lastDiffProperty,
					cachedBeforeJson, lastDiffAfterJson, "History.Command.EditProperty", true);
				cachedBeforeJson = lastDiffAfterJson;
			}
			else
			{
				auto after = SceneEditSnapshot::Capture(*scene, targets);
				history.Record(std::move(before), after, "History.Command.EditProperties", true);
				m_CachedSnapshot = std::move(after);
				cachedBeforeJson = lastDiffAfterJson;
			}
		}
		else
		{
			auto after = SceneEditSnapshot::Capture(*scene, targets);
			history.Record(std::move(before), after, "History.Command.EditProperties", !componentEnableChanged);
			m_CachedSnapshot = std::move(after);
		}
		m_CachedRevision = history.Revision();

		auto& prefabMode = PrefabModeManager::Get();
		if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
			prefabMode.MarkDirty();
	}

	if (result == Engine::ComponentVisitResult::InvalidEntity)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.EntityUnavailable"));
	}
	else if (result == Engine::ComponentVisitResult::NotInitialized)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.ReflectionUnavailable"));
	}
	else if (componentCount == 0)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.NoReflectedComponents"));
	}
}

#pragma region Add Component
