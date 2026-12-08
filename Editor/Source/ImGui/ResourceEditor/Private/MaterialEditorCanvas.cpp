#include "MaterialEditor.h"
#include "NodeEditorUI.h"
#include "GraphCanvas.h"
#include "EditorUI.h"
#include "ShortcutManager.h"
#include "GraphMessageLocalization.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "IconsFontAwesome7.h"
#include "ShaderGraphCompiler.h"
#include "ShaderNodeLibrary.h"
#include "GraphNodePalette.h"
#include <imgui_node_editor.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>

namespace ed = ax::NodeEditor;

namespace
{

float GetMaterialPinValueWidth(Engine::EGraphPinType type)
{
	switch (type)
	{
	case Engine::EGraphPinType::Bool: return 24.0f;
	case Engine::EGraphPinType::Int: return 60.0f;
	case Engine::EGraphPinType::Float: return 60.0f;
	case Engine::EGraphPinType::Float2: return 120.0f;
	case Engine::EGraphPinType::Float3: return 170.0f;
	case Engine::EGraphPinType::Float4: return 220.0f;
	case Engine::EGraphPinType::String: return 120.0f;
	default: return 80.0f;
	}
}
}

const std::vector<const char*>* MaterialEditor::GetEnumPinLabelKeys(const std::string& type, const std::string& pin)
{
	// 순서는 Engine::ESamplerFilter·ESamplerAddressMode와 TextureSample mode 값과 같다.
	static const std::vector<const char*> filters = {
		"MaterialEditor.SamplerFilterPoint", "MaterialEditor.SamplerFilterLinear", "MaterialEditor.SamplerFilterAnisotropic" };
	static const std::vector<const char*> wraps = {
		"MaterialEditor.SamplerWrapWrap", "MaterialEditor.SamplerWrapMirror", "MaterialEditor.SamplerWrapClamp",
		"MaterialEditor.SamplerWrapBorder", "MaterialEditor.SamplerWrapMirrorOnce" };
	static const std::vector<const char*> modes = {
		"MaterialEditor.TextureSampleModeSample", "MaterialEditor.TextureSampleModeLevel", "MaterialEditor.TextureSampleModeGrad" };
	if (type == "Shader.Sampler")
	{
		if (pin == "filter") return &filters;
		if (pin == "wrapU" || pin == "wrapV") return &wraps;
	}
	if (type == "Shader.TextureSample" && pin == "mode") return &modes;
	// Shader.TransformVector space(GraphTransformVector 순서)
	static const std::vector<const char*> spaces = { "MaterialEditor.TransformWorldToView", "MaterialEditor.TransformViewToWorld" };
	if (type == "Shader.TransformVector" && pin == "space") return &spaces;
	// 출력 노드 대상 패스(Engine::EShaderOutputTarget 순서, G5 O3)
	static const std::vector<const char*> targets = {
		"MaterialEditor.OutputTargetAll", "MaterialEditor.OutputTargetGBuffer", "MaterialEditor.OutputTargetForwardTransparent",
		"MaterialEditor.OutputTargetShadowDepth" };
	if (pin == "target" && type.starts_with("Shader.") && type.ends_with("Output")) return &targets;
	return nullptr;
}

// 출력 노드 입력 핀의 접이식 묶음(로캘 키). nullptr은 항상 보이는 기본 표면 핀이다.
static const char* PinGroupKey(const std::string& type, const std::string& pin)
{
	if (type != "Shader.MaterialOutput" && type != "Shader.SurfaceOutput") return nullptr;
	if (pin == "worldPositionOffset" || pin == "customUV0" || pin == "customUV1") return "MaterialEditor.PinGroupVertex";
	if (pin == "subsurfaceColor" || pin == "clearCoat" || pin == "clearCoatRoughness" || pin == "sheenColor" ||
		pin == "anisotropy" || pin == "anisotropyDirection") return "MaterialEditor.PinGroupShadingModel";
	if (pin == "ior" || pin == "thickness" || pin == "absorptionColor") return "MaterialEditor.PinGroupTransmission";
	if (pin == "active" || pin == "target") return "MaterialEditor.PinGroupOutput";
	return nullptr;
}

bool MaterialEditor::UsesDefaultUV(const std::string& type, const std::string& pin)
{
	if (type == "Shader.TextureSample") return pin == "uv";
	const auto* definition = Engine::ShaderNodeLibrary::Get().Find(type);
	return definition && std::any_of(definition->DefaultExpressions.begin(), definition->DefaultExpressions.end(),
		[&](const auto& item) { return item.first == pin && item.second == "input.TexCoord"; });
}

bool MaterialEditor::DrawEnumPinCombo(const char* id, const std::vector<const char*>& keys, std::int64_t& value)
{
	const bool valid = value >= 0 && value < static_cast<std::int64_t>(keys.size());
	const std::string preview = valid ? LOCAL(keys[static_cast<size_t>(value)]) : std::to_string(value);
	bool changed = false;
	if (ImGui::BeginCombo(id, preview.c_str()))
	{
		for (size_t index = 0; index < keys.size(); ++index)
		{
			const bool selected = valid && static_cast<size_t>(value) == index;
			if (ImGui::Selectable(LOCAL_LABEL(keys[index]).c_str(), selected) && !selected)
			{
				value = static_cast<std::int64_t>(index);
				changed = true;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
	return changed;
}

std::string MaterialEditor::DescribeSlotSampler(const Engine::GraphNode& node) const
{
	// 슬롯 바인딩에 사용자 샘플러가 없으면 SamplerManager 기본 샘플러(선형·반복)를 쓴다. SamplerDesc 기본값과 같다.
	const auto binding = GetTextureSampleBinding(node);
	const Engine::SamplerDesc desc = binding && binding->hasCustomSampler ? binding->samplerDesc : Engine::SamplerDesc{};
	const auto& filters = *GetEnumPinLabelKeys("Shader.Sampler", "filter");
	const auto& wraps = *GetEnumPinLabelKeys("Shader.Sampler", "wrapU");
	const auto label = [](const std::vector<const char*>& keys, auto value)
	{
		const auto index = static_cast<size_t>(value);
		return index < keys.size() ? LOCAL(keys[index]) : std::to_string(index);
	};
	return LOCAL_FMT("MaterialEditor.SamplerAuto", label(filters, desc.MinFilter), label(wraps, desc.AddressU), label(wraps, desc.AddressV));
}

void MaterialEditor::DrawCenterCanvasPane(float width, float height)
{
	if (ImGui::BeginChild("##MaterialCenterCanvasArea", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		// 1. 상단 툴바
		EditorUI::ToolbarLayout toolbar;
		DrawShaderGraphToolbar(toolbar);

		// 2. 캔버스 및 하단 상태바 높이 계산
		const float statusBarHeight = ImGui::GetFrameHeightWithSpacing() + 4.0f;
		const float canvasHeight = (std::max)(64.0f, ImGui::GetContentRegionAvail().y - statusBarHeight);

		// 3. 셰이더 그래프 캔버스
		DrawShaderGraphCanvas(canvasHeight);

		// 4. 하단 상태 바
		DrawShaderGraphStatusBar(statusBarHeight);
	}
	ImGui::EndChild();
}

void MaterialEditor::DrawShaderGraphToolbar(EditorUI::ToolbarLayout& toolbar)
{
	// ToolbarLayout은 다음 항목을 자동으로 같은 줄에 두거나 줄을 바꾼다.
	// Button(id, icon, labelKey)는 아이콘과 로캘 라벨을 합쳐 그리므로 아이콘 자리에 문구를 넣지 않고, 그 앞에 수동 SameLine을 두지 않는다.
	if (toolbar.Button("CompileHotReload", ICON_FA_BOLT, "MaterialEditor.CompileHotReload"))
		LiveHotReloadShader();

	// 자동 컴파일 체크박스: 남은 폭에 들어갈 때만 같은 줄에 둔다.
	const auto autoCompileLabel = LOCAL("MaterialEditor.AutoCompile");
	EditorUI::SameLineIfFits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(autoCompileLabel.c_str()).x);
	if (ImGui::Checkbox(autoCompileLabel.c_str(), &m_AutoCompileEnabled) && m_AutoCompileEnabled)
		m_LiveCompileCooldown = 0.05f;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", LOCAL_CSTR("MaterialEditor.AutoCompileTooltip"));

	// 컴파일 상태 표시
	const auto& build = m_ShaderGraph.ShaderBuild;
	const auto statusText = LOCAL(build.StatusKey.c_str());
	EditorUI::SameLineIfFits(ImGui::CalcTextSize(statusText.c_str()).x);
	ImGui::AlignTextToFramePadding();
	if (build.StatusKey == "MaterialEditor.CompilePassed")
		ImGui::TextColored(ImVec4(0.3f, 0.9f, 0.3f, 1.0f), "%s", statusText.c_str());
	else if (build.StatusKey == "MaterialEditor.CompileFailed")
		ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", statusText.c_str());
	else
		ImGui::TextDisabled("%s", statusText.c_str());
	if (ImGui::IsItemHovered() && !build.Details.empty())
	{
		// 컴파일러 메시지가 길어 툴팁이 화면 밖으로 늘어나지 않게 폭을 제한해 줄바꿈한다.
		ImGui::BeginTooltip();
		ImGui::PushTextWrapPos(ImGui::GetFontSize() * 45.0f);
		ImGui::TextUnformatted(build.Details.c_str());
		ImGui::PopTextWrapPos();
		ImGui::EndTooltip();
	}

	if (toolbar.Button("AddNode", ICON_FA_PLUS, "MaterialEditor.AddNode"))
		OpenAddNodeMenu();

	if (GraphCommon::DrawResetViewToolbarIcon(toolbar, "MaterialEditor.ResetView"))
		ResetCanvasView();

	int wireStyleIndex = static_cast<int>(m_WireStyle);
	if (GraphCommon::DrawWireStyleToolbarIcon(toolbar, wireStyleIndex))
		m_WireStyle = static_cast<EWireStyle>(wireStyleIndex);
}

void MaterialEditor::DrawShaderGraphCanvas(float height)
{
	if (!m_ShaderGraph.Context)
	{
		ed::Config config;
		config.SettingsName = nullptr;
		config.NavigateButtonIndex = 2; // 마우스 휠 클릭 드래그로 팬
		m_ShaderGraph.Context = NodeEditorUI::CreateDefaultEditor(&config);

		const GraphCommon::GraphCanvasScope restore;
		ed::SetCurrentEditor(m_ShaderGraph.Context);
		for (const auto& node : m_ShaderGraph.Data.GetNodes())
		{
			ed::SetNodePosition(ed::NodeId(node.Id), ImVec2(node.PositionX, node.PositionY));
		}
		m_NeedsNavigateToContent = true;
	}

	const GraphCommon::GraphCanvasScope restore;
	ed::SetCurrentEditor(m_ShaderGraph.Context);
	ed::EnableShortcuts(false);
	ed::GetStyle().LinkStrength = (m_WireStyle == EWireStyle::Straight) ? 0.0f : 100.0f;

	ed::Begin("##MaterialShaderCanvas", ImVec2(0.0f, height));

	Engine::GraphNodeId addedParameter = 0;
	if (!m_PendingParameterNode.empty() && CanEditShaderGraph() && m_ShaderGraph.Data.FindVariable(m_PendingParameterNode))
	{
		const auto result = m_ShaderGraph.Data.AddNode(m_GraphRegistry, "Variable.Get." + m_PendingParameterNode);
		if (result.Succeeded())
		{
			const auto topLeft = ImGui::GetWindowPos();
			const auto size = ImGui::GetWindowSize();
			const auto position = ed::ScreenToCanvas(ImVec2(topLeft.x + size.x * 0.5f, topLeft.y + height * 0.5f));
			ed::SetNodePosition(ed::NodeId(result.Node), position);
			(void)m_ShaderGraph.Data.SetNodePosition(result.Node, position.x, position.y);
			addedParameter = result.Node;
			CommitShaderGraphEdit();
		}
	}
	m_PendingParameterNode.clear();

	// 저장된 위치는 노드를 그리기 전에 적용하고, 화면 맞춤은 노드 크기가 정해진 뒤(이번 프레임의 노드를 모두 그린 뒤)에 한다.
	// 노드를 그리기 전에 맞추면 노드 영역이 0이라 카메라가 엉뚱한 곳으로 가서 캔버스가 비어 보인다.
	const bool navigateToContent = m_NeedsNavigateToContent;
	if (navigateToContent)
	{
		for (const auto& node : m_ShaderGraph.Data.GetNodes())
		{
			ed::SetNodePosition(ed::NodeId(node.Id), ImVec2(node.PositionX, node.PositionY));
		}
		m_NeedsNavigateToContent = false;
	}

	ReserveEditorIds();

	for (const auto& node : m_ShaderGraph.Data.GetNodes())
	{
		if (node.Type == "System.Comment" || node.Type == "Core.Comment")
			DrawCommentNode(node);
		else if (node.Type == "System.Reroute" || node.Type.rfind("Core.Reroute", 0) == 0)
			DrawRerouteNode(node);
		else
			DrawNode(node);
	}

	DrawLinks();
	HandleConnections();
	if (addedParameter != 0) ed::SelectNode(ed::NodeId(addedParameter));
	if (!m_ParameterToReveal.empty())
	{
		const auto getter = "Variable.Get." + m_ParameterToReveal;
		bool found = false;
		for (const auto& node : m_ShaderGraph.Data.GetNodes())
		{
			if (node.Type != getter) continue;
			ed::SelectNode(ed::NodeId(node.Id), found);
			found = true;
		}
		if (found) ed::NavigateToSelection(true);
		m_ParameterToReveal.clear();
	}
	ReadSelection();

	if (navigateToContent)
		ed::NavigateToContent(0.0f);

	// 컨텍스트 메뉴 감지는 ed::Begin과 ed::End 사이에서 수행
	bool openNodePopup = false;
	bool openLinkPopup = false;
	bool openBgPopup = false;
	ed::PinId contextPinId;
	ed::NodeId contextNodeId;
	ed::LinkId contextLinkId;
	const bool openPinPopup = ed::ShowPinContextMenu(&contextPinId);
	if (openPinPopup)
	{
		m_ContextPin = ResolveCanvasPin(contextPinId);
		const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
		m_PinMenuPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
	}
	else if (ed::ShowNodeContextMenu(&contextNodeId))
	{
		m_SelectedNode = static_cast<Engine::GraphNodeId>(contextNodeId.Get());
		if (GraphCommon::PreserveOrSelectNode(contextNodeId))
		{
			m_SelectedNodes = { m_SelectedNode };
			m_SelectedLinks.clear();
		}
		openNodePopup = true;
	}
	else if (ed::ShowLinkContextMenu(&contextLinkId))
	{
		const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
		m_AddPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
		m_ContextLinkId = static_cast<Engine::GraphLinkId>(contextLinkId.Get());
		if (GraphCommon::PreserveOrSelectLink(contextLinkId))
		{
			m_SelectedNodes.clear();
			m_SelectedLinks = { m_ContextLinkId };
		}
		openLinkPopup = true;
	}
	else if (ed::ShowBackgroundContextMenu())
	{
		const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
		m_AddPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
		m_MenuSourcePin = {};
		PrepareNodeMenu(m_MenuSourcePin);
		openBgPopup = true;
	}

	// 툴바·단축키로 요청된 노드 메뉴는 마우스 위치를 캔버스 좌표로 바꿔 추가 위치로 쓴다.
	if (m_OpenAddNodePopup && m_AddNodeAtMouse)
	{
		const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
		m_AddPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
	}
	m_AddNodeAtMouse = false;

	ed::Suspend();
	if (openPinPopup && m_ContextPin.Node != 0) ImGui::OpenPopup("##MaterialPinMenu");
	if (openNodePopup) ImGui::OpenPopup("##MaterialNodePopup");
	if (openLinkPopup && m_ContextLinkId != 0) ImGui::OpenPopup("##MaterialLinkMenu");
	if (openBgPopup || m_OpenAddNodePopup) ImGui::OpenPopup("##MaterialAddNodePopup");
	m_OpenAddNodePopup = false;
	DrawNodeMenu();
	DrawPinContextMenu();
	DrawLinkContextMenu();
	if (m_OpenTexturePicker) ImGui::OpenPopup("##MaterialSampleBinding");
	m_OpenTexturePicker = false;
	if (m_OpenEnumPinPopup) ImGui::OpenPopup("##MaterialEnumPin");
	m_OpenEnumPinPopup = false;
	if (ImGui::IsPopupOpen("##MaterialEnumPin"))
		ImGui::SetNextWindowPos(m_EnumPinPopupPosition, ImGuiCond_Appearing);
	if (ImGui::BeginPopup("##MaterialEnumPin"))
	{
		const auto* node = m_ShaderGraph.Data.FindNode(m_EnumPin.Node);
		const auto* keys = node ? GetEnumPinLabelKeys(node->Type, m_EnumPin.Pin) : nullptr;
		if (!keys) ImGui::CloseCurrentPopup();
		else
		{
			const auto stored = node->InputValues.find(m_EnumPin.Pin);
			const auto* current = stored == node->InputValues.end() ? nullptr : std::get_if<std::int64_t>(&stored->second);
			const auto* pin = m_GraphRegistry.FindPin(node->Type, m_EnumPin.Pin);
			const auto* fallback = pin ? std::get_if<std::int64_t>(&pin->DefaultValue) : nullptr;
			const std::int64_t value = current ? *current : fallback ? *fallback : 0;
			for (size_t index = 0; index < keys->size(); ++index)
			{
				const bool selected = static_cast<size_t>(value) == index;
				if (ImGui::Selectable(LOCAL_LABEL(keys->at(index)).c_str(), selected) && !selected &&
					m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, m_EnumPin, static_cast<std::int64_t>(index)).Succeeded())
					CommitShaderGraphEdit();
			}
		}
		ImGui::EndPopup();
	}
	if (ImGui::IsPopupOpen("##MaterialSampleBinding"))
		ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 20.0f, 0.0f), ImGuiCond_Always);
	if (ImGui::BeginPopup("##MaterialSampleBinding"))
	{
		const auto* node = m_ShaderGraph.Data.FindNode(m_TexturePickerNode);
		if (node && node->Type == "Shader.TextureSample") DrawTextureSampleBinding(*node);
		else ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
	if (m_OpenFindNodePopup || ImGui::IsPopupOpen("##MaterialFindNode"))
	{
		std::vector<GraphCommon::FindNodeEntry> entries;
		entries.reserve(m_ShaderGraph.Data.GetNodes().size());
		auto& localization = LocalizationManager::Get();
		for (const auto& node : m_ShaderGraph.Data.GetNodes())
		{
			const auto* schema = m_GraphRegistry.Find(node.Type);
			const bool isMaterialOutput = (node.Type == "Shader.MaterialOutput");
			std::string title = isMaterialOutput
				? LOCAL("ResourceType.Material")
				: (schema && !schema->DisplayName.empty() ? localization.GetText(schema->DisplayName) : node.Type);
			if (!node.Comment.empty()) title += " (" + node.Comment + ")";
			entries.push_back({ ed::NodeId(static_cast<uintptr_t>(node.Id)), std::move(title), node.Type });
		}
		ed::NodeId selectedId = ed::NodeId::Invalid;
		if (GraphCommon::DrawFindNodePopup("##MaterialFindNode", m_OpenFindNodePopup, m_FindNodeSearch, sizeof(m_FindNodeSearch), entries, &selectedId))
		{
			m_SelectedNode = static_cast<Engine::GraphNodeId>(selectedId.Get());
			m_SelectedNodes = { m_SelectedNode };
			m_SelectedLinks.clear();
			m_SelectedLink = 0;
		}
	}
	ed::Resume();

	ed::End();
}

void MaterialEditor::DrawShaderGraphStatusBar(float height)
{
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
	if (ImGui::BeginChild("##MaterialStatusBar", ImVec2(0.0f, height), false, ImGuiWindowFlags_NoScrollbar))
	{
		ImGui::Separator();
		ImGui::AlignTextToFramePadding();
		const char* helpText = LOCAL_CSTR("MaterialEditor.StatusHelp");
		const auto saveNote = LOCAL("MaterialEditor.StatusSaveNote");
		const float availWidth = ImGui::GetContentRegionAvail().x;
		const float helpWidth = ImGui::CalcTextSize(helpText).x;
		const float noteWidth = ImGui::CalcTextSize(saveNote.c_str()).x;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;

		// 오른쪽 문구는 창 기준 오른쪽 끝에 맞춘다. 왼쪽 문구와 겹칠 만큼 좁으면 생략하고 왼쪽 문구만 말줄임 처리한다(상태바는 한 줄 고정).
		if (helpWidth + spacing + noteWidth <= availWidth)
		{
			ImGui::TextDisabled("%s", helpText);
			const float noteX = ImGui::GetWindowContentRegionMax().x - noteWidth;
			ImGui::SameLine(noteX);
			ImGui::TextDisabled("%s", saveNote.c_str());
		}
		else
		{
			EditorUI::TextEllipsisDisabled(helpText, availWidth);
		}
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
}

void MaterialEditor::DrawNode(const Engine::GraphNode& node)
{
	const auto* schema = m_GraphRegistry.Find(node.Type);
	if (!schema) return;

	const bool isMaterialOutput = (node.Type == "Shader.MaterialOutput");
	auto& localization = LocalizationManager::Get();
	const std::string title = isMaterialOutput
		? LOCAL("ResourceType.Material")
		: (schema->DisplayName.empty() ? node.Type : localization.GetText(schema->DisplayName));
	std::vector<const Engine::GraphPin*> inputs;
	std::vector<const Engine::GraphPin*> outputs;
	bool hasExecutionPin = false;
	for (const auto& pin : schema->Pins)
	{
		hasExecutionPin |= pin.Type == Engine::EGraphPinType::Execution;
		if (pin.Direction == Engine::EGraphPinDirection::Input)
			inputs.push_back(&pin);
		else if (pin.Direction == Engine::EGraphPinDirection::Output)
			outputs.push_back(&pin);
	}

	const auto& links = m_ShaderGraph.Data.GetLinks();
	const auto isConnected = [&](const Engine::GraphPin& pin)
	{
		return std::any_of(links.begin(), links.end(),
			[&](const auto& link) { return link.To.Node == node.Id && link.To.Pin == pin.Key; });
	};
	const auto hasValueEditor = [](Engine::EGraphPinType type)
	{
		switch (type)
		{
		case Engine::EGraphPinType::Bool:
		case Engine::EGraphPinType::Float:
		case Engine::EGraphPinType::Float2:
		case Engine::EGraphPinType::Float3:
		case Engine::EGraphPinType::Float4:
		case Engine::EGraphPinType::String:
			return true;
		default:
			return false;
		}
	};

	constexpr float pinIconWidth = 18.0f;
	float maxInputWidth = 0.0f;
	for (const auto* pin : inputs)
	{
		const auto pinText = localization.GetTextForDisplay(pin->DisplayName);
		const char* label = pin->DisplayName.empty() ? pin->Key.c_str() : pinText.c_str();
		float width = ImGui::CalcTextSize(label).x + pinIconWidth + 85.0f;
		if (hasValueEditor(pin->Type))
			width = std::max(width, GetMaterialPinValueWidth(pin->Type));
		maxInputWidth = std::max(maxInputWidth, width);
	}

	float maxOutputWidth = 0.0f;
	for (const auto* pin : outputs)
	{
		const auto pinText = localization.GetTextForDisplay(pin->DisplayName);
		const char* label = pin->DisplayName.empty() ? pin->Key.c_str() : pinText.c_str();
		maxOutputWidth = std::max(maxOutputWidth, ImGui::CalcTextSize(label).x + pinIconWidth);
	}

	const float minNodeWidth = 140.0f;
	const float titleWidth = ImGui::CalcTextSize(title.c_str()).x + 24.0f;
	const float targetWidth = std::max({ minNodeWidth, titleWidth, maxInputWidth + maxOutputWidth + 20.0f });
	const ImU32 headerColor = hasExecutionPin ? NodeEditorUI::Colors::HeaderDefault : NodeEditorUI::Colors::HeaderFunction;
	std::vector<NodeEditorUI::BorderPin> borderPins;

	ed::BeginNode(ed::NodeId(node.Id));
	ImGui::PushID(static_cast<int>(node.Id));
	ImGui::BeginGroup();
	const float headerBottom = NodeEditorUI::BeginNodeHeader(title.c_str(), targetWidth);
	ImGui::Spacing();
	if (node.Type == "Shader.TextureSample")
	{
		DrawTextureSampleThumbnail(node);
		ImGui::PushID(std::to_string(node.Id).c_str());
		if (ImGui::SmallButton(LOCAL_LABEL("MaterialEditor.EditSampleBinding").c_str()))
		{
			m_TexturePickerNode = node.Id;
			m_OpenTexturePicker = true;
		}
		ImGui::PopID();
	}

	float leftColumnWidth = 0.0f;
	if (maxInputWidth > 0.0f)
	{
		ImGui::BeginGroup();
		// 기본 핀을 먼저, 이어서 묶음별로 그린다. 접힌 묶음은 연결된 핀만 보여 링크가 끊기지 않게 한다.
		std::vector<std::pair<const char*, std::vector<const Engine::GraphPin*>>> sections{ { nullptr, {} } };
		for (const auto* pin : inputs)
		{
			const char* group = PinGroupKey(node.Type, pin->Key);
			auto it = std::find_if(sections.begin(), sections.end(), [&](const auto& s) { return s.first == group; });
			if (it == sections.end()) it = sections.insert(sections.end(), { group, {} });
			it->second.push_back(pin);
		}
		for (const auto& [group, sectionPins] : sections)
		for (const auto* pin : sectionPins)
		{
			if (group)
			{
				const std::string stateKey = std::to_string(node.Id) + "/" + group;
				const bool expanded = m_ExpandedPinGroups.contains(stateKey);
				if (pin == sectionPins.front())
				{
					const auto hidden = std::count_if(sectionPins.begin(), sectionPins.end(), [&](const auto* p) { return !isConnected(*p); });
					const std::string header = LOCAL(group) + " (" + std::to_string(hidden) + ")";
					// 노드 폭 전체를 채우는 한 줄 헤더(트리 노드 모양).
					ImGui::PushID(group);
					const ImVec2 min = ImGui::GetCursorScreenPos();
					const float height = ImGui::GetTextLineHeightWithSpacing();
					if (ImGui::InvisibleButton("##PinGroup", ImVec2(targetWidth, height)))
					{
						if (expanded) m_ExpandedPinGroups.erase(stateKey);
						else m_ExpandedPinGroups.insert(stateKey);
					}
					auto* drawList = ImGui::GetWindowDrawList();
					const ImVec2 max(min.x + targetWidth, min.y + height);
					drawList->AddRectFilled(min, max, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_HeaderHovered : ImGuiCol_Header), 3.0f);
					const float arrow = ImGui::GetTextLineHeight() * 0.3f;
					const ImVec2 center(min.x + 10.0f, (min.y + max.y) * 0.5f);
					const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
					if (expanded)
						drawList->AddTriangleFilled(ImVec2(center.x - arrow, center.y - arrow * 0.5f), ImVec2(center.x + arrow, center.y - arrow * 0.5f),
							ImVec2(center.x, center.y + arrow), textColor);
					else
						drawList->AddTriangleFilled(ImVec2(center.x - arrow * 0.5f, center.y - arrow), ImVec2(center.x + arrow, center.y),
							ImVec2(center.x - arrow * 0.5f, center.y + arrow), textColor);
					drawList->AddText(ImVec2(min.x + 22.0f, min.y + (height - ImGui::GetTextLineHeight()) * 0.5f), textColor, header.c_str());
					ImGui::PopID();
				}
				if (!expanded && !isConnected(*pin)) continue;
			}
			const auto pinText = localization.GetTextForDisplay(pin->DisplayName);
			const char* label = pin->DisplayName.empty() ? pin->Key.c_str() : pinText.c_str();
			ImGui::TextUnformatted(label);

			if (!pin->LiteralOnly)
			{
				const float centerY = (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f;
				borderPins.push_back({ FindPinId({ node.Id, pin->Key }), ed::PinKind::Input, centerY, PinColor(pin->Type) });
			}

			if (!isConnected(*pin))
			{
				if (UsesDefaultUV(node.Type, pin->Key))
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.TextureDefaultUV"));
				else if (node.Type == "Shader.TextureSample" && pin->Key == "sampler")
					ImGui::TextDisabled("%s", DescribeSlotSampler(node).c_str());
				else
					DrawPinValue(node, *pin);
			}
		}
		ImGui::EndGroup();
		leftColumnWidth = ImGui::GetItemRectSize().x;
	}

	if (maxOutputWidth > 0.0f)
	{
		const float availableWidth = std::max(targetWidth, leftColumnWidth + maxOutputWidth + 24.0f);
		const float rightSpacing = std::max(16.0f, availableWidth - leftColumnWidth - maxOutputWidth);
		if (leftColumnWidth > 0.0f)
			ImGui::SameLine(0.0f, rightSpacing);
		else
		{
			ImGui::Dummy(ImVec2(rightSpacing, 1.0f));
			ImGui::SameLine(0.0f, 0.0f);
		}

		ImGui::BeginGroup();
		for (const auto* pin : outputs)
		{
			const auto pinText = localization.GetTextForDisplay(pin->DisplayName);
			const char* label = pin->DisplayName.empty() ? pin->Key.c_str() : pinText.c_str();
			const float indent = std::max(0.0f, maxOutputWidth - ImGui::CalcTextSize(label).x);
			if (indent > 0.0f) ImGui::Indent(indent);
			ImGui::TextUnformatted(label);
			const float centerY = (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f;
			borderPins.push_back({ FindPinId({ node.Id, pin->Key }), ed::PinKind::Output,
				centerY, PinColor(pin->Type) });
			if (indent > 0.0f) ImGui::Unindent(indent);
		}
		ImGui::EndGroup();
	}

	ImGui::EndGroup();
	if (!borderPins.empty())
		NodeEditorUI::DrawNodeBorderPins(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), borderPins);

	ImGui::PopID();
	ed::EndNode();

	NodeEditorUI::DrawNodeHeader(ed::NodeId(node.Id), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), headerBottom, headerColor);
}

void MaterialEditor::DrawPinValue(const Engine::GraphNode& node, const Engine::GraphPin& pin)
{
	const auto it = node.InputValues.find(pin.Key);
	const Engine::GraphValue& value = (it != node.InputValues.end()) ? it->second : pin.DefaultValue;

	ImGui::PushID(pin.Key.c_str());
	ImGui::SetNextItemWidth(GetMaterialPinValueWidth(pin.Type));

	switch (pin.Type)
	{
	case Engine::EGraphPinType::Int:
	{
		std::int64_t slot = std::holds_alternative<std::int64_t>(value) ? std::get<std::int64_t>(value) : 0;
		if (const auto* keys = GetEnumPinLabelKeys(node.Type, pin.Key))
		{
			const bool valid = slot >= 0 && slot < static_cast<std::int64_t>(keys->size());
			const std::string preview = valid ? LOCAL(keys->at(static_cast<size_t>(slot))) : std::to_string(slot);
			const std::string buttonLabel = preview + " " ICON_FA_CARET_DOWN;
			const float buttonWidth = (std::max)(110.0f, ImGui::CalcTextSize(buttonLabel.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f);
			if (ImGui::Button((buttonLabel + "##pVal").c_str(), ImVec2(buttonWidth, 0.0f)))
			{
				m_EnumPin = { node.Id, pin.Key };
				m_EnumPinPopupPosition = ed::CanvasToScreen(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y));
				m_OpenEnumPinPopup = true;
			}
			break;
		}
		const std::int64_t minSlot = 0, maxSlot = 7; // ShaderGraphCompiler GraphTextureSlotCount - 1
		const bool textureSlot = Engine::ShaderGraphCompiler::IsTextureSlotPin(node.Type, pin.Key);
		if (ImGui::DragScalar("##pVal", ImGuiDataType_S64, &slot, 1.0f, textureSlot ? &minSlot : nullptr, textureSlot ? &maxSlot : nullptr,
			nullptr, textureSlot ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None))
		{
			if (m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, slot).Succeeded())
				CommitShaderGraphEdit();
		}
		break;
	}
	case Engine::EGraphPinType::Bool:
	{
		bool val = std::holds_alternative<bool>(value) ? std::get<bool>(value) : false;
		if (ImGui::Checkbox("##pVal", &val))
		{
			(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, val);
			CommitShaderGraphEdit();
		}
		break;
	}
	case Engine::EGraphPinType::Float:
	{
		float val = std::holds_alternative<float>(value) ? std::get<float>(value) : 0.0f;
		if (ImGui::DragFloat("##pVal", &val, 0.01f, 0.0f, 0.0f, "%.6g"))
		{
			(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, val);
			CommitShaderGraphEdit();
		}
		break;
	}
	case Engine::EGraphPinType::Float2:
	{
		auto val = std::holds_alternative<std::array<float, 2>>(value) ? std::get<std::array<float, 2>>(value) : std::array<float, 2>{ 0.0f, 0.0f };
		if (ImGui::DragFloat2("##pVal", val.data(), 0.01f, 0.0f, 0.0f, "%.6g"))
		{
			(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, val);
			CommitShaderGraphEdit();
		}
		break;
	}
	case Engine::EGraphPinType::Float3:
	{
		auto val = std::holds_alternative<std::array<float, 3>>(value) ? std::get<std::array<float, 3>>(value) : std::array<float, 3>{ 0.0f, 0.0f, 0.0f };
		if (ImGui::DragFloat3("##pVal", val.data(), 0.01f, 0.0f, 0.0f, "%.6g"))
		{
			(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, val);
			CommitShaderGraphEdit();
		}
		break;
	}
	case Engine::EGraphPinType::Float4:
	{
		auto val = std::holds_alternative<std::array<float, 4>>(value) ? std::get<std::array<float, 4>>(value) : std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 0.0f };
		if (ImGui::DragFloat4("##pVal", val.data(), 0.01f, 0.0f, 0.0f, "%.6g"))
		{
			(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, val);
			CommitShaderGraphEdit();
		}
		break;
	}
	case Engine::EGraphPinType::String:
	{
		std::string val = std::holds_alternative<std::string>(value) ? std::get<std::string>(value) : "";
		char buf[128];
		strncpy_s(buf, val.c_str(), sizeof(buf) - 1);
		if (ImGui::InputText("##pVal", buf, sizeof(buf)))
		{
			(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, std::string(buf));
			CommitShaderGraphEdit();
		}
		break;
	}
	default: break;
	}

	ImGui::PopID();
}

void MaterialEditor::DrawLinks()
{
	for (const auto& link : m_ShaderGraph.Data.GetLinks())
	{
		const auto fromPin = FindPinId(link.From);
		const auto toPin = FindPinId(link.To);
		if (fromPin != 0 && toPin != 0)
		{
			const auto* fromNode = m_ShaderGraph.Data.FindNode(link.From.Node);
			const auto* pin = fromNode ? m_GraphRegistry.FindPin(fromNode->Type, link.From.Pin) : nullptr;
			const ImU32 color = pin ? PinColor(pin->Type) : IM_COL32(200, 200, 200, 255);
			ed::Link(ed::LinkId(link.Id), ed::PinId(fromPin), ed::PinId(toPin), ImColor(color), 2.5f);
		}
	}
}

Engine::GraphPinReference MaterialEditor::ResolveCanvasPin(ed::PinId id, Engine::EGraphPinDirection* direction) const
{
	for (const auto& node : m_ShaderGraph.Data.GetNodes())
	{
		const auto* definition = m_GraphRegistry.Find(node.Type);
		if (!definition) continue;
		for (const auto& pin : definition->Pins)
		{
			if (pin.LiteralOnly || FindPinId({ node.Id, pin.Key }) != static_cast<int>(id.Get())) continue;
			if (direction) *direction = pin.Direction;
			return { node.Id, pin.Key };
		}
	}
	return {};
}

void MaterialEditor::HandleConnections()
{
	// 1. 새 링크 생성. EndCreate()는 BeginCreate()가 true일 때만 호출해야 한다(라이브러리 assert).
	if (ed::BeginCreate())
	{
		// QueryNewLink의 첫 핀은 입력 핀이 아니라 드래그를 시작한 핀이다. 방향은 핀 정의로 판정한다.
		ed::PinId startPinId, endPinId;
		if (ed::QueryNewLink(&startPinId, &endPinId) && startPinId && endPinId)
		{
			Engine::EGraphPinDirection startDirection{}, endDirection{};
			const auto start = ResolveCanvasPin(startPinId, &startDirection);
			const auto end = ResolveCanvasPin(endPinId, &endDirection);
			const bool startIsOutput = startDirection == Engine::EGraphPinDirection::Output;
			const auto& from = startIsOutput ? start : end;
			const auto& to = startIsOutput ? end : start;

			// 입력 핀에는 링크 하나만 둔다. 기존 연결을 끊고 새로 잇는 작업을 사본에서 먼저 확인해 실패하면 원본을 건드리지 않는다.
			Engine::Graph candidate = m_ShaderGraph.Data;
			bool valid = start.Node != 0 && end.Node != 0 && startDirection != endDirection && start.Node != end.Node;
			if (valid)
			{
				std::vector<Engine::GraphLinkId> replaced;
				for (const auto& link : candidate.GetLinks())
					if (link.To == to) replaced.push_back(link.Id);
				for (const auto linkId : replaced)
					valid = valid && candidate.Disconnect(linkId).Succeeded();
				valid = valid && candidate.Connect(m_GraphRegistry, from, to).Succeeded();
			}

			if (!valid)
			{
				ed::RejectNewItem(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), 2.0f);
			}
			else if (ed::AcceptNewItem())
			{
				m_ShaderGraph.Data = std::move(candidate);
				CommitShaderGraphEdit();
			}
		}

		// 핀을 빈 곳에 놓으면 그 핀을 기준으로 노드 메뉴를 연다. 팝업은 생성 트랜잭션이 끝난 뒤 캔버스에서 연다.
		ed::PinId droppedPinId;
		if (ed::QueryNewNode(&droppedPinId) && ed::AcceptNewItem())
		{
			m_MenuSourcePin = ResolveCanvasPin(droppedPinId);
			const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
			m_AddPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
			PrepareNodeMenu(m_MenuSourcePin);
			m_OpenAddNodePopup = true;
		}

		ed::EndCreate();
	}

	// 2. 링크·노드 삭제. 삭제 트랜잭션 안에서는 대상만 모으고, EndDelete() 뒤에 한 번에 지운 다음 이력 한 건으로 기록한다.
	if (ed::BeginDelete())
	{
		std::vector<Engine::GraphLinkId> linksToDelete;
		std::vector<Engine::GraphNodeId> nodesToDelete;

		ed::LinkId linkId;
		while (ed::QueryDeletedLink(&linkId))
		{
			if (ed::AcceptDeletedItem())
				linksToDelete.push_back(static_cast<Engine::GraphLinkId>(linkId.Get()));
		}

		ed::NodeId nodeId;
		while (ed::QueryDeletedNode(&nodeId))
		{
			if (ed::AcceptDeletedItem())
				nodesToDelete.push_back(static_cast<Engine::GraphNodeId>(nodeId.Get()));
		}
		ed::EndDelete();

		bool changed = false;
		for (const auto id : linksToDelete)
			changed |= m_ShaderGraph.Data.Disconnect(id).Succeeded();
		for (const auto id : nodesToDelete)
			changed |= m_ShaderGraph.Data.RemoveNode(id).Succeeded();
		if (changed)
		{
			m_SelectedNode = 0;
			m_SelectedLink = 0;
			CommitShaderGraphEdit();
		}
	}
}

void MaterialEditor::ReadSelection()
{
	m_SelectedNodes.clear();
	for (const auto id : GraphCommon::GetSelectedNodeIds())
		m_SelectedNodes.push_back(static_cast<Engine::GraphNodeId>(id.Get()));

	m_SelectedLinks.clear();
	for (const auto id : GraphCommon::GetSelectedLinkIds())
		m_SelectedLinks.push_back(static_cast<Engine::GraphLinkId>(id.Get()));

	m_SelectedNode = m_SelectedNodes.empty() ? 0 : m_SelectedNodes.front();
	m_SelectedLink = m_SelectedLinks.empty() ? 0 : m_SelectedLinks.front();
}

void MaterialEditor::ReserveEditorIds()
{
	// 노드 위치 동기화
	for (const auto& node : m_ShaderGraph.Data.GetNodes())
	{
		const auto pos = ed::GetNodePosition(ed::NodeId(node.Id));
		if (pos.x != FLT_MAX && pos.y != FLT_MAX && (pos.x != 0.0f || pos.y != 0.0f))
		{
			(void)m_ShaderGraph.Data.SetNodePosition(node.Id, pos.x, pos.y);
		}
	}
}

int MaterialEditor::FindPinId(const Engine::GraphPinReference& reference) const
{
	if (reference.Node == 0 || reference.Pin.empty()) return 0;
	const uint32_t pinHash = std::hash<std::string>{}(reference.Pin) & 0x3FF;
	return static_cast<int>((reference.Node << 10) | pinHash);
}

std::pair<int, int> MaterialEditor::GetConnectionPins(const Engine::GraphLink& link) const
{
	return { FindPinId(link.From), FindPinId(link.To) };
}

ImU32 MaterialEditor::PinColor(Engine::EGraphPinType type) const
{
	switch (type)
	{
	case Engine::EGraphPinType::Bool:   return IM_COL32(230, 70, 70, 255);
	case Engine::EGraphPinType::Int:    return IM_COL32(70, 200, 230, 255);
	case Engine::EGraphPinType::Float:  return IM_COL32(150, 230, 70, 255);
	case Engine::EGraphPinType::Float2: return IM_COL32(230, 200, 70, 255);
	case Engine::EGraphPinType::Float3: return IM_COL32(230, 140, 70, 255);
	case Engine::EGraphPinType::Float4: return IM_COL32(200, 100, 230, 255);
	case Engine::EGraphPinType::String: return IM_COL32(230, 120, 180, 255);
	case Engine::EGraphPinType::Object: return IM_COL32(70, 120, 230, 255);
	default: return IM_COL32(180, 180, 180, 255);
	}
}


void MaterialEditor::DrawCommentNode(const Engine::GraphNode& node)
{
	ImVec2 groupSize(400.0f, 250.0f);
	const auto foundSize = node.InputValues.find("Size");
	if (foundSize != node.InputValues.end() && std::holds_alternative<std::array<float, 2>>(foundSize->second))
	{
		const auto size = std::get<std::array<float, 2>>(foundSize->second);
		groupSize = ImVec2(size[0], size[1]);
	}

	ed::PushStyleColor(ed::StyleColor_NodeBg, ImColor(255, 255, 255, 14));
	ed::PushStyleColor(ed::StyleColor_NodeBorder, ImColor(255, 255, 255, 40));
	ed::PushStyleColor(ed::StyleColor_HovNodeBorder, ImColor(255, 255, 255, 120));
	ed::PushStyleColor(ed::StyleColor_SelNodeBorder, ImColor(255, 220, 60, 220));
	ed::PushStyleVar(ed::StyleVar_NodeRounding, 6.0f);
	ed::PushStyleVar(ed::StyleVar_NodeBorderWidth, 1.2f);
	ed::PushStyleVar(ed::StyleVar_GroupRounding, 6.0f);
	ed::PushStyleVar(ed::StyleVar_GroupBorderWidth, 1.2f);

	ed::BeginNode(ed::NodeId(node.Id));
	ImGui::PushID(static_cast<int>(node.Id));
	ImGui::BeginGroup();
	if (m_EditingCommentNode == node.Id && CanEditShaderGraph())
	{
		if (m_FocusCommentTitle) ImGui::SetKeyboardFocusHere();
		m_FocusCommentTitle = false;
		ImGui::SetNextItemWidth((std::max)(120.0f, groupSize.x - 30.0f));
		const bool submitted = ImGui::InputText("##CommentTitle", &m_CommentDraft,
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		if (Engine::InputManager::Get().IsKeyButtonDown(Engine::EKeyCode::Escape))
			m_EditingCommentNode = 0;
		else if (submitted || ImGui::IsItemDeactivated())
		{
			if (m_CommentDraft != node.Comment && m_ShaderGraph.Data.SetNodeComment(node.Id, m_CommentDraft).Succeeded())
				CommitShaderGraphEdit();
			m_EditingCommentNode = 0;
		}
	}
	else
	{
		ImGui::TextUnformatted(node.Comment.empty() ? LOCAL_CSTR("EditorCommon.Comment") : node.Comment.c_str());
		if (CanEditShaderGraph() && ImGui::IsItemHovered() &&
			Engine::InputManager::Get().IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
		{
			m_CommentDraft = node.Comment;
			m_EditingCommentNode = node.Id;
			m_FocusCommentTitle = true;
		}
	}
	ed::Group(groupSize);
	ImGui::EndGroup();
	ImGui::PopID();
	ed::EndNode();
	ed::PopStyleVar(4);
	ed::PopStyleColor(4);

	ed::NodeState state{};
	if (ed::GetNodeState(ed::NodeId(node.Id), &state) && state.GroupSize.x > 0.0f && state.GroupSize.y > 0.0f &&
		(std::abs(state.GroupSize.x - groupSize.x) > 0.5f || std::abs(state.GroupSize.y - groupSize.y) > 0.5f))
	{
		const auto result = m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, "Size" },
			std::array<float, 2>{ state.GroupSize.x, state.GroupSize.y });
		if (result.Succeeded()) CommitShaderGraphEdit();
	}
}

void MaterialEditor::CreateCommentBoxFromSelection(const ImVec2* anchor)
{
	if (!CanEditShaderGraph() || !m_GraphReady || !m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore;
	ed::SetCurrentEditor(m_ShaderGraph.Context);

	const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
	ImVec2 position = anchor ? *anchor : ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
	ImVec2 size(400.0f, 250.0f);
	if (const auto bounds = GraphCommon::CommentBoundsAround(CollectSelectedNodeRects(nullptr)))
	{
		position = ImVec2(bounds->position.x, bounds->position.y);
		size = ImVec2(bounds->size.x, bounds->size.y);
	}
	const auto added = m_ShaderGraph.Data.AddNode(m_GraphRegistry, "Core.Comment");
	if (!added.Succeeded()) return;
	(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { added.Node, "Size" }, std::array<float, 2>{ size.x, size.y });
	(void)m_ShaderGraph.Data.SetNodePosition(added.Node, position.x, position.y);
	ed::SetNodePosition(ed::NodeId(added.Node), position);
	CommitShaderGraphEdit();
}

void MaterialEditor::DrawRerouteNode(const Engine::GraphNode& node)
{
	const auto* schema = m_GraphRegistry.Find(node.Type);
	if (!schema) return;

	const auto* inPin = m_GraphRegistry.FindPin(node.Type, "In");
	const auto* outPin = m_GraphRegistry.FindPin(node.Type, "Out");
	if (!inPin || !outPin) return;

	const ImU32 pinColor = PinColor(inPin->Type);
	const bool straight = m_WireStyle == EWireStyle::Straight;
	if (straight) ed::PushStyleVar(ed::StyleVar_LinkStrength, 0.0f);
	ed::PushStyleColor(ed::StyleColor_NodeBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleColor(ed::StyleColor_NodeBorder, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleColor(ed::StyleColor_HovNodeBorder, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleColor(ed::StyleColor_SelNodeBorder, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleVar(ed::StyleVar_NodeBorderWidth, 0.0f);
	ed::PushStyleVar(ed::StyleVar_HoveredNodeBorderWidth, 0.0f);
	ed::PushStyleVar(ed::StyleVar_SelectedNodeBorderWidth, 0.0f);
	ed::PushStyleVar(ed::StyleVar_NodePadding, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));

	ed::BeginNode(ed::NodeId(node.Id));
	ImGui::PushID(static_cast<int>(node.Id));
	const ImVec4 dotColor = ed::IsNodeSelected(ed::NodeId(node.Id))
		? ImVec4(1.0f, 0.85f, 0.3f, 1.0f)
		: ImGui::ColorConvertU32ToFloat4(pinColor);
	ImGui::TextColored(dotColor, ICON_FA_CIRCLE);
	const ImVec2 dotMin = ImGui::GetItemRectMin();
	const ImVec2 dotMax = ImGui::GetItemRectMax();
	const ImVec2 dotCenter((dotMin.x + dotMax.x) * 0.5f, (dotMin.y + dotMax.y) * 0.5f);

	ed::BeginPin(ed::PinId(FindPinId({ node.Id, "In" })), ed::PinKind::Input);
	ed::PinRect(dotMin, ImVec2(dotCenter.x, dotMax.y));
	ed::PinPivotRect(dotCenter, dotCenter);
	ed::EndPin();
	ed::BeginPin(ed::PinId(FindPinId({ node.Id, "Out" })), ed::PinKind::Output);
	ed::PinRect(ImVec2(dotCenter.x, dotMin.y), dotMax);
	ed::PinPivotRect(dotCenter, dotCenter);
	ed::EndPin();
	ImGui::PopID();
	ed::EndNode();
	ed::PopStyleVar(4);
	ed::PopStyleColor(4);
	if (straight) ed::PopStyleVar();
}

void MaterialEditor::InsertRerouteNodeOnLink(Engine::GraphLinkId linkId)
{
	if (!CanEditShaderGraph() || !m_GraphReady || linkId == 0) return;

	const auto links = m_ShaderGraph.Data.GetLinks();
	const auto linkIt = std::find_if(links.begin(), links.end(),
		[linkId](const Engine::GraphLink& l) { return l.Id == linkId; });
	if (linkIt == links.end()) return;

	const auto originalFrom = linkIt->From;
	const auto originalTo = linkIt->To;
	const auto* fromNode = m_ShaderGraph.Data.FindNode(originalFrom.Node);
	const auto* fromPin = fromNode ? m_GraphRegistry.FindPin(fromNode->Type, originalFrom.Pin) : nullptr;
	if (!fromPin) return;

	std::string rerouteType;
	switch (fromPin->Type)
	{
	case Engine::EGraphPinType::Bool: rerouteType = "Core.Reroute.Bool"; break;
	case Engine::EGraphPinType::Int: rerouteType = "Core.Reroute.Int"; break;
	case Engine::EGraphPinType::Float: rerouteType = "Core.Reroute.Float"; break;
	case Engine::EGraphPinType::Float2: rerouteType = "Core.Reroute.Float2"; break;
	case Engine::EGraphPinType::Float3: rerouteType = "Core.Reroute.Float3"; break;
	case Engine::EGraphPinType::Float4: rerouteType = "Core.Reroute.Float4"; break;
	default: return;
	}

	if (!m_ShaderGraph.Data.Disconnect(linkId).Succeeded()) return;
	const auto added = m_ShaderGraph.Data.AddNode(m_GraphRegistry, rerouteType);
	if (!added.Succeeded() || added.Node == 0) return;

	(void)m_ShaderGraph.Data.SetNodePosition(added.Node, m_AddPosition.x, m_AddPosition.y);
	(void)m_ShaderGraph.Data.Connect(m_GraphRegistry, originalFrom, { added.Node, "In" });
	(void)m_ShaderGraph.Data.Connect(m_GraphRegistry, { added.Node, "Out" }, originalTo);
	if (m_ShaderGraph.Context)
	{
		const GraphCommon::GraphCanvasScope restore(m_ShaderGraph.Context);
		ed::SetNodePosition(ed::NodeId(added.Node), m_AddPosition);
	}
	m_SelectedNode = added.Node;
	m_SelectedNodes = { added.Node };
	m_SelectedLinks.clear();
	CommitShaderGraphEdit();
}

std::vector<GraphCommon::GraphNodeRect> MaterialEditor::CollectSelectedNodeRects(std::vector<Engine::GraphNodeId>* ids) const
{
	std::vector<GraphCommon::GraphNodeRect> rects;
	for (const auto id : m_SelectedNodes)
	{
		const auto* node = m_ShaderGraph.Data.FindNode(id);
		GraphCommon::GraphNodeRect rect;
		if (!node || node->Type == "Core.Comment" || node->Type == "System.Comment" || !GraphCommon::TryGetNodeRect(ed::NodeId(id), rect)) continue;
		rects.push_back(rect);
		if (ids) ids->push_back(id);
	}
	return rects;
}

void MaterialEditor::AlignSelectedNodes(char direction)
{
	if (!CanEditShaderGraph() || !m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore(m_ShaderGraph.Context);
	std::vector<Engine::GraphNodeId> ids;
	const auto positions = GraphCommon::AlignNodeRects(direction, CollectSelectedNodeRects(&ids));
	for (size_t i = 0; i < ids.size(); ++i)
	{
		ed::SetNodePosition(ed::NodeId(ids[i]), ImVec2(positions[i].x, positions[i].y));
		// Undo 스냅샷이 새 위치를 담도록 문서에도 바로 반영한다.
		(void)m_ShaderGraph.Data.SetNodePosition(ids[i], positions[i].x, positions[i].y);
	}
	CommitShaderGraphEdit();
}

void MaterialEditor::DuplicateSelection()
{
	if (!m_GraphReady || !m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore;
	ed::SetCurrentEditor(m_ShaderGraph.Context);

	std::vector<Engine::GraphNodeId> newNodes;
	for (auto id : m_SelectedNodes)
	{
		const auto* node = m_ShaderGraph.Data.FindNode(id);
		if (!node) continue;
		auto diag = m_ShaderGraph.Data.AddNode(m_GraphRegistry, node->Type);
		if (diag.Succeeded() && !m_ShaderGraph.Data.GetNodes().empty())
		{
			auto newId = m_ShaderGraph.Data.GetNodes().back().Id;
			const auto pos = ed::GetNodePosition(ed::NodeId(id));
			ed::SetNodePosition(ed::NodeId(newId), ImVec2(pos.x + 30.0f, pos.y + 30.0f));
			newNodes.push_back(newId);
		}
	}
	if (!newNodes.empty())
	{
		CommitShaderGraphEdit();
	}
}

void MaterialEditor::BreakAllNodeLinks(Engine::GraphNodeId nodeId)
{
	std::vector<Engine::GraphLinkId> linksToRemove;
	for (const auto& link : m_ShaderGraph.Data.GetLinks())
	{
		if (link.From.Node == nodeId || link.To.Node == nodeId)
			linksToRemove.push_back(link.Id);
	}
	for (auto lId : linksToRemove)
		(void)m_ShaderGraph.Data.Disconnect(lId);

	CommitShaderGraphEdit();
}

void MaterialEditor::PrepareNodeMenu(const Engine::GraphPinReference& sourcePin)
{
	m_NodeCandidates = FindGraphNodeCandidates(m_ShaderGraph.Data, m_GraphRegistry, sourcePin);
	std::erase_if(m_NodeCandidates, [this](const GraphNodeCandidate& candidate)
	{
		// 지운 커스텀 함수의 노드 정의는 레지스트리에 남으므로(GraphRegistry에 제거가 없음) 문서에 있는 함수만 보인다.
		if (candidate.Type.starts_with("Custom."))
			return !m_ShaderGraph.Data.FindCustomFunction(candidate.Type.substr(7));
		// 서브그래프 노드도 레지스트리에 다른 문서 것이 남으므로 이 문서의 인터페이스·참조에 있는 것만 보인다.
		const auto& graph = m_ShaderGraph.Data;
		if (candidate.Type.starts_with("Subgraph.Call."))
			return !graph.FindSubgraph(candidate.Type.substr(14));
		if (candidate.Type.starts_with("Subgraph.Input."))
			return std::ranges::none_of(graph.GetSubgraphInputs(), [&](const auto& pin) { return candidate.Type == Engine::Graph::SubgraphInputNodeType(pin.Name); });
		if (candidate.Type == Engine::Graph::SubgraphOutputNodeType)
			return graph.GetSubgraphOutputs().empty();
		return !Engine::ShaderGraphCompiler::SupportsNode(candidate.Type);
	});
	m_NodeSearch[0] = '\0';
	m_NewParameterName[0] = '\0';
}

void MaterialEditor::DrawNodeMenu()
{
	if (ImGui::BeginPopup("##MaterialAddNodePopup"))
	{
		EditorUI::SearchBarOptions searchOptions;
		searchOptions.Width = ImGui::GetFontSize() * 28.0f;
		searchOptions.FocusOnDraw = ImGui::IsWindowAppearing();
		EditorUI::DrawSearchBar("NodeSearch", m_NodeSearch, IM_ARRAYSIZE(m_NodeSearch),
			"GraphPanel.SearchNodes", searchOptions);
		if (m_MenuSourcePin.Node == 0 && ImGui::MenuItem(LOCAL_LABEL("GraphPanel.CreateCommentBox").c_str(),
			ShortcutManager::Get().GetShortcutHint("Graph.CreateComment"), false, CanEditShaderGraph()))
			CreateCommentBoxFromSelection(&m_AddPosition);
		if (m_MenuSourcePin.Node == 0 && ImGui::BeginMenu(LOCAL_LABEL("MaterialEditor.AddParameterNode").c_str(), CanEditShaderGraph()))
		{
			ImGui::InputTextWithHint("##ParameterName", LOCAL_CSTR("MaterialEditor.ParameterNodeName"),
				m_NewParameterName, IM_ARRAYSIZE(m_NewParameterName), ImGuiInputTextFlags_CharsNoBlank);
			const std::string name(m_NewParameterName);
			const bool valid = !name.empty() &&
				name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::string::npos &&
				!m_ShaderGraph.Data.FindVariable(name) && !m_Material->GetParameters().contains(name);
			using Type = Engine::EGraphPinType;
			const auto addParameter = [&](const char* label, Type type, Engine::GraphValue initial)
			{
				if (!ImGui::MenuItem(label, nullptr, false, valid)) return;
				if (!AddGraphParameter(name, type, std::move(initial), &m_AddPosition))
					NotificationManager::Get().AddNotification(GetDisplayName(),
						LOCAL("MaterialEditor.ParameterDeclarationInvalid"), ELogLevel::Warn);
			};
			addParameter("Float", Type::Float, 0.0f);
			addParameter("Float2", Type::Float2, std::array<float, 2>{});
			addParameter("Float3", Type::Float3, std::array<float, 3>{});
			addParameter("Float4", Type::Float4, std::array<float, 4>{});
			ImGui::EndMenu();
		}
		ImGui::Separator();

		NodeEditorUI::DrawNodePalette(m_GraphRegistry, m_NodeCandidates, m_NodeSearch,
			[this](const GraphNodeCandidate& candidate)
			{
				const auto result = AddGraphNodeCandidate(m_ShaderGraph.Data, m_GraphRegistry, candidate, m_MenuSourcePin);
				if (!result.Succeeded()) return false;
				ed::SetNodePosition(ed::NodeId(result.Node), m_AddPosition);
				CommitShaderGraphEdit();
				return true;
			});

		ImGui::EndPopup();
	}

	if (ImGui::BeginPopup("##MaterialNodePopup"))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.CreateCommentBox").c_str(),
			ShortcutManager::Get().GetShortcutHint("Graph.CreateComment"), false, CanEditShaderGraph()))
			CreateCommentBoxFromSelection();
		if (ImGui::MenuItem(LOCAL_CSTR("GraphPanel.BreakAllPinLinks")))
		{
			BreakAllNodeLinks(m_SelectedNode);
		}
		if (CanEditShaderGraph() && m_SelectedNodes.size() >= 2)
		{
			ImGui::Separator();
			if (const char direction = GraphCommon::DrawAlignmentMenu(m_SelectedNodes.size())) AlignSelectedNodes(direction);
			ImGui::Separator();
		}
		if (ImGui::MenuItem(LOCAL_CSTR("EditorCommon.Delete")))
		{
			DeleteSelectedElements();
		}
		ImGui::EndPopup();
	}
}

void MaterialEditor::DrawLinkContextMenu()
{
	if (!ImGui::BeginPopup("##MaterialLinkMenu")) return;
	const auto action = GraphCommon::DrawLinkContextMenu(CanEditShaderGraph(), true);
	if (action == GraphCommon::ELinkContextAction::AddReroute)
	{
		InsertRerouteNodeOnLink(m_ContextLinkId);
		ImGui::CloseCurrentPopup();
	}
	else if (action == GraphCommon::ELinkContextAction::Delete)
	{
		DeleteSelectedElements();
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void MaterialEditor::DrawPinContextMenu()
{
	if (!ImGui::BeginPopup("##MaterialPinMenu")) return;

	const auto* node = m_ShaderGraph.Data.FindNode(m_ContextPin.Node);
	const auto* pin = node ? m_GraphRegistry.FindPin(node->Type, m_ContextPin.Pin) : nullptr;
	if (!pin)
	{
		ImGui::CloseCurrentPopup();
	}
	else
	{
		using Action = NodeEditorUI::PinMenuAction;
		const auto links = FindGraphPinLinks(m_ShaderGraph.Data, m_ContextPin);
		const bool isInput = pin->Direction == Engine::EGraphPinDirection::Input;
		const bool canAdd = !m_IsReadOnly && !pin->LiteralOnly && (!isInput || links.empty());
		const bool canReset = !m_IsReadOnly && isInput && links.empty() && node->InputValues.contains(m_ContextPin.Pin);
		const auto name = pin->DisplayName.empty() ? pin->Key : LOCAL(pin->DisplayName);
		const auto action = NodeEditorUI::DrawPinMenu(name.c_str(), LOCAL_CSTR(NodeEditorUI::PinTypeNameKey(pin->Type)),
			canAdd, !m_IsReadOnly && !links.empty(), canReset);
		if (action == Action::AddConnectedNode)
		{
			m_MenuSourcePin = m_ContextPin;
			m_AddPosition = m_PinMenuPosition;
			PrepareNodeMenu(m_MenuSourcePin);
			m_OpenAddNodePopup = true;
		}
		else if (action == Action::BreakLinks)
		{
			bool changed = false;
			for (auto id : links)
				changed |= m_ShaderGraph.Data.Disconnect(id).Succeeded();
			if (changed) CommitShaderGraphEdit();
		}
		else if (action == Action::ResetValue && m_ShaderGraph.Data.ResetInputValue(m_GraphRegistry, m_ContextPin).Succeeded())
		{
			CommitShaderGraphEdit();
		}
	}
	ImGui::EndPopup();
}

void MaterialEditor::DeleteSelectedElements()
{
	for (auto linkId : m_SelectedLinks)
		(void)m_ShaderGraph.Data.Disconnect(linkId);
	for (auto nodeId : m_SelectedNodes)
		(void)m_ShaderGraph.Data.RemoveNode(nodeId);

	m_SelectedLinks.clear();
	m_SelectedNodes.clear();
	m_SelectedNode = 0;
	m_SelectedLink = 0;
	CommitShaderGraphEdit();
}

void MaterialEditor::OpenAddNodeMenu()
{
	// 툴바·단축키는 캔버스(ed::Begin~End) 밖에서 호출된다. ed::Suspend()는 캔버스 안에서만 쓸 수 있고,
	// 팝업도 캔버스의 ID 스택에서 열어야 DrawNodeMenu()의 BeginPopup과 맞으므로 요청만 남기고 다음 캔버스 그리기에서 연다.
	if (!m_GraphReady) return;
	m_MenuSourcePin = {};
	PrepareNodeMenu(m_MenuSourcePin);
	m_AddNodeAtMouse = true;
	m_OpenAddNodePopup = true;
}

void MaterialEditor::ResetCanvasView()
{
	if (!m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore;
	ed::SetCurrentEditor(m_ShaderGraph.Context);
	ed::NavigateToContent(0.5f);
}
