#include "MaterialEditorInternal.h"

void MaterialEditor::DrawRightInspectorPane(float width, float height)
{
	if (ImGui::BeginChild("##MaterialRightInspectorArea", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar))
	{
		constexpr float minNodePropsH = 100.0f;
		constexpr float minDiagnosticsH = 80.0f;
		constexpr float minHlslH = 100.0f;
		const float usableHeight = (std::max)(1.0f, ImGui::GetContentRegionAvail().y - Editor::GetSplitterExtent() * 2.0f);
		if (usableHeight < minNodePropsH + minDiagnosticsH + minHlslH)
		{
			m_RightNodePropsHeight = usableHeight * 0.4f;
			m_RightDiagnosticsHeight = usableHeight * 0.25f;
		}
		else
		{
			m_RightNodePropsHeight = std::clamp(m_RightNodePropsHeight, minNodePropsH, usableHeight - (minDiagnosticsH + minHlslH));
			m_RightDiagnosticsHeight = std::clamp(m_RightDiagnosticsHeight, minDiagnosticsH, usableHeight - m_RightNodePropsHeight - minHlslH);
		}
		float hlslHeight = (std::max)(1.0f, usableHeight - m_RightNodePropsHeight - m_RightDiagnosticsHeight);

		// ── 1. [상단]: 노드 속성 (Node Properties) ──
		if (ImGui::BeginChild("##MaterialRightNodePropsArea", ImVec2(0.0f, m_RightNodePropsHeight), true))
		{
			if (ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.NodeProperties"), ImGuiTreeNodeFlags_DefaultOpen))
				DrawSelectedNodeProperties();
		}
		ImGui::EndChild();

		// 수평 스플리터 1: 상단(노드 속성) ↔ 중단(셰이더 로그)
		float topH = m_RightNodePropsHeight;
		float midH = m_RightDiagnosticsHeight;
		if (Editor::SplitterH("##SplitterNodePropsDiag", &topH, &midH, minNodePropsH, minDiagnosticsH))
		{
			m_RightNodePropsHeight = topH;
			m_RightDiagnosticsHeight = midH;
		}

		// ── 2. [중단]: 셰이더 진단 및 로그 (Shader Diagnostics & Log) ──
		if (ImGui::BeginChild("##MaterialRightDiagnosticsArea", ImVec2(0.0f, m_RightDiagnosticsHeight), true))
		{
			DrawShaderDiagnostics();
		}
		ImGui::EndChild();

		// 수평 스플리터 2: 중단(셰이더 로그) ↔ 하단(생성된 HLSL 파일)
		midH = m_RightDiagnosticsHeight;
		float botH = hlslHeight;
		if (Editor::SplitterH("##SplitterDiagHlsl", &midH, &botH, minDiagnosticsH, minHlslH))
		{
			m_RightDiagnosticsHeight = midH;
		}

		// ── 3. [하단]: 생성된 HLSL 소스 파일 (Generated HLSL Source) ──
		hlslHeight = (std::max)(1.0f, usableHeight - m_RightNodePropsHeight - m_RightDiagnosticsHeight);
		if (ImGui::BeginChild("##MaterialRightHlslArea", ImVec2(0.0f, hlslHeight), true))
		{
			DrawGeneratedHlsl();
		}
		ImGui::EndChild();
	}
	ImGui::EndChild();
}

void MaterialEditor::DrawSelectedNodeProperties()
{
	// 이 영역은 우측 패널의 한 섹션이다. 패널 전체 기준 빈 상태(EmptyState)는 커서를 세로 중앙으로 옮겨 아래 섹션을 밀어내므로 쓰지 않는다.
	const auto* node = (m_GraphReady && m_SelectedNode != 0) ? m_ShaderGraph.Data.FindNode(m_SelectedNode) : nullptr;
	if (!node)
	{
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.NoNodeSelected"));
		ImGui::PopTextWrapPos();
		return;
	}

	const auto* schema = m_GraphRegistry.Find(node->Type);
	const std::string title = schema && !schema->DisplayName.empty() ? schema->DisplayName : node->Type;
	ImGui::TextUnformatted(LOCAL_FMT("MaterialEditor.NodeTitle", node->Id, title).c_str());

	// 코멘트/설명 편집
	std::string comment = node->Comment;
	ImGui::SetNextItemWidth(-FLT_MIN);
	if (ImGui::InputTextWithHint("##NodeComment", LOCAL_CSTR("EditorCommon.Comment"), &comment))
	{
		(void)m_ShaderGraph.Data.SetNodeComment(node->Id, comment);
		CommitShaderGraphEdit();
	}

	if (!schema) return;

	if (const auto* function = node->Type.starts_with("Custom.") ? m_ShaderGraph.Data.FindCustomFunction(node->Type.substr(7)) : nullptr)
	{
		ImGui::TextWrapped("%s", LOCAL_FMT("MaterialEditor.CustomFunctionNodeSummary", function->Name).c_str());
		ImGui::BeginDisabled(!CanEditShaderGraph());
		if (ImGui::Button(LOCAL_LABEL("MaterialEditor.EditCustomFunction").c_str()))
			OpenCustomFunctionEditor(function);
		ImGui::EndDisabled();
	}

	if (node->Type.starts_with("Variable.Get."))
	{
		const auto name = node->Type.substr(sizeof("Variable.Get.") - 1);
		if (const auto* variable = m_ShaderGraph.Data.FindVariable(name))
		{
			ImGui::TextWrapped("%s", LOCAL_FMT("GraphPanel.PinSummary", name, LOCAL_CSTR(NodeEditorUI::PinTypeNameKey(variable->Type))).c_str());
			const auto defaultValue = std::visit([](const auto& value) -> std::string
			{
				using Value = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<Value, std::monostate>) return {};
				else if constexpr (std::is_arithmetic_v<Value> || std::is_same_v<Value, std::string>)
					return fmt::format("{}", value);
				else return fmt::format("{}", fmt::join(value, ", "));
			}, variable->DefaultValue);
			ImGui::TextWrapped("%s: %s", LOCAL_CSTR("MaterialEditor.GraphParameterDefault"), defaultValue.c_str());
			const auto& parameters = m_Material->GetParameters();
			if (const auto found = parameters.find(name); found != parameters.end())
			{
				ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.Value"));
				ImGui::PushID("SelectedParameterValue");
				ImGui::BeginDisabled(m_IsReadOnly);
				DrawMaterialParameterValue(name, found->second);
				ImGui::EndDisabled();
				ImGui::PopID();
			}
		}
		return;
	}

	if (node->Type == "Shader.TextureSample")
	{
		ImGui::PushID("SelectedSampleBinding");
		DrawTextureSampleBinding(*node);
		ImGui::PopID();
	}

	ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.InputPins"));
	// 인스펙터·리소스 편집기와 같은 공용 속성 표(라벨 폭·여백·잘린 라벨 툴팁)를 쓴다.
	auto tableStyle = EditorUI::InspectorPropertyTableStyle();
	tableStyle.LabelWidth = (std::min)(tableStyle.LabelWidth, ImGui::GetContentRegionAvail().x * 0.4f);
	if (EditorUI::BeginPropertyTable("##NodeInputPins", tableStyle))
	{
		const auto& links = m_ShaderGraph.Data.GetLinks();
		for (const auto& pin : schema->Pins)
		{
			if (pin.Direction != Engine::EGraphPinDirection::Input) continue;

			ImGui::PushID(pin.Key.c_str());
			const auto label = pin.DisplayName.empty() ? pin.Key : LOCAL(pin.DisplayName);
			EditorUI::PropertyLabel(label.c_str(), LOCAL_CSTR(NodeEditorUI::PinTypeNameKey(pin.Type)));
			EditorUI::PropertyValue();
			const bool isConnected = std::any_of(links.begin(), links.end(),
				[&](const auto& link) { return link.To.Node == node->Id && link.To.Pin == pin.Key; });
			if (isConnected)
			{
				ImGui::AlignTextToFramePadding();
				ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_CSTR("MaterialEditor.PinConnected"));
			}
			else if (UsesDefaultUV(node->Type, pin.Key))
				ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.TextureDefaultUV"));
			else
			{
				DrawPinInspectorValue(*node, pin);
			}
			ImGui::PopID();
		}
		EditorUI::EndPropertyTable();
	}
}

void MaterialEditor::DrawPinInspectorValue(const Engine::GraphNode& node, const Engine::GraphPin& pin)
{
	// 우측 속성 표용 값 위젯: 값 열 폭을 채우고, 벡터는 인스펙터와 같은 축별 입력(좁으면 세로 배치)을 쓴다.
	// 노드 안의 작은 입력칸(DrawPinValue)은 캔버스 전용으로 그대로 둔다.
	const auto it = node.InputValues.find(pin.Key);
	const Engine::GraphValue& value = it != node.InputValues.end() ? it->second : pin.DefaultValue;
	const auto apply = [&](Engine::GraphValue next)
	{
		if (m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, std::move(next)).Succeeded())
			CommitShaderGraphEdit();
	};

	reflection::Metadata metadata;
	(void)metadata.Add("Step", 0.01);

	switch (pin.Type)
	{
	case Engine::EGraphPinType::Bool:
	{
		bool current = std::holds_alternative<bool>(value) && std::get<bool>(value);
		if (ImGui::Checkbox("##PinValue", &current)) apply(current);
		break;
	}
	case Engine::EGraphPinType::Int:
	{
		// GraphValue의 정수는 int64_t다.
		std::int64_t current = std::holds_alternative<std::int64_t>(value) ? std::get<std::int64_t>(value) : 0;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (const auto* keys = GetEnumPinLabelKeys(node.Type, pin.Key))
		{
			if (DrawEnumPinCombo("##PinValue", *keys, current)) apply(current);
			break;
		}
		const bool textureSlot = Engine::ShaderGraphCompiler::IsTextureSlotPin(node.Type, pin.Key);
		const std::int64_t minSlot = 0, maxSlot = 7; // ShaderGraphCompiler GraphTextureSlotCount - 1
		if (ImGui::DragScalar("##PinValue", ImGuiDataType_S64, &current, 1.0f,
			textureSlot ? &minSlot : nullptr, textureSlot ? &maxSlot : nullptr, nullptr,
			textureSlot ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None))
			apply(current);
		break;
	}
	case Engine::EGraphPinType::Float:
	{
		float current = std::holds_alternative<float>(value) ? std::get<float>(value) : 0.0f;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::DragFloat("##PinValue", &current, 0.01f, 0.0f, 0.0f, "%.6g")) apply(current);
		break;
	}
	case Engine::EGraphPinType::Float2:
	{
		auto current = std::holds_alternative<std::array<float, 2>>(value) ? std::get<std::array<float, 2>>(value) : std::array<float, 2>{};
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::DragFloat2("##PinValue", current.data(), 0.01f, 0.0f, 0.0f, "%.6g")) apply(current);
		break;
	}
	case Engine::EGraphPinType::Float3:
	{
		const auto stored = std::holds_alternative<std::array<float, 3>>(value) ? std::get<std::array<float, 3>>(value) : std::array<float, 3>{};
		glm::vec3 current(stored[0], stored[1], stored[2]);
		if (ReflectionPropertyDrawer::DrawVector3(metadata, current))
			apply(std::array<float, 3>{ current.x, current.y, current.z });
		break;
	}
	case Engine::EGraphPinType::Float4:
	{
		const auto stored = std::holds_alternative<std::array<float, 4>>(value) ? std::get<std::array<float, 4>>(value) : std::array<float, 4>{};
		glm::vec4 current(stored[0], stored[1], stored[2], stored[3]);
		if (ReflectionPropertyDrawer::DrawVector4(metadata, current))
			apply(std::array<float, 4>{ current.x, current.y, current.z, current.w });
		break;
	}
	case Engine::EGraphPinType::String:
	{
		std::string current = std::holds_alternative<std::string>(value) ? std::get<std::string>(value) : std::string{};
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputText("##PinValue", &current)) apply(std::move(current));
		break;
	}
	default:
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("%s", LOCAL_CSTR(NodeEditorUI::PinTypeNameKey(pin.Type)));
		break;
	}
}

void MaterialEditor::DrawShaderBuildDetails()
{
	auto& build = m_ShaderGraph.ShaderBuild;

	if (ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.ShaderDiagnostics"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (!build.Details.empty())
		{
			// 컴파일러 메시지는 공백 없는 긴 절대 경로를 포함한다. 패널 폭에서 줄바꿈하고 복사 버튼과 전체 내용 툴팁을 둔다.
			if (EditorUI::SmallIconButton("CopyDiagnostics", ICON_FA_COPY, "MaterialEditor.CopyDiagnostics"))
				ImGui::SetClipboardText(build.Details.c_str());

			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(build.Details.c_str());
			ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
			if (ImGui::IsItemHovered())
			{
				ImGui::BeginTooltip();
				ImGui::PushTextWrapPos(ImGui::GetFontSize() * 45.0f);
				ImGui::TextUnformatted(build.Details.c_str());
				ImGui::PopTextWrapPos();
				ImGui::EndTooltip();
			}
		}
		else
		{
			ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "%s", LOCAL_CSTR("GraphPanel.Valid"));
		}
	}

	if (ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.GeneratedHlsl"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		EditorUI::TextButtonOptions copyOptions;
		copyOptions.Icon = ICON_FA_COPY;
		if (EditorUI::TextButton("CopyHlsl", "MaterialEditor.CopyHlsl", copyOptions))
		{
			ImGui::SetClipboardText(build.Source.c_str());
		}
		EditorUI::TextButtonOptions genOptions;
		genOptions.Icon = ICON_FA_ARROWS_ROTATE;
		genOptions.SameLine = true;
		if (EditorUI::TextButton("RegenHlsl", "MaterialEditor.SourceGenerated", genOptions))
		{
			GenerateShaderSource();
		}

		// 읽기 전용 여러 줄 입력창: 일부를 선택해 Ctrl+C로 복사할 수 있고, 긴 줄은 가로 스크롤한다.
		ImGui::InputTextMultiline("##HlslView", &build.Source, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 16.0f),
			ImGuiInputTextFlags_ReadOnly);
	}
}

void MaterialEditor::DrawShaderDiagnostics()
{
	auto& build = m_ShaderGraph.ShaderBuild;

	if (ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.ShaderDiagnostics"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (!build.Details.empty())
		{
			if (EditorUI::SmallIconButton("CopyDiagnostics", ICON_FA_COPY, "MaterialEditor.CopyDiagnostics"))
				ImGui::SetClipboardText(build.Details.c_str());

			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
			const float wrapWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
			ImGui::TextUnformatted(build.Details.c_str());
			ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
			if (ImGui::IsItemHovered())
			{
				ImGui::BeginTooltip();
				ImGui::PushTextWrapPos(ImGui::GetFontSize() * 45.0f);
				ImGui::TextUnformatted(build.Details.c_str());
				ImGui::PopTextWrapPos();
				ImGui::EndTooltip();
			}
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 0.9f, 0.4f, 1.0f));
			ImGui::TextWrapped("%s", LOCAL_CSTR("GraphPanel.Valid"));
			ImGui::PopStyleColor();
		}
	}
}

void MaterialEditor::DrawGeneratedHlsl()
{
	auto& build = m_ShaderGraph.ShaderBuild;

	if (ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.GeneratedHlsl"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		EditorUI::TextButtonOptions copyOptions;
		copyOptions.Icon = ICON_FA_COPY;
		if (EditorUI::TextButton("CopyHlsl", "MaterialEditor.CopyHlsl", copyOptions))
		{
			ImGui::SetClipboardText(build.Source.c_str());
		}
		EditorUI::TextButtonOptions genOptions;
		genOptions.Icon = ICON_FA_ARROWS_ROTATE;
		genOptions.SameLine = true;
		if (EditorUI::TextButton("RegenHlsl", "MaterialEditor.SourceGenerated", genOptions))
		{
			GenerateShaderSource();
		}

		// 남은 하단 영역 전체를 채우도록 -FLT_MIN 지정
		ImGui::InputTextMultiline("##HlslView", &build.Source, ImVec2(-FLT_MIN, -FLT_MIN), ImGuiInputTextFlags_ReadOnly);
	}
}

bool MaterialEditor::HasLinkedShaderGraph() const
{
	return m_Material && !m_Material->GetShaderGraphPath().empty();
}

bool MaterialEditor::HasInheritedShaderGraph() const
{
	return HasLinkedShaderGraph() && !m_Material->HasShaderGraph();
}

bool MaterialEditor::CanEditShaderGraph() const
{
	return m_Material && !m_IsReadOnly && !HasInheritedShaderGraph();
}

std::filesystem::path MaterialEditor::ResolveShaderGraphPath(const std::string& storedPath) const
{
	// 피커가 돌려주는 가상 URI(Project:// 등), 프로젝트 기준 상대 경로, 이전 파일의 머티리얼 폴더 기준 상대 경로를 차례로 확인한다.
	if (storedPath.empty()) return {};
	if (PlatformPath::IsVirtualUri(storedPath))
		return PlatformPath::ResolveUri(storedPath);

	const auto projectRelative = PlatformPath::ResolveProjectRelative(storedPath);
	if (std::filesystem::exists(projectRelative)) return projectRelative;

	const auto besideMaterial = m_TargetResourcePath.parent_path() / Engine::Utf8ToPath(storedPath);
	return std::filesystem::exists(besideMaterial) ? besideMaterial : projectRelative;
}

void MaterialEditor::TryLoadLinkedShaderGraph()
{
	// 연결된 그래프를 읽기만 한다. 없는 파일을 만들거나 머티리얼 경로·셰이더를 바꾸지 않는다.
	m_InheritedGraph.reset();
	if (HasInheritedShaderGraph())
	{
		// 인스턴스: 원본 그래프를 읽어 정적 값 조합을 맞춘다(원본이 바뀐 뒤 열면 조합 셰이더를 새로 만든다).
		Engine::Graph inherited(Engine::EGraphDomain::Shader);
		const auto path = ResolveShaderGraphPath(m_Material->GetShaderGraphPath());
		if (ReflectionRegistry::IsCreated() && std::filesystem::exists(path) && Engine::LoadGraphJson(path, inherited, m_GraphRegistry,
			ReflectionRegistry::Get().GetRegistry(), ReflectionRegistry::Get().GetPropertyCodecs()).Succeeded())
		{
			ResolveSubgraphs(inherited);
			inherited.RegisterDocumentNodes(m_GraphRegistry);
			m_InheritedGraph = std::move(inherited);
			RefreshInstanceStaticVariant();
		}
		return;
	}
	if (!HasLinkedShaderGraph()) return;

	const std::string storedPath = m_Material->GetShaderGraphPath();
	const auto targetPath = ResolveShaderGraphPath(storedPath);
	if (!std::filesystem::exists(targetPath))
	{
		m_ShaderGraph.ShaderBuild.StatusKey = "MaterialEditor.ShaderGraphMissing";
		m_ShaderGraph.ShaderBuild.Details = storedPath;
		return;
	}

	if (!LoadShaderGraph(targetPath))
	{
		m_ShaderGraph.ShaderBuild.StatusKey = "MaterialEditor.ShaderGraphLoadFailed";
		m_ShaderGraph.ShaderBuild.Details = LocalizeGraphMessage(m_LastGraphDiagnostic.Message);
	}
}

bool MaterialEditor::LinkShaderGraph(const std::string& graphUri)
{
	// 고른 그래프를 먼저 불러와 보고, 셰이더 그래프로 읽혔을 때만 머티리얼에 연결한다.
	if (!CanEditShaderGraph() || graphUri.empty()) return false;

	const auto targetPath = ResolveShaderGraphPath(graphUri);
	m_ShaderGraph = {};
	m_GraphReady = false;
	if (!std::filesystem::exists(targetPath) || !LoadShaderGraph(targetPath))
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.MaterialTitle"),
			LOCAL("MaterialEditor.ShaderGraphLoadFailed"), ELogLevel::Warn, 4.0f);
		// 연결은 바꾸지 않았으므로 기존 그래프를 다시 읽는다.
		TryLoadLinkedShaderGraph();
		return false;
	}

	m_Material->SetShaderGraphPath(graphUri);
	m_History.MarkEdited();
	return true;
}

void MaterialEditor::UnlinkShaderGraph()
{
	if (!CanEditShaderGraph() || !HasLinkedShaderGraph()) return;
	m_Material->SetShaderGraphPath("");
	m_History.MarkEdited();
	m_ShaderGraph = {};
	m_GraphReady = false;
	m_LiveCompileCooldown = 0.0f;
	m_SelectedNode = 0;
	m_SelectedLink = 0;
	m_SelectedNodes.clear();
	m_SelectedLinks.clear();
}

bool MaterialEditor::DrawShaderGraphPathPicker(const std::string& current, std::string& picked, bool canEdit)
{
	return DrawInspectorAssetPathPicker(current, picked, ShaderGraphPicker, canEdit);
}

void MaterialEditor::DrawShaderGraphLinkControls()
{
	// 인스펙터의 Animator·Timeline 지정과 같은 경로 피커: 목록 선택·드래그 앤 드롭·해제를 지원한다.
	const bool canEdit = CanEditShaderGraph();
	const std::string current = m_Material ? m_Material->GetShaderGraphPath() : std::string{};
	std::string picked;
	ImGui::PushID("ShaderGraphLink");
	if (DrawInspectorAssetPathPicker(current, picked, ShaderGraphPicker, canEdit) && canEdit && picked != current)
	{
		if (picked.empty())
			UnlinkShaderGraph();
		else
			(void)LinkShaderGraph(picked);
	}

	if (!HasLinkedShaderGraph())
	{
		EditorUI::TextButtonOptions createOptions;
		createOptions.Icon = ICON_FA_PLUS;
		createOptions.Enabled = canEdit;
		createOptions.FullWidth = true;
		if (EditorUI::TextButton("CreateShaderGraph", "MaterialEditor.CreateShaderGraph", createOptions))
			CreateShaderGraphForMaterial();
	}
	ImGui::PopID();
}

void MaterialEditor::CreateShaderGraphForMaterial()
{
	// 사용자가 요청했을 때만 기본 그래프를 만들고 머티리얼에 연결한다.
	if (!m_Material || m_IsReadOnly || HasLinkedShaderGraph()) return;

	const auto targetPath = GenerateDefaultShaderGraphPath();
	if (!std::filesystem::exists(targetPath) && !CreateDefaultMaterialShaderGraph(targetPath))
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.MaterialTitle"),
			LOCAL("MaterialEditor.ShaderGraphCreateFailed"), ELogLevel::Error, 4.0f);
		return;
	}

	m_Material->SetShaderGraphPath(PlatformPath::ToProjectRelative(targetPath).string());
	m_History.MarkEdited();
	m_ShaderGraph = {};
	m_GraphReady = false;
	TryLoadLinkedShaderGraph();
}

void MaterialEditor::DrawNoShaderGraphState(float width, float height)
{
	// 그래프가 없거나 읽지 못한 머티리얼도 중앙 영역을 유지하고, 안내와 함께 기존 그래프 지정·새로 만들기를 보여 준다.
	if (ImGui::BeginChild("##MaterialCenterCanvasArea", ImVec2(width, height), ImGuiChildFlags_Borders))
	{
		const bool missing = HasLinkedShaderGraph();
		const bool inherited = HasInheritedShaderGraph();
		const auto message = LOCAL(inherited ? "MaterialEditor.GraphInherited" :
			(missing ? m_ShaderGraph.ShaderBuild.StatusKey.c_str() : "MaterialEditor.NoShaderGraph"));
		const ImVec2 avail = ImGui::GetContentRegionAvail();
		const float boxWidth = (std::min)(avail.x, ImGui::GetFontSize() * 24.0f);
		const float textHeight = ImGui::CalcTextSize(message.c_str(), nullptr, false, boxWidth).y;
		// 안내 1줄 + 피커 + 만들기 버튼 높이로 세로 중앙을 잡는다.
		const float blockHeight = textHeight + (ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y) * 2.0f;
		ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + (std::max)(0.0f, (avail.x - boxWidth) * 0.5f),
			ImGui::GetCursorPosY() + (std::max)(0.0f, (avail.y - blockHeight) * 0.5f)));

		if (ImGui::BeginChild("##ShaderGraphLinkBox", ImVec2(boxWidth, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled("%s", message.c_str());
			ImGui::PopTextWrapPos();
			if (missing && !m_ShaderGraph.ShaderBuild.Details.empty() && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", m_ShaderGraph.ShaderBuild.Details.c_str());
			ImGui::Spacing();
			if (!inherited) DrawShaderGraphLinkControls();
		}
		ImGui::EndChild();
	}
	ImGui::EndChild();
}

bool MaterialEditor::LoadShaderGraph(const std::filesystem::path& path)
{
	if (m_ShaderGraph.LoadedPath == path && m_GraphReady) return true;

	if (!ReflectionRegistry::IsCreated()) return false;
	const auto& reflection = ReflectionRegistry::Get();

	Engine::Graph candidate(Engine::EGraphDomain::Shader);
	const auto result = Engine::LoadGraphJson(path, candidate, m_GraphRegistry,
		reflection.GetRegistry(), reflection.GetPropertyCodecs());

	if (!result.Succeeded())
	{
		m_LastGraphDiagnostic = result.GraphError;
		EDITOR_LOG_ERROR("Failed to load shader graph {}: {}", path.string(), result.GraphError.Message);
		return false;
	}

	m_ShaderGraph.Data = std::move(candidate);
	m_AovPreviewNode = 0;
	ResolveSubgraphs(m_ShaderGraph.Data);
	// 참조 문서가 등록한 Subgraph.Input·Output 정의를 이 문서 것으로 되돌린다.
	m_ShaderGraph.Data.RegisterDocumentNodes(m_GraphRegistry);
	m_ShaderGraph.FilePath = path;
	m_ShaderGraph.LoadedPath = path;
	m_GraphReady = true;
	m_NeedsNavigateToContent = true;
	// ── 그래프 로드 성공 시 노드 핀 값들을 머티리얼 파라미터로 자동 동기화 ──
	SyncParametersFromGraph();
	InvalidateShaderBuild();
	GenerateShaderSource();
	return true;
}

bool MaterialEditor::SaveShaderGraph()
{
	if (HasInheritedShaderGraph() || !m_GraphReady || m_ShaderGraph.FilePath.empty()) return true;

	if (!ReflectionRegistry::IsCreated()) return false;
	const auto& reflection = ReflectionRegistry::Get();

	const auto result = Engine::SaveGraphJson(m_ShaderGraph.FilePath, m_ShaderGraph.Data, m_GraphRegistry,
		reflection.GetRegistry(), reflection.GetPropertyCodecs());

	if (result.Succeeded()) return true;

	const auto detail = result.SystemError ? result.SystemError.message() :
		(!result.GraphError.Succeeded() ? LocalizeGraphMessage(result.GraphError.Message) : result.ArchiveError.Field);
	EDITOR_LOG_ERROR("Graph save failed: path={}, stage={}, archive={}, field={}, node={}, pin={}, link={}, system={}, detail={}",
		m_ShaderGraph.FilePath.string(), static_cast<int>(result.Stage), static_cast<int>(result.ArchiveError.Code),
		result.ArchiveError.Field, result.GraphError.Node, result.GraphError.Pin, result.GraphError.Link,
		result.SystemError.value(), detail);
	m_ShaderGraph.ShaderBuild.Details = detail.empty() ?
		LOCAL_FMT("MaterialEditor.GraphSaveStage", static_cast<int>(result.Stage), static_cast<int>(result.ArchiveError.Code)) : detail;
	return false;
}

std::filesystem::path MaterialEditor::GenerateDefaultShaderGraphPath() const
{
	std::string baseName = "NewMaterial";
	if (m_Material && !m_TargetResourcePath.empty())
	{
		baseName = m_TargetResourcePath.stem().string();
		for (const std::string_view suffix : { ".bammatinst", ".bammat" })
		{
			if (baseName.size() > suffix.size() && baseName.ends_with(suffix))
			{
				baseName = baseName.substr(0, baseName.size() - suffix.size());
				break;
			}
		}
	}
	const std::string filename = baseName + ".bamgraph.json";
	return PlatformPath::ResolveProjectRelative(std::filesystem::path("Assets/Shaders/Graphs") / filename);
}

bool MaterialEditor::CreateDefaultMaterialShaderGraph(const std::filesystem::path& path) const
{
	try
	{
		std::filesystem::create_directories(path.parent_path());
		return AssetFactory::SaveDefaultShaderGraph(path, IsTerrainDomain());
	}
	catch (const std::exception& e)
	{
		EDITOR_LOG_ERROR("Failed to create default shader graph: {}", e.what());
		return false;
	}
}

void MaterialEditor::SaveTarget()
{
	if (m_Material && m_Material->HasBundleReferences())
	{
		const auto path = Engine::Unicode::WideToUtf8(m_TargetResourcePath.wstring());
		EDITOR_LOG_ERROR("Material save rejected: bundle reference preservation is not supported yet, path=\"{}\"", path);
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL_FMT("Notification.SaveFailed", path), ELogLevel::Error);
		return;
	}
	if (!CommitDocumentEdit()) return;
	if (!m_Material || m_IsReadOnly) return;
	// 출력 미리보기 셰이더가 머티리얼에 저장되지 않도록 표면 셰이더로 되돌린다.
	if (m_AovPreviewNode != 0)
	{
		m_AovPreviewNode = 0;
		LiveHotReloadShader();
	}
	// 이번 세션에 컴파일해 묶은 셰이더가 아니면(디스크에서 읽은 예전 컴파일 결과) 지금 그래프로 다시 컴파일한 뒤 내보낸다.
	else if (CanEditShaderGraph() && HasLinkedShaderGraph() && m_Material->GetPixelShaderHandle().Get() != m_LivePixelShader.Get())
	{
		LiveHotReloadShader();
		if (m_Material->GetPixelShaderHandle().Get() != m_LivePixelShader.Get())
			EDITOR_LOG_WARN("Material graph did not compile; saving the previously compiled shader: {}", m_TargetResourcePath.string());
	}

	if (!SaveShaderGraph())
	{
		NotificationManager::Get().AddNotification(GetDisplayName(),
			LOCAL_FMT("MaterialEditor.GraphSaveFailedDetail", m_ShaderGraph.FilePath.string(), m_ShaderGraph.ShaderBuild.Details),
			ELogLevel::Error);
		return;
	}

	// 그래프 셰이더는 Temp(지워도 되는 폴더)가 아닌 머티리얼 루트의 Shader/bin에 두고 그 URI를 저장한다(패키징·참조 검사 대상).
	std::vector<std::filesystem::path> publishedShaders;
	if (!PublishGraphShaders(publishedShaders))
	{
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL_FMT("Notification.SaveFailed", m_TargetResourcePath.string()),
			ELogLevel::Error);
		return;
	}

	auto& manager = Engine::ResourceManager::Get();
	const std::string path = m_TargetResourcePath.string();
	const EResult result = path.ends_with(".json")
		? manager.SaveToJsonFile(m_Material, m_TargetResourcePath.wstring())
		: manager.SaveToBinaryFile(m_Material, m_TargetResourcePath.wstring());

	if (result != EResult::Success)
	{
		EDITOR_LOG_ERROR("Failed to save material: {}", path);
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL_FMT("Notification.SaveFailed", path), ELogLevel::Error);
		return;
	}

	RemoveStalePublishedShaders(publishedShaders);
	m_MissingResources.clear();
	m_History.MarkSaved();
	if (AssetCache::IsCreated())
		AssetCache::Get().RequestInvalidate(m_TargetResourcePath);
	EDITOR_LOG_INFO("Material saved: {}", path);
}

bool MaterialEditor::CanCreateMaterialInstance() const
{
	return m_Open && m_Material && !IsAsyncLoading() && !m_TargetResourcePath.empty() &&
		dynamic_cast<const Engine::Material*>(m_Material) != nullptr;
}

void MaterialEditor::CreateMaterialInstance()
{
	if (!CanCreateMaterialInstance())
		return;

	const std::wstring baseStem = Editor::AssetFactory::StripCompoundExtension(m_TargetResourcePath) + L"_Inst";
	const std::filesystem::path targetDir = Editor::AssetFactory::ResolveWritableDirectory(m_TargetResourcePath, L"Material");
	const auto instPath = Editor::AssetFactory::CreateMaterialInstanceFile(targetDir, m_TargetResourcePath.wstring(), baseStem);
	if (!instPath)
	{
		NotificationManager::Get().AddNotification(GetDisplayName(),
			LOCAL("MaterialEditor.CreateInstanceFailed"), ELogLevel::Error);
		return;
	}

	if (AssetCache::IsCreated())
		AssetCache::Get().RequestInvalidate(*instPath);
	EDITOR_LOG_INFO("Created Material Instance (JSON): {}", Engine::Unicode::WideToUtf8(instPath->wstring()));
	NotificationManager::Get().AddNotification(LOCAL("Notification.InstanceCreated"),
		Engine::Unicode::WideToUtf8(instPath->filename().wstring()), ELogLevel::Info, 3.0f);
	const std::filesystem::path openTarget = *instPath;
	RunWithDiscardConfirmation([this, openTarget] { AsyncResourceOpenService::Get().RequestOpen(this, openTarget); }, true);
}

std::optional<MaterialEditor::DocumentSnapshot> MaterialEditor::CaptureDocument() const
{
	archive::JsonArchive ar;
	DocumentSnapshot snapshot;
	if (!m_Material || !m_Material->WriteArchive(ar) || !ar.ToJson(snapshot.MaterialJson)) return std::nullopt;
	snapshot.HasGraph = m_GraphReady;
	if (m_GraphReady)
	{
		snapshot.GraphFilePath = m_ShaderGraph.FilePath;
		snapshot.GraphData = m_ShaderGraph.Data;
	}
	return snapshot;
}

bool MaterialEditor::PrepareAssetPathRelocation(AssetPathRelocation& relocation)
{
	if (!PrepareTargetPathRelocation(relocation)) return false;
	if (m_Material)
	{
		relocation.AfterCommit([this] {
			if (auto snapshot = CaptureDocument()) m_History.Reset(std::move(*snapshot));
			else m_History.Clear();
		});
	}
	return true;
}

bool MaterialEditor::CommitDocumentEdit()
{
	if (!m_History.HasPendingEdit()) return true;
	auto snapshot = CaptureDocument();
	return snapshot && m_History.Record(std::move(*snapshot),
		[this](const auto& value) { return ApplyDocumentSnapshot(value); }, LOCAL("History.Command.EditProperty"));
}

bool MaterialEditor::ApplyDocumentSnapshot(const DocumentSnapshot& snapshot)
{
	if (!m_Material) return false;
	archive::JsonArchive ar;
	archive::JsonArchive previous;
	if (!ar.Parse(snapshot.MaterialJson) || !m_Material->WriteArchive(previous)) return false;
	if (!m_Material->ReadArchive(ar))
	{
		(void)m_Material->ReadArchive(previous);
		return false;
	}

	if (snapshot.HasGraph)
	{
		m_ShaderGraph.Data = snapshot.GraphData;
		m_ShaderGraph.Data.RegisterDocumentNodes(m_GraphRegistry);
		m_ShaderGraph.FilePath = snapshot.GraphFilePath;
		m_ShaderGraph.LoadedPath = snapshot.GraphFilePath;
		m_GraphReady = true;
		// 캔버스는 매 프레임 노드 위치를 문서로 다시 읽어 가므로(ReserveEditorIds) 되돌린 위치를 캔버스에도 적용한다.
		if (m_ShaderGraph.Context)
		{
			const GraphCommon::GraphCanvasScope restore(m_ShaderGraph.Context);
			for (const auto& node : m_ShaderGraph.Data.GetNodes())
				ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(node.Id), ImVec2(node.PositionX, node.PositionY));
		}
		InvalidateShaderBuild();
		if (m_AutoCompileEnabled) m_LiveCompileCooldown = 0.05f;
	}
	else
	{
		m_ShaderGraph = {};
		m_GraphReady = false;
		m_LiveCompileCooldown = 0.0f;
	}

	m_SelectedNode = 0;
	m_SelectedLink = 0;
	m_SelectedNodes.clear();
	m_SelectedLinks.clear();
	m_Material->IncreaseVersion();
	m_PreviewDirtyTimer = 0.2f;
	return true;
}

bool MaterialEditor::CommitShaderGraphEdit()
{
	InvalidateShaderBuild();

	// 그래프 변경을 머티리얼 파라미터에 먼저 반영한 뒤 단일 통합 스냅샷으로 기록한다.
	SyncParametersFromGraph();
	if (m_Material)
	{
		m_Material->IncreaseVersion();
		m_PreviewDirtyTimer = 0.2f;
	}

	// 자동 컴파일 활성화 시 0.25초 쿨다운 시작
	if (m_AutoCompileEnabled)
	{
		m_LiveCompileCooldown = 0.25f;
	}

	m_History.MarkEdited();
	// 슬라이더/드래그 중에는 제스처 종료 시 DrawCustomContent()에서 1회로 묶어 기록하고,
	// 노드 추가/삭제/연결 같은 단발성 액션은 즉시 통합 스냅샷을 기록한다.
	if (!IsHistoryGestureActive())
		return CommitDocumentEdit();
	return true;
}

bool MaterialEditor::CanUndoDocument() const
{
	return CanSaveDocument() && m_History.CanUndo() && (!m_History.HasPendingEdit() || !IsHistoryGestureActive());
}

bool MaterialEditor::CanRedoDocument() const
{
	return CanSaveDocument() && m_History.CanRedo();
}

void MaterialEditor::UndoDocument()
{
	if (CanUndoDocument() && CommitDocumentEdit())
		m_History.Undo();
}

void MaterialEditor::RedoDocument()
{
	if (CanRedoDocument())
		m_History.Redo();
}

void MaterialEditor::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);
	workspace.SetSplitter("Material.LeftPaneWidth", m_LeftPaneWidth);
	workspace.SetSplitter("Material.PreviewHeight", m_PreviewHeight);
	workspace.SetSplitter("Material.RightPaneWidth", m_RightPaneWidth);
	workspace.SetSplitter("Material.RightNodePropsHeight", m_RightNodePropsHeight);
	workspace.SetSplitter("Material.RightDiagnosticsHeight", m_RightDiagnosticsHeight);
}

void MaterialEditor::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	m_LeftPaneWidth = workspace.GetSplitter("Material.LeftPaneWidth", 320.0f);
	m_PreviewHeight = workspace.GetSplitter("Material.PreviewHeight", 280.0f);
	m_RightPaneWidth = workspace.GetSplitter("Material.RightPaneWidth", 300.0f);
	m_RightNodePropsHeight = workspace.GetSplitter("Material.RightNodePropsHeight", 300.0f);
	m_RightDiagnosticsHeight = workspace.GetSplitter("Material.RightDiagnosticsHeight", 150.0f);
}

void MaterialEditor::AlignNodes(char direction) { if (!IsAsyncLoading()) AlignSelectedNodes(direction); }
void MaterialEditor::DuplicateSelectedNodes() { if (!IsAsyncLoading()) DuplicateSelection(); }
void MaterialEditor::CreateCommentBox() { if (!IsAsyncLoading()) CreateCommentBoxFromSelection(); }

void MaterialEditor::SyncParametersFromGraph()
{
	if (!CanEditShaderGraph() || !m_GraphReady) return;

	const auto texDescriptors = Engine::ShaderGraphCompiler::CollectTextureDescriptors(m_ShaderGraph.Data);
	m_Material->SyncTextureBindings(texDescriptors);

	// 선언의 기본값은 아직 런타임 값이 없는 변수에만 적용한다.
	const auto& curParams = m_Material->GetParameters();
	const auto hasParam = [&](const std::string& name) {
		const std::string lower = Engine::ToLowerStr(name);
		return std::any_of(curParams.begin(), curParams.end(), [&](const auto& pair) {
			return Engine::ToLowerStr(pair.first) == lower;
			});
		};

	// 그래프에 선언된 사용자 정의 변수(GraphVariable)도 머티리얼 파라미터로 자동 노출
	for (const auto& var : m_ShaderGraph.Data.GetVariables())
	{
		// 정적 값은 그래프가 원본이므로 머티리얼 쪽은 항상 그래프 값을 따른다.
		if (var.Static && std::holds_alternative<bool>(var.DefaultValue))
		{
			m_Material->SetBool(var.Name, std::get<bool>(var.DefaultValue));
			continue;
		}
		if (hasParam(var.Name)) continue;

		if (var.Type == Engine::EGraphPinType::Float && std::holds_alternative<float>(var.DefaultValue))
			m_Material->AddFloat(var.Name, std::get<float>(var.DefaultValue));
		else if (var.Type == Engine::EGraphPinType::Float2 && std::holds_alternative<std::array<float, 2>>(var.DefaultValue))
		{
			const auto arr = std::get<std::array<float, 2>>(var.DefaultValue);
			m_Material->AddFloat2(var.Name, Engine::vec2(arr[0], arr[1]));
		}
		else if (var.Type == Engine::EGraphPinType::Float3 && std::holds_alternative<std::array<float, 3>>(var.DefaultValue))
		{
			const auto arr = std::get<std::array<float, 3>>(var.DefaultValue);
			m_Material->AddFloat3(var.Name, Engine::vec3(arr[0], arr[1], arr[2]));
		}
		else if (var.Type == Engine::EGraphPinType::Float4 && std::holds_alternative<std::array<float, 4>>(var.DefaultValue))
		{
			const auto arr = std::get<std::array<float, 4>>(var.DefaultValue);
			m_Material->AddFloat4(var.Name, Engine::vec4(arr[0], arr[1], arr[2], arr[3]));
		}
		else if (var.Type == Engine::EGraphPinType::Int && std::holds_alternative<std::int64_t>(var.DefaultValue))
			m_Material->AddInt(var.Name, static_cast<int32>(std::get<std::int64_t>(var.DefaultValue)));
		else if (var.Type == Engine::EGraphPinType::Bool && std::holds_alternative<bool>(var.DefaultValue))
			m_Material->AddBool(var.Name, std::get<bool>(var.DefaultValue));
	}

	// 마스터 노드(Shader.MaterialOutput·SurfaceOutput) 탐색
	const Engine::GraphNode* masterNode = FindSurfaceOutputNode(m_ShaderGraph.Data);
	if (!masterNode) return;

	const auto* schema = m_GraphRegistry.Find(masterNode->Type);
	if (!schema) return;

	const auto links = m_ShaderGraph.Data.GetLinks();
	const auto hasLink = [&](const std::string& pin) {
		return std::any_of(links.begin(), links.end(), [&](const Engine::GraphLink& link) {
			return link.To.Node == masterNode->Id && link.To.Pin == pin;
			});
		};

	// 마스터 노드의 입력 핀 순회 (링크가 연결되지 않은 핀의 값을 머티리얼 파라미터로 동기화)
	for (const auto& pin : schema->Pins)
	{
		if (pin.Direction != Engine::EGraphPinDirection::Input) continue;
		if (pin.Key == "worldPositionOffset" || pin.Key == "customUV0" || pin.Key == "customUV1") continue;
		if (hasLink(pin.Key)) continue; // 노드 링크 연결이 있으면 그래프 연산식이 우선

		const auto it = masterNode->InputValues.find(pin.Key);
		const Engine::GraphValue& graphVal = (it != masterNode->InputValues.end()) ? it->second : pin.DefaultValue;

		if (std::holds_alternative<float>(graphVal))
		{
			m_Material->SetFloat(pin.Key, std::get<float>(graphVal));
		}
		else if (std::holds_alternative<std::array<float, 3>>(graphVal))
		{
			const auto arr = std::get<std::array<float, 3>>(graphVal);
			m_Material->SetFloat3(pin.Key, Engine::vec3(arr[0], arr[1], arr[2]));
		}
		else if (std::holds_alternative<std::array<float, 4>>(graphVal))
		{
			const auto arr = std::get<std::array<float, 4>>(graphVal);
			m_Material->SetFloat4(pin.Key, Engine::vec4(arr[0], arr[1], arr[2], arr[3]));
		}
	}


	if (!hasParam("baseColor")) m_Material->SetFloat4("baseColor", Engine::vec4(1.0f));
	if (!hasParam("roughness")) m_Material->SetFloat("roughness", 0.5f);
	if (!hasParam("metallic")) m_Material->SetFloat("metallic", 0.0f);
	if (!hasParam("emissive")) m_Material->SetFloat3("emissive", Engine::vec3(0.0f));
}

void MaterialEditor::SyncGraphFromParameter(const std::string& name, const void* data, Engine::EMaterialParameterType type)
{
	if (!CanEditShaderGraph() || !m_GraphReady || !data || m_ShaderGraph.Data.FindVariable(name)) return;

	if (const auto* surfaceOutput = FindSurfaceOutputNode(m_ShaderGraph.Data))
	{
		const auto& node = *surfaceOutput;
		{
			const std::string lower = Engine::ToLowerStr(name);
			const auto* schema = m_GraphRegistry.Find(node.Type);
			if (!schema) return;

			for (const auto& pin : schema->Pins)
			{
				if (pin.Direction != Engine::EGraphPinDirection::Input) continue;
				if (Engine::ToLowerStr(pin.Key) == lower)
				{
					Engine::GraphValue nextVal;
					if (type == Engine::EMaterialParameterType::Float)
					{
						nextVal = *reinterpret_cast<const float*>(data);
					}
					else if (type == Engine::EMaterialParameterType::Float3)
					{
						const auto v = *reinterpret_cast<const Engine::vec3*>(data);
						nextVal = std::array<float, 3>{ v.x, v.y, v.z };
					}
					else if (type == Engine::EMaterialParameterType::Float4)
					{
						const auto v = *reinterpret_cast<const Engine::vec4*>(data);
						nextVal = std::array<float, 4>{ v.x, v.y, v.z, v.w };
					}

					// 공식 API인 SetInputValue를 통해 안전하게 핀 값 수정
					(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, pin.Key }, std::move(nextVal));
					break;
				}
			}
		}
	}
}
