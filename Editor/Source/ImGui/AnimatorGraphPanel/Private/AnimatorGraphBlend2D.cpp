#include "AnimatorGraphPanel.h"
#include "AnimatorComponent.h"
#include "EditorUI.h"
#include "Entity.h"
#include "IconsFontAwesome7.h"
#include "InputManager.h"
#include "ResourcePicker.h"
#include "Scene.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>

void AnimatorGraphPanel::DrawBlend2DPreview(const Engine::AnimState& state)
{
	if (!m_ShowPreviewViewport || !m_PreviewWidget.GetScene() || !m_PreviewModelEntity) return;

	auto& world = m_PreviewWidget.GetRegistry();
	const auto entity = m_PreviewModelEntity->GetEntityHandle();
	auto* animator = world.try_get<Engine::AnimatorComponent>(entity);
	if (!animator) return;

	auto& runtime = animator->runtimeState;
	if (runtime.GetStateMachine() != m_StateMachine || runtime.GetCurrentStateName() != state.name) return;

	const auto input = runtime.GetCurrentBlendInput();
	if (!input) return;

	const auto& tree = state.blendTree2D;
	std::array<Engine::BlendClipWeight2D, 4> weights{};
	if (!tree.Evaluate(input->x, input->y, weights)) return;

	const auto& parameters = runtime.GetParameters().GetAll();
	const auto x = parameters.find(tree.parameterX);
	const auto y = parameters.find(tree.parameterY);
	if (x == parameters.end() || y == parameters.end() ||
		x->second.type != Engine::EAnimatorParamType::Float ||
		y->second.type != Engine::EAnimatorParamType::Float ||
		!std::isfinite(x->second.floatValue) || !std::isfinite(y->second.floatValue))
	{
		return;
	}

	Engine::vec2 target(
		std::clamp(x->second.floatValue, tree.minX, tree.maxX),
		std::clamp(y->second.floatValue, tree.minY, tree.maxY));

	const bool sharedAxis = tree.parameterX == tree.parameterY;
	const bool canDrag = !sharedAxis && tree.clip00.Get() && tree.clip10.Get() &&
		tree.clip01.Get() && tree.clip11.Get();

	ImGui::TextUnformatted(LOCAL_CSTR("AnimatorGraph.Blend2DPreviewTitle"));

	const float side = (std::min)(ImGui::GetContentRegionAvail().x, 160.0f);
	if (side > 14.0f)
	{
		ImGui::PushID(state.name.c_str());
		if (canDrag)
			ImGui::InvisibleButton("##Blend2DInput", ImVec2(side, side), ImGuiButtonFlags_MouseButtonLeft);
		else
			ImGui::Dummy(ImVec2(side, side));
		const bool isDragging = canDrag && ImGui::IsItemActive();
		ImGui::PopID();

		if (ImGui::IsItemVisible())
		{
			const auto rectMin = ImGui::GetItemRectMin();
			const auto rectMax = ImGui::GetItemRectMax();
			const ImVec2 plotMin(rectMin.x + 7.0f, rectMin.y + 7.0f);
			const ImVec2 plotMax(rectMax.x - 7.0f, rectMax.y - 7.0f);
			const float plotWidth = plotMax.x - plotMin.x;
			const float plotHeight = plotMax.y - plotMin.y;

			auto& mouseInput = Engine::InputManager::Get();
			if (isDragging && mouseInput.IsMouseButtonPressed(Engine::EMouseButton::Left))
			{
				const auto mouse = mouseInput.GetScreenMousePosition();
				const float u = std::clamp((mouse.x - plotMin.x) / plotWidth, 0.0f, 1.0f);
				const float v = std::clamp((plotMax.y - mouse.y) / plotHeight, 0.0f, 1.0f);
				target.x = std::lerp(tree.minX, tree.maxX, u);
				target.y = std::lerp(tree.minY, tree.maxY, v);
				runtime.SetFloat(tree.parameterX, target.x);
				runtime.SetFloat(tree.parameterY, target.y);
			}

			const auto toPoint = [&](const Engine::vec2& value)
				{
					const double u = (static_cast<double>(value.x) - tree.minX) /
						(static_cast<double>(tree.maxX) - tree.minX);
					const double v = (static_cast<double>(value.y) - tree.minY) /
						(static_cast<double>(tree.maxY) - tree.minY);

					return ImVec2(
						plotMin.x + static_cast<float>(std::clamp(u, 0.0, 1.0)) * plotWidth,
						plotMax.y - static_cast<float>(std::clamp(v, 0.0, 1.0)) * plotHeight);
				};

			auto* drawList = ImGui::GetWindowDrawList();
			const ImU32 grid = IM_COL32(85, 95, 110, 255);
			const float middleX = (plotMin.x + plotMax.x) * 0.5f;
			const float middleY = (plotMin.y + plotMax.y) * 0.5f;

			drawList->AddRectFilled(rectMin, rectMax, IM_COL32(28, 32, 40, 255), 4.0f);
			drawList->AddRect(plotMin, plotMax, grid);
			drawList->AddLine(ImVec2(middleX, plotMin.y), ImVec2(middleX, plotMax.y), grid);
			drawList->AddLine(ImVec2(plotMin.x, middleY), ImVec2(plotMax.x, middleY), grid);
			drawList->AddCircle(toPoint(target), 5.0f, IM_COL32(255, 210, 80, 255), 0, 2.0f);
			drawList->AddCircleFilled(toPoint(*input), 3.5f, IM_COL32(0, 235, 200, 255));
		}

		if (canDrag)
			ImGui::TextWrapped("%s", LOCAL_CSTR("AnimatorGraph.Blend2DDragHint"));
		else if (sharedAxis)
			ImGui::TextWrapped("%s", LOCAL_CSTR("AnimatorGraph.Blend2DDragSharedAxis"));
	}

	ImGui::TextWrapped("%s", LOCAL_FMT("AnimatorGraph.Blend2DTarget", target.x, target.y).c_str());
	ImGui::TextWrapped("%s", LOCAL_FMT("AnimatorGraph.Blend2DSampled", input->x, input->y).c_str());
	ImGui::TextWrapped("%s", LOCAL_FMT("AnimatorGraph.Blend2DWeights",
		weights[0].Weight * 100.0f, weights[1].Weight * 100.0f,
		weights[2].Weight * 100.0f, weights[3].Weight * 100.0f).c_str());
}

void AnimatorGraphPanel::DrawBlend2DFreeformEditor(Engine::AnimState& state)
{
	auto& tree = state.blendTree2D;
	const int sampleCount = static_cast<int>(tree.samples.size());
	if (m_Blend2DSelectedSampleIndex >= sampleCount) m_Blend2DSelectedSampleIndex = -1;
	if (m_Blend2DDraggingSampleIndex >= sampleCount)
	{
		m_Blend2DDraggingSampleIndex = -1;
		m_Blend2DDragModified = false;
	}

	ImGui::TextUnformatted(LOCAL_CSTR("AnimatorGraph.Blend2DFreeformTitle"));

	// 드래그 중에는 좌표계가 흔들리지 않도록 잠근 범위 유지
	Blend2DBounds bounds;
	if (m_Blend2DDraggingSampleIndex >= 0)
	{
		bounds = m_Blend2DLockedBounds;
	}
	else
	{
		float sMinX = -1.0f, sMaxX = 1.0f;
		float sMinY = -1.0f, sMaxY = 1.0f;
		for (const auto& sample : tree.samples)
		{
			if (std::isfinite(sample.x))
			{
				sMinX = (std::min)(sMinX, sample.x);
				sMaxX = (std::max)(sMaxX, sample.x);
			}
			if (std::isfinite(sample.y))
			{
				sMinY = (std::min)(sMinY, sample.y);
				sMaxY = (std::max)(sMaxY, sample.y);
			}
		}
		if (std::isfinite(m_Blend2DTestPos.x))
		{
			sMinX = (std::min)(sMinX, m_Blend2DTestPos.x);
			sMaxX = (std::max)(sMaxX, m_Blend2DTestPos.x);
		}
		if (std::isfinite(m_Blend2DTestPos.y))
		{
			sMinY = (std::min)(sMinY, m_Blend2DTestPos.y);
			sMaxY = (std::max)(sMaxY, m_Blend2DTestPos.y);
		}

		const float padX = (std::max)(0.2f, (sMaxX - sMinX) * 0.1f);
		const float padY = (std::max)(0.2f, (sMaxY - sMinY) * 0.1f);
		bounds.minX = (sMinX < -1.0f) ? (sMinX - padX) : -1.0f;
		bounds.maxX = (sMaxX > 1.0f) ? (sMaxX + padX) : 1.0f;
		bounds.minY = (sMinY < -1.0f) ? (sMinY - padY) : -1.0f;
		bounds.maxY = (sMaxY > 1.0f) ? (sMaxY + padY) : 1.0f;
	}

	const float spanX = (std::max)(0.001f, bounds.maxX - bounds.minX);
	const float spanY = (std::max)(0.001f, bounds.maxY - bounds.minY);
	const float side = (std::min)(ImGui::GetContentRegionAvail().x, 240.0f);

	if (side > 32.0f)
	{
		ImGui::PushID(state.name.c_str());
		ImGui::InvisibleButton("##Blend2DFreeformCanvas", ImVec2(side, side),
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
		const bool hovered = ImGui::IsItemHovered();
		const ImVec2 rectMin = ImGui::GetItemRectMin();
		const ImVec2 rectMax = ImGui::GetItemRectMax();
		ImGui::PopID();

		const float pad = 12.0f;
		const ImVec2 plotMin(rectMin.x + pad, rectMin.y + pad);
		const ImVec2 plotMax(rectMax.x - pad, rectMax.y - pad);
		const float plotW = (std::max)(1.0f, plotMax.x - plotMin.x);
		const float plotH = (std::max)(1.0f, plotMax.y - plotMin.y);

		const auto worldToScreen = [&](float wx, float wy) -> ImVec2
		{
			const float u = (wx - bounds.minX) / spanX;
			const float v = (wy - bounds.minY) / spanY;
			return ImVec2(plotMin.x + u * plotW, plotMax.y - v * plotH);
		};

		const auto screenToWorld = [&](const ImVec2& sp) -> Engine::vec2
		{
			const float u = std::clamp((sp.x - plotMin.x) / plotW, 0.0f, 1.0f);
			const float v = std::clamp((plotMax.y - sp.y) / plotH, 0.0f, 1.0f);
			return Engine::vec2(bounds.minX + u * spanX, bounds.minY + v * spanY);
		};

		auto& blendInput = Engine::InputManager::Get();
		const Engine::vec2 inputMouse = blendInput.GetScreenMousePosition();
		const ImVec2 mousePos(inputMouse.x, inputMouse.y);
		const bool shiftHeld = blendInput.IsShiftPressed();

		// 테스트 커서 이동: 우클릭 또는 Shift+좌클릭 드래그
		if (hovered && (blendInput.IsMouseButtonDown(Engine::EMouseButton::Right) ||
			(shiftHeld && blendInput.IsMouseButtonDown(Engine::EMouseButton::Left))))
		{
			m_Blend2DDraggingTestCursor = true;
		}
		if (m_Blend2DDraggingTestCursor)
		{
			if (blendInput.IsMouseButtonPressed(Engine::EMouseButton::Right) ||
				(shiftHeld && blendInput.IsMouseButtonPressed(Engine::EMouseButton::Left)))
			{
				m_Blend2DTestPos = screenToWorld(mousePos);
			}
			else
			{
				m_Blend2DDraggingTestCursor = false;
			}
		}

		// 샘플 포인트 선택 및 드래그 (일반 좌클릭)
		if (hovered && !shiftHeld && blendInput.IsMouseButtonDown(Engine::EMouseButton::Left))
		{
			int hitIndex = -1;
			constexpr float hitRadiusSq = 10.0f * 10.0f;
			for (int i = sampleCount - 1; i >= 0; --i)
			{
				const auto& sample = tree.samples[i];
				if (!std::isfinite(sample.x) || !std::isfinite(sample.y)) continue;
				const ImVec2 sp = worldToScreen(sample.x, sample.y);
				const float dx = mousePos.x - sp.x;
				const float dy = mousePos.y - sp.y;
				if (dx * dx + dy * dy <= hitRadiusSq)
				{
					hitIndex = i;
					break;
				}
			}

			m_Blend2DSelectedSampleIndex = hitIndex;
			if (hitIndex >= 0)
			{
				m_Blend2DDraggingSampleIndex = hitIndex;
				m_Blend2DDragModified = false;
				m_Blend2DLockedBounds = bounds;
			}
		}

		if (m_Blend2DDraggingSampleIndex >= 0 && m_Blend2DDraggingSampleIndex < sampleCount)
		{
			if (blendInput.IsMouseButtonPressed(Engine::EMouseButton::Left))
			{
				const Engine::vec2 newPos = screenToWorld(mousePos);
				auto& dragged = tree.samples[m_Blend2DDraggingSampleIndex];
				if (std::abs(dragged.x - newPos.x) > 1e-4f || std::abs(dragged.y - newPos.y) > 1e-4f)
				{
					dragged.x = std::round(newPos.x * 100.0f) * 0.01f;
					dragged.y = std::round(newPos.y * 100.0f) * 0.01f;
					m_Blend2DDragModified = true;
				}
			}
			else
			{
				if (m_Blend2DDragModified) m_History.MarkEdited();
				m_Blend2DDraggingSampleIndex = -1;
				m_Blend2DDragModified = false;
			}
		}

		// 실시간 가중치 평가
		std::vector<Engine::BlendClipWeight2D> weights;
		const bool hasWeights = tree.Evaluate(m_Blend2DTestPos.x, m_Blend2DTestPos.y, weights);

		auto* drawList = ImGui::GetWindowDrawList();
		drawList->PushClipRect(rectMin, rectMax, true);

		// 배경 및 테두리
		drawList->AddRectFilled(rectMin, rectMax, IM_COL32(26, 30, 38, 255), 4.0f);
		drawList->AddRect(plotMin, plotMax, IM_COL32(75, 85, 100, 255));

		// 그리드 라인 (범위에 따라 0.5 또는 1.0 간격 선택)
		const auto calcStep = [](float span) -> float
		{
			if (span <= 2.5f) return 0.5f;
			if (span <= 6.0f) return 1.0f;
			if (span <= 15.0f) return 2.0f;
			return 5.0f;
		};
		const float stepX = calcStep(spanX);
		const float stepY = calcStep(spanY);
		const ImU32 gridColor = IM_COL32(50, 56, 68, 255);
		const ImU32 axisColor = IM_COL32(105, 115, 135, 255);

		for (float gx = std::ceil(bounds.minX / stepX) * stepX; gx <= bounds.maxX + 1e-4f; gx += stepX)
		{
			const float sx = worldToScreen(gx, bounds.minY).x;
			const bool isOrigin = std::abs(gx) < 1e-3f;
			drawList->AddLine(ImVec2(sx, plotMin.y), ImVec2(sx, plotMax.y), isOrigin ? axisColor : gridColor, isOrigin ? 1.5f : 1.0f);
		}
		for (float gy = std::ceil(bounds.minY / stepY) * stepY; gy <= bounds.maxY + 1e-4f; gy += stepY)
		{
			const float sy = worldToScreen(bounds.minX, gy).y;
			const bool isOrigin = std::abs(gy) < 1e-3f;
			drawList->AddLine(ImVec2(plotMin.x, sy), ImVec2(plotMax.x, sy), isOrigin ? axisColor : gridColor, isOrigin ? 1.5f : 1.0f);
		}

		// 각 샘플 포인트 및 가중치 원 시각화
		int hoveredSampleIndex = -1;
		for (int i = 0; i < sampleCount; ++i)
		{
			const auto& sample = tree.samples[i];
			if (!std::isfinite(sample.x) || !std::isfinite(sample.y)) continue;

			const ImVec2 sp = worldToScreen(sample.x, sample.y);
			const auto* clipPtr = sample.clip.Get();

			float sampleWeight = 0.0f;
			if (hasWeights && clipPtr)
			{
				for (const auto& w : weights)
				{
					if (w.Clip == clipPtr) sampleWeight += w.Weight;
				}
			}
			sampleWeight = std::clamp(sampleWeight, 0.0f, 1.0f);

			const bool isSelected = (i == m_Blend2DSelectedSampleIndex);
			const float dx = mousePos.x - sp.x;
			const float dy = mousePos.y - sp.y;
			if (hovered && dx * dx + dy * dy <= 10.0f * 10.0f) hoveredSampleIndex = i;

			// 가중치 반경 원
			if (sampleWeight > 0.005f)
			{
				const float weightRadius = 6.0f + sampleWeight * 18.0f;
				const int fillAlpha = static_cast<int>(35.0f + sampleWeight * 95.0f);
				drawList->AddCircleFilled(sp, weightRadius, IM_COL32(70, 180, 255, fillAlpha));
				drawList->AddCircle(sp, weightRadius, IM_COL32(100, 210, 255, 220), 0, 1.5f);
			}

			// 샘플 중심 포인트
			const ImU32 pointColor = isSelected ? IM_COL32(255, 200, 60, 255)
				: (clipPtr ? IM_COL32(220, 230, 245, 255) : IM_COL32(160, 100, 100, 255));
			drawList->AddCircleFilled(sp, isSelected ? 6.0f : 4.5f, pointColor);
			if (isSelected)
				drawList->AddCircle(sp, 7.5f, IM_COL32(255, 255, 255, 230), 0, 1.5f);

			// 퍼센트 텍스트
			if (sampleWeight > 0.005f)
			{
				char pctBuf[16];
				std::snprintf(pctBuf, sizeof(pctBuf), "%.0f%%", sampleWeight * 100.0f);
				drawList->AddText(ImVec2(sp.x + 7.0f, sp.y - 14.0f), IM_COL32(235, 245, 255, 255), pctBuf);
			}
		}

		// 테스트 커서 시각화
		const ImVec2 cursorSp = worldToScreen(m_Blend2DTestPos.x, m_Blend2DTestPos.y);
		const ImU32 cursorColor = IM_COL32(0, 235, 200, 255);
		drawList->AddLine(ImVec2(cursorSp.x - 7.0f, cursorSp.y), ImVec2(cursorSp.x + 7.0f, cursorSp.y), cursorColor, 1.5f);
		drawList->AddLine(ImVec2(cursorSp.x, cursorSp.y - 7.0f), ImVec2(cursorSp.x, cursorSp.y + 7.0f), cursorColor, 1.5f);
		drawList->AddCircle(cursorSp, 5.0f, cursorColor, 0, 1.5f);

		drawList->PopClipRect();

		if (hoveredSampleIndex >= 0 && m_Blend2DDraggingSampleIndex < 0)
		{
			const auto& hs = tree.samples[hoveredSampleIndex];
			const std::string clipName = (hs.clip.IsValid() && hs.clip.Get())
				? Engine::Unicode::WideToUtf8(std::filesystem::path(hs.clip->GetPath()).filename().wstring())
				: LOCAL("AnimatorGraph.NoMotion");
			ImGui::SetTooltip("#%d %s (%.2f, %.2f)", hoveredSampleIndex, clipName.c_str(), hs.x, hs.y);
		}
	}

	ImGui::TextWrapped("%s", LOCAL_FMT("AnimatorGraph.Blend2DTestCursor", m_Blend2DTestPos.x, m_Blend2DTestPos.y).c_str());
	EditorUI::TextWrappedDisabled(LOCAL_CSTR("AnimatorGraph.Blend2DFreeformHint"));
}

void AnimatorGraphPanel::DrawBlend2DSamplesSection(Engine::AnimState& state)
{
	auto& tree = state.blendTree2D;

	ImGui::Spacing();
	ImGui::Text("%s (%d)", LOCAL_CSTR("AnimatorGraph.Samples"), static_cast<int>(tree.samples.size()));

	EditorUI::TextButtonOptions addSampleOptions;
	addSampleOptions.Icon = ICON_FA_PLUS;
	addSampleOptions.SameLine = true;
	if (EditorUI::TextButton("Blend2DAddSample", "AnimatorGraph.Blend2DAddSample", addSampleOptions))
	{
		tree.samples.push_back(Engine::BlendSample2D{});
		m_Blend2DSelectedSampleIndex = static_cast<int>(tree.samples.size()) - 1;
		m_History.MarkEdited();
	}

	if (tree.samples.empty()) return;

	int sampleToRemove = -1;
	if (ImGui::BeginTable("##Blend2DSamplesTable", 4, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn(LOCAL_CSTR("AnimatorGraph.Blend2DPosX"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("AnimatorGraph.Blend2DPosY"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("AnimatorGraph.Clip"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Delete"), ImGuiTableColumnFlags_WidthFixed,
			(std::max)(EditorUI::GetIconButtonSize(ICON_FA_TRASH, true).x, ImGui::CalcTextSize(LOCAL_CSTR("EditorCommon.Delete")).x));
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < tree.samples.size(); ++i)
		{
			auto& sample = tree.samples[i];
			ImGui::PushID(static_cast<int>(i));

			ImGui::TableNextRow();
			if (static_cast<int>(i) == m_Blend2DSelectedSampleIndex)
				ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(60, 90, 130, 70));

			ImGui::TableSetColumnIndex(0);
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat("##SampleX", &sample.x, 0.02f, -100.0f, 100.0f, "%.2f"))
			{
				m_Blend2DSelectedSampleIndex = static_cast<int>(i);
				m_History.MarkEdited();
			}
			if (ImGui::IsItemActivated()) m_Blend2DSelectedSampleIndex = static_cast<int>(i);

			ImGui::TableSetColumnIndex(1);
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat("##SampleY", &sample.y, 0.02f, -100.0f, 100.0f, "%.2f"))
			{
				m_Blend2DSelectedSampleIndex = static_cast<int>(i);
				m_History.MarkEdited();
			}
			if (ImGui::IsItemActivated()) m_Blend2DSelectedSampleIndex = static_cast<int>(i);

			ImGui::TableSetColumnIndex(2);
			if (Editor::DrawInspectorResourcePicker(sample.clip, true))
			{
				m_Blend2DSelectedSampleIndex = static_cast<int>(i);
				m_History.MarkEdited();
			}

			ImGui::TableSetColumnIndex(3);
			if (EditorUI::SmallIconButton("DelBlend2DSample", ICON_FA_TRASH, "EditorCommon.Delete"))
				sampleToRemove = static_cast<int>(i);

			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	if (sampleToRemove >= 0 && sampleToRemove < static_cast<int>(tree.samples.size()))
	{
		tree.samples.erase(tree.samples.begin() + sampleToRemove);
		if (m_Blend2DSelectedSampleIndex == sampleToRemove)
			m_Blend2DSelectedSampleIndex = -1;
		else if (m_Blend2DSelectedSampleIndex > sampleToRemove)
			--m_Blend2DSelectedSampleIndex;

		if (m_Blend2DDraggingSampleIndex == sampleToRemove)
		{
			m_Blend2DDraggingSampleIndex = -1;
			m_Blend2DDragModified = false;
		}
		else if (m_Blend2DDraggingSampleIndex > sampleToRemove)
		{
			--m_Blend2DDraggingSampleIndex;
		}

		m_History.MarkEdited();
	}
}
