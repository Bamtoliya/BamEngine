#include "MaterialEditor.h"
#include "EditorUI.h"
#include "GraphFile.h"
#include "GraphMessageLocalization.h"
#include "IconsFontAwesome7.h"
#include "LocalizationManager.h"
#include "NodeEditorUI.h"
#include "NotificationManager.h"
#include "ReflectionRegistry.h"
#include <imgui_stdlib.h>
#include <algorithm>
#include <cctype>
#include <memory>

namespace
{
	using PinType = Engine::EGraphPinType;

	Engine::GraphValue ZeroValue(PinType type)
	{
		switch (type)
		{
		case PinType::Bool: return false;
		case PinType::Int: return std::int64_t{ 0 };
		case PinType::Float2: return std::array<float, 2>{};
		case PinType::Float3: return std::array<float, 3>{};
		case PinType::Float4: return std::array<float, 4>{};
		default: return 0.0f;
		}
	}

	bool SamePins(std::span<const Engine::GraphSubgraphPin> a, const std::vector<Engine::GraphSubgraphPin>& b)
	{
		return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) { return x.Name == y.Name && x.Type == y.Type; });
	}

	// 파일 이름("Tinted.bamgraph.json")에서 HLSL 식별자 참조 이름을 만든다.
	std::string ReferenceNameFromPath(const std::string& path)
	{
		auto name = Engine::Unicode::WideToUtf8(Engine::Utf8ToPath(path).filename().wstring());
		name = name.substr(0, name.find('.'));
		for (auto& ch : name)
			if (!std::isalnum(static_cast<unsigned char>(ch))) ch = '_';
		if (name.empty() || std::isdigit(static_cast<unsigned char>(name.front()))) name.insert(name.begin(), '_');
		return name.substr(0, 48);
	}

}

namespace Editor
{
	void MaterialEditor::DrawSubgraphPinList(const char* id, std::vector<Engine::GraphSubgraphPin>& pins)
	{
		ImGui::PushID(id);
		int remove = -1;
		for (int index = 0; index < static_cast<int>(pins.size()); ++index)
		{
			auto& pin = pins[static_cast<size_t>(index)];
			ImGui::PushID(index);
			const float typeWidth = ImGui::GetFontSize() * 6.0f;
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - typeWidth - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x * 2.0f);
			ImGui::InputTextWithHint("##Name", LOCAL_CSTR("MaterialEditor.CustomFunctionInputNameHint"), &pin.Name, ImGuiInputTextFlags_CharsNoBlank);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(typeWidth);
			if (DrawPinTypeCombo("##Type", pin.Type))
				pin.DefaultValue = ZeroValue(pin.Type); // 기본값은 타입과 맞아야 한다
			ImGui::SameLine();
			if (EditorUI::SmallIconButton("Remove", ICON_FA_XMARK, "MaterialEditor.RemoveSubgraphPin"))
				remove = index;
			ImGui::PopID();
		}
		if (remove >= 0) pins.erase(pins.begin() + remove);
		ImGui::BeginDisabled(pins.size() >= 16);
		if (ImGui::SmallButton(("+ " + LOCAL("MaterialEditor.AddSubgraphPin")).c_str()))
			pins.push_back({ std::string(id) + std::to_string(pins.size()), PinType::Float, 0.0f });
		ImGui::EndDisabled();
		ImGui::PopID();
	}

	void MaterialEditor::ResolveSubgraphs(Engine::Graph& graph, int depth)
	{
		// 같은 파일을 다시 만나도 읽는다. 순환은 펼칠 때(ExpandSubgraphs) 경로로 잡고, 여기서는 깊이로만 멈춘다.
		// shortcut: 순환 참조면 깊이 16까지 파일을 거듭 읽는다(참조가 여럿이면 더 많이), 열기가 느려지는 사례가 나오면 경로 스택으로 끊는다.
		if (!ReflectionRegistry::IsCreated() || depth >= 16) return;
		const auto& reflection = ReflectionRegistry::Get();
		for (const auto& reference : graph.GetSubgraphs())
		{
			const auto path = ResolveShaderGraphPath(reference.Path);
			auto loaded = std::make_shared<Engine::Graph>(Engine::EGraphDomain::Shader);
			if (!std::filesystem::exists(path) || !Engine::LoadGraphJson(path, *loaded, m_GraphRegistry,
				reflection.GetRegistry(), reflection.GetPropertyCodecs()).Succeeded())
			{
				graph.SetResolvedSubgraph(reference.Name, nullptr);
				continue;
			}
			ResolveSubgraphs(*loaded, depth + 1);
			// 서브그래프 안의 커스텀 함수 노드를 컴파일러가 찾도록 등록한다.
			loaded->RegisterDocumentNodes(m_GraphRegistry);
			graph.SetResolvedSubgraph(reference.Name, std::move(loaded));
		}
	}

	void MaterialEditor::AddSubgraphReference(const std::string& path)
	{
		const auto fail = [&](const std::string& message)
		{
			NotificationManager::Get().AddNotification(GetDisplayName(), message, ELogLevel::Warn);
		};
		if (!CanEditShaderGraph() || !m_GraphReady || !ReflectionRegistry::IsCreated()) return;
		const auto filePath = ResolveShaderGraphPath(path);
		std::error_code error;
		if (std::filesystem::equivalent(filePath, m_ShaderGraph.FilePath, error))
			return fail(LocalizeGraphMessage("GRAPH_ERROR_SUBGRAPH_CYCLE: " + path));

		Engine::Graph document(Engine::EGraphDomain::Shader);
		const auto& reflection = ReflectionRegistry::Get();
		if (!Engine::LoadGraphJson(filePath, document, m_GraphRegistry, reflection.GetRegistry(), reflection.GetPropertyCodecs()).Succeeded())
			return fail(LocalizeGraphMessage("GRAPH_ERROR_SUBGRAPH_NOT_LOADED: " + path));
		if (document.GetSubgraphOutputs().empty())
			return fail(LOCAL("MaterialEditor.SubgraphNoOutputs"));

		auto name = ReferenceNameFromPath(path);
		for (int suffix = 2; m_ShaderGraph.Data.FindSubgraph(name); ++suffix)
			name = ReferenceNameFromPath(path) + std::to_string(suffix);
		const auto inputs = document.GetSubgraphInputs();
		const auto outputs = document.GetSubgraphOutputs();
		auto candidate = m_ShaderGraph.Data;
		const auto result = candidate.SetSubgraphReference(m_GraphRegistry,
			{ name, path, { inputs.begin(), inputs.end() }, { outputs.begin(), outputs.end() } });
		if (!result.Succeeded()) return fail(LocalizeGraphMessage(result.Message));
		ResolveSubgraphs(candidate);
		candidate.RegisterDocumentNodes(m_GraphRegistry);
		m_ShaderGraph.Data = std::move(candidate);
		CommitShaderGraphEdit();
	}

	void MaterialEditor::RefreshSubgraphReference(const std::string& name)
	{
		// 파일을 다시 읽고 참조의 인터페이스 사본을 파일 것으로 맞춘다. 빠진 핀의 연결·값은 SetSubgraphReference가 정리한다.
		const auto* reference = m_ShaderGraph.Data.FindSubgraph(name);
		if (!CanEditShaderGraph() || !m_GraphReady || !reference) return;
		auto candidate = m_ShaderGraph.Data;
		ResolveSubgraphs(candidate);
		const auto* document = candidate.FindResolvedSubgraph(name);
		if (!document)
		{
			NotificationManager::Get().AddNotification(GetDisplayName(),
				LocalizeGraphMessage("GRAPH_ERROR_SUBGRAPH_NOT_LOADED: " + reference->Path), ELogLevel::Warn);
			return;
		}
		auto updated = *reference;
		updated.Inputs.assign(document->GetSubgraphInputs().begin(), document->GetSubgraphInputs().end());
		updated.Outputs.assign(document->GetSubgraphOutputs().begin(), document->GetSubgraphOutputs().end());
		if (const auto result = candidate.SetSubgraphReference(m_GraphRegistry, std::move(updated)); !result.Succeeded())
		{
			NotificationManager::Get().AddNotification(GetDisplayName(), LocalizeGraphMessage(result.Message), ELogLevel::Warn);
			return;
		}
		m_ShaderGraph.Data = std::move(candidate);
		CommitShaderGraphEdit();
	}

	void MaterialEditor::DrawSubgraphs()
	{
		if (!m_GraphReady || !ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.Subgraphs")))
			return;

		const bool canEdit = CanEditShaderGraph();
		const auto& graph = m_ShaderGraph.Data;

		// 1. 이 그래프를 서브그래프로 쓸 때의 입력·출력
		ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.SubgraphInterface"));
		const auto inputs = graph.GetSubgraphInputs();
		const auto outputs = graph.GetSubgraphOutputs();
		if (outputs.empty()) ImGui::TextWrapped("%s", LOCAL_CSTR("MaterialEditor.SubgraphInterfaceEmpty"));
		else
		{
			std::string inputList;
			for (const auto& pin : inputs) inputList += (inputList.empty() ? "" : ", ") + pin.Name;
			std::string outputList;
			for (const auto& pin : outputs) outputList += (outputList.empty() ? "" : ", ") + pin.Name;
			ImGui::Indent(4.0f);
			EditorUI::TextEllipsis(("(" + inputList + ")  ->  (" + outputList + ")").c_str());
			ImGui::Unindent(4.0f);
		}
		ImGui::Spacing();
		ImGui::BeginDisabled(!canEdit);
		if (ImGui::Button(LOCAL_LABEL("MaterialEditor.EditSubgraphInterface").c_str()))
		{
			m_SubgraphInputsDraft.assign(inputs.begin(), inputs.end());
			m_SubgraphOutputsDraft.assign(outputs.begin(), outputs.end());
			m_SubgraphInterfaceError.clear();
			m_OpenSubgraphInterfaceEditor = true;
		}
		ImGui::EndDisabled();

		// 2. 이 그래프가 호출하는 서브그래프
		ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.SubgraphReferences"));
		std::string picked;
		ImGui::PushID("AddSubgraph");
		if (DrawShaderGraphPathPicker({}, picked, canEdit) && !picked.empty())
			AddSubgraphReference(picked);
		ImGui::PopID();

		const auto references = graph.GetSubgraphs();
		if (references.empty())
			ImGui::TextWrapped("%s", LOCAL_CSTR("MaterialEditor.SubgraphReferencesEmpty"));

		std::string refresh;
		bool confirmRemove = false;
		if (!references.empty() && ImGui::BeginTable("##SubgraphReferences", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("##Name", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
			for (const auto& reference : references)
			{
				ImGui::PushID(reference.Name.c_str());
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::AlignTextToFramePadding();
				EditorUI::TextEllipsis(reference.Name.c_str(), 0.0f, reference.Path.c_str());
				const auto* document = graph.FindResolvedSubgraph(reference.Name);
				const char* state = !document ? "MaterialEditor.SubgraphMissing"
					: (!SamePins(document->GetSubgraphInputs(), reference.Inputs) || !SamePins(document->GetSubgraphOutputs(), reference.Outputs))
					? "MaterialEditor.SubgraphChanged" : nullptr;
				if (state) ImGui::TextDisabled("%s", LOCAL_CSTR(state));

				ImGui::TableSetColumnIndex(1);
				EditorUI::IconButtonOptions actions;
				actions.Compact = true;
				actions.NoWrap = true;
				if (EditorUI::IconButton("SubgraphActions", ICON_FA_ELLIPSIS_VERTICAL, "MaterialEditor.SubgraphActions", actions))
					ImGui::OpenPopup("##SubgraphActions");
				if (ImGui::BeginPopup("##SubgraphActions"))
				{
					if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.RefreshSubgraph").c_str(), nullptr, false, canEdit))
						refresh = reference.Name;
					if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.RemoveSubgraph").c_str(), nullptr, false, canEdit))
					{
						m_SubgraphToRemove = reference.Name;
						confirmRemove = true;
					}
					ImGui::EndPopup();
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		if (!refresh.empty()) RefreshSubgraphReference(refresh);

		const auto removeTitle = LOCAL_LABEL("MaterialEditor.RemoveSubgraphTitle");
		if (confirmRemove) ImGui::OpenPopup(removeTitle.c_str());
		ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopupModal(removeTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextWrapped("%s", LOCAL_FMT("MaterialEditor.RemoveSubgraphMessage", m_SubgraphToRemove).c_str());
			const EditorUI::DialogAction buttons[] = { { "EditorCommon.Cancel" }, { "EditorCommon.Delete", true, true } };
			const int action = EditorUI::DialogButtonBar("SubgraphRemove", buttons, IM_ARRAYSIZE(buttons));
			if (action == 1 && CanEditShaderGraph() && m_GraphReady)
			{
				auto candidate = m_ShaderGraph.Data;
				if (candidate.RemoveSubgraphReference(m_SubgraphToRemove).Succeeded())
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
				m_SubgraphToRemove.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	void MaterialEditor::DrawSubgraphInterfaceEditor()
	{
		const auto title = LOCAL_LABEL("MaterialEditor.SubgraphInterfaceTitle");
		if (m_OpenSubgraphInterfaceEditor) ImGui::OpenPopup(title.c_str());
		m_OpenSubgraphInterfaceEditor = false;
		ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, 0.0f), ImGuiCond_Appearing);
		if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings))
			return;

		ImGui::TextWrapped("%s", LOCAL_CSTR("MaterialEditor.SubgraphInterfaceHelp"));
		ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.SubgraphInputs"));
		DrawSubgraphPinList("input", m_SubgraphInputsDraft);
		ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.SubgraphOutputs"));
		DrawSubgraphPinList("output", m_SubgraphOutputsDraft);

		if (!m_SubgraphInterfaceError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
			ImGui::TextWrapped("%s", m_SubgraphInterfaceError.c_str());
			ImGui::PopStyleColor();
		}

		const EditorUI::DialogAction buttons[] = { { "EditorCommon.Cancel" }, { "EditorCommon.OK", CanEditShaderGraph() && m_GraphReady } };
		const int action = EditorUI::DialogButtonBar("SubgraphInterface", buttons, IM_ARRAYSIZE(buttons));
		if (action == 1)
		{
			auto candidate = m_ShaderGraph.Data;
			const auto result = candidate.SetSubgraphInterface(m_GraphRegistry, m_SubgraphInputsDraft, m_SubgraphOutputsDraft);
			if (result.Succeeded())
			{
				m_ShaderGraph.Data = std::move(candidate);
				CommitShaderGraphEdit();
				ImGui::CloseCurrentPopup();
			}
			else m_SubgraphInterfaceError = LocalizeGraphMessage(result.Message);
		}
		else if (action == 0) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
}
