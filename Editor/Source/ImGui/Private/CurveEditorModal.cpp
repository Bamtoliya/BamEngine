#include "Editor_Includes.h"
#include "CurveEditorModal.h"
#include "CurveCanvasWidget.h"
#include "Editor_Macros.h"
#include "EditorUI.h"
#include "LocalizationManager.h"
#include <fmt/format.h>
#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace Editor
{
	void CurveEditorModal::Open(const std::string& title, Engine::FloatCurve* targetCurve, std::function<void()> onApplied)
	{
		if (!targetCurve) return;
		m_Title = title;
		m_TargetCurve = targetCurve;
		m_WorkingCurve = *targetCurve;
		m_OnApplied = std::move(onApplied);
		m_SelectedKeyIndex = m_WorkingCurve.IsEmpty() ? -1 : 0;
		m_IsOpen = true;
		m_JustOpened = true;
		FitView(m_WorkingCurve);
	}

	void CurveEditorModal::FitView(const Engine::FloatCurve& curve)
	{
		const auto autoRange = EditorUI::ComputeAutoCurveAxisRange(curve, 0.2f);
		const float tSpan = std::max(autoRange.TimeMax - autoRange.TimeMin, 0.2f);
		const float vSpan = std::max(autoRange.ValueMax - autoRange.ValueMin, 0.2f);
		m_ViewTimeMin = std::min(0.0f, autoRange.TimeMin - tSpan * 0.05f);
		m_ViewTimeMax = std::max(1.0f, autoRange.TimeMax + tSpan * 0.05f);
		m_ViewValueMin = autoRange.ValueMin - vSpan * 0.15f;
		m_ViewValueMax = autoRange.ValueMax + vSpan * 0.15f;
	}

	bool CurveEditorModal::Draw()
	{
		if (!m_IsOpen) return false;

		const std::string popupId = "##CurveEditorModalWindow";
		if (m_JustOpened)
		{
			ImGui::OpenPopup(popupId.c_str());
			m_JustOpened = false;
		}

		ImGui::SetNextWindowSize(ImVec2(780.0f, 620.0f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSizeConstraints(ImVec2(680.0f, 520.0f), ImVec2(1600.0f, 1200.0f));
		bool applied = false;

		if (ImGui::BeginPopupModal(popupId.c_str(), nullptr, ImGuiWindowFlags_NoCollapse))
		{
			std::string cleanTitle = m_Title;
			if (const size_t pos = cleanTitle.find("###"); pos != std::string::npos) cleanTitle = cleanTitle.substr(0, pos);
			ImGui::TextUnformatted(cleanTitle.c_str());
			ImGui::SameLine();
			EditorUI::TextEllipsisDisabled(fmt::format("({})", LOCAL_CSTR("VFXEditor.CurveHintDouble")).c_str());

			ImGui::Separator();
			ImGui::Spacing();

			if (ImGui::SmallButton(LOCAL_CSTR("VFXEditor.CurvePresetLinear"))) { m_WorkingCurve = Engine::FloatCurve::CreateLinear(0.0f, 1.0f); FitView(m_WorkingCurve); }
			ImGui::SameLine();
			if (ImGui::SmallButton(LOCAL_CSTR("VFXEditor.CurvePresetEaseIn"))) { m_WorkingCurve = Engine::FloatCurve::CreateEaseIn(0.0f, 1.0f); FitView(m_WorkingCurve); }
			ImGui::SameLine();
			if (ImGui::SmallButton(LOCAL_CSTR("VFXEditor.CurvePresetEaseOut"))) { m_WorkingCurve = Engine::FloatCurve::CreateEaseOut(0.0f, 1.0f); FitView(m_WorkingCurve); }
			ImGui::SameLine();
			if (ImGui::SmallButton(LOCAL_CSTR("VFXEditor.CurvePresetEaseInOut"))) { m_WorkingCurve = Engine::FloatCurve::CreateEaseInOut(0.0f, 1.0f); FitView(m_WorkingCurve); }
			ImGui::SameLine();
			if (ImGui::SmallButton(LOCAL_CSTR("VFXEditor.CurvePresetSpike"))) { m_WorkingCurve = Engine::FloatCurve::CreateSpike(1.0f, 0.2f); FitView(m_WorkingCurve); }
			ImGui::SameLine();
			if (ImGui::SmallButton(LOCAL_CSTR("VFXEditor.FitView"))) { FitView(m_WorkingCurve); }

			static Engine::EEasingType s_ModalBakeEasing = Engine::EEasingType::CubicInOut;
			ImGui::SameLine();
			ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.5f);
			if (EditorUI::DrawEasingTypeCombo("##ModalEasingBake", s_ModalBakeEasing))
			{
				const float t0 = m_WorkingCurve.IsEmpty() ? 0.0f : m_WorkingCurve.keys.front().time;
				const float t1 = (m_WorkingCurve.keys.size() >= 2) ? m_WorkingCurve.keys.back().time : (t0 + 1.0f);
				m_WorkingCurve = Engine::FloatCurve::BakeFromEasing(s_ModalBakeEasing, t0, std::max(t1, t0 + 0.1f), 0.0f, 1.0f, 12);
				m_SelectedKeyIndex = m_WorkingCurve.IsEmpty() ? -1 : 0;
				FitView(m_WorkingCurve);
			}

			ImGui::Spacing();

			const float canvasW = ImGui::GetContentRegionAvail().x;
			const float canvasH = 240.0f;
			DrawGraphCanvas(m_WorkingCurve, canvasW, canvasH);

			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();

			DrawKeyDetail(m_WorkingCurve);

			ImGui::Spacing();

			constexpr EditorUI::DialogAction actions[] = {
				{ "EditorCommon.Cancel", true, false },
				{ "EditorCommon.OK", true, false }
			};
			const int actionIdx = EditorUI::DialogButtonBar("CurveModalButtons", actions, 2);
			if (actionIdx == 0)
			{
				m_IsOpen = false;
				ImGui::CloseCurrentPopup();
			}
			else if (actionIdx == 1)
			{
				applied = m_TargetCurve && (*m_TargetCurve != m_WorkingCurve);
				if (applied)
				{
					*m_TargetCurve = m_WorkingCurve;
					if (m_OnApplied) m_OnApplied();
				}
				m_IsOpen = false;
				ImGui::CloseCurrentPopup();
			}

			ImGui::EndPopup();
		}
		else
		{
			m_IsOpen = false;
		}

		return applied;
	}

	bool CurveEditorModal::DrawGraphCanvas(Engine::FloatCurve& curve, float width, float height)
	{
		EditorUI::CurveCanvasOptions options{};
		options.FixedRange = EditorUI::CurveCanvasAxisRange{ m_ViewTimeMin, m_ViewTimeMax, m_ViewValueMin, m_ViewValueMax };
		options.ShowTangentHandles = true;
		return EditorUI::DrawCurveCanvas("ModalCurveCanvas", curve, m_SelectedKeyIndex, ImVec2(width, height), options);
	}

	bool CurveEditorModal::DrawKeyDetail(Engine::FloatCurve& curve)
	{
		return EditorUI::DrawCurveKeyDetailEditor("ModalCurveKeyDetail", curve, m_SelectedKeyIndex, m_ViewTimeMin, m_ViewTimeMax);
	}
}
