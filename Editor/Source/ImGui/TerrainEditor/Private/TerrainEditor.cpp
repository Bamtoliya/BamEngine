#include "TerrainEditor.h"
#include "WaterBodyComponent.h"
#include "ParticleFluidVolumeComponent.h"
#include "EntityFactory.h"
#include "EditorUI.h"
#include "EditorPanelRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "ImGuiManager.h"
#include "Application.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "TerrainComponent.h"
#include "LandscapeComponent.h"
#include "TerrainLayerAsset.h"
#include "SplineComponent.h"
#include "WorldComponents.h"
#include "Scene.h"
#include "imgui.h"
#include "FileDialogs.h"
#include "TerrainUtility.h"
#include "SceneEditHistory.h"
#include "ReflectionPropertyDrawer.h"
#include "ReflectionRegistry.h"
#include "NotificationManager.h"
#include "ShortcutManager.h"
#include "InputManager.h"
#include "EditorAssetFactory.h"
#include "ResourcePicker.h"
#include "PlatformPath.h"
#include "ConfigManager.h"
#include "ResourceManager.h"
#include "IconsFontAwesome7.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <filesystem>
#include <unordered_set>

namespace
{
	const Engine::ScopedLocalizationCatalogRegistrar s_TerrainEditorLocalizationRegistrar(
		"com.bam.terrain",
		L"Plugins://BamTerrain/Editor/Resources/Data/Localization/Editor.TerrainEditor.csv",
		10);

	const Editor::ScopedEditorPanelRegistrar s_TerrainEditorPanelRegistrar([]()
	{
		Editor::EditorPanelRegistration reg;
		reg.Id = L"Terrain Editor";
		reg.Category = Editor::EPanelMenuCategory::SceneEditing;
		reg.DefaultOpen = true;
		reg.Factory = []() -> Editor::IImGui* { return new TerrainEditor(); };
		reg.OwnerPluginId = "com.bam.terrain";
		return reg;
	}());
}

TerrainEditor* TerrainEditor::s_Instance = nullptr;

TerrainEditor::TerrainEditor()
{
	s_Instance = this;
	m_Name = L"Terrain Editor";
	m_DisplayNameKey = "TerrainEditor.Title";
	m_Open = true;
}

TerrainEditor::~TerrainEditor()
{
	if (s_Instance == this) s_Instance = nullptr;
}

void TerrainEditor::SetActiveTab(ETerrainEditorTab tab)
{
	m_ActiveTab = tab;
	m_RequestedTab = tab;
	m_HasRequestedTab = true;
	if (tab == ETerrainEditorTab::Sculpt && m_Tool != ETerrainTool::Sculpt && m_Tool != ETerrainTool::CopyPaste)
		m_Tool = ETerrainTool::Sculpt;
	else if (tab == ETerrainEditorTab::Paint && m_Tool != ETerrainTool::Paint && m_Tool != ETerrainTool::Attribute && m_Tool != ETerrainTool::Water)
		m_Tool = ETerrainTool::Paint;
}

void TerrainEditor::LoadUserPresets()
{
	m_UserPresets.clear();
	const auto path = Engine::PlatformPath::GetProjectRoot() / L".bam" / L"terrain_brush_presets.json";
	std::error_code ec;
	if (!std::filesystem::exists(path, ec)) return;

	archive::JsonArchive reader;
	if (!reader.LoadFromFile(path)) return;
	uint32 count = 0;
	if (!reader.Read("Count", count)) return;
	count = (std::min)(count, 64u);
	for (uint32 i = 0; i < count; ++i)
	{
		const std::string p = "P" + std::to_string(i) + "_";
		TerrainBrushPreset preset{};
		if (!reader.Read(p + "Name", preset.Name) || preset.Name.empty()) continue;
		uint8 mode = 0, curve = 0;
		static_cast<void>(reader.Read(p + "Mode", mode));
		static_cast<void>(reader.Read(p + "Radius", preset.Brush.Radius));
		static_cast<void>(reader.Read(p + "Strength", preset.Brush.Strength));
		static_cast<void>(reader.Read(p + "Falloff", preset.Brush.Falloff));
		static_cast<void>(reader.Read(p + "FalloffCurve", curve));
		static_cast<void>(reader.Read(p + "TargetHeight", preset.Brush.TargetHeight));
		static_cast<void>(reader.Read(p + "NoiseScale", preset.Brush.NoiseScale));
		static_cast<void>(reader.Read(p + "NoiseSeed", preset.Brush.NoiseSeed));
		static_cast<void>(reader.Read(p + "TerraceSteps", preset.Brush.TerraceSteps));
		static_cast<void>(reader.Read(p + "TerraceSharpness", preset.Brush.TerraceSharpness));
		static_cast<void>(reader.Read(p + "StampRot", preset.Brush.StampRotationDeg));
		static_cast<void>(reader.Read(p + "FollowStroke", preset.Brush.FollowStrokeDirection));
		static_cast<void>(reader.Read(p + "RotJitter", preset.Brush.RotationJitterDeg));
		static_cast<void>(reader.Read(p + "ScaleJitter", preset.Brush.ScaleJitter));
		static_cast<void>(reader.Read(p + "Spacing", preset.Brush.Spacing));
		static_cast<void>(reader.Read(p + "MirrorX", preset.Brush.MirrorX));
		static_cast<void>(reader.Read(p + "MirrorZ", preset.Brush.MirrorZ));
		static_cast<void>(reader.Read(p + "UseHeightMask", preset.Mask.UseHeightMask));
		static_cast<void>(reader.Read(p + "MinHeight", preset.Mask.MinHeight));
		static_cast<void>(reader.Read(p + "MaxHeight", preset.Mask.MaxHeight));
		static_cast<void>(reader.Read(p + "UseSlopeMask", preset.Mask.UseSlopeMask));
		static_cast<void>(reader.Read(p + "MinSlopeDeg", preset.Mask.MinSlopeDeg));
		static_cast<void>(reader.Read(p + "MaxSlopeDeg", preset.Mask.MaxSlopeDeg));
		preset.Brush.Mode = static_cast<Engine::ETerrainBrushMode>(std::min<uint8>(mode, 9u));
		preset.Brush.FalloffCurve = static_cast<Engine::ETerrainFalloffCurve>(std::min<uint8>(curve, 3u));
		m_UserPresets.push_back(std::move(preset));
	}
}

void TerrainEditor::SaveUserPresets() const
{
	archive::JsonArchive writer;
	const uint32 count = static_cast<uint32>(m_UserPresets.size());
	static_cast<void>(writer.Write("Count", count));
	for (uint32 i = 0; i < count; ++i)
	{
		const std::string p = "P" + std::to_string(i) + "_";
		const auto& preset = m_UserPresets[i];
		static_cast<void>(writer.Write(p + "Name", preset.Name));
		static_cast<void>(writer.Write(p + "Mode", static_cast<uint8>(preset.Brush.Mode)));
		static_cast<void>(writer.Write(p + "Radius", preset.Brush.Radius));
		static_cast<void>(writer.Write(p + "Strength", preset.Brush.Strength));
		static_cast<void>(writer.Write(p + "Falloff", preset.Brush.Falloff));
		static_cast<void>(writer.Write(p + "FalloffCurve", static_cast<uint8>(preset.Brush.FalloffCurve)));
		static_cast<void>(writer.Write(p + "TargetHeight", preset.Brush.TargetHeight));
		static_cast<void>(writer.Write(p + "NoiseScale", preset.Brush.NoiseScale));
		static_cast<void>(writer.Write(p + "NoiseSeed", preset.Brush.NoiseSeed));
		static_cast<void>(writer.Write(p + "TerraceSteps", preset.Brush.TerraceSteps));
		static_cast<void>(writer.Write(p + "TerraceSharpness", preset.Brush.TerraceSharpness));
		static_cast<void>(writer.Write(p + "StampRot", preset.Brush.StampRotationDeg));
		static_cast<void>(writer.Write(p + "FollowStroke", preset.Brush.FollowStrokeDirection));
		static_cast<void>(writer.Write(p + "RotJitter", preset.Brush.RotationJitterDeg));
		static_cast<void>(writer.Write(p + "ScaleJitter", preset.Brush.ScaleJitter));
		static_cast<void>(writer.Write(p + "Spacing", preset.Brush.Spacing));
		static_cast<void>(writer.Write(p + "MirrorX", preset.Brush.MirrorX));
		static_cast<void>(writer.Write(p + "MirrorZ", preset.Brush.MirrorZ));
		static_cast<void>(writer.Write(p + "UseHeightMask", preset.Mask.UseHeightMask));
		static_cast<void>(writer.Write(p + "MinHeight", preset.Mask.MinHeight));
		static_cast<void>(writer.Write(p + "MaxHeight", preset.Mask.MaxHeight));
		static_cast<void>(writer.Write(p + "UseSlopeMask", preset.Mask.UseSlopeMask));
		static_cast<void>(writer.Write(p + "MinSlopeDeg", preset.Mask.MinSlopeDeg));
		static_cast<void>(writer.Write(p + "MaxSlopeDeg", preset.Mask.MaxSlopeDeg));
	}
	const auto path = Engine::PlatformPath::GetProjectRoot() / L".bam" / L"terrain_brush_presets.json";
	static_cast<void>(Engine::ConfigManager::SaveDocument(writer, path));
}

void TerrainEditor::SelectPaintLayer(uint32 layer)
{
	if (layer < Engine::TerrainComponent::MaxLayers) m_PaintLayer = layer;
}

void TerrainEditor::AdjustBrushRadius(float factor)
{
	m_BrushParams.Radius = std::clamp(m_BrushParams.Radius * factor, 1.0f, 100.0f);
}

void TerrainEditor::AdjustBrushStrength(float factor)
{
	if (m_Tool == ETerrainTool::Paint)
		m_PaintStrength = std::clamp(m_PaintStrength * factor, 0.05f, 5.0f);
	else
		m_BrushParams.Strength = std::clamp(m_BrushParams.Strength * factor, 0.1f, 50.0f);
}

void TerrainEditor::SetFlattenTargetHeight(float heightMeters)
{
	m_BrushParams.TargetHeight = std::max(0.0f, heightMeters);
	m_BrushParams.Mode = Engine::ETerrainBrushMode::Flatten;
}

void TerrainEditor::ApplyBuiltinBrushPreset(int index)
{
	m_Tool = ETerrainTool::Sculpt;
	m_BrushParams.AlphaStamp = nullptr;
	m_AlphaStampPreset = 0;
	switch (index)
	{
	case 0: // Soft Hill
		m_BrushParams.Mode = Engine::ETerrainBrushMode::Raise;
		m_BrushParams.Radius = 18.0f; m_BrushParams.Strength = 4.0f; m_BrushParams.Falloff = 0.75f;
		m_BrushParams.FalloffCurve = Engine::ETerrainFalloffCurve::Smooth;
		break;
	case 1: // Sharp Ridge
		m_BrushParams.Mode = Engine::ETerrainBrushMode::Pinch;
		m_BrushParams.Radius = 10.0f; m_BrushParams.Strength = 10.0f; m_BrushParams.Falloff = 0.65f;
		m_BrushParams.FalloffCurve = Engine::ETerrainFalloffCurve::Tip;
		break;
	case 2: // Mesa Terrace
		m_BrushParams.Mode = Engine::ETerrainBrushMode::Terrace;
		m_BrushParams.Radius = 16.0f; m_BrushParams.Strength = 8.0f; m_BrushParams.Falloff = 0.4f;
		m_BrushParams.TerraceSteps = 6.0f;
		m_BrushParams.FalloffCurve = Engine::ETerrainFalloffCurve::Linear;
		break;
	case 3: // Clay Sculpt
		m_BrushParams.Mode = Engine::ETerrainBrushMode::Clay;
		m_BrushParams.Radius = 12.0f; m_BrushParams.Strength = 6.0f; m_BrushParams.Falloff = 0.45f;
		m_BrushParams.FalloffCurve = Engine::ETerrainFalloffCurve::Spherical;
		break;
	case 4: // Erosion Detail
		m_BrushParams.Mode = Engine::ETerrainBrushMode::Erode;
		m_BrushParams.Radius = 14.0f; m_BrushParams.Strength = 9.0f; m_BrushParams.Falloff = 0.6f;
		m_BrushParams.FalloffCurve = Engine::ETerrainFalloffCurve::Smooth;
		break;
	default:
		break;
	}
}

namespace
{
	std::vector<entt::entity> TerrainSelectionHandles()
	{
		std::vector<entt::entity> handles;
		for (const auto selected : SelectionManager::Get().GetSelectedEntities())
			handles.push_back(selected.GetEntityHandle());
		return handles;
	}

	std::filesystem::path ResolveLayerAssetPath(const Engine::TerrainLayerAsset& asset)
	{
		const auto& uri = asset.GetPath().empty() ? asset.GetKey() : asset.GetPath();
		return Engine::PlatformPath::ResolveUri(uri);
	}

	void OpenLayerAssetInEditor(const Engine::TerrainLayerAsset& asset)
	{
		const auto resolved = ResolveLayerAssetPath(asset);
		if (!resolved.empty())
			ImGuiManager::Get().RequestOpenResourceEditor(resolved);
	}

	std::filesystem::path ResolveFoliageTypeAssetPath(const Engine::FoliageTypeAsset& asset)
	{
		const auto& uri = asset.GetPath().empty() ? asset.GetKey() : asset.GetPath();
		return Engine::PlatformPath::ResolveUri(uri);
	}

	Engine::FoliageTypeSettings BuildFoliageTypeSettingsFromLayer(const Engine::TerrainFoliageLayer& layer)
	{
		Engine::FoliageTypeSettings settings;
		settings.ModelHandle = layer.ModelHandle;
		settings.ModelVariants = layer.ModelVariants;
		settings.MeshHandle = layer.MeshHandle;
		settings.CardPreset = layer.CardPreset;
		settings.EnableTreeWind = layer.EnableTreeWind;
		settings.Lod1MeshHandle = layer.Lod1MeshHandle;
		settings.Lod1Distance = layer.Lod1Distance;
		settings.BillboardMaterialHandle = layer.BillboardMaterialHandle;
		settings.BillboardDistance = layer.BillboardDistance;
		settings.LodCrossFadeDistance = layer.LodCrossFadeDistance;
		settings.UseSphericalCanopyNormals = layer.UseSphericalCanopyNormals;
		settings.UseGrassShading = layer.UseGrassShading;
		settings.ClumpDryness = layer.ClumpDryness;
		settings.ClumpBrightnessVariation = layer.ClumpBrightnessVariation;
		settings.StartDistance = layer.StartDistance;
		settings.MaterialHandle = layer.MaterialHandle;
		settings.CullDistance = layer.CullDistance;
		settings.FadeDistance = layer.FadeDistance;
		settings.DensityFalloffDistance = layer.DensityFalloffDistance;
		settings.CastShadows = layer.CastShadows;
		settings.ShadowDistance = layer.ShadowDistance;
		return settings;
	}

	std::filesystem::path FindNewLayerDirectory(const std::vector<Engine::TerrainLayerSlot>& layers)
	{
		std::error_code ec;
		for (const auto& slot : layers)
		{
			if (const auto* asset = slot.Layer.Get())
			{
				const auto resolved = ResolveLayerAssetPath(*asset);
				if (!resolved.empty() && std::filesystem::exists(resolved.parent_path(), ec))
					return resolved.parent_path();
			}
		}
		const auto assetsDir = Engine::PlatformPath::GetProjectRoot() / L"Assets";
		if (std::filesystem::exists(assetsDir, ec)) return assetsDir;
		return Engine::PlatformPath::GetProjectRoot();
	}

	std::string FormatLayerSlotLabel(uint32 index, const std::vector<Engine::TerrainLayerSlot>& layers)
	{
		if (index < layers.size())
		{
			if (const auto* asset = layers[index].Layer.Get())
				return std::to_string(index + 1) + ": " + asset->GetDisplayName();
		}
		return LOCAL_FMT("TerrainEditor.LayerSlot", index + 1);
	}

	bool DrawLayerNameCombo(const char* comboId, uint32& layerIndex, const std::vector<Engine::TerrainLayerSlot>& layers)
	{
		if (layerIndex >= Engine::TerrainComponent::MaxLayers) layerIndex = 0;
		const std::string preview = FormatLayerSlotLabel(layerIndex, layers);
		bool changed = false;
		if (ImGui::BeginCombo(comboId, preview.c_str()))
		{
			for (uint32 i = 0; i < Engine::TerrainComponent::MaxLayers; ++i)
			{
				const bool selected = (i == layerIndex);
				const std::string itemLabel = FormatLayerSlotLabel(i, layers);
				ImGui::PushID(static_cast<int>(i));
				if (ImGui::Selectable(itemLabel.c_str(), selected))
				{
					layerIndex = i;
					changed = true;
				}
				if (selected) ImGui::SetItemDefaultFocus();
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		return changed;
	}
}

void TerrainEditor::DrawPalette(Engine::Scene& scene, Engine::Entity targetEntity, Engine::TerrainComponent& terrain)
{
	if (m_Tool == ETerrainTool::Paint)
	{
		auto& registry = scene.GetRegistry();
		const entt::entity targetHandle = targetEntity.GetEntityHandle();
		const entt::entity landscapeEntity = Engine::TerrainUtility::FindOwningLandscape(registry, targetHandle);
		auto* landscape = landscapeEntity != entt::null ? registry.try_get<Engine::LandscapeComponent>(landscapeEntity) : nullptr;
		const auto& activeLayers = landscape ? landscape->Layers : terrain.Layers;

		const auto assignLayerSlot = [&](uint32 slot, const Engine::Handle& handle, const char* historyKey)
			{
				if (slot >= Engine::TerrainComponent::MaxLayers) return;
				const std::array targets{ landscape ? landscapeEntity : targetHandle };
				SceneEditSnapshot before = SceneEditSnapshot::Capture(scene, targets);
				auto& layers = landscape ? landscape->Layers : terrain.Layers;
				if (layers.size() <= slot) layers.resize(slot + 1);
				layers[slot].Layer = Engine::ResourceHandle<Engine::TerrainLayerAsset>(handle);
				if (landscape)
					Engine::TerrainUtility::SyncLandscapeTiles(registry);
				else
					terrain.IsDataDirty = true;
				SceneEditSnapshot after = SceneEditSnapshot::Capture(scene, targets);
				Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL(historyKey));
			};

		// 레이어 팔레트: 8칸(4×2). 색 견본은 구분용 고정 색이며 레이어 텍스처는 TerrainLayer 에셋 단계에서 연결한다.
		static constexpr ImVec4 swatches[Engine::TerrainComponent::MaxLayers] = {
			{ 0.35f, 0.60f, 0.25f, 1.0f }, { 0.55f, 0.55f, 0.58f, 1.0f }, { 0.55f, 0.40f, 0.25f, 1.0f }, { 0.70f, 0.68f, 0.60f, 1.0f },
			{ 0.30f, 0.45f, 0.70f, 1.0f }, { 0.80f, 0.75f, 0.45f, 1.0f }, { 0.60f, 0.35f, 0.55f, 1.0f }, { 0.85f, 0.85f, 0.90f, 1.0f } };

		ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.LayerPalette"));
		const float cellWidth = std::max(32.0f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f);
		const float cellHeight = std::max(44.0f, ImGui::GetFrameHeight() * 2.2f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		bool openAssignPopup = false;

		for (uint32 layer = 0; layer < Engine::TerrainComponent::MaxLayers; ++layer)
		{
			if (layer % 4 != 0) ImGui::SameLine();
			ImGui::PushID(static_cast<int>(layer));
			const bool selected = layer == m_PaintLayer;
			const auto* asset = layer < activeLayers.size() ? activeLayers[layer].Layer.Get() : nullptr;
			const std::string label = asset ? asset->GetDisplayName() : LOCAL_FMT("TerrainEditor.LayerSlot", layer + 1);
			const std::string actionId = "Terrain.Layer." + std::to_string(layer + 1);
			const std::string tooltipText = LOCAL_FMT("TerrainEditor.LayerTooltip", layer + 1, ShortcutManager::Get().GetShortcutHint(actionId));

			// L2-1: 레이어 에셋에 알베도 텍스처가 있으면 실제 썸네일을 표시하고, 없으면 구분용 단색 견본을 쓴다.
			const Engine::Texture* albedoTex = asset ? asset->GetSettings().Albedo.Get() : nullptr;
			const ImTextureID thumbId = (albedoTex && albedoTex->GetRHITexture())
				? ImGuiManager::Get().GetImGuiTextureID(albedoTex->GetRHITexture())
				: static_cast<ImTextureID>(0);

			if (thumbId != static_cast<ImTextureID>(0))
			{
				const ImVec2 pos = ImGui::GetCursorScreenPos();
				const ImVec2 maxPos(pos.x + cellWidth, pos.y + cellHeight);
				if (ImGui::InvisibleButton("TerrainLayerThumb", ImVec2(cellWidth, cellHeight)))
					SelectPaintLayer(layer);
				const bool hovered = ImGui::IsItemHovered();
				drawList->AddImageRounded(thumbId, pos, maxPos, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 255), 4.0f);
				// 하단 반투명 바 + 말줄임 레이어 이름
				const float barH = ImGui::GetTextLineHeight() + 4.0f;
				drawList->AddRectFilled(ImVec2(pos.x, maxPos.y - barH), maxPos, IM_COL32(12, 14, 18, 185), 4.0f, ImDrawFlags_RoundCornersBottom);
				const std::string clipped = EditorUI::EllipsizeText(label.c_str(), std::max(8.0f, cellWidth - 8.0f));
				const ImVec2 textSize = ImGui::CalcTextSize(clipped.c_str());
				drawList->AddText(ImVec2(pos.x + (cellWidth - textSize.x) * 0.5f, maxPos.y - barH + 2.0f), IM_COL32(245, 248, 255, 255), clipped.c_str());
				if (selected || hovered)
				{
					drawList->AddRect(pos, maxPos, selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(210, 225, 255, 200), 4.0f, 0, selected ? 2.5f : 1.5f);
				}
				if (hovered)
					ImGui::SetTooltip("%s\n%s", label.c_str(), tooltipText.c_str());
			}
			else
			{
				ImGui::PushStyleColor(ImGuiCol_Button, swatches[layer]);
				ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, selected ? 3.0f : 0.0f);
				ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
				EditorUI::TextButtonOptions layerBtnOptions;
				layerBtnOptions.FullWidth = true;
				layerBtnOptions.MaxWidth = cellWidth;
				layerBtnOptions.Height = cellHeight;
				layerBtnOptions.TooltipText = tooltipText.c_str();
				if (EditorUI::TextButtonRaw("TerrainLayerBtn", label.c_str(), layerBtnOptions))
					SelectPaintLayer(layer);
				ImGui::PopStyleColor(2);
				ImGui::PopStyleVar();
			}

			// R3: 더블클릭으로 레이어 편집기 열기
			if (asset && ImGui::IsItemHovered() && Engine::InputManager::Get().IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
				OpenLayerAssetInEditor(*asset);

			// R3: 콘텐츠 브라우저에서 .bamterrainlayer 드래그앤드롭 할당
			if (ImGui::BeginDragDropTarget())
			{
				if (const auto* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
				{
					if (const auto droppedPath = DecodeInspectorResourcePath(payload->Data, payload->DataSize))
					{
						const std::filesystem::path fsPath(*droppedPath);
						if (Engine::TerrainLayerAsset::IsTerrainLayerFile(fsPath))
						{
							const auto handle = Engine::ResourceManager::Get().LoadFile(*droppedPath);
							if (handle.IsValid())
								assignLayerSlot(layer, handle, "TerrainEditor.HistoryLayerAssign");
						}
						else
						{
							NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.LayerPalette"),
								LOCAL("TerrainEditor.LayerDropInvalid"), ELogLevel::Warn, 2.5f);
						}
					}
				}
				ImGui::EndDragDropTarget();
			}

			// R3: 우클릭 메뉴(할당·비우기·새 레이어 에셋·편집기에서 열기)
			if (ImGui::BeginPopupContextItem("LayerSlotContext"))
			{
				if (ImGui::MenuItem(LOCAL_CSTR("TerrainEditor.LayerContextAssign")))
				{
					m_AssignPopupSlot = static_cast<int>(layer);
					m_LayerSearchBuf[0] = '\0';
					openAssignPopup = true;
				}
				if (ImGui::MenuItem(LOCAL_CSTR("TerrainEditor.LayerContextClear"), nullptr, false, asset != nullptr))
					assignLayerSlot(layer, Engine::Handle{}, "TerrainEditor.HistoryLayerClear");
				ImGui::Separator();
				if (ImGui::MenuItem(LOCAL_CSTR("TerrainEditor.LayerContextNew")))
				{
					if (const auto created = AssetFactory::CreateTerrainLayerFile(FindNewLayerDirectory(activeLayers)))
					{
						Detail::InvalidatePickerAssetCatalog();
						const auto handle = Engine::ResourceManager::Get().LoadFile(created->wstring());
						if (handle.IsValid())
							assignLayerSlot(layer, handle, "TerrainEditor.HistoryLayerAssign");
						ImGuiManager::Get().RequestOpenResourceEditor(*created);
					}
				}
				if (ImGui::MenuItem(LOCAL_CSTR("TerrainEditor.LayerContextOpen"), nullptr, false, asset != nullptr))
					OpenLayerAssetInEditor(*asset);
				ImGui::EndPopup();
			}

			ImGui::PopID();
		}

		if (openAssignPopup)
			ImGui::OpenPopup("TerrainLayerAssignPopup");

		if (ImGui::BeginPopup("TerrainLayerAssignPopup"))
		{
			const uint32 targetSlot = (m_AssignPopupSlot >= 0 && m_AssignPopupSlot < static_cast<int>(Engine::TerrainComponent::MaxLayers))
				? static_cast<uint32>(m_AssignPopupSlot) : 0u;
			ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.LayerAssignTitle"));
			ImGui::Separator();
			if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
			ImGui::SetNextItemWidth(std::max(180.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x));
			ImGui::InputTextWithHint("##LayerSearch", LOCAL_CSTR("TerrainEditor.LayerSearchHint"), m_LayerSearchBuf, sizeof(m_LayerSearchBuf));
			if (ImGui::IsItemFocused() && Engine::InputManager::Get().IsKeyButtonDown(Engine::EKeyCode::Escape))
				m_LayerSearchBuf[0] = '\0';
			ImGui::SameLine();
			if (EditorUI::IconButton("ClearLayerSearch", ICON_FA_XMARK, nullptr))
				m_LayerSearchBuf[0] = '\0';

			std::string query(m_LayerSearchBuf);
			std::transform(query.begin(), query.end(), query.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

			if (ImGui::Selectable(LOCAL_CSTR("TerrainEditor.LayerContextClear")))
			{
				assignLayerSlot(targetSlot, Engine::Handle{}, "TerrainEditor.HistoryLayerClear");
				ImGui::CloseCurrentPopup();
			}
			ImGui::Separator();

			ImGui::BeginChild("##LayerAssignList", ImVec2(280.0f, 220.0f));
			const auto& catalog = Detail::GetPickerAssetCatalog();
			std::unordered_set<std::wstring> listedKeys;
			for (const auto& entry : catalog.Files)
			{
				if (!Detail::IsResourceExtensionCompatible<Engine::TerrainLayerAsset>(entry.LowerFilename)) continue;
				if (!query.empty() && entry.LowerFilename.find(query) == std::string::npos) continue;
				const std::wstring keyPath = entry.Path.wstring();
				listedKeys.insert(Engine::PlatformPath::Normalize(entry.Path).wstring());
				if (ImGui::Selectable(entry.Filename.c_str()))
				{
					const auto handle = Engine::ResourceManager::Get().LoadFile(keyPath);
					if (handle.IsValid())
						assignLayerSlot(targetSlot, handle, "TerrainEditor.HistoryLayerAssign");
					ImGui::CloseCurrentPopup();
				}
			}
			auto& resourceManager = Engine::ResourceManager::Get();
			for (const auto& snap : resourceManager.GetDebugSnapshot())
			{
				const auto handle = resourceManager.FindHandleByKey(snap.Key);
				auto* loaded = dynamic_cast<Engine::TerrainLayerAsset*>(resourceManager.GetResource(handle));
				if (!loaded) continue;
				const auto resolved = Engine::PlatformPath::Normalize(ResolveLayerAssetPath(*loaded)).wstring();
				if (!resolved.empty() && listedKeys.contains(resolved)) continue;
				const std::string display = loaded->GetDisplayName();
				std::string lowerDisplay = display;
				std::transform(lowerDisplay.begin(), lowerDisplay.end(), lowerDisplay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (!query.empty() && lowerDisplay.find(query) == std::string::npos) continue;
				if (ImGui::Selectable(display.c_str()))
				{
					assignLayerSlot(targetSlot, handle, "TerrainEditor.HistoryLayerAssign");
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::EndChild();
			ImGui::EndPopup();
		}

		// 선택한 레이어의 게임 속성 요약
		const auto* selectedAsset = m_PaintLayer < activeLayers.size() ? activeLayers[m_PaintLayer].Layer.Get() : nullptr;
		ImGui::PushTextWrapPos(0.0f);
		if (selectedAsset)
		{
			const auto& settings = selectedAsset->GetSettings();
			ImGui::TextDisabled("%s", LOCAL_FMT("TerrainEditor.LayerSummary", LOCAL(settings.Walkable ? "TerrainEditor.Walkable" : "TerrainEditor.NotWalkable"),
				settings.NavCost, settings.SurfaceType).c_str());
		}
		else
		{
			ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.LayerUndefined"));
		}
		ImGui::PopTextWrapPos();
		return;
	}

	// 속성 페인트: 게임 의미(이동 차단·물·구멍)를 맵에 칠한다. 지우기는 None을 칠한다.
	ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.AttributePalette"));
	int attribute = m_PaintAttribute;
	ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeErase").c_str(), &attribute, static_cast<int>(Engine::ETerrainAttribute::None)); ImGui::SameLine();
	ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeBlocked").c_str(), &attribute, static_cast<int>(Engine::ETerrainAttribute::Blocked));
	ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeWater").c_str(), &attribute, static_cast<int>(Engine::ETerrainAttribute::Water)); ImGui::SameLine();
	ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeHole").c_str(), &attribute, static_cast<int>(Engine::ETerrainAttribute::Hole));
	m_PaintAttribute = static_cast<uint8>(attribute);
	ImGui::PushTextWrapPos(0.0f);
	ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.AttributeHint"));
	ImGui::PopTextWrapPos();
}

void TerrainEditor::DiscardWorldPreview()
{
	m_WorldPreview = {};
	m_PreviewTarget = entt::null;
	m_PreviewSelection.clear();
	m_PreviewTile = 1;
	if (m_PendingDestructiveAction == EDestructiveTerrainAction::GenerateWorldTiles)
	{
		m_PendingDestructiveAction = EDestructiveTerrainAction::None;
		m_OpenDestructiveModal = false;
	}
}

void TerrainEditor::OnBeforeSceneUnload()
{
	DiscardWorldPreview();
	m_TargetEntity = Engine::Entity::Null();
	m_TargetSplineEntity = Engine::Entity::Null();
	m_IsSculpting = false;
}

void TerrainEditor::SetOpen(bool open)
{
	if (!open) DiscardWorldPreview();
	IImGui::SetOpen(open);
}

void TerrainEditor::DrawWorldPreview()
{
	const auto& tiles = m_WorldPreview.Tiles;
	const auto scope = m_WorldPreview.Landscape == entt::null ? "TerrainEditor.WorldStandalone" : "TerrainEditor.WorldLandscape";
	ImGui::TextWrapped("%s", LOCAL_FMT(scope, tiles.size(), m_ProceduralParams.Seed).c_str());
	ImGui::TextWrapped("%s", LOCAL_CSTR("TerrainEditor.ConfirmWorldGenBody"));
	const auto paint = m_WorldPreview.ApplyAutoSplat ? "TerrainEditor.WorldReplaceSplat" : "TerrainEditor.WorldKeepSplat";
	ImGui::TextWrapped("%s", LOCAL_CSTR(paint));
	ImGui::Spacing();
	if (tiles.size() > 1)
	{
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::SliderInt("##WorldTile", &m_PreviewTile, 1, static_cast<int>(tiles.size()), "%d", ImGuiSliderFlags_AlwaysClamp);
	}
	const auto& tile = tiles[static_cast<std::size_t>(m_PreviewTile - 1)];
	ImGui::TextWrapped("%s", LOCAL_FMT("TerrainEditor.WorldTile", tile.TileX, tile.TileZ, tile.Resolution).c_str());
	const float side = (std::min)(ImGui::GetFontSize() * 9.0f, ImGui::GetContentRegionAvail().x * 0.4f);
	const auto origin = ImGui::GetCursorScreenPos();
	ImGui::Dummy(ImVec2(side, side));
	const std::size_t axis = static_cast<std::size_t>(tile.Resolution) + 1;
	if (tile.HeightData.size() == axis * axis)
	{
		auto* list = ImGui::GetWindowDrawList();
		constexpr int samples = 32;
		const float step = side / samples;
		for (int z = 0; z < samples; ++z)
		{
			const std::size_t row = z * tile.Resolution / (samples - 1) * axis;
			for (int x = 0; x < samples; ++x)
			{
				const float height = tile.HeightData[row + x * tile.Resolution / (samples - 1)];
				const int shade = std::isfinite(height) ? static_cast<int>(std::clamp(height, 0.0f, 1.0f) * 255.0f) : 0;
				list->AddRectFilled(ImVec2(origin.x + x * step, origin.y + z * step),
					ImVec2(origin.x + (x + 1) * step, origin.y + (z + 1) * step), IM_COL32(shade, shade, shade, 255));
			}
		}
	}
	ImGui::SameLine();
	if (ImGui::BeginChild("##WorldTileCounts", ImVec2(0.0f, side)))
	{
		ImGui::TextWrapped("%s", LOCAL_CSTR("TerrainEditor.WorldCandidates"));
		if (tile.FoliageCounts.empty())
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("TerrainEditor.WorldNoRules"));
		for (std::size_t i = 0; i < tile.FoliageCounts.size(); ++i)
			ImGui::TextWrapped("%s", LOCAL_FMT("TerrainEditor.WorldRuleCount", i + 1, tile.FoliageCounts[i]).c_str());
	}
	ImGui::EndChild();
}

void TerrainEditor::ApplyWorldPreview(Engine::Scene& scene)
{
	std::vector<entt::entity> handles;
	handles.reserve(m_WorldPreview.Tiles.size());
	for (const auto& tile : m_WorldPreview.Tiles)
		handles.push_back(tile.Entity);
	auto& history = Application::Get().GetEditHistory();
	auto before = SceneEditSnapshot::Capture(scene, handles);
	if (!history.Enabled() || !before ||
		!Engine::TerrainUtility::ApplyWorldProceduralPreview(scene.GetRegistry(), m_WorldPreview))
	{
		NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.ConfirmWorldGenTitle"),
			LOCAL("TerrainEditor.WorldApplyFailed"), ELogLevel::Warn);
		return;
	}
	auto after = SceneEditSnapshot::Capture(scene, handles);
	if (!after)
	{
		if (!before.Restore()) history.NotifyUntrackedChange();
		NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.ConfirmWorldGenTitle"),
			LOCAL("TerrainEditor.WorldHistoryFailed"), ELogLevel::Warn);
		return;
	}
	history.Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistoryWorldProcedural"));
}

void TerrainEditor::Draw()
{
	if (!m_Open) return;

	if (BeginPanelWindow(LOCAL_LABEL("TerrainEditor.Title").c_str(), m_Open))
	{
		Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
		if (!scene)
		{
			DiscardWorldPreview();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.NoScene"));
			ImGui::PopTextWrapPos();
			ImGui::End();
			return;
		}

		auto& registry = scene->GetRegistry();

		// 현재 선택된 엔티티가 TerrainComponent를 가지고 있으면 자동 추적
		const Engine::Entity selected = SelectionManager::Get().GetPrimarySelectedEntity();
		if (selected && selected.GetScene() == scene)
		{
			if (registry.try_get<Engine::TerrainComponent>(selected.GetEntityHandle()))
			{
				m_TargetEntity = selected;
			}
		}

		auto* terrainComp = (m_TargetEntity && m_TargetEntity.GetScene() == scene) ?
			registry.try_get<Engine::TerrainComponent>(m_TargetEntity.GetEntityHandle()) : nullptr;

		if (terrainComp)
		{
			const auto* nameComp = registry.try_get<Engine::NameComponent>(m_TargetEntity.GetEntityHandle());
			std::string nameStr = nameComp ? Engine::Unicode::WideToUtf8(nameComp->name) : LOCAL("TerrainEditor.DefaultName");
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(ImVec4(0.3f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_FMT("TerrainEditor.Target", nameStr).c_str());
			ImGui::PopTextWrapPos();
		}
		else
		{
			DiscardWorldPreview();
			EditorUI::EmptyState("TerrainEditor.NoSelection");
			m_IsSculpting = false;
			ImGui::End();
			return;
		}

		ImGui::Separator();

		if (!m_UserPresetsLoaded)
		{
			LoadUserPresets();
			m_UserPresetsLoaded = true;
		}

		// 스컬프팅 On/Off 큰 버튼 (단축키 힌트 포함)
		EditorUI::TextButtonOptions sculptBtnOpt;
		sculptBtnOpt.FullWidth = true;
		sculptBtnOpt.Height = ImGui::GetFrameHeight() * 1.25f;
		sculptBtnOpt.ShortcutHint = ShortcutManager::Get().GetShortcutHint("Terrain.ToggleSculpt");
		if (m_IsSculpting)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.7f, 0.3f, 1.0f));
			if (EditorUI::TextButton("ToggleSculpt", "TerrainEditor.SculptOn", sculptBtnOpt)) m_IsSculpting = false;
			ImGui::PopStyleColor();
		}
		else
		{
			if (EditorUI::TextButton("ToggleSculpt", "TerrainEditor.SculptOff", sculptBtnOpt)) m_IsSculpting = true;
		}

		const entt::entity targetHandle = m_TargetEntity.GetEntityHandle();
		const entt::entity landscapeEntity = Engine::TerrainUtility::FindOwningLandscape(registry, targetHandle);
		auto* landscapeComp = landscapeEntity != entt::null ? registry.try_get<Engine::LandscapeComponent>(landscapeEntity) : nullptr;
		const auto& activeLayers = landscapeComp ? landscapeComp->Layers : terrainComp->Layers;
		if (!m_WorldPreview.Tiles.empty() && (m_WorldPreview.Owner != &registry || m_PreviewTarget != targetHandle ||
			m_WorldPreview.Landscape != landscapeEntity || m_PreviewSelection != TerrainSelectionHandles()))
			DiscardWorldPreview();

		const auto recordTerrainEdit = [&](const char* labelKey, const auto& edit)
			{
				const std::array targets{ targetHandle };
				SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
				if (!edit()) return false;
				SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
				Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL(labelKey));
				return true;
			};

		EditorUI::TextButtonOptions fileActionOpt;
		fileActionOpt.FullWidth = true;

		const auto executeResetTerrain = [&]()
			{
				recordTerrainEdit("TerrainEditor.HistoryReset", [&]
					{
						std::fill(terrainComp->HeightData.begin(), terrainComp->HeightData.end(), 0.0f);
						terrainComp->MarkHeightDirty();
						terrainComp->IsDataDirty = true;
						Engine::TerrainUtility::RebaseEditLayers(*terrainComp);
						return true;
					});
			};

		struct EditLayerTileState
		{
			entt::entity Entity = entt::null;
			std::vector<Engine::f32> HeightData;
			std::vector<Engine::f32> BaseHeightData;
			std::vector<Engine::TerrainEditLayer> EditLayers;
			int32 ActiveEditLayerIndex = -1;
		};
		std::vector<entt::entity> editTiles;
		if (landscapeEntity != entt::null)
		{
			for (auto h : registry.view<Engine::TerrainComponent>())
				if (Engine::TerrainUtility::FindOwningLandscape(registry, h) == landscapeEntity) editTiles.push_back(h);
		}
		else
		{
			editTiles.push_back(targetHandle);
		}
		const auto captureEditLayerStates = [&]() -> std::vector<EditLayerTileState>
			{
				std::vector<EditLayerTileState> states;
				states.reserve(editTiles.size());
				for (const entt::entity h : editTiles)
				{
					const auto& t = registry.get<Engine::TerrainComponent>(h);
					states.push_back({ h, t.HeightData, t.BaseHeightData, t.EditLayers, t.ActiveEditLayerIndex });
				}
				return states;
			};
		const auto applyEditLayerStates = [scene](const std::vector<EditLayerTileState>& states) -> bool
			{
				if (SceneManager::Get().GetCurrentScene() != scene) return false;
				auto& reg = scene->GetRegistry();
				for (const auto& s : states)
				{
					auto* t = reg.valid(s.Entity) ? reg.try_get<Engine::TerrainComponent>(s.Entity) : nullptr;
					if (!t) continue;
					t->HeightData = s.HeightData;
					t->BaseHeightData = s.BaseHeightData;
					t->EditLayers = s.EditLayers;
					t->ActiveEditLayerIndex = s.ActiveEditLayerIndex;
					t->MarkHeightDirty();
					t->IsDataDirty = true;
				}
				return true;
			};
		const auto recordEditLayerStates = [&](const char* labelKey, std::vector<EditLayerTileState> beforeStates)
			{
				auto afterStates = captureEditLayerStates();
				Application::Get().GetEditHistory().Commands().Record(std::make_unique<CallbackEditorCommand>(
					LOCAL(labelKey),
					[applyEditLayerStates, afterStates = std::move(afterStates)]() { return applyEditLayerStates(afterStates); },
					[applyEditLayerStates, beforeStates = std::move(beforeStates)]() { return applyEditLayerStates(beforeStates); }));
			};
		const auto executeBakeEditLayers = [&]()
			{
				auto before = captureEditLayerStates();
				for (const entt::entity h : editTiles)
					Engine::TerrainUtility::BakeEditLayers(registry.get<Engine::TerrainComponent>(h));
				recordEditLayerStates("TerrainEditor.HistoryEditLayerBake", std::move(before));
			};

		ImGui::Spacing();
		const auto tabFlags = [&](ETerrainEditorTab tab) -> ImGuiTabItemFlags
			{
				return (m_HasRequestedTab && m_RequestedTab == tab) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
			};
		const auto tabTooltip = [&](const char* actionId)
			{
				if (ImGui::IsItemHovered())
				{
					const char* hint = ShortcutManager::Get().GetShortcutHint(actionId);
					if (hint && hint[0] != '\0') ImGui::SetTooltip("%s", hint);
				}
			};

		if (ImGui::BeginTabBar("TerrainEditorTabs"))
		{
			// ── 1. 관리 탭 (하이트맵 입출력 · 초기화 · 비파괴 편집 레이어) ──
			if (ImGui::BeginTabItem(LOCAL_LABEL("TerrainEditor.TabManage").c_str(), nullptr, tabFlags(ETerrainEditorTab::Manage)))
			{
				m_ActiveTab = ETerrainEditorTab::Manage;
				tabTooltip("Terrain.Tool.Manage");

				ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.HeightmapFile"));
				if (EditorUI::TextButton("ImportHeightmap", "TerrainEditor.ImportHeightmap", fileActionOpt))
				{
					std::wstring openPath;
					const std::vector<FileDialogFilter> filters = {
						{ Engine::Unicode::Utf8ToWide(LOCAL("TerrainEditor.HeightmapFiles")), L"*.png;*.raw;*.r16;*.jpg;*.jpeg;*.bmp;*.tga" },
						{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.AllFiles")), L"*.*" }
					};
					if (FileDialogs::OpenFileDialog(openPath, filters, L"", EFileDialogContext::HeightmapOpen))
					{
						const bool imported = recordTerrainEdit("TerrainEditor.HistoryImport",
							[&] { return Engine::TerrainUtility::LoadHeightmapFromFile(*terrainComp, openPath); });
						if (!imported)
							NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.HeightmapFile"),
								LOCAL_FMT("TerrainEditor.ImportFailed", Engine::Unicode::WideToUtf8(std::filesystem::path(openPath).filename().wstring())), ELogLevel::Warn);
					}
				}
				if (EditorUI::TextButton("ExportHeightmap", "TerrainEditor.ExportHeightmap", fileActionOpt))
				{
					std::wstring savePath;
					const std::vector<FileDialogFilter> filters = {
						{ Engine::Unicode::Utf8ToWide(LOCAL("TerrainEditor.Png16Files")), L"*.png" },
						{ Engine::Unicode::Utf8ToWide(LOCAL("TerrainEditor.RawFiles")), L"*.raw;*.r16" }
					};
					if (FileDialogs::SaveFileDialog(savePath, filters, L"Terrain_Heightmap", L"png", EFileDialogContext::HeightmapSave))
					{
						const auto fileName = Engine::Unicode::WideToUtf8(std::filesystem::path(savePath).filename().wstring());
						if (Engine::TerrainUtility::SaveHeightmapToFile(*terrainComp, savePath))
							NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.HeightmapFile"),
								LOCAL_FMT("TerrainEditor.ExportDone", fileName), ELogLevel::Info, 3.0f);
						else
							NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.HeightmapFile"),
								LOCAL_FMT("TerrainEditor.ExportFailed", fileName), ELogLevel::Warn);
					}
				}
				EditorUI::TextButtonOptions resetOpt = fileActionOpt;
				resetOpt.Style = EditorUI::EButtonStyle::Danger;
				if (EditorUI::TextButton("ResetTerrain", "TerrainEditor.ResetTerrain", resetOpt))
				{
					m_PendingDestructiveAction = EDestructiveTerrainAction::ResetTerrain;
					m_OpenDestructiveModal = true;
				}

				ImGui::Spacing();
				ImGui::Separator();
				ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.EditLayersSection"));
				static std::vector<EditLayerTileState> s_EditLayerSliderBefore;
				if (terrainComp->EditLayers.empty())
				{
					EditorUI::TextButtonOptions opt;
					opt.FullWidth = true;
					if (EditorUI::TextButton("InitEditLayers", "TerrainEditor.EnableEditLayers", opt))
					{
						auto before = captureEditLayerStates();
						for (const entt::entity h : editTiles)
							Engine::TerrainUtility::InitializeEditLayers(registry.get<Engine::TerrainComponent>(h));
						recordEditLayerStates("TerrainEditor.HistoryEditLayerInit", std::move(before));
					}
				}
				else
				{
					for (int i = 0; i < static_cast<int>(terrainComp->EditLayers.size()); ++i)
					{
						auto& layer = terrainComp->EditLayers[static_cast<std::size_t>(i)];
						ImGui::PushID(i);
						bool visibleVal = layer.Visible;
						if (ImGui::Checkbox("##Vis", &visibleVal))
						{
							auto before = captureEditLayerStates();
							for (const entt::entity h : editTiles)
							{
								auto& t = registry.get<Engine::TerrainComponent>(h);
								if (static_cast<std::size_t>(i) < t.EditLayers.size()) t.EditLayers[static_cast<std::size_t>(i)].Visible = visibleVal;
								Engine::TerrainUtility::RecompositeEditLayers(t);
							}
							recordEditLayerStates("TerrainEditor.HistoryEditLayerEdit", std::move(before));
						}
						ImGui::SameLine();
						if (ImGui::RadioButton(layer.Name.c_str(), terrainComp->ActiveEditLayerIndex == i))
						{
							auto before = captureEditLayerStates();
							for (const entt::entity h : editTiles)
								registry.get<Engine::TerrainComponent>(h).ActiveEditLayerIndex = i;
							recordEditLayerStates("TerrainEditor.HistoryEditLayerEdit", std::move(before));
						}
						ImGui::SameLine();
						ImGui::SetNextItemWidth(90.0f);
						float weightVal = layer.Weight;
						const bool weightChanged = ImGui::SliderFloat("##W", &weightVal, 0.0f, 2.0f, "%.2f");
						if (ImGui::IsItemActivated())
							s_EditLayerSliderBefore = captureEditLayerStates();
						if (weightChanged)
						{
							for (const entt::entity h : editTiles)
							{
								auto& t = registry.get<Engine::TerrainComponent>(h);
								if (static_cast<std::size_t>(i) < t.EditLayers.size()) t.EditLayers[static_cast<std::size_t>(i)].Weight = weightVal;
								Engine::TerrainUtility::RecompositeEditLayers(t);
							}
						}
						if (ImGui::IsItemDeactivatedAfterEdit() && !s_EditLayerSliderBefore.empty())
						{
							recordEditLayerStates("TerrainEditor.HistoryEditLayerEdit", std::move(s_EditLayerSliderBefore));
							s_EditLayerSliderBefore.clear();
						}
						ImGui::PopID();
					}
					if (EditorUI::TextButton("AddEditLayer", "TerrainEditor.AddEditLayer"))
					{
						auto before = captureEditLayerStates();
						const std::string newName = LOCAL_FMT("TerrainEditor.DefaultEditLayerName", terrainComp->EditLayers.size() + 1);
						for (const entt::entity h : editTiles)
							Engine::TerrainUtility::AddEditLayer(registry.get<Engine::TerrainComponent>(h), newName);
						recordEditLayerStates("TerrainEditor.HistoryEditLayerAdd", std::move(before));
					}
					EditorUI::TextButtonOptions bakeOpt;
					bakeOpt.SameLine = true;
					bakeOpt.Style = EditorUI::EButtonStyle::Danger;
					if (EditorUI::TextButton("BakeEditLayers", "TerrainEditor.BakeEditLayers", bakeOpt))
					{
						m_PendingDestructiveAction = EDestructiveTerrainAction::BakeEditLayers;
						m_OpenDestructiveModal = true;
					}
				}
				ImGui::EndTabItem();
			}
			else tabTooltip("Terrain.Tool.Manage");

			// ── 2. 조형 탭 (높이 브러시 · 복사/붙여넣기 · 알파 스탬프 · 프리셋) ──
			if (ImGui::BeginTabItem(LOCAL_LABEL("TerrainEditor.TabSculpt").c_str(), nullptr, tabFlags(ETerrainEditorTab::Sculpt)))
			{
				m_ActiveTab = ETerrainEditorTab::Sculpt;
				tabTooltip("Terrain.Tool.Sculpt");
				if (m_Tool != ETerrainTool::Sculpt && m_Tool != ETerrainTool::CopyPaste)
					m_Tool = ETerrainTool::Sculpt;

				const auto subToolBtn = [this](const char* id, ETerrainTool tool, const char* labelKey, const char* actionId, bool sameLine)
					{
						EditorUI::TextButtonOptions opt;
						opt.Active = (m_Tool == tool);
						opt.SameLine = sameLine;
						opt.ShortcutHint = ShortcutManager::Get().GetShortcutHint(actionId);
						if (EditorUI::TextButton(id, labelKey, opt)) m_Tool = tool;
					};
				subToolBtn("ToolSculpt", ETerrainTool::Sculpt, "TerrainEditor.Sculpt", "Terrain.Tool.Sculpt", false);
				subToolBtn("ToolCopyPaste", ETerrainTool::CopyPaste, "TerrainEditor.CopyPasteTool", "Terrain.Tool.CopyPaste", true);
				ImGui::Spacing();

				if (m_Tool == ETerrainTool::Sculpt)
				{
					ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.BrushMode"));
					struct BrushModeItem
					{
						Engine::ETerrainBrushMode Mode;
						const char* Key;
					};
					static constexpr BrushModeItem brushModes[] = {
						{ Engine::ETerrainBrushMode::Raise, "TerrainEditor.Raise" },
						{ Engine::ETerrainBrushMode::Lower, "TerrainEditor.Lower" },
						{ Engine::ETerrainBrushMode::Smooth, "TerrainEditor.Smooth" },
						{ Engine::ETerrainBrushMode::Flatten, "TerrainEditor.Flatten" },
						{ Engine::ETerrainBrushMode::Noise, "TerrainEditor.Noise" },
						{ Engine::ETerrainBrushMode::Terrace, "TerrainEditor.Terrace" },
						{ Engine::ETerrainBrushMode::Ramp, "TerrainEditor.Ramp" },
						{ Engine::ETerrainBrushMode::Erode, "TerrainEditor.Erode" },
						{ Engine::ETerrainBrushMode::Pinch, "TerrainEditor.Pinch" },
						{ Engine::ETerrainBrushMode::Clay, "TerrainEditor.Clay" }
					};
					constexpr int cols = 4;
					const float cellWidth = std::max(40.0f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * (cols - 1)) / static_cast<float>(cols));
					const float cellHeight = std::max(28.0f, ImGui::GetFrameHeight() * 1.45f);
					for (int bi = 0; bi < static_cast<int>(IM_ARRAYSIZE(brushModes)); ++bi)
					{
						if (bi % cols != 0) ImGui::SameLine();
						const auto& item = brushModes[bi];
						EditorUI::TextButtonOptions modeOpt;
						modeOpt.Active = (m_BrushParams.Mode == item.Mode);
						modeOpt.FullWidth = true;
						modeOpt.MaxWidth = cellWidth;
						modeOpt.Height = cellHeight;
						modeOpt.TooltipKey = item.Key;
						if (EditorUI::TextButton(("BrushMode" + std::to_string(bi)).c_str(), item.Key, modeOpt))
							m_BrushParams.Mode = item.Mode;
					}
					ImGui::PushTextWrapPos(0.0f);
					if (m_BrushParams.Mode == Engine::ETerrainBrushMode::Ramp)
						ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.RampHint"));
					else
						ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.ModifierHint"));
					ImGui::PopTextWrapPos();
				}
				else
				{
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.CopyPasteHint"));
					ImGui::PopTextWrapPos();
					if (m_RegionStamp.IsValid())
						ImGui::TextColored(ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "%s", LOCAL_FMT("TerrainEditor.StampReady", m_RegionStamp.Width, m_RegionStamp.Height).c_str());
					else
						ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.StampEmpty"));
					ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.PasteSplat").c_str(), &m_PasteSplat);
					ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.PasteStrength").c_str(), &m_PasteStrength, 0.05f, 1.0f, "%.2f");
				}

				ImGui::Spacing();
				ImGui::Separator();
				if (EditorUI::BeginPropertyTable("TerrainSculptFields", EditorUI::InspectorPropertyTableStyle()))
				{
					EditorUI::PropertyRow("TerrainEditor.Radius");
					ImGui::SetNextItemWidth(-FLT_MIN);
					ImGui::SliderFloat("##BrushRadius", &m_BrushParams.Radius, 1.0f, 100.0f, "%.1f m");
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", LOCAL_FMT("TerrainEditor.RadiusTooltip", ShortcutManager::Get().GetShortcutHint("Terrain.Brush.Smaller"),
							ShortcutManager::Get().GetShortcutHint("Terrain.Brush.Larger")).c_str());
					if (m_Tool == ETerrainTool::Sculpt)
					{
						EditorUI::PropertyRow("TerrainEditor.Strength");
						ImGui::SetNextItemWidth(-FLT_MIN);
						ImGui::SliderFloat("##SculptStrength", &m_BrushParams.Strength, 0.1f, 50.0f, "%.1f");
					}
					EditorUI::PropertyRow("TerrainEditor.Falloff");
					ImGui::SetNextItemWidth(-FLT_MIN);
					ImGui::SliderFloat("##BrushFalloff", &m_BrushParams.Falloff, 0.0f, 1.0f, "%.2f");
					if (m_Tool == ETerrainTool::Sculpt)
					{
						EditorUI::PropertyRow("TerrainEditor.FalloffCurve");
						ImGui::SetNextItemWidth(-FLT_MIN);
						int curveIdx = static_cast<int>(m_BrushParams.FalloffCurve);
						const char* curveNames[4] = {
							LOCAL_CSTR("TerrainEditor.CurveSmooth"), LOCAL_CSTR("TerrainEditor.CurveLinear"),
							LOCAL_CSTR("TerrainEditor.CurveSpherical"), LOCAL_CSTR("TerrainEditor.CurveTip")
						};
						if (ImGui::Combo("##FalloffCurve", &curveIdx, curveNames, 4))
							m_BrushParams.FalloffCurve = static_cast<Engine::ETerrainFalloffCurve>(curveIdx);
						EditorUI::PropertyRow("TerrainEditor.Symmetry");
						ImGui::Checkbox("X##MirrorX", &m_BrushParams.MirrorX); ImGui::SameLine();
						ImGui::Checkbox("Z##MirrorZ", &m_BrushParams.MirrorZ);
						if (m_BrushParams.Mode == Engine::ETerrainBrushMode::Flatten)
						{
							EditorUI::PropertyRow("TerrainEditor.TargetHeight");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##TargetHeight", &m_BrushParams.TargetHeight, 0.0f, terrainComp->MaxHeight, "%.1f m");
						}
						else if (m_BrushParams.Mode == Engine::ETerrainBrushMode::Noise)
						{
							EditorUI::PropertyRow("TerrainEditor.NoiseScale");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##NoiseScale", &m_BrushParams.NoiseScale, 0.005f, 1.0f, "%.3f");
							EditorUI::PropertyRow("TerrainEditor.Seed");
							ImGui::SetNextItemWidth(-FLT_MIN);
							int seed = static_cast<int>(m_BrushParams.NoiseSeed);
							if (ImGui::DragInt("##BrushNoiseSeed", &seed, 1.0f, 0, 1000000))
								m_BrushParams.NoiseSeed = static_cast<uint32>(std::max(0, seed));
						}
						else if (m_BrushParams.Mode == Engine::ETerrainBrushMode::Terrace)
						{
							EditorUI::PropertyRow("TerrainEditor.TerraceSteps");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##TerraceSteps", &m_BrushParams.TerraceSteps, 2.0f, 32.0f, "%.0f");
							EditorUI::PropertyRow("TerrainEditor.TerraceSharpness");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##TerraceSharpness", &m_BrushParams.TerraceSharpness, 0.0f, 1.0f, "%.2f");
						}
					}
					EditorUI::EndPropertyTable();
				}

				if (m_Tool == ETerrainTool::Sculpt && ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.AlphaStampSection").c_str()))
				{
					const char* stampNames[6] = {
						LOCAL_CSTR("TerrainEditor.StampNone"), LOCAL_CSTR("TerrainEditor.StampStar"),
						LOCAL_CSTR("TerrainEditor.StampCrater"), LOCAL_CSTR("TerrainEditor.StampRidge"),
						LOCAL_CSTR("TerrainEditor.StampSquare"), LOCAL_CSTR("TerrainEditor.StampCustom")
					};
					if (ImGui::Combo(LOCAL_LABEL("TerrainEditor.AlphaStampType").c_str(), &m_AlphaStampPreset, stampNames, 6))
					{
						if (m_AlphaStampPreset == 0)
							m_BrushParams.AlphaStamp = nullptr;
						else if (m_AlphaStampPreset >= 1 && m_AlphaStampPreset <= 4)
						{
							m_AlphaStamp = Engine::TerrainUtility::MakeBuiltinAlphaStamp(static_cast<uint32>(m_AlphaStampPreset), 64u);
							m_BrushParams.AlphaStamp = &m_AlphaStamp;
						}
					}
					if (EditorUI::TextButton("LoadAlphaStamp", "TerrainEditor.LoadAlphaStamp"))
					{
						std::wstring path;
						const std::vector<FileDialogFilter> filters = {
							{ Engine::Unicode::Utf8ToWide(LOCAL("TerrainEditor.HeightmapFiles")), L"*.png;*.jpg;*.jpeg;*.bmp;*.raw;*.r16" },
							{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.AllFiles")), L"*.*" }
						};
						if (FileDialogs::OpenFileDialog(path, filters, L"", EFileDialogContext::HeightmapOpen) &&
							Engine::TerrainUtility::LoadAlphaStampFromFile(path, m_AlphaStamp))
						{
							m_AlphaStampPreset = 5;
							m_BrushParams.AlphaStamp = &m_AlphaStamp;
						}
					}
					ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.StampRotation").c_str(), &m_BrushParams.StampRotationDeg, 0.0f, 360.0f, "%.0f deg");
					ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.FollowStroke").c_str(), &m_BrushParams.FollowStrokeDirection);
					ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.RotationJitter").c_str(), &m_BrushParams.RotationJitterDeg, 0.0f, 180.0f, "%.0f deg");
					ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.ScaleJitter").c_str(), &m_BrushParams.ScaleJitter, 0.0f, 0.75f, "%.2f");
					ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.BrushSpacing").c_str(), &m_BrushParams.Spacing, 0.0f, 1.5f, "%.2f");
				}

				if (ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.BrushPresetsSection").c_str()))
				{
					const char* presetKeys[5] = {
						"TerrainEditor.BrushPresetSoftHill", "TerrainEditor.BrushPresetSharpRidge",
						"TerrainEditor.BrushPresetMesa", "TerrainEditor.BrushPresetClay", "TerrainEditor.BrushPresetErode"
					};
					for (int i = 0; i < 5; ++i)
					{
						EditorUI::TextButtonOptions opt;
						opt.SameLine = (i % 2 == 1);
						if (EditorUI::TextButton(("BuiltinPreset" + std::to_string(i)).c_str(), presetKeys[i], opt))
							ApplyBuiltinBrushPreset(i);
					}
					ImGui::Spacing();
					ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 130.0f));
					ImGui::InputTextWithHint("##PresetName", LOCAL_CSTR("TerrainEditor.PresetNameHint"), m_PresetNameBuf, sizeof(m_PresetNameBuf));
					ImGui::SameLine();
					if (EditorUI::TextButton("SaveUserPreset", "TerrainEditor.SaveBrushPreset"))
					{
						TerrainBrushPreset p{};
						p.Name = m_PresetNameBuf[0] != '\0' ? std::string(m_PresetNameBuf)
							: LOCAL_FMT("TerrainEditor.DefaultPresetName", m_UserPresets.size() + 1);
						p.Brush = m_BrushParams;
						p.Brush.AlphaStamp = nullptr;
						p.Mask = m_PaintMask;
						m_UserPresets.push_back(std::move(p));
						m_PresetNameBuf[0] = '\0';
						SaveUserPresets();
					}
					int removePresetIdx = -1;
					for (std::size_t i = 0; i < m_UserPresets.size(); ++i)
					{
						ImGui::PushID(static_cast<int>(i));
						if (ImGui::SmallButton(m_UserPresets[i].Name.c_str()))
						{
							m_BrushParams = m_UserPresets[i].Brush;
							m_PaintMask = m_UserPresets[i].Mask;
						}
						ImGui::SameLine();
						if (EditorUI::SmallIconButton("DelPreset", ICON_FA_XMARK, "TerrainEditor.DeletePreset"))
							removePresetIdx = static_cast<int>(i);
						ImGui::PopID();
					}
					if (removePresetIdx >= 0)
					{
						m_UserPresets.erase(m_UserPresets.begin() + removePresetIdx);
						SaveUserPresets();
					}
				}
				ImGui::EndTabItem();
			}
			else tabTooltip("Terrain.Tool.Sculpt");

			// ── 3. 페인트 탭 (레이어 페인트 · 속성 페인트 · 마스크) ──
			if (ImGui::BeginTabItem(LOCAL_LABEL("TerrainEditor.TabPaint").c_str(), nullptr, tabFlags(ETerrainEditorTab::Paint)))
			{
				m_ActiveTab = ETerrainEditorTab::Paint;
				tabTooltip("Terrain.Tool.Paint");
				if (m_Tool != ETerrainTool::Paint && m_Tool != ETerrainTool::Attribute && m_Tool != ETerrainTool::Water)
					m_Tool = ETerrainTool::Paint;

				const auto subPaintBtn = [this](const char* id, ETerrainTool tool, const char* labelKey, const char* actionId, bool sameLine)
					{
						EditorUI::TextButtonOptions opt;
						opt.Active = (m_Tool == tool);
						opt.SameLine = sameLine;
						opt.ShortcutHint = actionId ? ShortcutManager::Get().GetShortcutHint(actionId) : nullptr;
						if (EditorUI::TextButton(id, labelKey, opt)) m_Tool = tool;
					};
				subPaintBtn("ToolPaint", ETerrainTool::Paint, "TerrainEditor.PaintTool", "Terrain.Tool.Paint", false);
				subPaintBtn("ToolAttribute", ETerrainTool::Attribute, "TerrainEditor.AttributeTool", "Terrain.Tool.Attribute", true);
				subPaintBtn("ToolWater", ETerrainTool::Water, "TerrainEditor.WaterTool", nullptr, true);
				ImGui::Spacing();

				if (m_Tool == ETerrainTool::Water)
				{
					const struct { Engine::ETerrainWaterBrushMode Mode; const char* LabelKey; } waterModes[] = {
						{ Engine::ETerrainWaterBrushMode::RaiseWater, "TerrainEditor.WaterRaise" },
						{ Engine::ETerrainWaterBrushMode::LowerWater, "TerrainEditor.WaterLower" },
						{ Engine::ETerrainWaterBrushMode::FlattenWater, "TerrainEditor.WaterFlatten" },
						{ Engine::ETerrainWaterBrushMode::EraseWater, "TerrainEditor.WaterErase" }
					};
					for (int i = 0; i < 4; ++i)
					{
						EditorUI::TextButtonOptions opt;
						opt.Active = (m_WaterBrushMode == waterModes[i].Mode);
						opt.SameLine = (i % 2 == 1);
						const std::string btnId = "WaterMode_" + std::to_string(i);
						if (EditorUI::TextButton(btnId.c_str(), waterModes[i].LabelKey, opt))
							m_WaterBrushMode = waterModes[i].Mode;
					}
				}
				else
				{
					DrawPalette(*scene, m_TargetEntity, *terrainComp);
				}
				ImGui::Spacing();
				ImGui::Separator();

				if (EditorUI::BeginPropertyTable("TerrainPaintFields", EditorUI::InspectorPropertyTableStyle()))
				{
					EditorUI::PropertyRow("TerrainEditor.Radius");
					ImGui::SetNextItemWidth(-FLT_MIN);
					ImGui::SliderFloat("##PaintRadius", &m_BrushParams.Radius, 1.0f, 100.0f, "%.1f m");
					if (m_Tool == ETerrainTool::Paint)
					{
						EditorUI::PropertyRow("TerrainEditor.Strength");
						ImGui::SetNextItemWidth(-FLT_MIN);
						ImGui::SliderFloat("##PaintStrength", &m_PaintStrength, 0.05f, 5.0f, "%.2f");
						EditorUI::PropertyRow("TerrainEditor.Falloff");
						ImGui::SetNextItemWidth(-FLT_MIN);
						ImGui::SliderFloat("##PaintFalloff", &m_BrushParams.Falloff, 0.0f, 1.0f, "%.2f");
						EditorUI::PropertyRow("TerrainEditor.Symmetry");
						ImGui::Checkbox("X##PaintMirrorX", &m_BrushParams.MirrorX); ImGui::SameLine();
						ImGui::Checkbox("Z##PaintMirrorZ", &m_BrushParams.MirrorZ);
					}
					else if (m_Tool == ETerrainTool::Water)
					{
						EditorUI::PropertyRow("TerrainEditor.WaterStrength");
						ImGui::SetNextItemWidth(-FLT_MIN);
						ImGui::SliderFloat("##WaterStrength", &m_WaterStrength, 0.1f, 20.0f, "%.2f m/s");
						EditorUI::PropertyRow("TerrainEditor.Falloff");
						ImGui::SetNextItemWidth(-FLT_MIN);
						ImGui::SliderFloat("##WaterFalloff", &m_BrushParams.Falloff, 0.0f, 1.0f, "%.2f");
					}
					EditorUI::EndPropertyTable();
				}

				if (m_Tool == ETerrainTool::Paint && ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.PaintMaskSection").c_str()))
				{
					ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.UseHeightMask").c_str(), &m_PaintMask.UseHeightMask);
					if (m_PaintMask.UseHeightMask)
					{
						ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.MinHeight").c_str(), &m_PaintMask.MinHeight, 0.0f, 1.0f, "%.2f");
						ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.MaxHeight").c_str(), &m_PaintMask.MaxHeight, 0.0f, 1.0f, "%.2f");
						if (m_PaintMask.MaxHeight < m_PaintMask.MinHeight) m_PaintMask.MaxHeight = m_PaintMask.MinHeight;
					}
					ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.UseSlopeMask").c_str(), &m_PaintMask.UseSlopeMask);
					if (m_PaintMask.UseSlopeMask)
					{
						ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.MinSlope").c_str(), &m_PaintMask.MinSlopeDeg, 0.0f, 90.0f, "%.0f deg");
						ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.MaxSlope").c_str(), &m_PaintMask.MaxSlopeDeg, 0.0f, 90.0f, "%.0f deg");
						if (m_PaintMask.MaxSlopeDeg < m_PaintMask.MinSlopeDeg) m_PaintMask.MaxSlopeDeg = m_PaintMask.MinSlopeDeg;
					}
				}
				ImGui::EndTabItem();
			}
			else tabTooltip("Terrain.Tool.Paint");

			// ── 4. 생성 탭 (절차 생성 · 레시피 · 바이옴 · 침식) ──
			if (ImGui::BeginTabItem(LOCAL_LABEL("TerrainEditor.TabGenerate").c_str(), nullptr, tabFlags(ETerrainEditorTab::Generate)))
			{
				m_ActiveTab = ETerrainEditorTab::Generate;
				tabTooltip("Terrain.Tool.Generate");
			if (EditorUI::BeginPropertyTable("TerrainProceduralFields", EditorUI::InspectorPropertyTableStyle()))
			{
				EditorUI::PropertyRow("TerrainEditor.NoiseType");
				ImGui::SetNextItemWidth(-FLT_MIN);
				int noiseType = static_cast<int>(m_ProceduralParams.Type);
				const auto fbm = LOCAL("TerrainEditor.NoiseFbm");
				const auto ridged = LOCAL("TerrainEditor.NoiseRidged");
				const auto billow = LOCAL("TerrainEditor.NoiseBillow");
				const char* noiseTypes[] = { fbm.c_str(), ridged.c_str(), billow.c_str() };
				if (ImGui::Combo("##NoiseType", &noiseType, noiseTypes, 3))
					m_ProceduralParams.Type = static_cast<Engine::ETerrainNoiseType>(noiseType);

				EditorUI::PropertyRow("TerrainEditor.Seed");
				ImGui::SetNextItemWidth(-FLT_MIN);
				int seed = static_cast<int>(m_ProceduralParams.Seed);
				if (ImGui::DragInt("##ProcSeed", &seed, 1.0f, 0, 1000000))
					m_ProceduralParams.Seed = static_cast<uint32>(std::max(0, seed));

				EditorUI::PropertyRow("TerrainEditor.Frequency");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##ProcFreq", &m_ProceduralParams.Frequency, 0.5f, 24.0f, "%.2f");

				EditorUI::PropertyRow("TerrainEditor.Octaves");
				ImGui::SetNextItemWidth(-FLT_MIN);
				int oct = static_cast<int>(m_ProceduralParams.Octaves);
				if (ImGui::SliderInt("##ProcOctaves", &oct, 1, 8))
					m_ProceduralParams.Octaves = static_cast<uint32>(oct);

				EditorUI::PropertyRow("TerrainEditor.Amplitude");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##ProcAmp", &m_ProceduralParams.Amplitude, 0.05f, 1.0f, "%.2f");

				EditorUI::PropertyRow("TerrainEditor.BaseHeight");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##ProcBase", &m_ProceduralParams.BaseHeight, 0.0f, 0.9f, "%.2f");
				EditorUI::EndPropertyTable();
			}
			if (EditorUI::TextButton("GenerateProcedural", "TerrainEditor.GenerateProcedural", fileActionOpt))
			{
				if (landscapeEntity != entt::null)
				{
					std::vector<entt::entity> allTiles;
					for (auto h : registry.view<Engine::TerrainComponent>())
						if (Engine::TerrainUtility::FindOwningLandscape(registry, h) == landscapeEntity) allTiles.push_back(h);
					if (!allTiles.empty())
					{
						SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, allTiles);
						bool anyGenerated = false;
						for (const entt::entity h : allTiles)
							anyGenerated |= Engine::TerrainUtility::GenerateProceduralHeightmap(registry.get<Engine::TerrainComponent>(h), m_ProceduralParams);
						if (anyGenerated)
						{
							for (const entt::entity h : allTiles)
								Engine::TerrainUtility::SyncSceneTerrainSeams(registry, h);
							SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, allTiles);
							Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistoryProcedural"));
						}
					}
				}
				else
				{
					recordTerrainEdit("TerrainEditor.HistoryProcedural", [&]
						{
							return Engine::TerrainUtility::GenerateProceduralHeightmap(*terrainComp, m_ProceduralParams);
						});
				}
			}

			// L6: 비파괴 Heightfield 레시피 프리셋 · 바이옴 자동 스플랫 · 월드 전체 타일 일괄 생성
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.RecipeSection"));
			const char* presets[] = {
				LOCAL_CSTR("TerrainEditor.PresetMountain"),
				LOCAL_CSTR("TerrainEditor.PresetCanyon"),
				LOCAL_CSTR("TerrainEditor.PresetArchipelago")
			};
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::Combo("##RecipePreset", &m_RecipePreset, presets, 3);
			ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.RecipeAutoSplat").c_str(), &m_RecipeApplyAutoSplat);

			if (EditorUI::TextButton("RunRecipeCurrent", "TerrainEditor.RunRecipeCurrent", fileActionOpt))
			{
				recordTerrainEdit("TerrainEditor.HistoryProceduralRecipe", [&]
					{
						const auto recipe = Engine::TerrainUtility::MakeProceduralRecipePreset(static_cast<uint32>(m_RecipePreset), m_ProceduralParams.Seed);
						const Engine::vec2 originXZ(static_cast<Engine::f32>(terrainComp->TileX) * terrainComp->Width,
							static_cast<Engine::f32>(terrainComp->TileZ) * terrainComp->Length);
						if (!Engine::TerrainUtility::EvaluateProceduralRecipe(*terrainComp, recipe, originXZ))
							return false;
						if (m_RecipeApplyAutoSplat)
							Engine::TerrainUtility::ApplyBiomeAutoSplat(*terrainComp, Engine::TerrainUtility::MakeDefaultBiomeRules(*terrainComp), true);
						return true;
					});
			}
			if (EditorUI::TextButton("ApplyBiomeAutoSplat", "TerrainEditor.ApplyBiomeAutoSplat", fileActionOpt))
			{
				if (landscapeEntity != entt::null)
				{
					std::vector<entt::entity> allTiles;
					for (auto h : registry.view<Engine::TerrainComponent>())
						if (Engine::TerrainUtility::FindOwningLandscape(registry, h) == landscapeEntity) allTiles.push_back(h);
					if (!allTiles.empty())
					{
						const auto biomeRules = Engine::TerrainUtility::MakeDefaultBiomeRules(*landscapeComp);
						SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, allTiles);
						bool anyApplied = false;
						for (const entt::entity h : allTiles)
							anyApplied |= Engine::TerrainUtility::ApplyBiomeAutoSplat(registry.get<Engine::TerrainComponent>(h), biomeRules, true);
						if (anyApplied)
						{
							for (const entt::entity h : allTiles)
								Engine::TerrainUtility::SyncSceneTerrainSeams(registry, h);
							SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, allTiles);
							Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistoryBiomeAutoSplat"));
						}
					}
				}
				else
				{
					recordTerrainEdit("TerrainEditor.HistoryBiomeAutoSplat", [&]
						{
							return Engine::TerrainUtility::ApplyBiomeAutoSplat(*terrainComp, Engine::TerrainUtility::MakeDefaultBiomeRules(*terrainComp), true);
						});
				}
			}
			if (EditorUI::TextButton("GenerateWorldTiles", "TerrainEditor.GenerateWorldTiles", fileActionOpt))
			{
				const auto recipe = Engine::TerrainUtility::MakeProceduralRecipePreset(
					static_cast<uint32>(m_RecipePreset), m_ProceduralParams.Seed);
				const auto rules = landscapeComp ? Engine::TerrainUtility::MakeDefaultBiomeRules(*landscapeComp)
					: Engine::TerrainUtility::MakeDefaultBiomeRules(*terrainComp);
				if (Engine::TerrainUtility::PreviewWorldProceduralTiles(registry, landscapeEntity, recipe, rules,
					m_RecipeApplyAutoSplat, m_WorldPreview) && !m_WorldPreview.Tiles.empty())
				{
					m_PreviewTarget = targetHandle;
					m_PreviewSelection = TerrainSelectionHandles();
					m_PendingDestructiveAction = EDestructiveTerrainAction::GenerateWorldTiles;
					m_OpenDestructiveModal = true;
				}
				else
				{
					DiscardWorldPreview();
					NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.ConfirmWorldGenTitle"),
						LOCAL("TerrainEditor.WorldPreviewFailed"), ELogLevel::Warn);
				}
			}

				ImGui::Spacing();
				ImGui::Separator();
				ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.ErosionSection"));
				if (EditorUI::BeginPropertyTable("TerrainErosionFields", EditorUI::InspectorPropertyTableStyle()))
				{
					EditorUI::PropertyRow("TerrainEditor.ErosionIterations");
					ImGui::SetNextItemWidth(-FLT_MIN);
					int iters = static_cast<int>(m_ErosionParams.Iterations);
					if (ImGui::SliderInt("##ThermalIters", &iters, 1, 150))
						m_ErosionParams.Iterations = static_cast<uint32>(iters);

					EditorUI::PropertyRow("TerrainEditor.TalusAngle");
					ImGui::SetNextItemWidth(-FLT_MIN);
					ImGui::SliderFloat("##TalusAngle", &m_ErosionParams.TalusAngleDeg, 10.0f, 70.0f, "%.0f deg");

					EditorUI::PropertyRow("TerrainEditor.Droplets");
					ImGui::SetNextItemWidth(-FLT_MIN);
					int drops = static_cast<int>(m_ErosionParams.Droplets);
					if (ImGui::SliderInt("##HydraulicDrops", &drops, 500, 40000))
						m_ErosionParams.Droplets = static_cast<uint32>(drops);

					EditorUI::PropertyRow("TerrainEditor.ErosionRate");
					ImGui::SetNextItemWidth(-FLT_MIN);
					ImGui::SliderFloat("##ErosionRate", &m_ErosionParams.ErosionRate, 0.05f, 0.8f, "%.2f");
					EditorUI::EndPropertyTable();
				}
				if (EditorUI::TextButton("ApplyThermalErosion", "TerrainEditor.ApplyThermalErosion", fileActionOpt))
				{
					recordTerrainEdit("TerrainEditor.HistoryThermalErosion", [&]
						{
							return Engine::TerrainUtility::ApplyThermalErosion(*terrainComp, m_ErosionParams);
						});
				}
				if (EditorUI::TextButton("ApplyHydraulicErosion", "TerrainEditor.ApplyHydraulicErosion", fileActionOpt))
				{
					recordTerrainEdit("TerrainEditor.HistoryHydraulicErosion", [&]
						{
							return Engine::TerrainUtility::ApplyHydraulicErosion(*terrainComp, m_ErosionParams);
						});
				}
				ImGui::EndTabItem();
			}
			else tabTooltip("Terrain.Tool.Generate");

			// ── 5. 스플라인 탭 (Terrain ↔ Spline · 강 · 폭포 지형 상호작용) ──
			if (ImGui::BeginTabItem(LOCAL_LABEL("TerrainEditor.TabSpline").c_str(), nullptr, tabFlags(ETerrainEditorTab::Spline)))
			{
				m_ActiveTab = ETerrainEditorTab::Spline;
				tabTooltip("Terrain.Tool.Spline");

				// 지형 스플라인 탭에서는 브러시 스컬프트 대신 뷰포트 스플라인 기즈모/Shift+좌클릭 배치가 동작하도록 전환
				if (EditorUI::TextButton("CreateTerrainSpline", "TerrainEditor.CreateTerrainSpline", fileActionOpt))
				{
					m_IsSculpting = false;
					const auto* terrWorld = registry.try_get<Engine::WorldTransformComponent>(targetHandle);
					const Engine::vec3 baseOrigin = terrWorld ? Engine::vec3(terrWorld->worldMatrix[3]) : Engine::vec3(0.0f);
					Engine::Entity newSplineEnt = EntityFactory::CreateEmptyEntity(scene, L"RiverSpline");
					if (newSplineEnt)
					{
						auto& sp = scene->AddComponent<Engine::SplineComponent>(newSplineEnt);
						sp.Closed = false;
						sp.Points.clear();
						const Engine::vec2 offsets[3] = { { 0.0f, 16.0f }, { 0.0f, 8.0f }, { 0.0f, 0.0f } };
						for (const auto& off : offsets)
						{
							Engine::vec3 wp(baseOrigin.x + off.x, baseOrigin.y, baseOrigin.z + off.y);
							Engine::TerrainSurfaceSample surf{};
							if (Engine::TerrainUtility::SampleSceneHeightWorld(registry, wp.x, wp.z, surf))
								wp.y = surf.WorldY + m_RiverSurfaceOffset;
							Engine::SplinePoint pt{};
							pt.Position = wp;
							sp.Points.push_back(pt);
						}
						m_TargetSplineEntity = newSplineEnt;
						SelectionManager::Get().SetSelectedEntity(newSplineEnt);
					}
				}

				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.SplineViewportHint"));
				ImGui::PopTextWrapPos();
				ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.SplineAutoSnap").c_str(), &m_SplineSnapToTerrain);
				ImGui::Spacing();

				std::vector<Engine::Entity> splineEntities;
				auto splineView = registry.view<Engine::SplineComponent, Engine::WorldTransformComponent>();
				for (auto spHandle : splineView)
				{
					if (Engine::Entity ent = scene->FindEntity(spHandle))
						splineEntities.push_back(ent);
				}

				if (splineEntities.empty())
				{
					m_TargetSplineEntity = Engine::Entity::Null();
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.NoSpline"));
					ImGui::PopTextWrapPos();
				}
				else
				{
					// 뷰포트에서 다른 스플라인 엔티티를 선택 중이면 자동으로 대상을 동기화한다.
					if (const auto primarySel = SelectionManager::Get().GetPrimarySelectedEntity();
						primarySel && primarySel.GetScene() == scene &&
						registry.all_of<Engine::SplineComponent, Engine::WorldTransformComponent>(primarySel.GetEntityHandle()))
					{
						m_TargetSplineEntity = primarySel;
					}

					const bool splineValid = m_TargetSplineEntity && m_TargetSplineEntity.GetScene() == scene &&
						registry.all_of<Engine::SplineComponent, Engine::WorldTransformComponent>(m_TargetSplineEntity.GetEntityHandle());
					if (!splineValid)
						m_TargetSplineEntity = splineEntities.front();

					const auto getSplineName = [&](Engine::Entity ent) -> std::string
						{
							const auto* nc = registry.try_get<Engine::NameComponent>(ent.GetEntityHandle());
							return nc ? Engine::Unicode::WideToUtf8(nc->name) : LOCAL("TerrainEditor.DefaultSplineName");
						};

					if (EditorUI::BeginPropertyTable("TerrainSplineFields", EditorUI::InspectorPropertyTableStyle()))
					{
						EditorUI::PropertyRow("TerrainEditor.SplineTarget");
						ImGui::SetNextItemWidth(-FLT_MIN);
						const std::string curSplineName = getSplineName(m_TargetSplineEntity);
						if (ImGui::BeginCombo("##SplineTarget", curSplineName.c_str()))
						{
							for (const Engine::Entity ent : splineEntities)
							{
								const bool isSel = (ent == m_TargetSplineEntity);
								if (ImGui::Selectable(getSplineName(ent).c_str(), isSel))
								{
									m_TargetSplineEntity = ent;
									SelectionManager::Get().SetSelectedEntity(ent);
									m_IsSculpting = false;
								}
								if (isSel) ImGui::SetItemDefaultFocus();
							}
							ImGui::EndCombo();
						}

						EditorUI::PropertyRow("TerrainEditor.SplineDeformMode");
						ImGui::SetNextItemWidth(-FLT_MIN);
						int deformMode = static_cast<int>(m_SplineDeformParams.Mode);
						const char* deformModes[] = {
							LOCAL_CSTR("TerrainEditor.SplineFlatten"),
							LOCAL_CSTR("TerrainEditor.SplineRaiseOnly"),
							LOCAL_CSTR("TerrainEditor.SplineLowerOnly"),
							LOCAL_CSTR("TerrainEditor.SplineRiverChannel")
						};
						if (ImGui::Combo("##SplineDeformMode", &deformMode, deformModes, 4))
							m_SplineDeformParams.Mode = static_cast<Engine::ETerrainSplineDeformMode>(deformMode);

						EditorUI::PropertyRow("TerrainEditor.SplineWidth");
						ImGui::SetNextItemWidth(-FLT_MIN);
						if (ImGui::SliderFloat("##SplineWidth", &m_SplineDeformParams.Width, 0.5f, 64.0f, "%.1f m"))
							m_SplinePaintParams.Width = m_SplineDeformParams.Width;

						EditorUI::PropertyRow("TerrainEditor.SplineFalloff");
						ImGui::SetNextItemWidth(-FLT_MIN);
						if (ImGui::SliderFloat("##SplineFalloff", &m_SplineDeformParams.FalloffWidth, 0.0f, 32.0f, "%.1f m"))
							m_SplinePaintParams.FalloffWidth = m_SplineDeformParams.FalloffWidth;

						EditorUI::PropertyRow("TerrainEditor.SplineHeightOffset");
						ImGui::SetNextItemWidth(-FLT_MIN);
						ImGui::SliderFloat("##SplineHeightOffset", &m_SplineDeformParams.HeightOffset, -15.0f, 15.0f, "%.2f m");

						EditorUI::PropertyRow("TerrainEditor.Strength");
						ImGui::SetNextItemWidth(-FLT_MIN);
						ImGui::SliderFloat("##SplineStrength", &m_SplineDeformParams.Strength, 0.05f, 1.0f, "%.2f");
						EditorUI::EndPropertyTable();
					}

					ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.SplinePaintLayer").c_str(), &m_SplinePaintParams.PaintLayer);
					if (m_SplinePaintParams.PaintLayer)
					{
						ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.SplineLayerIndex"));
						ImGui::SameLine();
						ImGui::SetNextItemWidth(-FLT_MIN);
						DrawLayerNameCombo("##SplineLayerCombo", m_SplinePaintParams.TargetLayer, activeLayers);
						ImGui::SliderFloat(LOCAL_LABEL("TerrainEditor.SplineLayerIntensity").c_str(), &m_SplinePaintParams.LayerIntensity, 0.05f, 1.0f, "%.2f");
					}

					ImGui::Checkbox(LOCAL_LABEL("TerrainEditor.SplinePaintAttribute").c_str(), &m_SplinePaintParams.PaintAttribute);
					if (m_SplinePaintParams.PaintAttribute)
					{
						int attr = static_cast<int>(m_SplinePaintParams.Attribute);
						ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeErase").c_str(), &attr, static_cast<int>(Engine::ETerrainAttribute::None)); ImGui::SameLine();
						ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeBlocked").c_str(), &attr, static_cast<int>(Engine::ETerrainAttribute::Blocked));
						ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeWater").c_str(), &attr, static_cast<int>(Engine::ETerrainAttribute::Water)); ImGui::SameLine();
						ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.AttributeHole").c_str(), &attr, static_cast<int>(Engine::ETerrainAttribute::Hole));
						m_SplinePaintParams.Attribute = static_cast<uint8>(attr);
					}

					const entt::entity splineHandle = m_TargetSplineEntity.GetEntityHandle();
					const auto* terrainTransform = registry.try_get<Engine::WorldTransformComponent>(targetHandle);
					auto* splineComp = registry.try_get<Engine::SplineComponent>(splineHandle);
					const auto* splineTransform = registry.try_get<Engine::WorldTransformComponent>(splineHandle);

					// 랜드스케이프 멀티 타일 전체를 함께 처리하기 위한 타일 수집 헬퍼
					std::vector<entt::entity> targetTerrainTiles;
					if (landscapeEntity != entt::null)
					{
						if (const auto* lh = registry.try_get<Engine::HierarchyComponent>(landscapeEntity))
						{
							for (entt::entity child : lh->children)
								if (registry.valid(child) && registry.all_of<Engine::TerrainComponent, Engine::WorldTransformComponent>(child))
									targetTerrainTiles.push_back(child);
						}
					}
					if (targetTerrainTiles.empty() && terrainTransform)
						targetTerrainTiles.push_back(targetHandle);

					if (terrainTransform && splineComp && splineTransform)
					{
						if (EditorUI::TextButton("SnapSplineToTerrain", "TerrainEditor.SnapSplineToTerrain", fileActionOpt))
						{
							const std::array<entt::entity, 1> targets{ splineHandle };
							SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
							if (Engine::TerrainUtility::SnapSplineToTerrain(registry, *splineComp, splineTransform->worldMatrix, m_RiverSurfaceOffset, false))
							{
								if (auto* wb = registry.try_get<Engine::WaterBodyComponent>(splineHandle)) wb->CachedSignature = 0;
								SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
								Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.SnapSplineToTerrain"));
							}
						}
						if (EditorUI::TextButton("SnapSplineDownhill", "TerrainEditor.SnapSplineDownhill", fileActionOpt))
						{
							const std::array<entt::entity, 1> targets{ splineHandle };
							SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
							if (Engine::TerrainUtility::SnapSplineToTerrain(registry, *splineComp, splineTransform->worldMatrix, m_RiverSurfaceOffset, true))
							{
								if (auto* wb = registry.try_get<Engine::WaterBodyComponent>(splineHandle)) wb->CachedSignature = 0;
								SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
								Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.SnapSplineDownhill"));
							}
						}

						if (EditorUI::TextButton("ApplySplineDeform", "TerrainEditor.ApplySplineDeform", fileActionOpt))
						{
							SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targetTerrainTiles);
							bool any = false;
							for (entt::entity tile : targetTerrainTiles)
							{
								auto& tc = registry.get<Engine::TerrainComponent>(tile);
								const auto& tw = registry.get<Engine::WorldTransformComponent>(tile);
								if (Engine::TerrainUtility::ApplySplineDeform(tc, tw.worldMatrix, *splineComp, splineTransform->worldMatrix, m_SplineDeformParams))
								{
									Engine::TerrainUtility::SyncSceneTerrainSeams(registry, tile);
									tc.IsFoliageDirty = true;
									any = true;
								}
							}
							if (any)
							{
								SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targetTerrainTiles);
								Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistorySplineDeform"));
							}
						}
						if (EditorUI::TextButton("ApplySplinePaint", "TerrainEditor.ApplySplinePaint", fileActionOpt))
						{
							SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targetTerrainTiles);
							bool any = false;
							for (entt::entity tile : targetTerrainTiles)
							{
								auto& tc = registry.get<Engine::TerrainComponent>(tile);
								const auto& tw = registry.get<Engine::WorldTransformComponent>(tile);
								if (Engine::TerrainUtility::ApplySplinePaint(tc, tw.worldMatrix, *splineComp, splineTransform->worldMatrix, m_SplinePaintParams))
								{
									tc.IsFoliageDirty = true;
									any = true;
								}
							}
							if (any)
							{
								SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targetTerrainTiles);
								Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistorySplinePaint"));
							}
						}

						ImGui::Spacing();
						ImGui::SeparatorText(LOCAL_CSTR("TerrainEditor.HydrologySection"));
						if (EditorUI::BeginPropertyTable("TerrainHydrologyFields", EditorUI::InspectorPropertyTableStyle()))
						{
							EditorUI::PropertyRow("TerrainEditor.RiverSurfaceOffset");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##RiverSurfaceOffset", &m_RiverSurfaceOffset, 0.05f, 3.0f, "%.2f m");

							EditorUI::PropertyRow("TerrainEditor.RiverFlowSpeed");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##RiverFlowSpeed", &m_RiverFlowSpeed, 0.2f, 8.0f, "%.1f m/s");

							EditorUI::PropertyRow("TerrainEditor.RiverTargetEndLevel");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##RiverEndLevel", &m_RiverEndWaterLevel, -10.0f, 50.0f, "%.2f m");

							EditorUI::PropertyRow("TerrainEditor.WaterfallMinSlope");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##WfMinSlope", &m_WaterfallMinSlopeDeg, 20.0f, 75.0f, "%.0f deg");

							EditorUI::PropertyRow("TerrainEditor.WaterfallMinDrop");
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::SliderFloat("##WfMinDrop", &m_WaterfallMinDrop, 1.0f, 30.0f, "%.1f m");
							EditorUI::EndPropertyTable();
						}

						if (EditorUI::TextButton("TraceNaturalRiver", "TerrainEditor.TraceNaturalRiver", fileActionOpt) && !splineComp->Points.empty())
						{
							// 씬에 Lake/Ocean이 있으면 해당 수면 높이를 우선 하류 기준점으로 삼는다.
							f32 endWaterY = m_RiverEndWaterLevel;
							for (auto [wbEnt, wb, wbTr] : registry.view<Engine::WaterBodyComponent, Engine::WorldTransformComponent>().each())
							{
								if (wbEnt != splineHandle && (wb.BodyType == Engine::EWaterBodyType::Lake || wb.BodyType == Engine::EWaterBodyType::Ocean))
								{
									endWaterY = wbTr.worldMatrix[3].y;
									m_RiverEndWaterLevel = endWaterY;
									break;
								}
							}
							const Engine::vec3 startWorld = Engine::vec3(splineTransform->worldMatrix * Engine::vec4(splineComp->Points.front().Position, 1.0f));
							std::vector<Engine::vec3> tracedWorld;
							if (Engine::TerrainUtility::TraceDownhillRiverPath(registry, startWorld, endWaterY, 3.0f, 12u, tracedWorld))
							{
								const Engine::mat4 invSplineWorld = glm::inverse(splineTransform->worldMatrix);
								const std::array<entt::entity, 1> targets{ splineHandle };
								SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
								splineComp->Points.clear();
								for (const auto& wp : tracedWorld)
								{
									Engine::SplinePoint pt{};
									pt.Position = Engine::vec3(invSplineWorld * Engine::vec4(wp.x, wp.y + m_RiverSurfaceOffset, wp.z, 1.0f));
									splineComp->Points.push_back(pt);
								}
								if (auto* wb = registry.try_get<Engine::WaterBodyComponent>(splineHandle)) wb->CachedSignature = 0;
								SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
								Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.TraceNaturalRiver"));
							}
						}

						if (EditorUI::TextButton("BuildFullRiverChannel", "TerrainEditor.BuildFullRiverChannel", fileActionOpt))
						{
							std::vector<entt::entity> combinedTargets = targetTerrainTiles;
							combinedTargets.push_back(splineHandle);
							SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, combinedTargets);

							// 1) 스플라인을 먼저 현재 지형 표면에 밀착(단조 하강)시킨다.
							Engine::TerrainUtility::SnapSplineToTerrain(registry, *splineComp, splineTransform->worldMatrix, 0.0f, true);

							// 2) 모든 대상 타일에 U자 하천 수로 절토 + 수변 암석/모래 스플랫 + Water 속성 적용
							Engine::TerrainSplineDeformParams channelParams = m_SplineDeformParams;
							channelParams.Mode = Engine::ETerrainSplineDeformMode::RiverChannel;
							if (std::abs(channelParams.HeightOffset) < 0.25f) channelParams.HeightOffset = -1.1f;
							Engine::TerrainSplinePaintParams riverPaint = m_SplinePaintParams;
							riverPaint.Width = channelParams.Width;
							riverPaint.FalloffWidth = (std::max)(2.0f, channelParams.FalloffWidth);
							riverPaint.PaintAttribute = true;
							riverPaint.Attribute = static_cast<uint8>(Engine::ETerrainAttribute::Water);

							for (entt::entity tile : targetTerrainTiles)
							{
								auto& tc = registry.get<Engine::TerrainComponent>(tile);
								const auto& tw = registry.get<Engine::WorldTransformComponent>(tile);
								Engine::TerrainUtility::ApplySplineDeform(tc, tw.worldMatrix, *splineComp, splineTransform->worldMatrix, channelParams);
								Engine::TerrainUtility::ApplySplinePaint(tc, tw.worldMatrix, *splineComp, splineTransform->worldMatrix, riverPaint);
								Engine::TerrainUtility::SyncSceneTerrainSeams(registry, tile);
								tc.IsFoliageDirty = true;
							}

							// 3) 파인 강바닥 위로 수면 오프셋만큼 스플라인을 재밀착하고 지형 밀착 강(WaterBodyComponent) 구성
							const f32 bedDepth = std::abs(channelParams.HeightOffset);
							const f32 surfaceOffset = std::clamp(m_RiverSurfaceOffset, 0.15f, bedDepth + 0.5f);
							Engine::TerrainUtility::SnapSplineToTerrain(registry, *splineComp, splineTransform->worldMatrix, surfaceOffset, false);

							auto& waterBody = registry.get_or_emplace<Engine::WaterBodyComponent>(splineHandle);
							waterBody.IsEnabled = true;
							waterBody.BodyType = Engine::EWaterBodyType::River;
							waterBody.RiverWidth = (std::max)(1.5f, channelParams.Width);
							waterBody.FlowSpeed = m_RiverFlowSpeed;
							waterBody.Subdivisions = (std::max)(96u, waterBody.Subdivisions);
							waterBody.ConformToTerrain = true;
							waterBody.TerrainSurfaceOffset = surfaceOffset;
							waterBody.SlopeFlowBoost = 1.6f;
							waterBody.VolumeDepth = (std::max)(1.2f, bedDepth + 0.5f);
							if (!waterBody.WaterMaterial.Get())
							{
								auto matHandle = Engine::ResourceManager::Get().GetResourceHandle<Engine::MaterialInterface>(L"Engine://Material/WaterSurfaceMaterial.bammat.json");
								if (!matHandle.Get())
									matHandle = Engine::ResourceHandle<Engine::MaterialInterface>(Engine::ResourceManager::Get().LoadFile(L"Engine://Material/WaterSurfaceMaterial.bammat.json"));
								if (matHandle.Get())
									waterBody.WaterMaterial = matHandle;
							}
							waterBody.CachedSignature = 0;

							SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, combinedTargets);
							Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.BuildFullRiverChannel"));
						}

						if (EditorUI::TextButton("SpawnCliffWaterfall", "TerrainEditor.SpawnCliffWaterfall", fileActionOpt))
						{
							const f32 riverW = registry.any_of<Engine::WaterBodyComponent>(splineHandle)
								? registry.get<Engine::WaterBodyComponent>(splineHandle).RiverWidth
								: (std::max)(2.0f, m_SplineDeformParams.Width);
							Engine::TerrainWaterfallPlacement placement{};
							if (!Engine::TerrainUtility::DetectSplineWaterfallDrop(
								registry, *splineComp, splineTransform->worldMatrix, riverW, m_WaterfallMinSlopeDeg, m_WaterfallMinDrop, placement))
							{
								NotificationManager::Get().AddNotification(
									LOCAL("TerrainEditor.Title"), LOCAL("TerrainEditor.WaterfallNoDropFound"), ELogLevel::Warn, 4.0f);
							}
							else
							{
								const std::wstring wfName = Engine::Unicode::Utf8ToWide(getSplineName(m_TargetSplineEntity) + "_Waterfall");
								Engine::Entity wfEntity = Engine::Entity::Null();
								for (auto [ent, nc, pbf] : registry.view<Engine::NameComponent, Engine::ParticleFluidVolumeComponent>().each())
								{
									if (nc.name == wfName) { wfEntity = scene->FindEntity(ent); break; }
								}
								if (!wfEntity)
									wfEntity = EntityFactory::CreateEmptyEntity(scene, wfName);

								if (wfEntity)
								{
									const entt::entity wfHandle = wfEntity.GetEntityHandle();
									const std::array<entt::entity, 1> wfTargets{ wfHandle };
									SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, wfTargets);

									auto& tr = registry.get<Engine::TransformComponent>(wfHandle);
									tr.position = placement.WorldCenter;
									tr.eulerRotation = Engine::vec3(0.0f);
									tr.rotation = Engine::quat(1.0f, 0.0f, 0.0f, 0.0f);
									tr.scale = Engine::vec3(1.0f);

									auto& pbf = registry.get_or_emplace<Engine::ParticleFluidVolumeComponent>(wfHandle);
									pbf.IsEnabled = true;
									pbf.SurfaceMode = Engine::EParticleFluidSurfaceMode::ScreenSpaceFluid;
									pbf.EmitterShape = Engine::EParticleFluidEmitterShape::Box;
									pbf.ParticleBudget = Engine::EParticleFluidBudget::High;
									pbf.BoundsHalfExtents = placement.BoundsHalfExtents;
									pbf.EmitterOffset = placement.EmitterOffset;
									pbf.EmitterHalfExtents = placement.EmitterHalfExtents;
									pbf.InitialVelocity = placement.InitialVelocity;
									pbf.EmissionRate = std::clamp(riverW * 950.0f, 2500.0f, 12000.0f);
									pbf.EnableCoreSheet = true;
									pbf.CoreSheetOpacity = 0.82f;
									pbf.CoreSheetScrollSpeed = 2.6f;
									pbf.EnableWhitewater = true;
									pbf.EnableTerrainCollision = true;
									pbf.EnableColliderCollision = true;
									pbf.EnableInteractors = true;
									pbf.UseSceneWind = true;

									SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, wfTargets);
									Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.SpawnCliffWaterfall"));
									NotificationManager::Get().AddNotification(
										LOCAL("TerrainEditor.Title"),
										LOCAL_FMT("TerrainEditor.WaterfallPlaced", placement.DropHeight, placement.MaxSlopeDeg),
										ELogLevel::Info, 4.0f);
								}
							}
						}

						if (EditorUI::TextButton("CreateRiverWaterBody", "TerrainEditor.CreateRiverWaterBody", fileActionOpt))
						{
							const std::array<entt::entity, 1> targets{ splineHandle };
							SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
							auto& waterBody = registry.get_or_emplace<Engine::WaterBodyComponent>(splineHandle);
							waterBody.IsEnabled = true;
							waterBody.BodyType = Engine::EWaterBodyType::River;
							waterBody.RiverWidth = (std::max)(1.0f, m_SplineDeformParams.Width);
							waterBody.FlowSpeed = m_RiverFlowSpeed;
							waterBody.Subdivisions = (std::max)(96u, waterBody.Subdivisions);
							waterBody.ConformToTerrain = true;
							waterBody.TerrainSurfaceOffset = m_RiverSurfaceOffset;
							waterBody.CachedSignature = 0;
							SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
							Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.CreateRiverWaterBody"));
						}
					}
				}
				ImGui::EndTabItem();
			}
			else tabTooltip("Terrain.Tool.Spline");

			// ── 6. 식생 탭 (프로시저럴 식생 규칙) ──
			if (ImGui::BeginTabItem(LOCAL_LABEL("TerrainEditor.TabFoliage").c_str(), nullptr, tabFlags(ETerrainEditorTab::Foliage)))
			{
				m_ActiveTab = ETerrainEditorTab::Foliage;
				tabTooltip("Terrain.Tool.Foliage");

				EditorUI::TextWrappedDisabled(LOCAL_CSTR("TerrainEditor.FoliageTypeHint"));
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("TerrainEditor.FoliageCardHint"));
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("TerrainEditor.FoliageModelHint"));
				auto& foliageTarget = landscapeComp ? landscapeComp->FoliageLayers : terrainComp->FoliageLayers;
				for (std::size_t fi = 0; fi < foliageTarget.size(); ++fi)
				{
					ImGui::PushID(static_cast<int>(fi));
					uint32 selectedLayer = foliageTarget[fi].TargetTerrainLayer;
					const std::string rowLabel = LOCAL_FMT("TerrainEditor.FoliageTargetLayer", fi + 1);
					ImGui::TextUnformatted(rowLabel.c_str());
					ImGui::SameLine();
					const bool hasFoliageType = foliageTarget[fi].UseFoliageType && foliageTarget[fi].TypeHandle.Get() != nullptr;
					const std::string actionLabel = hasFoliageType
						? LOCAL("TerrainEditor.FoliageEditType")
						: LOCAL("TerrainEditor.FoliageConvertToType");
					const float actionButtonWidth = ImGui::CalcTextSize(actionLabel.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
					ImGui::SetNextItemWidth(-(actionButtonWidth + ImGui::GetStyle().ItemSpacing.x));
					if (DrawLayerNameCombo("##FoliageTargetLayer", selectedLayer, activeLayers))
					{
						const std::array targets{ landscapeComp ? landscapeEntity : targetHandle };
						SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
						foliageTarget[fi].TargetTerrainLayer = selectedLayer;
						if (landscapeComp)
							Engine::TerrainUtility::SyncLandscapeTiles(registry);
						else
							terrainComp->IsFoliageDirty = true;
						SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
						Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistoryFoliage"));
					}
					ImGui::SameLine();
					EditorUI::TextButtonOptions actionBtnOptions;
					actionBtnOptions.MaxWidth = actionButtonWidth;
					if (EditorUI::TextButtonRaw("##FoliageTypeAction", actionLabel.c_str(), actionBtnOptions))
					{
						if (hasFoliageType)
						{
							const auto resolved = ResolveFoliageTypeAssetPath(*foliageTarget[fi].TypeHandle.Get());
							if (!resolved.empty())
								ImGuiManager::Get().RequestOpenResourceEditor(resolved);
						}
						else
						{
							std::wstring savePath;
							const std::vector<FileDialogFilter> filters = { { L"Foliage Type (*.bamfoliage.json)", L"*.bamfoliage.json" } };
							const std::wstring defaultName = L"FoliageType_" + std::to_wstring(fi + 1);
							if (FileDialogs::SaveFileDialog(savePath, filters, defaultName, L"bamfoliage.json"))
							{
								std::filesystem::path fsPath(savePath);
								if (!Engine::FoliageTypeAsset::IsFoliageTypeFile(fsPath))
									fsPath += Engine::FoliageTypeAsset::FileSuffix;
								Engine::FoliageTypeCreateDesc desc;
								auto* asset = Engine::FoliageTypeAsset::Create(&desc);
								const bool saved = asset && asset->SetSettings(BuildFoliageTypeSettingsFromLayer(foliageTarget[fi])) && asset->SaveToFile(fsPath);
								Engine::ResourceManager::DestroyUnregisteredResource(asset);
								const auto fileName = Engine::Unicode::WideToUtf8(fsPath.filename().wstring());
								if (saved)
								{
									Detail::InvalidatePickerAssetCatalog();
									const auto handle = Engine::ResourceManager::Get().LoadFile(fsPath.wstring());
									if (handle.IsValid())
									{
										const std::array targets{ landscapeComp ? landscapeEntity : targetHandle };
										SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
										foliageTarget[fi].UseFoliageType = true;
										foliageTarget[fi].TypeHandle = Engine::ResourceHandle<Engine::FoliageTypeAsset>(handle);
										if (landscapeComp)
											Engine::TerrainUtility::SyncLandscapeTiles(registry);
										else
											terrainComp->IsFoliageDirty = true;
										SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
										Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistoryFoliage"));
									}
									ImGuiManager::Get().RequestOpenResourceEditor(fsPath);
									NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.Foliage"),
										LOCAL_FMT("TerrainEditor.FoliageConvertSaved", fileName), ELogLevel::Info);
								}
								else
								{
									NotificationManager::Get().AddNotification(LOCAL("TerrainEditor.Foliage"),
										LOCAL_FMT("TerrainEditor.FoliageConvertFailed", fileName), ELogLevel::Warn);
								}
							}
						}
					}
					ImGui::PopID();
				}

				const auto& reflRegistry = Engine::ReflectionRegistry::Get().GetRegistry();
				const auto* type = reflRegistry.FindType<Engine::TerrainComponent>();
				const auto* property = type ? type->FindProperty("FoliageLayers") : nullptr;
				if (property)
				{
					Engine::TerrainComponent draft;
					draft.FoliageLayers = foliageTarget;
					if (Editor::ReflectionPropertyDrawer::DrawValue(*property, reflection::ObjectView::From(draft), &reflRegistry))
					{
						const std::array targets{ landscapeComp ? landscapeEntity : targetHandle };
						SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
						foliageTarget = std::move(draft.FoliageLayers);
						if (landscapeComp)
							Engine::TerrainUtility::SyncLandscapeTiles(registry);
						else
							terrainComp->IsFoliageDirty = true;
						SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
						Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistoryFoliage"));
					}
				}
				ImGui::EndTabItem();
			}
			else tabTooltip("Terrain.Tool.Foliage");

			m_HasRequestedTab = false;
			ImGui::EndTabBar();
		}

		// R6: 파괴적 작업 확인 모달(Danger)
		const char* modalTitleKey = "TerrainEditor.ConfirmResetTitle";
		const char* modalBodyKey = "TerrainEditor.ConfirmResetBody";
		if (m_PendingDestructiveAction == EDestructiveTerrainAction::BakeEditLayers)
		{
			modalTitleKey = "TerrainEditor.ConfirmBakeTitle";
			modalBodyKey = "TerrainEditor.ConfirmBakeBody";
		}
		else if (m_PendingDestructiveAction == EDestructiveTerrainAction::GenerateWorldTiles)
		{
			modalTitleKey = "TerrainEditor.ConfirmWorldGenTitle";
		}
		const std::string modalTitle = LOCAL(modalTitleKey) + "###TerrainDestructiveConfirm";
		if (m_OpenDestructiveModal)
		{
			ImGui::OpenPopup(modalTitle.c_str());
			m_OpenDestructiveModal = false;
		}
		const bool worldPreview = m_PendingDestructiveAction == EDestructiveTerrainAction::GenerateWorldTiles;
		if (worldPreview)
		{
			const auto available = ImGui::GetWindowViewport()->WorkSize;
			ImGui::SetNextWindowSizeConstraints(ImVec2((std::min)(ImGui::GetFontSize() * 30.0f, available.x * 0.9f), 0.0f),
				ImVec2(available.x * 0.9f, available.y * 0.9f));
		}
		if (ImGui::BeginPopupModal(modalTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			if (m_PendingDestructiveAction == EDestructiveTerrainAction::None)
			{
				ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
				ImGui::End();
				return;
			}
			if (worldPreview) DrawWorldPreview();
			else
			{
				ImGui::PushTextWrapPos(360.0f);
				ImGui::TextUnformatted(LOCAL_CSTR(modalBodyKey));
				ImGui::PopTextWrapPos();
			}
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
			const EditorUI::DialogAction actions[] = {
				{ "EditorCommon.Cancel" },
				{ worldPreview ? "EditorCommon.Apply" : "TerrainEditor.Confirm", true, true }
			};
			const int result = EditorUI::DialogButtonBar("TerrainDestructiveActions", actions, IM_ARRAYSIZE(actions));
			if (result == 1)
			{
				if (m_PendingDestructiveAction == EDestructiveTerrainAction::ResetTerrain) executeResetTerrain();
				else if (m_PendingDestructiveAction == EDestructiveTerrainAction::BakeEditLayers) executeBakeEditLayers();
				else if (worldPreview) ApplyWorldPreview(*scene);
			}
			if (result == 0 || result == 1)
			{
				if (worldPreview) DiscardWorldPreview();
				m_PendingDestructiveAction = EDestructiveTerrainAction::None;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
		else if (worldPreview && !ImGui::IsPopupOpen(modalTitle.c_str()))
			DiscardWorldPreview();
	}
	if (!m_Open) DiscardWorldPreview();
	ImGui::End();
}
