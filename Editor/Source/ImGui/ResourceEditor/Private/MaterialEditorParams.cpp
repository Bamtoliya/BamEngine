#include "MaterialEditorInternal.h"

void MaterialEditor::DrawShaderSettings()
{
	if (!ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.ShaderSettings"), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const bool readOnly = m_IsReadOnly || !m_Material;
	ImGui::BeginDisabled(readOnly);

	// ── 셰이더 그래프 연결: 인스펙터와 같은 경로 피커로 지정·해제하고, 없으면 새로 만든다 ──
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(LOCAL_CSTR("MaterialEditor.ShaderGraphPath"));
	DrawShaderGraphLinkControls();

	const float availWidth = ImGui::GetContentRegionAvail().x;

	// ── 기본 셰이더 (2열 프로퍼티 테이블: 좌측 라벨, 우측 리소스 피커) ──
	ImGui::Separator();
	ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.DefaultShaders"));

	auto defaultPropsStyle = EditorUI::InspectorPropertyTableStyle();
	defaultPropsStyle.LabelWidth = std::clamp(availWidth * 0.40f, 100.0f, 135.0f);

	if (EditorUI::BeginPropertyTable("##DefaultShadersProps", defaultPropsStyle))
	{
		EditorUI::PropertyRow("MaterialEditor.DefaultVS");
		auto vsHandle = m_Material->GetVertexShaderHandle();
		if (Editor::DrawInspectorResourcePicker(vsHandle, !readOnly) && !readOnly)
		{
			m_Material->SetVertexShaderHandle(vsHandle);
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}

		EditorUI::PropertyRow("MaterialEditor.DefaultPS");
		auto psHandle = m_Material->GetPixelShaderHandle();
		if (Editor::DrawInspectorResourcePicker(psHandle, !readOnly) && !readOnly)
		{
			m_Material->SetPixelShaderHandle(psHandle);
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}

		EditorUI::EndPropertyTable();
	}

	// ── 패스별 셰이더 목록 & 컨트롤 ──
	ImGui::Separator();
	ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.PassSpecificShaders"));

	// 상단 컨트롤: 패스 종류 선택 및 [+ 추가] 버튼
	constexpr const char* const passKeys[] = {
		"MaterialOption.Custom", "MaterialOption.Geometry", "MaterialOption.Lighting", "MaterialOption.Shadow",
		"MaterialOption.Forward", "MaterialOption.ForwardTransparent", "MaterialOption.PostProcess",
		"MaterialOption.UI", "MaterialOption.Distortion"
	};
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
	LocalizedCombo("##NewPassTypeCombo", &m_NewPassTypeIndex, passKeys);
	ImGui::SameLine();
	if (ImGui::Button(("+ " + LOCAL("MaterialEditor.AddPassShader")).c_str()))
	{
		auto passType = static_cast<Engine::ERenderPassType>(m_NewPassTypeIndex);
		if (!m_Material->HasPassShader(passType))
		{
			if (!m_Material->HasPassShader(passType))
				m_Material->SetPassShader(passType, {}, {});
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
	}

	// 패스 셰이더 목록: 항목별 카드 테이블로 묶어서 표시
	// Row 0: | [PassName] (좌측)               | (공백)            [휴지통] |
	// Row 1: | 정점 셰이더                     | 리소스 피커                |
	// Row 2: | 픽셀 셰이더                     | 리소스 피커                |
	const auto& passes = m_Material->GetPassShaders();
	int passToRemove = -1;

	if (!passes.empty())
	{
		auto passPropsStyle = EditorUI::InspectorPropertyTableStyle();
		passPropsStyle.LabelWidth = std::clamp(availWidth * 0.40f, 100.0f, 135.0f);

		for (size_t i = 0; i < passes.size(); ++i)
		{
			const auto& entry = passes[i];
			ImGui::PushID(static_cast<int>(entry.passType));

			int pIdx = static_cast<int>(entry.passType);
			const auto passName = LOCAL(pIdx >= 0 && pIdx < IM_ARRAYSIZE(passKeys) ? passKeys[pIdx] : "MaterialOption.Unknown");

			ImGui::Spacing();

			// ── 패스 카드 헤더: 좌측 [PassName] + 우측 끝 [휴지통] ──
			ImGui::AlignTextToFramePadding();
			ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "[%s]", passName.c_str());
			const bool generated = IsGraphShader(entry.vertexShader) && IsGraphShader(entry.pixelShader);

			const ImGuiStyle& style = ImGui::GetStyle();
			const float btnWidth = (std::max)(ImGui::GetFrameHeight(),
				ImGui::CalcTextSize(ICON_FA_TRASH).x + style.FramePadding.x * 2.0f);
			const float rightMargin = style.ItemInnerSpacing.x;
			ImGui::SameLine();
			const float remaining = ImGui::GetContentRegionAvail().x;
			const float offsetX = remaining - btnWidth - rightMargin;
			if (offsetX > 0.0f)
				ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offsetX);

			EditorUI::IconButtonOptions delOpt;
			delOpt.Compact = true;
			delOpt.NoWrap = true;
			if (EditorUI::IconButton("DelPass", ICON_FA_TRASH, "MaterialEditor.DeletePassShader", delOpt))
			{
				passToRemove = static_cast<int>(entry.passType);
			}
			ImGui::TextWrapped("%s", LOCAL_CSTR(generated ? "MaterialEditor.GraphPassGenerated" : "MaterialEditor.GraphPassManual"));

			// ── 패스 셰이더 프로퍼티 테이블 ──
			if (EditorUI::BeginPropertyTable("##PassShaderProps", passPropsStyle))
			{

				// 정점 셰이더 행
				EditorUI::PropertyRow("MaterialEditor.VertexShader");
				auto vs = entry.vertexShader;
				if (Editor::DrawInspectorResourcePicker(vs, !readOnly && !generated) && !readOnly && !generated)
				{
					m_Material->SetPassShader(entry.passType, vs, entry.pixelShader);
					m_Material->IncreaseVersion();
					m_History.MarkEdited();
					m_PreviewDirtyTimer = 0.2f;
				}

				// 픽셀 셰이더 행
				EditorUI::PropertyRow("MaterialEditor.PixelShader");
				auto ps = entry.pixelShader;
				if (Editor::DrawInspectorResourcePicker(ps, !readOnly && !generated) && !readOnly && !generated)
				{
					m_Material->SetPassShader(entry.passType, entry.vertexShader, ps);
					m_Material->IncreaseVersion();
					m_History.MarkEdited();
					m_PreviewDirtyTimer = 0.2f;
				}

				EditorUI::EndPropertyTable();
			}

			ImGui::Spacing();
			ImGui::PopID();
		}

		if (passToRemove >= 0)
		{
			const auto pass = static_cast<Engine::ERenderPassType>(passToRemove);
			m_Material->RemovePassShader(pass);
			if (pass == m_Material->GetPrimaryPassType())
			{
				if (IsGraphShader(m_Material->GetVertexShaderHandle())) m_Material->SetVertexShaderHandle({});
				if (IsGraphShader(m_Material->GetPixelShaderHandle())) m_Material->SetPixelShaderHandle({});
			}
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
	}

	ImGui::EndDisabled();
}

std::vector<Engine::MaterialTextureBinding> MaterialEditor::GetEffectiveTextureBindings() const
{
	auto bindings = m_Material->GetTextureBindings();
	const auto* instance = dynamic_cast<const Engine::MaterialInstance*>(m_Material);
	const auto* base = instance ? instance->GetBaseMaterial() : nullptr;
	if (base)
	{
		for (const auto& binding : base->GetTextureBindings())
		{
			if (!m_Material->HasTextureBindingBySlot(binding.slot) &&
				(binding.name.empty() || !m_Material->HasTextureBinding(binding.name)))
				bindings.push_back(binding);
		}
	}
	const auto reflected = Engine::ReflectMaterialShaders(*m_Material);
	for (const auto& texSlot : reflected.textureSlots)
	{
		const bool alreadyPresent = std::ranges::any_of(bindings,
			[&](const auto& b) { return b.slot == texSlot.slot; });
		if (alreadyPresent) continue;
		Engine::MaterialTextureBinding placeholder;
		placeholder.slot = texSlot.slot;
		placeholder.name = texSlot.name;
		bindings.push_back(std::move(placeholder));
	}
	std::sort(bindings.begin(), bindings.end(),
		[](const auto& a, const auto& b) { return a.slot < b.slot; });
	return bindings;
}

void MaterialEditor::DrawTextureBindingPicker(const Engine::MaterialTextureBinding& binding)
{
	auto texture = binding.texture;
	if (!Editor::DrawInspectorResourcePicker(texture, !m_IsReadOnly, true) || m_IsReadOnly) return;

	auto name = binding.name;
	if (name.empty())
	{
		const auto stem = "TextureSlot" + std::to_string(binding.slot);
		name = stem;
		const auto bindings = GetEffectiveTextureBindings();
		for (unsigned suffix = 1; std::ranges::any_of(bindings,
			[&](const auto& other) { return other.slot != binding.slot && other.name == name; }); ++suffix)
			name = stem + "_" + std::to_string(suffix);
	}
	const bool hadLocalBinding = m_Material->HasTextureBindingBySlot(binding.slot);
	m_Material->SetTextureBinding(name, binding.slot, texture);
	if (!hadLocalBinding && binding.hasCustomSampler)
		m_Material->SetSamplerDescBySlot(binding.slot, binding.samplerDesc);
	if (CanEditShaderGraph() && m_GraphReady)
	{
		const std::string texUri = (texture.IsValid() && texture.Get())
			? Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToProjectRelative(texture.Get()->GetKey()).wstring())
			: std::string{};
		for (const auto& node : m_ShaderGraph.Data.GetNodes())
		{
			if (node.Type != "Shader.TextureSample") continue;
			const auto itSlot = node.InputValues.find("slot");
			const std::int64_t nodeSlot = (itSlot != node.InputValues.end() && std::holds_alternative<std::int64_t>(itSlot->second))
				? std::get<std::int64_t>(itSlot->second) : 0;
			if (nodeSlot == static_cast<std::int64_t>(binding.slot))
				(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, "defaultTexture" }, texUri);
		}
	}
	m_Material->IncreaseVersion();
	m_History.MarkEdited();
	m_PreviewDirtyTimer = 0.2f;
}

std::optional<Engine::MaterialTextureBinding> MaterialEditor::GetTextureSampleBinding(const Engine::GraphNode& node) const
{
	const auto stored = node.InputValues.find("slot");
	const auto* value = stored == node.InputValues.end() ? nullptr : std::get_if<std::int64_t>(&stored->second);
	const auto slot = value ? *value : 0;
	if (!m_Material || slot < 0 || slot > 7) return std::nullopt;

	const auto nameStored = node.InputValues.find("name");
	const auto* nameVal = nameStored == node.InputValues.end() ? nullptr : std::get_if<std::string>(&nameStored->second);

	const auto& local = m_Material->GetTextureBindings();
	const auto key = static_cast<uint32>(slot);
	const auto found = std::ranges::find(local, key, &Engine::MaterialTextureBinding::slot);
	if (found != local.end())
	{
		auto binding = *found;
		if (binding.name.empty() && nameVal && !nameVal->empty())
			binding.name = *nameVal;
		return binding;
	}
	const auto* instance = dynamic_cast<const Engine::MaterialInstance*>(m_Material);
	const auto* base = instance ? instance->GetBaseMaterial() : nullptr;
	if (base)
	{
		const auto& bindings = base->GetTextureBindings();
		const auto inherited = std::ranges::find(bindings, key, &Engine::MaterialTextureBinding::slot);
		if (inherited != bindings.end() && (inherited->name.empty() || !m_Material->HasTextureBinding(inherited->name)))
		{
			auto binding = *inherited;
			if (binding.name.empty() && nameVal && !nameVal->empty())
				binding.name = *nameVal;
			return binding;
		}
	}
	Engine::MaterialTextureBinding binding{};
	binding.slot = key;
	if (nameVal && !nameVal->empty())
		binding.name = *nameVal;
	return binding;
}

void MaterialEditor::DrawTextureSampleBinding(const Engine::GraphNode& node)
{
	const auto binding = GetTextureSampleBinding(node);
	if (!binding) return;
	const auto name = binding->name.empty() ? LOCAL("MaterialEditor.TextureBindingEmpty") : binding->name;
	ImGui::TextWrapped("%s", LOCAL_FMT("MaterialEditor.TextureBindingSlot", binding->slot, name).c_str());
	if (!binding->name.empty() && !m_Material->HasTextureBindingBySlot(binding->slot))
		ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.BindingInherited"));
	DrawTextureBindingPicker(*binding);
}

void MaterialEditor::DrawTextureSampleThumbnail(const Engine::GraphNode& node) const
{
	const auto binding = GetTextureSampleBinding(node);
	const auto visual = Editor::Detail::GetResourceFieldThumbnail(binding ? binding->texture.Get() : nullptr);
	const auto id = visual.Texture ? Editor::Detail::GetResourcePickerTextureID(visual.Texture) : ImTextureID{};
	const float side = ImGui::GetFontSize() * 5.0f;
	const auto start = ImGui::GetCursorScreenPos();
	auto* drawList = ImGui::GetWindowDrawList();
	drawList->AddRectFilled(start, ImVec2(start.x + side, start.y + side),
		ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);
	if (id != ImTextureID{} && visual.Texture->GetWidth() && visual.Texture->GetHeight())
	{
		const auto width = static_cast<float>(visual.Texture->GetWidth());
		const auto height = static_cast<float>(visual.Texture->GetHeight());
		const float scale = side / (std::max)(width, height);
		const ImVec2 size(width * scale, height * scale);
		const ImVec2 min(start.x + (side - size.x) * 0.5f, start.y + (side - size.y) * 0.5f);
		drawList->AddImage(id, min, ImVec2(min.x + size.x, min.y + size.y), visual.UV0, visual.UV1);
	}
	else
	{
		EditorUI::DrawCenteredGlyph(drawList, start, ImVec2(start.x + side, start.y + side),
			ICON_FA_IMAGE, ImGui::GetColorU32(ImGuiCol_TextDisabled));
	}
	ImGui::Dummy(ImVec2(side, side));
}

void MaterialEditor::DrawTextureBindings()
{
	if (!ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.TextureBindings"), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const bool readOnly = m_IsReadOnly || !m_Material;
	ImGui::BeginDisabled(readOnly);

	// 상단 컨트롤: 표준 Lit 슬롯 프리셋 + 슬롯 번호 + 바인딩 이름 + [+ 바인딩 추가]
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
	if (ImGui::BeginCombo("##SlotPreset", LOCAL_CSTR("MaterialEditor.SlotPreset")))
	{
		for (const uint32 slot : { 0u, 1u, 2u, 3u, 4u, 7u, 8u, 9u, 10u })
		{
			const std::string label = std::to_string(slot) + " " + Editor::GetMaterialBindingName(slot);
			if (ImGui::Selectable(label.c_str()))
			{
				m_NewTextureSlotNumber = static_cast<int>(slot);
				strncpy_s(m_NewTextureSlotName, Editor::GetMaterialBindingName(slot), _TRUNCATE);
			}
		}
		ImGui::EndCombo();
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.5f);
	ImGui::InputInt("##NewSlotNum", &m_NewTextureSlotNumber, 0, 0);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
	ImGui::InputTextWithHint("##NewSlotName", LOCAL_CSTR("MaterialEditor.SlotNameHint"), m_NewTextureSlotName, sizeof(m_NewTextureSlotName));
	ImGui::SameLine();
	if (ImGui::Button(("+ " + LOCAL("MaterialEditor.AddBinding")).c_str()))
	{
		const auto current = GetEffectiveTextureBindings();
		const bool occupied = std::ranges::any_of(current, [this](const auto& binding)
		{
			return binding.slot == static_cast<uint32>(m_NewTextureSlotNumber) || binding.name == m_NewTextureSlotName;
		});
		if (m_NewTextureSlotName[0] != '\0' && m_NewTextureSlotNumber >= 0 && !occupied)
		{
			m_Material->SetTextureBinding(m_NewTextureSlotName, static_cast<uint32>(std::max(0, m_NewTextureSlotNumber)), {});
			m_NewTextureSlotName[0] = '\0';
			m_NewTextureSlotNumber++;
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
		else if (occupied)
		{
			NotificationManager::Get().AddNotification(GetDisplayName(),
				LOCAL("MaterialEditor.TextureBindingOccupied"), ELogLevel::Warn);
		}
	}

	const auto bindings = GetEffectiveTextureBindings();
	int slotToRemove = -1;

	if (!bindings.empty())
	{
		// 미리보기 칸 제거, 텍스처 리소스피커 버튼(썸네일 포함) 및 삭제 버튼을 갖춘 4열 테이블
		if (ImGui::BeginTable("##TextureBindingsTable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
		{
			ImGui::TableSetupColumn(LOCAL_CSTR("MaterialEditor.Slot"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 2.8f);
			ImGui::TableSetupColumn(LOCAL_CSTR("MaterialEditor.Name"), ImGuiTableColumnFlags_WidthStretch, 0.32f);
			ImGui::TableSetupColumn(LOCAL_CSTR("ResourceType.Texture"), ImGuiTableColumnFlags_WidthStretch, 0.68f);
			ImGui::TableSetupColumn("##DelBinding", ImGuiTableColumnFlags_WidthFixed, 28.0f);
			ImGui::TableHeadersRow();

			for (const auto& binding : bindings)
			{
				ImGui::PushID(static_cast<int>(binding.slot));
				ImGui::TableNextRow();

				const float rowH = ImGui::GetTextLineHeight() * 2.0f + ImGui::GetStyle().ItemInnerSpacing.y + ImGui::GetStyle().FramePadding.y * 2.0f;
				const float textOffsetY = (rowH - ImGui::GetTextLineHeight()) * 0.5f;

				// 0. 슬롯 번호 (썸네일 피커 높이에 맞춰 수직 중앙 정렬)
				ImGui::TableSetColumnIndex(0);
				if (textOffsetY > 0.0f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + textOffsetY);
				ImGui::Text("t%u", binding.slot);

				// 1. 바인딩 이름 (수직 중앙 정렬)
				ImGui::TableSetColumnIndex(1);
				if (textOffsetY > 0.0f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + textOffsetY);
				const bool local = m_Material->HasTextureBindingBySlot(binding.slot);
				const auto* instance = dynamic_cast<const Engine::MaterialInstance*>(m_Material);
				const auto* base = instance ? instance->GetBaseMaterial() : nullptr;
				const bool inherited = base && (base->HasTextureBindingBySlot(binding.slot) || base->HasTextureBinding(binding.name));
				const bool overrides = local && inherited;
				const bool isReflectedOnly = !local && !inherited;
				if (isReflectedOnly)
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
				EditorUI::TextEllipsis(binding.name.c_str());
				if (isReflectedOnly)
					ImGui::PopStyleColor();
				if (isReflectedOnly)
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.BindingDefault"));
				else if (!local || overrides)
					ImGui::TextDisabled("%s", LOCAL_CSTR(local ? "MaterialEditor.BindingOverride" : "MaterialEditor.BindingInherited"));

				// 2. 텍스처 리소스 피커 (클릭 시 에셋 선택 팝업 오픈, 썸네일 보이는 버전)
				ImGui::TableSetColumnIndex(2);
				ImGui::SetNextItemWidth(-FLT_MIN);
				DrawTextureBindingPicker(binding);

				// 3. 삭제 버튼 (휴지통 아이콘, NoWrap = true로 상시 노출 및 수직 중앙 정렬)
				ImGui::TableSetColumnIndex(3);
				const float btnOffsetY = (rowH - ImGui::GetFrameHeight()) * 0.5f;
				if (btnOffsetY > 0.0f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + btnOffsetY);
				EditorUI::IconButtonOptions delOpt;
				delOpt.Compact = true;
				delOpt.NoWrap = true;
				if (local && EditorUI::IconButton("DelBinding", overrides ? ICON_FA_ROTATE_LEFT : ICON_FA_TRASH,
					overrides ? "MaterialEditor.RestoreInheritedBinding" : "MaterialEditor.DeleteBinding", delOpt))
				{
					slotToRemove = static_cast<int>(binding.slot);
				}

				ImGui::PopID();
			}
			ImGui::EndTable();

			if (slotToRemove >= 0)
			{
				m_Material->RemoveTextureBindingBySlot(static_cast<uint32>(slotToRemove));
				m_Material->IncreaseVersion();
				m_History.MarkEdited();
				m_PreviewDirtyTimer = 0.2f;
			}
		}
	}

	ImGui::EndDisabled();
}

bool MaterialEditor::AddGraphParameter(const std::string& name, Engine::EGraphPinType type,
	Engine::GraphValue initial, const ImVec2* position, bool adoptExisting, bool isStatic)
{
	if (!CanEditShaderGraph() || !m_GraphReady || name.empty() ||
		name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
		return false;

	const auto lower = Engine::ToLowerStr(name);
	if (std::ranges::any_of(m_Material->GetParameters(),
		[&](const auto& parameter)
		{
			return Engine::ToLowerStr(parameter.first) == lower && (!adoptExisting || parameter.first != name);
		}) ||
		std::ranges::any_of(m_ShaderGraph.Data.GetVariables(),
			[&](const auto& variable) { return Engine::ToLowerStr(variable.Name) == lower; }))
		return false;

	auto next = m_ShaderGraph.Data;
	if (!next.AddVariable(m_GraphRegistry, { name, type, std::move(initial), isStatic }).Succeeded()) return false;
	if (position)
	{
		const auto result = next.AddNode(m_GraphRegistry, "Variable.Get." + name);
		if (!result.Succeeded()) return false;
		(void)next.SetNodePosition(result.Node, position->x, position->y);
		ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(result.Node), *position);
	}
	m_ShaderGraph.Data = std::move(next);
	CommitShaderGraphEdit();
	return true;
}

void MaterialEditor::DrawParameters()
{
	if (!ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.Parameters"), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const bool readOnly = m_IsReadOnly || !m_Material;
	ImGui::BeginDisabled(readOnly);

	// 상단 컨트롤 행 1: 이름 + 타입 + [+ 추가]
	constexpr const char* const typeKeys[] = { "EditorCommon.TypeFloat", "EditorCommon.TypeFloat2", "EditorCommon.TypeFloat3",
		"EditorCommon.TypeFloat4", "EditorCommon.TypeInt", "EditorCommon.TypeBool", "MaterialEditor.TypeStaticBool" };
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
	ImGui::InputTextWithHint("##NewParamName", LOCAL_CSTR("MaterialEditor.ParamNameHint"), m_NewParamName, sizeof(m_NewParamName));
	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.5f);
	LocalizedCombo("##NewParamType", &m_NewParamTypeIndex, typeKeys);
	ImGui::SameLine();
	ImGui::BeginDisabled(HasLinkedShaderGraph() && (!CanEditShaderGraph() || !m_GraphReady));
	if (ImGui::Button(("+ " + LOCAL("MaterialEditor.AddParam")).c_str()) && m_NewParamName[0] != '\0')
	{
		bool added = true;
		if (m_GraphReady)
		{
			using Type = Engine::EGraphPinType;
			constexpr Type types[] = { Type::Float, Type::Float2, Type::Float3, Type::Float4, Type::Int, Type::Bool, Type::Bool };
			const Engine::GraphValue defaults[] = { 0.0f, std::array<float, 2>{}, std::array<float, 3>{},
				std::array<float, 4>{}, std::int64_t{ 0 }, false, false };
			// 마지막 항목은 정적 Bool(G4b): 셰이더에 상수로 들어가고 StaticSwitch 조건에 쓴다.
			added = AddGraphParameter(m_NewParamName, types[m_NewParamTypeIndex], defaults[m_NewParamTypeIndex], nullptr, false,
				m_NewParamTypeIndex == 6);
		}
		else
		{
			switch (m_NewParamTypeIndex)
			{
			case 0: m_Material->SetFloat(m_NewParamName, 0.0f); break;
			case 1: m_Material->SetFloat2(m_NewParamName, Engine::vec2(0.0f)); break;
			case 2: m_Material->SetFloat3(m_NewParamName, Engine::vec3(0.0f)); break;
			case 3: m_Material->SetFloat4(m_NewParamName, Engine::vec4(0.0f)); break;
			case 4: m_Material->SetInt(m_NewParamName, 0); break;
			case 5: case 6: m_Material->SetBool(m_NewParamName, false); break; // 그래프가 없으면 정적 값이 쓰일 곳이 없다
			}
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
		if (added) m_NewParamName[0] = '\0';
		else NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("MaterialEditor.ParameterDeclarationInvalid"), ELogLevel::Warn);
	}
	ImGui::EndDisabled();

	// 상단 컨트롤 행 2: 표준 검색 바
	EditorUI::DrawSearchBar("MaterialParamSearch", m_ParameterSearch, sizeof(m_ParameterSearch), "MaterialEditor.SearchParameters");
	if (!m_HiddenParameters.empty())
		ImGui::Checkbox(LOCAL_LABEL("MaterialEditor.ShowHiddenParameters").c_str(), &m_ShowHiddenParameters);
	ImGui::Spacing();

	bool confirmDelete = false;
	const auto* instance = dynamic_cast<const Engine::MaterialInstance*>(m_Material);
	const auto* base = instance ? instance->GetBaseMaterial() : nullptr;
	const auto& localParams = m_Material->GetParameters();
	const auto builtInSpecs = Engine::GetBuiltInMaterialParameterSpecs(
		m_Material->GetDomain(), m_Material->GetPrimaryPassType(), m_Material->GetShadingModel(), m_Material->GetBlendMode());

	struct EffectiveParamRow
	{
		std::string name;
		Engine::MaterialParameter param;
		Engine::EMaterialParameterCategory category = Engine::EMaterialParameterCategory::Custom;
		bool isLocal = false;
		bool isInherited = false;
		bool isBuiltIn = false;
		bool isBuiltInUnused = false;
	};

	const auto findParamKey = [](const auto& map, const std::string& canonicalLower) -> const std::string*
	{
		for (const auto& [k, v] : map)
		{
			const auto kl = Engine::ToLowerStr(k);
			if (kl == canonicalLower) return &k;
			if (canonicalLower == "basecolor" && kl == "color") return &k;
			if (canonicalLower == "emissivecolor" && (kl == "emission" || kl == "emissive")) return &k;
		}
		return nullptr;
	};

	std::vector<EffectiveParamRow> rows;
	std::unordered_set<std::string> addedLower;

	// 1. 현재 Domain/Pass/ShadingModel/BlendMode가 소비하는 내장 파라미터 스키마(단일 진실 원천)
	for (const auto& spec : builtInSpecs)
	{
		const std::string canonicalLower = Engine::ToLowerStr(spec.name);
		const std::string* localKey = findParamKey(localParams, canonicalLower);
		const std::string* baseKey = base ? findParamKey(base->GetParameters(), canonicalLower) : nullptr;
		const std::string effectiveName = localKey ? *localKey : (baseKey ? *baseKey : std::string(spec.name));

		EffectiveParamRow row;
		row.name = effectiveName;
		row.category = spec.category;
		row.isLocal = localKey != nullptr;
		row.isInherited = baseKey != nullptr;
		row.isBuiltIn = true;
		if (localKey) row.param = localParams.at(*localKey);
		else if (baseKey) row.param = base->GetParameters().at(*baseKey);
		else row.param = Engine::MakeMaterialParameterFromSpec(spec);

		addedLower.insert(Engine::ToLowerStr(effectiveName));
		addedLower.insert(canonicalLower);
		rows.push_back(std::move(row));
	}

	// 2. 스키마에 포함되지 않은 로컬/베이스 파라미터(커스텀 파라미터 또는 다른 모델에서 남은 내장 키)
	std::map<std::string, Engine::MaterialParameter> remainingParams;
	for (const auto& [name, param] : localParams)
	{
		if (!addedLower.contains(Engine::ToLowerStr(name)))
			remainingParams.try_emplace(name, param);
	}
	if (base)
	{
		for (const auto& [name, param] : base->GetParameters())
		{
			if (!addedLower.contains(Engine::ToLowerStr(name)))
				remainingParams.try_emplace(name, param);
		}
	}
	for (const auto& [name, param] : remainingParams)
	{
		const auto* builtInSpec = Engine::FindBuiltInMaterialParameterSpec(name);
		EffectiveParamRow row;
		row.name = name;
		row.param = param;
		row.category = Engine::EMaterialParameterCategory::Custom;
		row.isLocal = m_Material->HasParameter(name);
		row.isInherited = base && base->HasParameter(name);
		row.isBuiltIn = builtInSpec != nullptr;
		row.isBuiltInUnused = builtInSpec != nullptr;
		addedLower.insert(Engine::ToLowerStr(name));
		rows.push_back(std::move(row));
	}

	// 3. m_BufferLayout에 선언된 커스텀 패스/셰이더 파라미터 중 아직 저장되지 않은 항목
	const auto& bufferLayout = m_Material->GetBufferLayout().HasCustomParameters()
		? m_Material->GetBufferLayout()
		: (base ? base->GetBufferLayout() : m_Material->GetBufferLayout());
	for (const auto& entry : bufferLayout.Entries)
	{
		if (entry.Name.empty() || addedLower.contains(Engine::ToLowerStr(entry.Name)))
			continue;
		const size_t size = entry.Size > 0 ? static_cast<size_t>(entry.Size) : sizeof(float) * 4;
		std::vector<Engine::uint8> zeros(size, 0);
		EffectiveParamRow row;
		row.name = entry.Name;
		row.param = Engine::MaterialParameter(entry.Type, zeros.data(), zeros.size(), entry.Offset);
		row.category = Engine::EMaterialParameterCategory::Custom;
		addedLower.insert(Engine::ToLowerStr(entry.Name));
		rows.push_back(std::move(row));
	}

	// 4. 주 패스 셰이더(SPIR-V 리플렉션)에서 추출된 커스텀 cbuffer(b0, space3) 파라미터
	const auto reflectedSchema = Engine::ReflectMaterialShaders(*m_Material);
	for (const auto& entry : reflectedSchema.customParameters)
	{
		if (entry.Name.empty() || addedLower.contains(Engine::ToLowerStr(entry.Name)))
			continue;
		const size_t size = entry.Size > 0 ? static_cast<size_t>(entry.Size) : sizeof(float) * 4;
		std::vector<Engine::uint8> zeros(size, 0);
		EffectiveParamRow row;
		row.name = entry.Name;
		row.param = Engine::MaterialParameter(entry.Type, zeros.data(), zeros.size(), entry.Offset);
		row.category = Engine::EMaterialParameterCategory::Custom;
		addedLower.insert(Engine::ToLowerStr(entry.Name));
		rows.push_back(std::move(row));
	}

	const std::string filterLower = Engine::ToLowerStr(m_ParameterSearch);
	std::string paramToRemove;

	constexpr struct { Engine::EMaterialParameterCategory category; const char* titleKey; const char* tableId; } kGroups[] = {
		{ Engine::EMaterialParameterCategory::Surface,      "MaterialEditor.ParamGroupSurface",      "##ParamsTable_Surface" },
		{ Engine::EMaterialParameterCategory::ShadingModel, "MaterialEditor.ParamGroupShadingModel", "##ParamsTable_ShadingModel" },
		{ Engine::EMaterialParameterCategory::Blend,        "MaterialEditor.ParamGroupBlend",        "##ParamsTable_Blend" },
		{ Engine::EMaterialParameterCategory::Custom,       "MaterialEditor.ParamGroupCustom",       "##ParamsTable_Custom" },
	};

	for (const auto& group : kGroups)
	{
		std::vector<const EffectiveParamRow*> visibleRows;
		for (const auto& row : rows)
		{
			if (row.category != group.category) continue;
			const bool hidden = m_HiddenParameters.contains(row.name);
			if ((hidden && !m_ShowHiddenParameters) ||
				(!filterLower.empty() && Engine::ToLowerStr(row.name).find(filterLower) == std::string::npos))
				continue;
			visibleRows.push_back(&row);
		}
		if (visibleRows.empty()) continue;

		ImGui::SeparatorText(LOCAL_CSTR(group.titleKey));
		if (ImGui::BeginTable(group.tableId, 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
		{
			ImGui::TableSetupColumn(LOCAL_CSTR("MaterialEditor.Name"), ImGuiTableColumnFlags_WidthStretch, 0.40f);
			ImGui::TableSetupColumn(LOCAL_CSTR("MaterialEditor.Value"), ImGuiTableColumnFlags_WidthStretch, 0.60f);
			ImGui::TableSetupColumn("##ParamActions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
			ImGui::TableHeadersRow();

			for (const auto* rowPtr : visibleRows)
			{
				const auto& row = *rowPtr;
				const auto& name = row.name;
				const auto& param = row.param;
				const bool hidden = m_HiddenParameters.contains(name);

				ImGui::PushID(name.c_str());
				ImGui::TableNextRow();

				ImGui::TableSetColumnIndex(0);
				ImGui::AlignTextToFramePadding();
				const bool isDefaultOnly = !row.isLocal && !row.isInherited;
				if (isDefaultOnly)
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
				EditorUI::TextEllipsis(name.c_str());
				if (isDefaultOnly)
					ImGui::PopStyleColor();

				if (isDefaultOnly)
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.BindingDefault"));
				else if (row.isLocal && (row.isInherited || row.isBuiltIn))
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.BindingOverride"));
				else if (!row.isLocal && row.isInherited)
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.BindingInherited"));

				const bool declared = m_GraphReady && m_ShaderGraph.Data.FindVariable(name);
				const auto getter = "Variable.Get." + name;
				const auto& graph = m_ShaderGraph.Data;
				const auto hasNode = declared && std::ranges::any_of(graph.GetNodes(),
					[&](const auto& node) { return node.Type == getter; });
				const bool graphUnused = declared && !std::ranges::any_of(graph.GetLinks(), [&](const auto& link)
				{
					const auto* node = graph.FindNode(link.From.Node);
					return node && node->Type == getter;
				});
				if (graphUnused || row.isBuiltInUnused)
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.ParameterUnused"));
				if (FindStaticParameter(name))
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.StaticParameter"));

				ImGui::TableSetColumnIndex(1);
				DrawMaterialParameterValue(name, param);

				ImGui::TableSetColumnIndex(2);
				EditorUI::IconButtonOptions actions;
				actions.Compact = true;
				actions.NoWrap = true;
				if (EditorUI::IconButton("ParamActions", ICON_FA_ELLIPSIS_VERTICAL, "MaterialEditor.ParameterActions", actions))
					ImGui::OpenPopup("##ParameterActions");
				if (ImGui::BeginPopup("##ParameterActions"))
				{
					const bool local = row.isLocal;
					const bool inherited = row.isInherited;
					if (declared)
					{
						if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.AddVariableGet").c_str(), nullptr, false, CanEditShaderGraph()))
							m_PendingParameterNode = name;
						if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.RevealParameter").c_str(), nullptr, false, hasNode))
							m_ParameterToReveal = name;
					}
					else if (m_GraphReady && CanEditShaderGraph() && local)
					{
						const bool builtIn = Engine::FindBuiltInMaterialParameterSpec(name) != nullptr;
						const auto [type, initial] = ReadGraphParameterDefault(param);
						if (!builtIn && type != Engine::EGraphPinType::Execution &&
							ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.ExposeParameter").c_str()) &&
							!AddGraphParameter(name, type, initial, nullptr, true))
						{
							NotificationManager::Get().AddNotification(GetDisplayName(),
								LOCAL("MaterialEditor.ParameterDeclarationInvalid"), ELogLevel::Warn);
						}
					}
					if (ImGui::MenuItem(LOCAL_LABEL(hidden ? "MaterialEditor.UnhideParameter" : "MaterialEditor.HideParameter").c_str()))
					{
						if (hidden) m_HiddenParameters.erase(name);
						else m_HiddenParameters.insert(name);
					}
					if (local)
					{
						const char* removeKey = "MaterialEditor.DeleteParam";
						if (!declared && inherited) removeKey = "MaterialEditor.RestoreInheritedBinding";
						else if (!declared && row.isBuiltIn) removeKey = "MaterialEditor.RestoreDefaultBinding";
						if (ImGui::MenuItem(LOCAL_LABEL(removeKey).c_str(), nullptr, false, !declared || CanEditShaderGraph()))
						{
							if (declared)
							{
								m_ParameterToDelete = name;
								confirmDelete = true;
							}
							else paramToRemove = name;
						}
					}
					ImGui::EndPopup();
				}

				ImGui::PopID();
			}

			ImGui::EndTable();
		}
	}

	if (!paramToRemove.empty())
	{
		m_Material->RemoveParameter(paramToRemove);
		m_HiddenParameters.erase(paramToRemove);
		if (!m_GraphReady && FindStaticParameter(paramToRemove)) RefreshInstanceStaticVariant();
		m_Material->IncreaseVersion();
		m_History.MarkEdited();
		m_PreviewDirtyTimer = 0.2f;
	}

	const auto deleteTitle = LOCAL_LABEL("MaterialEditor.DeleteGraphParameterTitle");
	if (confirmDelete) ImGui::OpenPopup(deleteTitle.c_str());
	if (ImGui::BeginPopupModal(deleteTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::TextWrapped("%s", LOCAL_FMT("MaterialEditor.DeleteGraphParameterMessage", m_ParameterToDelete).c_str());
		const EditorUI::DialogAction buttons[] = { { "EditorCommon.Cancel" }, { "EditorCommon.Delete", true, true } };
		const int action = EditorUI::DialogButtonBar("GraphParameterDelete", buttons, IM_ARRAYSIZE(buttons));
		if (action == 1 && CanEditShaderGraph() && m_GraphReady)
		{
			auto candidate = m_ShaderGraph.Data;
			const auto getter = "Variable.Get." + m_ParameterToDelete;
			const auto setter = "Variable.Set." + m_ParameterToDelete;
			std::vector<Engine::GraphNodeId> nodes;
			for (const auto& node : candidate.GetNodes())
				if (node.Type == getter || node.Type == setter) nodes.push_back(node.Id);
			for (auto id : nodes) (void)candidate.RemoveNode(id);
			if (candidate.RemoveVariable(m_GraphRegistry, m_ParameterToDelete).Succeeded())
			{
				m_ShaderGraph.Data = std::move(candidate);
				m_Material->RemoveParameter(m_ParameterToDelete);
				m_HiddenParameters.erase(m_ParameterToDelete);
				CommitShaderGraphEdit();
			}
		}
		if (action >= 0)
		{
			m_ParameterToDelete.clear();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	ImGui::EndDisabled();
}

void MaterialEditor::DrawMaterialParameterValue(const std::string& name, const Engine::MaterialParameter& param)
{
	ImGui::SetNextItemWidth(-FLT_MIN);
	const auto lower = Engine::ToLowerStr(name);
	const auto* builtInSpec = Engine::FindBuiltInMaterialParameterSpec(name);
	const auto ensureReflectedLayoutEntry = [this, &name, builtInSpec]()
	{
		if (builtInSpec || m_Material->GetBufferLayout().Find(name))
			return;
		const auto reflected = Engine::ReflectMaterialShaders(*m_Material);
		for (const auto& entry : reflected.customParameters)
		{
			if (Engine::ToLowerStr(entry.Name) != Engine::ToLowerStr(name))
				continue;
			auto layout = m_Material->GetBufferLayout();
			layout.Entries.push_back(entry);
			const Engine::uint32 endOffset = entry.Offset + entry.Size;
			const Engine::uint32 alignedSize = (endOffset + 15u) & ~15u;
			if (alignedSize > layout.TotalBufferSize)
				layout.TotalBufferSize = alignedSize;
			m_Material->SetBufferLayout(layout);
			break;
		}
	};
	const bool isColorParam = param.isColor || (builtInSpec && builtInSpec->isColor) ||
		lower.find("color") != std::string::npos || lower.find("tint") != std::string::npos;
	switch (param.type)
	{
	case Engine::EMaterialParameterType::Float:
	{
		float val = param.data.size() >= sizeof(float) ? *reinterpret_cast<const float*>(param.data.data()) : 0.0f;
		// 내장 스키마 범위(예: SubsurfaceStrength 0~4, Anisotropy -1~1)를 우선 사용하고, 그 외에는 param의 min/max를 따른다.
		bool changed = false;
		const bool hasSpecRange = builtInSpec && builtInSpec->minValue < builtInSpec->maxValue;
		const bool hasParamRange = param.minValue < param.maxValue;
		if (hasSpecRange || hasParamRange)
		{
			const float minV = hasSpecRange ? builtInSpec->minValue : param.minValue;
			const float maxV = hasSpecRange ? builtInSpec->maxValue : param.maxValue;
			changed = ImGui::SliderFloat("##val", &val, minV, maxV, "%.6g");
		}
		else
		{
			changed = ImGui::DragFloat("##val", &val, 0.01f, 0.0f, 0.0f, "%.6g");
		}

		if (changed)
		{
			ensureReflectedLayoutEntry();
			if (!m_Material->HasParameter(name) && builtInSpec)
				m_Material->AddFloat(name, val, builtInSpec->minValue, builtInSpec->maxValue);
			else
				m_Material->SetFloat(name, val);
			SyncGraphFromParameter(name, &val, Engine::EMaterialParameterType::Float);
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
		break;
	}
	case Engine::EMaterialParameterType::Float3:
	{
		Engine::vec3 val = param.data.size() >= sizeof(Engine::vec3) ? *reinterpret_cast<const Engine::vec3*>(param.data.data()) : Engine::vec3(0.0f);
		if (isColorParam)
		{
			if (ImGui::ColorEdit3("##val", &val.x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float))
			{
				ensureReflectedLayoutEntry();
				if (!m_Material->HasParameter(name))
					m_Material->AddColor3(name, val);
				else
					m_Material->SetFloat3(name, val);
				SyncGraphFromParameter(name, &val, Engine::EMaterialParameterType::Float3);
				m_Material->IncreaseVersion();
				m_History.MarkEdited();
				m_PreviewDirtyTimer = 0.2f;
			}
		}
		else
		{
			if (ImGui::DragFloat3("##val", &val.x, 0.01f, 0.0f, 0.0f, "%.6g"))
			{
				ensureReflectedLayoutEntry();
				m_Material->SetFloat3(name, val);
				SyncGraphFromParameter(name, &val, Engine::EMaterialParameterType::Float3);
				m_Material->IncreaseVersion();
				m_History.MarkEdited();
				m_PreviewDirtyTimer = 0.2f;
			}
		}
		break;
	}
	case Engine::EMaterialParameterType::Float4:
	{
		Engine::vec4 val = param.data.size() >= sizeof(Engine::vec4) ? *reinterpret_cast<const Engine::vec4*>(param.data.data()) : Engine::vec4(0.0f);
		if (isColorParam)
		{
			if (ImGui::ColorEdit4("##val", &val.x, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_Float))
			{
				ensureReflectedLayoutEntry();
				if (!m_Material->HasParameter(name))
					m_Material->AddColor4(name, val);
				else
					m_Material->SetFloat4(name, val);
				SyncGraphFromParameter(name, &val, Engine::EMaterialParameterType::Float4);
				m_Material->IncreaseVersion();
				m_History.MarkEdited();
				m_PreviewDirtyTimer = 0.2f;
			}
		}
		else
		{
			if (ImGui::DragFloat4("##val", &val.x, 0.01f, 0.0f, 0.0f, "%.6g"))
			{
				ensureReflectedLayoutEntry();
				m_Material->SetFloat4(name, val);
				SyncGraphFromParameter(name, &val, Engine::EMaterialParameterType::Float4);
				m_Material->IncreaseVersion();
				m_History.MarkEdited();
				m_PreviewDirtyTimer = 0.2f;
			}
		}
		break;
	}
	case Engine::EMaterialParameterType::Float2:
	{
		Engine::vec2 val = param.data.size() >= sizeof(Engine::vec2) ? *reinterpret_cast<const Engine::vec2*>(param.data.data()) : Engine::vec2(0.0f);
		if (ImGui::DragFloat2("##val", &val.x, 0.01f, 0.0f, 0.0f, "%.6g"))
		{
			ensureReflectedLayoutEntry();
			m_Material->SetFloat2(name, val);
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
		break;
	}
	case Engine::EMaterialParameterType::Int:
	{
		int val = param.data.size() >= sizeof(int) ? *reinterpret_cast<const int*>(param.data.data()) : 0;
		if (ImGui::DragInt("##val", &val))
		{
			ensureReflectedLayoutEntry();
			m_Material->SetInt(name, val);
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
		break;
	}
	case Engine::EMaterialParameterType::Bool:
	{
		bool val = param.data.size() >= sizeof(bool) ? *reinterpret_cast<const bool*>(param.data.data()) : false;
		if (ImGui::Checkbox("##val", &val))
		{
			ensureReflectedLayoutEntry();
			m_Material->SetBool(name, val);
			// 정적 값은 그래프 상수라 그래프 기본값을 바꾸고 다시 컴파일한다(Undo는 그래프 스냅샷으로 함께 되돌린다).
			const auto* variable = m_GraphReady ? m_ShaderGraph.Data.FindVariable(name) : nullptr;
			if (variable && variable->Static && CanEditShaderGraph() && m_ShaderGraph.Data.SetVariableDefault(name, val).Succeeded())
			{
				CommitShaderGraphEdit();
				break;
			}
			if (!m_GraphReady && FindStaticParameter(name)) RefreshInstanceStaticVariant();
			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
		}
		break;
	}
	default:
		ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.UnsupportedType"));
		break;
	}
}

