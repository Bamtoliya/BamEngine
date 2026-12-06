#include "TerrainEditor.h"
#include "EditorUI.h"
#include "ImGuiManager.h"
#include "Application.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "TerrainComponent.h"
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
#include <algorithm>
#include <array>
#include <string>
#include <filesystem>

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

void TerrainEditor::DrawPalette(const Engine::TerrainComponent& terrain)
{
	if (m_Tool == ETerrainTool::Paint)
	{
		// 레이어 팔레트: 8칸(4×2). 색 견본은 구분용 고정 색이며 레이어 텍스처는 TerrainLayer 에셋 단계에서 연결한다.
		static constexpr ImVec4 swatches[Engine::TerrainComponent::MaxLayers] = {
			{ 0.35f, 0.60f, 0.25f, 1.0f }, { 0.55f, 0.55f, 0.58f, 1.0f }, { 0.55f, 0.40f, 0.25f, 1.0f }, { 0.70f, 0.68f, 0.60f, 1.0f },
			{ 0.30f, 0.45f, 0.70f, 1.0f }, { 0.80f, 0.75f, 0.45f, 1.0f }, { 0.60f, 0.35f, 0.55f, 1.0f }, { 0.85f, 0.85f, 0.90f, 1.0f } };

		ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.LayerPalette"));
		const float cellWidth = std::max(32.0f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f);
		const float cellHeight = std::max(44.0f, ImGui::GetFrameHeight() * 2.2f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		for (uint32 layer = 0; layer < Engine::TerrainComponent::MaxLayers; ++layer)
		{
			if (layer % 4 != 0) ImGui::SameLine();
			ImGui::PushID(static_cast<int>(layer));
			const bool selected = layer == m_PaintLayer;
			const auto* asset = layer < terrain.Layers.size() ? terrain.Layers[layer].Layer.Get() : nullptr;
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
			ImGui::PopID();
		}
		// 선택한 레이어의 게임 속성 요약. 칸에 넣을 에셋은 인스펙터의 지형 컴포넌트 "레이어" 목록에서, 값은 지형 레이어 편집기에서 고친다.
		const auto* selectedAsset = m_PaintLayer < terrain.Layers.size() ? terrain.Layers[m_PaintLayer].Layer.Get() : nullptr;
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

void TerrainEditor::Draw()
{
	if (!m_Open) return;

	if (BeginPanelWindow(LOCAL_LABEL("TerrainEditor.Title").c_str(), m_Open))
	{
		Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
		if (!scene)
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.NoScene"));
			ImGui::PopTextWrapPos();
			ImGui::End();
			return;
		}

		auto& registry = scene->GetRegistry();

		// 현재 선택된 엔티티가 TerrainComponent를 가지고 있으면 자동 추적
		Engine::Entity* selected = SelectionManager::Get().GetPrimarySelectedEntity();
		if (selected && selected->GetScene() == scene)
		{
			if (registry.try_get<Engine::TerrainComponent>(selected->GetEntityHandle()))
			{
				m_TargetEntity = selected;
			}
		}

		auto* terrainComp = (m_TargetEntity && m_TargetEntity->GetScene() == scene) ?
			registry.try_get<Engine::TerrainComponent>(m_TargetEntity->GetEntityHandle()) : nullptr;

		if (terrainComp)
		{
			const auto* nameComp = registry.try_get<Engine::NameComponent>(m_TargetEntity->GetEntityHandle());
			std::string nameStr = nameComp ? Engine::Unicode::WideToUtf8(nameComp->name) : LOCAL("TerrainEditor.DefaultName");
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(ImVec4(0.3f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_FMT("TerrainEditor.Target", nameStr).c_str());
			ImGui::PopTextWrapPos();
		}
		else
		{
			EditorUI::EmptyState("TerrainEditor.NoSelection");
			m_IsSculpting = false;
			ImGui::End();
			return;
		}

		ImGui::Separator();

		// 스컬프팅 On/Off 큰 버튼
		EditorUI::TextButtonOptions sculptBtnOpt;
		sculptBtnOpt.FullWidth = true;
		sculptBtnOpt.Height = ImGui::GetFrameHeight() * 1.25f;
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

		// 도구: 조형 / 레이어 페인트 / 속성 페인트 (선택된 도구는 강조 색)
		ImGui::Spacing();
		ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.Tool"));
		const auto toolButton = [this](const char* id, ETerrainTool tool, const char* labelKey, bool sameLine)
			{
				EditorUI::TextButtonOptions opt;
				opt.Active = (m_Tool == tool);
				opt.SameLine = sameLine;
				if (EditorUI::TextButton(id, labelKey, opt)) m_Tool = tool;
			};
		toolButton("ToolSculpt", ETerrainTool::Sculpt, "TerrainEditor.Sculpt", false);
		toolButton("ToolPaint", ETerrainTool::Paint, "TerrainEditor.PaintTool", true);
		toolButton("ToolAttribute", ETerrainTool::Attribute, "TerrainEditor.AttributeTool", true);
		toolButton("ToolCopyPaste", ETerrainTool::CopyPaste, "TerrainEditor.CopyPasteTool", true);

		ImGui::Spacing();
		if (m_Tool == ETerrainTool::Sculpt)
		{
			ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.BrushMode"));
			int modeInt = static_cast<int>(m_BrushParams.Mode);
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Raise").c_str(), &modeInt, 0); ImGui::SameLine();
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Lower").c_str(), &modeInt, 1);
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Smooth").c_str(), &modeInt, 2); ImGui::SameLine();
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Flatten").c_str(), &modeInt, 3);
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Noise").c_str(), &modeInt, 4); ImGui::SameLine();
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Terrace").c_str(), &modeInt, 5);
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Ramp").c_str(), &modeInt, 6); ImGui::SameLine();
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Erode").c_str(), &modeInt, 7);
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Pinch").c_str(), &modeInt, 8); ImGui::SameLine();
			ImGui::RadioButton(LOCAL_LABEL("TerrainEditor.Clay").c_str(), &modeInt, 9);
			m_BrushParams.Mode = static_cast<Engine::ETerrainBrushMode>(modeInt);
			ImGui::PushTextWrapPos(0.0f);
			if (m_BrushParams.Mode == Engine::ETerrainBrushMode::Ramp)
				ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.RampHint"));
			else
				ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.ModifierHint"));
			ImGui::PopTextWrapPos();
		}
		else if (m_Tool == ETerrainTool::CopyPaste)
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
		else
		{
			DrawPalette(*terrainComp);
		}

		ImGui::Spacing();
		ImGui::Separator();

		if (EditorUI::BeginPropertyTable("TerrainBrushFields", EditorUI::InspectorPropertyTableStyle()))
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
			else if (m_Tool == ETerrainTool::Paint)
			{
				EditorUI::PropertyRow("TerrainEditor.Strength");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##PaintStrength", &m_PaintStrength, 0.05f, 5.0f, "%.2f");
			}
			if (m_Tool != ETerrainTool::Attribute)
			{
				EditorUI::PropertyRow("TerrainEditor.Falloff");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##BrushFalloff", &m_BrushParams.Falloff, 0.0f, 1.0f, "%.2f");
			}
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
			}
			if (m_Tool == ETerrainTool::Sculpt || m_Tool == ETerrainTool::Paint)
			{
				EditorUI::PropertyRow("TerrainEditor.Symmetry");
				ImGui::Checkbox("X##MirrorX", &m_BrushParams.MirrorX); ImGui::SameLine();
				ImGui::Checkbox("Z##MirrorZ", &m_BrushParams.MirrorZ);
			}

			if (m_Tool == ETerrainTool::Sculpt && m_BrushParams.Mode == Engine::ETerrainBrushMode::Flatten)
			{
				const float maxHeight = terrainComp->MaxHeight;
				EditorUI::PropertyRow("TerrainEditor.TargetHeight");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##TargetHeight", &m_BrushParams.TargetHeight, 0.0f, maxHeight, "%.1f m");
			}
			else if (m_Tool == ETerrainTool::Sculpt && m_BrushParams.Mode == Engine::ETerrainBrushMode::Noise)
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
			else if (m_Tool == ETerrainTool::Sculpt && m_BrushParams.Mode == Engine::ETerrainBrushMode::Terrace)
			{
				EditorUI::PropertyRow("TerrainEditor.TerraceSteps");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##TerraceSteps", &m_BrushParams.TerraceSteps, 2.0f, 32.0f, "%.0f");
			}
			EditorUI::EndPropertyTable();
		}

		// L7-1: 알파 스탬프 & 스트로크 지터/스페이싱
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

		// L7-4: 비파괴 편집 레이어 (Edit Layers)
		if (ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.EditLayersSection").c_str()))
		{
			if (terrainComp->EditLayers.empty())
			{
				EditorUI::TextButtonOptions opt;
				opt.FullWidth = true;
				if (EditorUI::TextButton("InitEditLayers", "TerrainEditor.EnableEditLayers", opt))
					Engine::TerrainUtility::InitializeEditLayers(*terrainComp);
			}
			else
			{
				for (int i = 0; i < static_cast<int>(terrainComp->EditLayers.size()); ++i)
				{
					auto& layer = terrainComp->EditLayers[static_cast<std::size_t>(i)];
					ImGui::PushID(i);
					bool changed = false;
					if (ImGui::Checkbox("##Vis", &layer.Visible)) changed = true;
					ImGui::SameLine();
					if (ImGui::RadioButton(layer.Name.c_str(), terrainComp->ActiveEditLayerIndex == i))
						terrainComp->ActiveEditLayerIndex = i;
					ImGui::SameLine();
					ImGui::SetNextItemWidth(90.0f);
					if (ImGui::SliderFloat("##W", &layer.Weight, 0.0f, 2.0f, "%.2f")) changed = true;
					if (changed) Engine::TerrainUtility::RecompositeEditLayers(*terrainComp);
					ImGui::PopID();
				}
				if (EditorUI::TextButton("AddEditLayer", "TerrainEditor.AddEditLayer"))
					Engine::TerrainUtility::AddEditLayer(*terrainComp, "Layer " + std::to_string(terrainComp->EditLayers.size() + 1));
				EditorUI::TextButtonOptions bakeOpt;
				bakeOpt.SameLine = true;
				if (EditorUI::TextButton("BakeEditLayers", "TerrainEditor.BakeEditLayers", bakeOpt))
					Engine::TerrainUtility::BakeEditLayers(*terrainComp);
			}
		}

		// L7-4: 브러시 프리셋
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
			if (EditorUI::TextButton("SaveUserPreset", "TerrainEditor.SaveBrushPreset"))
			{
				TerrainBrushPreset p{};
				p.Name = "Preset " + std::to_string(m_UserPresets.size() + 1);
				p.Brush = m_BrushParams;
				p.Brush.AlphaStamp = nullptr;
				p.Mask = m_PaintMask;
				m_UserPresets.push_back(std::move(p));
			}
			for (std::size_t i = 0; i < m_UserPresets.size(); ++i)
			{
				ImGui::PushID(static_cast<int>(i));
				if (ImGui::SmallButton(m_UserPresets[i].Name.c_str()))
				{
					m_BrushParams = m_UserPresets[i].Brush;
					m_PaintMask = m_UserPresets[i].Mask;
				}
				ImGui::SameLine();
				ImGui::PopID();
			}
			if (!m_UserPresets.empty()) ImGui::NewLine();
		}

		// L2-2: 레이어 페인트 자동 마스크 (높이·경사 범위)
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
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::TextUnformatted(LOCAL_CSTR("TerrainEditor.HeightmapFile"));

		// 가져오기·초기화는 높이 전체를 바꾸므로 스컬프트와 같은 장면 편집 이력으로 기록해 Ctrl+Z로 되돌린다.
		const auto recordTerrainEdit = [&](const char* labelKey, const auto& edit)
			{
				const std::array targets{ m_TargetEntity->GetEntityHandle() };
				SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, targets);
				if (!edit()) return false;
				SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, targets);
				Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL(labelKey));
				return true;
			};

		EditorUI::TextButtonOptions fileActionOpt;
		fileActionOpt.FullWidth = true;

		// 높이맵 가져오기 (Import): 16비트 PNG·8비트 이미지·RAW(.raw/.r16, 리틀 엔디언 uint16)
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

		// 높이맵 내보내기 (Export): 16비트 PNG 또는 RAW. 확장자로 형식을 정한다.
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

		// 지형 평탄화 초기화 (Reset)
		if (EditorUI::TextButton("ResetTerrain", "TerrainEditor.ResetTerrain", fileActionOpt))
		{
			recordTerrainEdit("TerrainEditor.HistoryReset", [&]
				{
					std::fill(terrainComp->HeightData.begin(), terrainComp->HeightData.end(), 0.0f);
					terrainComp->MarkHeightDirty();
					terrainComp->IsDataDirty = true;
					return true;
				});
		}

		ImGui::Spacing();
		if (ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.Foliage").c_str()))
		{
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("TerrainEditor.FoliageCardHint"));
			const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
			const auto* type = registry.FindType<Engine::TerrainComponent>();
			const auto* property = type ? type->FindProperty("FoliageLayers") : nullptr;
			if (property)
			{
				Engine::TerrainComponent draft;
				draft.FoliageLayers = terrainComp->FoliageLayers;
				if (Editor::ReflectionPropertyDrawer::DrawValue(*property, reflection::ObjectView::From(draft), &registry))
				{
					recordTerrainEdit("TerrainEditor.HistoryFoliage", [&]
						{
							terrainComp->FoliageLayers = std::move(draft.FoliageLayers);
							terrainComp->IsFoliageDirty = true;
							return true;
						});
				}
			}
		}

		// L2-3: 절차적 지형 생성 (Undo 통합)
		ImGui::Spacing();
		if (ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.ProceduralSection").c_str()))
		{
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
				recordTerrainEdit("TerrainEditor.HistoryProcedural", [&]
					{
						return Engine::TerrainUtility::GenerateProceduralHeightmap(*terrainComp, m_ProceduralParams);
					});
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
							Engine::TerrainUtility::ApplyBiomeAutoSplat(*terrainComp, Engine::TerrainUtility::MakeDefaultBiomeRules(), true);
						return true;
					});
			}
			if (EditorUI::TextButton("ApplyBiomeAutoSplat", "TerrainEditor.ApplyBiomeAutoSplat", fileActionOpt))
			{
				recordTerrainEdit("TerrainEditor.HistoryBiomeAutoSplat", [&]
					{
						return Engine::TerrainUtility::ApplyBiomeAutoSplat(*terrainComp, Engine::TerrainUtility::MakeDefaultBiomeRules(), true);
					});
			}
			if (EditorUI::TextButton("GenerateWorldTiles", "TerrainEditor.GenerateWorldTiles", fileActionOpt))
			{
				// 대상 지형이 속한 랜드스케이프의 타일만 생성한다(R1-4).
				const entt::entity landscape = Engine::TerrainUtility::FindOwningLandscape(registry, m_TargetEntity->GetEntityHandle());
				std::vector<entt::entity> allTerrainHandles;
				for (auto h : registry.view<Engine::TerrainComponent>())
					if (Engine::TerrainUtility::FindOwningLandscape(registry, h) == landscape) allTerrainHandles.push_back(h);
				if (!allTerrainHandles.empty())
				{
					SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene, allTerrainHandles);
					const auto recipe = Engine::TerrainUtility::MakeProceduralRecipePreset(static_cast<uint32>(m_RecipePreset), m_ProceduralParams.Seed);
					const uint32 count = Engine::TerrainUtility::GenerateWorldProceduralTiles(
						registry, landscape, recipe, Engine::TerrainUtility::MakeDefaultBiomeRules(), m_RecipeApplyAutoSplat);
					if (count > 0u)
					{
						SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene, allTerrainHandles);
						Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL("TerrainEditor.HistoryWorldProcedural"));
					}
				}
			}
		}

		// L2-3: 열/수력 침식 필터 (Undo 통합)
		if (ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.ErosionSection").c_str()))
		{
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
		}

		// L3: Terrain ↔ Spline 연동 (도로·강·절개지 변형 및 자동 페인트, Undo 통합)
		if (ImGui::CollapsingHeader(LOCAL_LABEL("TerrainEditor.SplineSection").c_str()))
		{
			std::vector<Engine::Entity*> splineEntities;
			auto splineView = registry.view<Engine::SplineComponent, Engine::WorldTransformComponent>();
			for (auto spHandle : splineView)
			{
				if (Engine::Entity* ent = scene->FindEntity(spHandle))
					splineEntities.push_back(ent);
			}

			if (splineEntities.empty())
			{
				m_TargetSplineEntity = nullptr;
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainEditor.NoSpline"));
				ImGui::PopTextWrapPos();
			}
			else
			{
				const bool splineValid = m_TargetSplineEntity && m_TargetSplineEntity->GetScene() == scene &&
					registry.all_of<Engine::SplineComponent, Engine::WorldTransformComponent>(m_TargetSplineEntity->GetEntityHandle());
				if (!splineValid)
					m_TargetSplineEntity = splineEntities.front();

				const auto getSplineName = [&](Engine::Entity* ent) -> std::string
					{
						const auto* nc = registry.try_get<Engine::NameComponent>(ent->GetEntityHandle());
						return nc ? Engine::Unicode::WideToUtf8(nc->name) : "Spline";
					};

				if (EditorUI::BeginPropertyTable("TerrainSplineFields", EditorUI::InspectorPropertyTableStyle()))
				{
					EditorUI::PropertyRow("TerrainEditor.SplineTarget");
					ImGui::SetNextItemWidth(-FLT_MIN);
					const std::string curSplineName = getSplineName(m_TargetSplineEntity);
					if (ImGui::BeginCombo("##SplineTarget", curSplineName.c_str()))
					{
						for (Engine::Entity* ent : splineEntities)
						{
							const bool isSel = (ent == m_TargetSplineEntity);
							if (ImGui::Selectable(getSplineName(ent).c_str(), isSel))
								m_TargetSplineEntity = ent;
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
						LOCAL_CSTR("TerrainEditor.SplineLowerOnly")
					};
					if (ImGui::Combo("##SplineDeformMode", &deformMode, deformModes, 3))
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
					int layerIdx = static_cast<int>(m_SplinePaintParams.TargetLayer) + 1;
					if (ImGui::SliderInt(LOCAL_LABEL("TerrainEditor.SplineLayerIndex").c_str(), &layerIdx, 1, static_cast<int>(Engine::TerrainComponent::MaxLayers)))
						m_SplinePaintParams.TargetLayer = static_cast<uint32>(layerIdx - 1);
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

				const auto* terrainTransform = registry.try_get<Engine::WorldTransformComponent>(m_TargetEntity->GetEntityHandle());
				const auto* splineComp = registry.try_get<Engine::SplineComponent>(m_TargetSplineEntity->GetEntityHandle());
				const auto* splineTransform = registry.try_get<Engine::WorldTransformComponent>(m_TargetSplineEntity->GetEntityHandle());
				if (terrainTransform && splineComp && splineTransform)
				{
					if (EditorUI::TextButton("ApplySplineDeform", "TerrainEditor.ApplySplineDeform", fileActionOpt))
					{
						recordTerrainEdit("TerrainEditor.HistorySplineDeform", [&]
							{
								return Engine::TerrainUtility::ApplySplineDeform(*terrainComp, terrainTransform->worldMatrix, *splineComp, splineTransform->worldMatrix, m_SplineDeformParams);
							});
					}
					if (EditorUI::TextButton("ApplySplinePaint", "TerrainEditor.ApplySplinePaint", fileActionOpt))
					{
						recordTerrainEdit("TerrainEditor.HistorySplinePaint", [&]
							{
								return Engine::TerrainUtility::ApplySplinePaint(*terrainComp, terrainTransform->worldMatrix, *splineComp, splineTransform->worldMatrix, m_SplinePaintParams);
							});
					}
					if (EditorUI::TextButton("ApplySplineBoth", "TerrainEditor.ApplySplineBoth", fileActionOpt))
					{
						recordTerrainEdit("TerrainEditor.HistorySplineBoth", [&]
							{
								const bool d = Engine::TerrainUtility::ApplySplineDeform(*terrainComp, terrainTransform->worldMatrix, *splineComp, splineTransform->worldMatrix, m_SplineDeformParams);
								const bool p = Engine::TerrainUtility::ApplySplinePaint(*terrainComp, terrainTransform->worldMatrix, *splineComp, splineTransform->worldMatrix, m_SplinePaintParams);
								return d || p;
							});
					}
				}
			}
		}
	}
	ImGui::End();
}
