#include "MaterialEditor.h"
#include "EditorUI.h"
#include "GraphMessageLocalization.h"
#include "IconsFontAwesome7.h"
#include "LocalizationManager.h"
#include "NodeEditorUI.h"
#include <imgui_stdlib.h>
#include <algorithm>

namespace
{
	using PinType = Engine::EGraphPinType;
	// Graph::SetCustomFunction이 허용하는 타입. 순서는 파라미터 추가 콤보와 같다.
	constexpr PinType CustomFunctionTypes[] = { PinType::Float, PinType::Float2, PinType::Float3, PinType::Float4, PinType::Int, PinType::Bool };

}

namespace Editor
{
	bool MaterialEditor::DrawPinTypeCombo(const char* id, Engine::EGraphPinType& type)
	{
		bool changed = false;
		if (ImGui::BeginCombo(id, LOCAL_CSTR(Editor::NodeEditorUI::PinTypeNameKey(type))))
		{
			for (const auto candidate : CustomFunctionTypes)
			{
				if (ImGui::Selectable(LOCAL_CSTR(Editor::NodeEditorUI::PinTypeNameKey(candidate)), candidate == type))
				{
					type = candidate;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		return changed;
	}
}

namespace
{

	// "(Float4 color, Float amount) -> Float4"
	std::string Signature(const Engine::GraphCustomFunction& function)
	{
		std::string text = "(";
		for (const auto& input : function.Inputs)
			text += (text.size() > 1 ? ", " : "") + LOCAL(Editor::NodeEditorUI::PinTypeNameKey(input.Type)) + " " + input.Name;
		return text + ") -> " + LOCAL(Editor::NodeEditorUI::PinTypeNameKey(function.OutputType));
	}
}

namespace Editor
{
	void MaterialEditor::OpenCustomFunctionEditor(const Engine::GraphCustomFunction* existing)
	{
		m_CustomFunctionDraftIsNew = existing == nullptr;
		m_CustomFunctionDraft = existing ? *existing : Engine::GraphCustomFunction{ {}, { { "uv", PinType::Float2 } }, PinType::Float4,
			"return float4(uv, 0.0f, 1.0f);" };
		m_CustomFunctionError.clear();
		m_OpenCustomFunctionEditor = true;
	}

	void MaterialEditor::DrawCustomFunctions()
	{
		if (!m_GraphReady || !ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.CustomFunctions")))
			return;

		const bool canEdit = CanEditShaderGraph() && !m_IsReadOnly;
		ImGui::BeginDisabled(!canEdit);
		if (ImGui::Button(("+ " + LOCAL("MaterialEditor.AddCustomFunction")).c_str()))
			OpenCustomFunctionEditor(nullptr);
		ImGui::EndDisabled();

		const auto functions = m_ShaderGraph.Data.GetCustomFunctions();
		if (functions.empty())
			ImGui::TextWrapped("%s", LOCAL_CSTR("MaterialEditor.CustomFunctionsEmpty"));

		const Engine::GraphCustomFunction* toEdit = nullptr;
		bool confirmDelete = false;
		if (!functions.empty() && ImGui::BeginTable("##CustomFunctions", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("##Name", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
			for (const auto& function : functions)
			{
				ImGui::PushID(function.Name.c_str());
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::AlignTextToFramePadding();
				const auto signature = Signature(function);
				EditorUI::TextEllipsis(function.Name.c_str(), 0.0f, signature.c_str());
				EditorUI::TextEllipsisDisabled(signature.c_str());

				ImGui::TableSetColumnIndex(1);
				EditorUI::IconButtonOptions actions;
				actions.Compact = true;
				actions.NoWrap = true;
				if (EditorUI::IconButton("CustomFunctionActions", ICON_FA_ELLIPSIS_VERTICAL, "MaterialEditor.CustomFunctionActions", actions))
					ImGui::OpenPopup("##CustomFunctionActions");
				if (ImGui::BeginPopup("##CustomFunctionActions"))
				{
					if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.EditCustomFunction").c_str(), nullptr, false, canEdit))
						toEdit = &function;
					if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.DeleteCustomFunction").c_str(), nullptr, false, canEdit))
					{
						m_CustomFunctionToDelete = function.Name;
						confirmDelete = true;
					}
					ImGui::EndPopup();
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		if (toEdit) OpenCustomFunctionEditor(toEdit);

		const auto deleteTitle = LOCAL_LABEL("MaterialEditor.DeleteCustomFunctionTitle");
		if (confirmDelete) ImGui::OpenPopup(deleteTitle.c_str());
		ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopupModal(deleteTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextWrapped("%s", LOCAL_FMT("MaterialEditor.DeleteCustomFunctionMessage", m_CustomFunctionToDelete).c_str());
			const EditorUI::DialogAction buttons[] = { { "EditorCommon.Cancel" }, { "EditorCommon.Delete", true, true } };
			const int action = EditorUI::DialogButtonBar("CustomFunctionDelete", buttons, IM_ARRAYSIZE(buttons));
			if (action == 1 && CanEditShaderGraph() && m_GraphReady)
			{
				auto candidate = m_ShaderGraph.Data;
				if (candidate.RemoveCustomFunction(m_CustomFunctionToDelete).Succeeded())
				{
					m_ShaderGraph.Data = std::move(candidate);
					m_SelectedNode = 0;
					m_SelectedNodes.clear();
					m_SelectedLinks.clear();
					CommitShaderGraphEdit();
				}
			}
			if (action >= 0)
			{
				m_CustomFunctionToDelete.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	void MaterialEditor::DrawCustomFunctionEditor()
	{
		const auto title = LOCAL_LABEL("MaterialEditor.CustomFunctionEditTitle");
		if (m_OpenCustomFunctionEditor) ImGui::OpenPopup(title.c_str());
		m_OpenCustomFunctionEditor = false;
		ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 34.0f, 0.0f), ImGuiCond_Appearing);
		if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings))
			return;

		auto& draft = m_CustomFunctionDraft;
		const auto tableStyle = EditorUI::InspectorPropertyTableStyle();
		if (EditorUI::BeginPropertyTable("##CustomFunctionHeader", tableStyle))
		{
			EditorUI::PropertyRow("MaterialEditor.CustomFunctionName");
			// 이름은 노드 타입(Custom.<Name>)이라 기존 함수는 바꾸지 않는다. 바꾸면 그 함수를 쓰는 노드가 끊긴다.
			ImGui::BeginDisabled(!m_CustomFunctionDraftIsNew);
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::InputTextWithHint("##Name", LOCAL_CSTR("MaterialEditor.CustomFunctionNameHint"), &draft.Name, ImGuiInputTextFlags_CharsNoBlank);
			ImGui::EndDisabled();
			EditorUI::PropertyRow("MaterialEditor.CustomFunctionOutput");
			ImGui::SetNextItemWidth(-FLT_MIN);
			DrawPinTypeCombo("##Output", draft.OutputType);
			EditorUI::EndPropertyTable();
		}

		ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.CustomFunctionInputs"));
		int removeInput = -1;
		for (int index = 0; index < static_cast<int>(draft.Inputs.size()); ++index)
		{
			auto& input = draft.Inputs[static_cast<size_t>(index)];
			ImGui::PushID(index);
			const float typeWidth = ImGui::GetFontSize() * 6.0f;
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - typeWidth - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x * 2.0f);
			ImGui::InputTextWithHint("##InputName", LOCAL_CSTR("MaterialEditor.CustomFunctionInputNameHint"), &input.Name, ImGuiInputTextFlags_CharsNoBlank);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(typeWidth);
			DrawPinTypeCombo("##InputType", input.Type);
			ImGui::SameLine();
			if (EditorUI::SmallIconButton("RemoveInput", ICON_FA_XMARK, "MaterialEditor.RemoveCustomFunctionInput"))
				removeInput = index;
			ImGui::PopID();
		}
		if (removeInput >= 0) draft.Inputs.erase(draft.Inputs.begin() + removeInput);
		ImGui::BeginDisabled(draft.Inputs.size() >= 16);
		if (ImGui::SmallButton(("+ " + LOCAL("MaterialEditor.AddCustomFunctionInput")).c_str()))
			draft.Inputs.push_back({ "input" + std::to_string(draft.Inputs.size()), PinType::Float });
		ImGui::EndDisabled();

		ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.CustomFunctionCode"));
		ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.CustomFunctionCodeHelp"));
		ImGui::InputTextMultiline("##Code", &draft.Code, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 12.0f), ImGuiInputTextFlags_AllowTabInput);

		if (!m_CustomFunctionError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
			ImGui::TextWrapped("%s", m_CustomFunctionError.c_str());
			ImGui::PopStyleColor();
		}

		const bool duplicate = m_CustomFunctionDraftIsNew && m_ShaderGraph.Data.FindCustomFunction(draft.Name);
		const EditorUI::DialogAction buttons[] = { { "EditorCommon.Cancel" }, { "EditorCommon.OK", CanEditShaderGraph() && !draft.Name.empty() } };
		const int action = EditorUI::DialogButtonBar("CustomFunctionEdit", buttons, IM_ARRAYSIZE(buttons));
		if (action == 1)
		{
			auto candidate = m_ShaderGraph.Data;
			const auto result = duplicate
				? Engine::GraphDiagnostic{ Engine::EGraphError::DuplicateType, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_NAME_INVALID: " + draft.Name }
				: candidate.SetCustomFunction(m_GraphRegistry, draft);
			if (result.Succeeded())
			{
				m_ShaderGraph.Data = std::move(candidate);
				CommitShaderGraphEdit();
				ImGui::CloseCurrentPopup();
			}
			else m_CustomFunctionError = LocalizeGraphMessage(result.Message);
		}
		else if (action == 0) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
}
