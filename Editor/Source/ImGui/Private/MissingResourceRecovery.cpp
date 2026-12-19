#include "MissingResourceRecovery.h"
#include "Application.h"
#include "EditorUI.h"
#include "FoliageTypeAsset.h"
#include "Functions.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PhysicsMaterial.h"
#include "PIEManager.h"
#include "ReflectionRegistry.h"
#include "Resources.h"
#include "ResourcePicker.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "imgui.h"
#include <algorithm>
#include <fmt/core.h>
#include <utility>

void MissingResourceRecovery::Show(const std::string& sceneName, std::vector<Engine::MissingResourceEntry>&& entries)
{
	m_Items.clear();
	m_Items.reserve(entries.size());
	for (auto& entry : entries)
		m_Items.push_back({ std::move(entry), false });
	m_SceneName = sceneName;
	Open();
	NotificationManager::Get().AddNotification(LOCAL("EditorDocument.MissingResourcesTitle"),
		LOCAL_FMT("EditorDocument.MissingResourcesToast", m_Items.size()), ELogLevel::Warn);
}

void MissingResourceRecovery::Clear()
{
	m_Items.clear();
	m_SceneName.clear();
	m_OpenRequested = false;
	m_IsOpen = false;
}

std::size_t MissingResourceRecovery::UnresolvedCount() const
{
	std::size_t count = 0;
	for (const auto& item : m_Items)
		if (!item.Resolved) ++count;
	return count;
}

bool MissingResourceRecovery::Open()
{
	if (m_Items.empty() || !PIEManager::Get().IsEditing())
		return false;
	m_IsOpen = true;
	m_OpenRequested = true;
	return true;
}

void MissingResourceRecovery::Draw()
{
	if (!m_IsOpen || m_Items.empty())
		return;

	const std::string modalTitle = LOCAL("EditorDocument.MissingResourcesTitle") + "###MissingResourceRecoveryModal";
	if (m_OpenRequested && !ImGui::IsPopupOpen(modalTitle.c_str()))
	{
		ImGui::OpenPopup(modalTitle.c_str());
		m_OpenRequested = false;
	}

	const ImVec2 viewportSize = ImGui::GetMainViewport()->WorkSize;
	const ImVec2 defaultSize(std::clamp(viewportSize.x * 0.68f, 680.0f, 1100.0f),
		std::clamp(viewportSize.y * 0.56f, 360.0f, 700.0f));
	ImGui::SetNextWindowSize(defaultSize, ImGuiCond_Appearing);
	ImGui::SetNextWindowSizeConstraints(ImVec2(620.0f, 300.0f), ImVec2(1400.0f, 900.0f));

	if (!ImGui::BeginPopupModal(modalTitle.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings))
		return;

	auto* scene = Engine::SceneManager::Get().GetCurrentScene();
	if (!scene)
	{
		Clear();
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}
	if (!PIEManager::Get().IsEditing() || !Engine::ReflectionRegistry::IsCreated())
	{
		m_IsOpen = false;
		m_OpenRequested = false;
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}

	ImGui::TextWrapped("%s", LOCAL_FMT("EditorDocument.MissingResourcesSummary",
		m_SceneName, m_Items.size()).c_str());
	ImGui::Spacing();

	std::size_t resolvedCount = 0;
	for (const auto& item : m_Items)
		if (item.Resolved) ++resolvedCount;
	const std::size_t nullCount = m_Items.size() - resolvedCount;
	ImGui::TextDisabled("%s", LOCAL_FMT("EditorDocument.MissingResourcesProgress",
		resolvedCount, m_Items.size(), nullCount).c_str());
	ImGui::Spacing();

	const EditorUI::DialogAction actions[] = { { "EditorCommon.OK" } };
	const float footerHeight = EditorUI::GetDialogButtonBarHeight(actions, IM_ARRAYSIZE(actions)) +
		ImGui::GetStyle().ItemSpacing.y * 2.0f;
	const float tableHeight = (std::max)(140.0f, ImGui::GetContentRegionAvail().y - footerHeight);

	auto drawRecoveryControl = [&](Item& item) -> bool
	{
		const auto entity = scene->FindEntityById(item.Entry.EntityPersistentId);
		if (!entity)
			return false;

		const auto* compEntry = Engine::ReflectionRegistry::Get().FindComponent(item.Entry.ComponentType);
		if (!compEntry || !compEntry->ReflectionType || !compEntry->Edit)
			return false;

		const auto compObj = compEntry->Edit(scene->GetRegistry(), entity.GetEntityHandle());
		if (!compObj.IsValid())
			return false;

		const auto* prop = compEntry->ReflectionType->FindProperty(item.Entry.PropertyName);
		if (!prop || !prop->CanWrite())
			return false;

		const auto read = prop->TryReadValue(compObj);
		if (!read)
			return false;

		auto drawTypedPicker = [&]<typename ResourceType>(const Engine::ResourceHandle<ResourceType>* current) -> bool
		{
			if (!current)
				return false;

			auto candidate = *current;
			const EditorUI::TextButtonOptions clearOptions{ .SameLine = true };
			const float keepNullWidth = candidate.IsValid()
				? EditorUI::GetTextButtonSize(LOCAL_CSTR("EditorDocument.MissingResourcesKeepNull"), clearOptions).x +
					ImGui::GetStyle().ItemSpacing.x
				: 0.0f;
			const float pickerWidth = EditorUI::GetLeadingItemWidth(keepNullWidth);

			bool changed = false;
			if (ImGui::BeginChild("##PickerWrap", ImVec2(pickerWidth, ImGui::GetFrameHeight()), ImGuiChildFlags_None,
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
			{
				changed = Editor::DrawInspectorResourcePicker(candidate, true, false);
			}
			ImGui::EndChild();

			if (candidate.IsValid())
			{
				if (EditorUI::TextButton("MissingResourcesKeepNull", "EditorDocument.MissingResourcesKeepNull", clearOptions))
				{
					candidate.Reset();
					changed = true;
				}
			}

			if (changed)
			{
				if (prop->TryWriteValue(compObj, reflection::ValueView::From(candidate)) == reflection::PropertyAccessError::None)
				{
					item.Resolved = candidate.IsValid();
					Application::Get().GetEditHistory().NotifyUntrackedChange();
				}
			}
			else
			{
				item.Resolved = current->IsValid();
			}
			return true;
		};

#define MISSING_RECOVERY_RESOURCE(Type) \
		if (drawTypedPicker(read.Value.Get<Engine::ResourceHandle<Engine::Type>>())) return true;
		MISSING_RECOVERY_RESOURCE(Texture)
		MISSING_RECOVERY_RESOURCE(Sprite)
		MISSING_RECOVERY_RESOURCE(Mesh)
		MISSING_RECOVERY_RESOURCE(Model)
		MISSING_RECOVERY_RESOURCE(Material)
		MISSING_RECOVERY_RESOURCE(MaterialInstance)
		MISSING_RECOVERY_RESOURCE(MaterialInterface)
		MISSING_RECOVERY_RESOURCE(Skeleton)
		MISSING_RECOVERY_RESOURCE(Shader)
		MISSING_RECOVERY_RESOURCE(Animation)
		MISSING_RECOVERY_RESOURCE(AudioClip)
		MISSING_RECOVERY_RESOURCE(SpriteAnimation)
		MISSING_RECOVERY_RESOURCE(ParticleEffect)
		MISSING_RECOVERY_RESOURCE(CompositeEffect)
		MISSING_RECOVERY_RESOURCE(TerrainLayerAsset)
		MISSING_RECOVERY_RESOURCE(FoliageTypeAsset)
		MISSING_RECOVERY_RESOURCE(PhysicsMaterial)
#undef MISSING_RECOVERY_RESOURCE
		return false;
	};

	constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
		ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
	if (ImGui::BeginTable("MissingResourcesTable", 5, tableFlags, ImVec2(0.0f, tableHeight)))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorDocument.MissingResourcesColEntity"), ImGuiTableColumnFlags_WidthStretch, 0.16f);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorDocument.MissingResourcesColComponent"), ImGuiTableColumnFlags_WidthStretch, 0.16f);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorDocument.MissingResourcesColField"), ImGuiTableColumnFlags_WidthStretch, 0.14f);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorDocument.MissingResourcesColPath"), ImGuiTableColumnFlags_WidthStretch, 0.28f);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorDocument.MissingResourcesColAction"), ImGuiTableColumnFlags_WidthStretch, 0.26f);
		ImGui::TableHeadersRow();

		for (std::size_t i = 0; i < m_Items.size(); ++i)
		{
			auto& item = m_Items[i];
			const auto& entry = item.Entry;

			ImGui::PushID(static_cast<int>(i));
			ImGui::TableNextRow();

			// 1. Entity
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			const std::string entityLabel = entry.EntityName.empty()
				? fmt::format("#{}", entry.EntityPersistentId)
				: fmt::format("{} (#{})", Engine::Unicode::WideToUtf8(entry.EntityName), entry.EntityPersistentId);
			EditorUI::TextEllipsis(entityLabel.c_str());

			// 2. Component
			ImGui::TableNextColumn();
			const std::string& compLabel = entry.ComponentDisplayName.empty()
				? entry.ComponentType : entry.ComponentDisplayName;
			EditorUI::TextEllipsis(compLabel.c_str(), 0.0f, entry.ComponentType.empty() ? nullptr : entry.ComponentType.c_str());

			// 3. Field
			ImGui::TableNextColumn();
			EditorUI::TextEllipsis(entry.PropertyName.c_str(), 0.0f,
				entry.ExpectedResourceType.empty() ? nullptr : entry.ExpectedResourceType.c_str());

			// 4. Missing Path
			ImGui::TableNextColumn();
			const std::string missingPath = Engine::Unicode::WideToUtf8(entry.AssetPath.empty() ? entry.AssetKey : entry.AssetPath);
			const ImVec4 pathColor = item.Resolved
				? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)
				: ImVec4(0.96f, 0.62f, 0.32f, 1.0f);
			EditorUI::TextEllipsisColored(pathColor, missingPath.c_str());

			// 5. Recovery Action
			ImGui::TableNextColumn();
			if (!drawRecoveryControl(item))
			{
				ImGui::TextDisabled("%s", LOCAL_CSTR("EditorDocument.MissingResourcesKeptNull"));
				if (const auto entity = scene->FindEntityById(entry.EntityPersistentId))
				{
					ImGui::SameLine();
					if (ImGui::SmallButton(LOCAL_CSTR("EditorDocument.MissingResourcesSelectEntity")))
						SelectionManager::Get().SetSelectedEntity(entity);
				}
			}

			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	ImGui::Spacing();
	const int action = EditorUI::DialogButtonBar("MissingResourceRecoveryActions", actions, IM_ARRAYSIZE(actions));
	if (action == 0)
	{
		m_IsOpen = false;
		m_OpenRequested = false;
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}
