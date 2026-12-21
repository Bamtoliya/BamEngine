#include "MaterialEditorInternal.h"

MaterialEditor::MaterialEditor()
{
	m_Name = L"Material Editor";
	m_DisplayNameKey = "ResourceEditor.MaterialTitle";
	m_PreviewRenderer.Initialize(512, 512);
	(void)m_GraphRegistry.RegisterBuiltins();
}

MaterialEditor::~MaterialEditor()
{
	CancelAsyncOpen();
	ReleaseResourceDocument();
}

namespace
{
	bool IsShaderGraphAssetPath(const std::filesystem::path& assetPath)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(assetPath.filename().wstring()));
		if (!name.ends_with(".bamgraph.json") && !name.ends_with(".graph.json") &&
			!name.ends_with(".bamgraph") && !name.ends_with(".graph"))
			return false;

		archive::JsonArchive graph;
		int domain = 0;
		return graph.LoadFromFile(assetPath) && graph.ReadObject("Graph", domain,
			[](const archive::IArchive& object, int& value) { return object.Read("Domain", value); }) &&
			domain == static_cast<int>(Engine::EGraphDomain::Shader);
	}
}

bool MaterialEditor::IsSupported(const std::filesystem::path& assetPath) const
{
	const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(assetPath.filename().wstring()));
	return name.ends_with(".bammat.json") || name.ends_with(".bammatinst.json") ||
		name.ends_with(".bammat") || name.ends_with(".bammatinst") ||
		name.ends_with(".mat") || IsShaderGraphAssetPath(assetPath);
}

bool MaterialEditor::HasUnsavedResourceChanges() const
{
	return m_History.IsDirty();
}

bool MaterialEditor::CanSaveDocument() const
{
	return m_Open && (m_Material != nullptr || m_GraphReady) && !m_IsReadOnly && !IsAsyncLoading();
}

void MaterialEditor::ApplyLoadedMaterial(const std::filesystem::path& assetPath, Engine::ResourceHandle<Engine::MaterialInterface> candidate,
	std::vector<Engine::MissingResourceEntry> missingResources)
{
	m_TargetResourcePath = assetPath;
	m_IsReadOnly = Engine::PlatformPath::IsReadOnlyTarget(assetPath);
	m_PreviewRenderer.ReleaseMaterial();
	m_MaterialHandle = std::move(candidate);
	m_Material = m_MaterialHandle.Get();
	m_MissingResources = std::move(missingResources);
	NotifyMissingResources(assetPath, m_MissingResources);

	// 이전 문서의 그래프 상태를 비우고, 연결된 그래프가 있을 때만 읽는다.
	// 여는 것만으로 그래프 파일을 만들거나 머티리얼의 셰이더를 바꾸지 않는다.
	m_ShaderGraph = {};
	m_PendingParameterNode.clear();
	m_ParameterToReveal.clear();
	m_ParameterToDelete.clear();
	m_HiddenParameters.clear();
	m_ShowHiddenParameters = false;
	m_EditingCommentNode = 0;
	m_TexturePickerNode = 0;
	m_OpenTexturePicker = false;
	m_OpenEnumPinPopup = false;
	m_GraphReady = false;
	m_LiveCompileCooldown = 0.0f;
	TryLoadLinkedShaderGraph();

	// 머티리얼 + 연결된 셰이더 그래프 초기 상태를 단일 기준 스냅샷으로 등록한다.
	if (auto initial = CaptureDocument()) m_History.Reset(std::move(*initial));
	else m_History.Clear();
}

void MaterialEditor::SetTargetResource(const std::filesystem::path& assetPath)
{
	CancelAsyncOpen();
	if (IsShaderGraphAssetPath(assetPath))
	{
		if (!RestoreSavedChanges()) return;
		m_TargetResourcePath = assetPath;
		m_IsReadOnly = Engine::PlatformPath::IsReadOnlyTarget(assetPath);
		m_PreviewRenderer.ReleaseMaterial();
		m_MaterialHandle.Reset();
		m_Material = nullptr;
		m_MissingResources.clear();
		m_ShaderGraph = {};
		m_ShaderGraph.FilePath = assetPath;
		if (ReflectionRegistry::IsCreated())
		{
			const auto& reflection = ReflectionRegistry::Get();
			m_GraphReady = Engine::LoadGraphJson(assetPath, m_ShaderGraph.Data, m_GraphRegistry,
				reflection.GetRegistry(), reflection.GetPropertyCodecs()).Succeeded();
		}
		else
		{
			m_GraphReady = false;
		}
		m_LiveCompileCooldown = 0.0f;
		if (auto initial = CaptureDocument()) m_History.Reset(std::move(*initial));
		else m_History.Clear();
		return;
	}
	const auto path = Engine::PlatformPath::ToProjectRelative(assetPath).wstring();
	auto& manager = Engine::ResourceManager::Get();
	Engine::MissingResourceRecoveryContext recovery;
	auto candidate = manager.GetResourceHandle<Engine::MaterialInterface>(path);
	if (!candidate.IsValid())
	{
		Engine::MissingResourceRecoveryScope recoveryScope(&recovery);
		candidate = Engine::ResourceHandle<Engine::MaterialInterface>(manager.LoadFile(path));
	}
	if (!candidate.Get() || !RestoreSavedChanges()) return;

	ApplyLoadedMaterial(assetPath, std::move(candidate), std::move(recovery.Entries));
}

bool MaterialEditor::BeginAsyncOpen(const std::filesystem::path& assetPath)
{
	if (!IsSupported(assetPath))
		return false;

	if (!RestoreSavedChanges())
		return false;

	CancelAsyncOpen();

	m_AsyncTargetPath = assetPath;
	m_AsyncStartTime = std::chrono::steady_clock::now();
	m_AsyncLoadStart = m_AsyncStartTime;
	m_AsyncLoadDurationMs = 0.0;
	m_AsyncStage = EAsyncStage::WaitingBackground;
	m_AsyncProgress = 0.08f;

	Open();
	Focus();
	return true;
}

bool MaterialEditor::StepAsyncOpen(float maxTimeSeconds)
{
	using Clock = std::chrono::steady_clock;
	using Milliseconds = std::chrono::duration<double, std::milli>;
	const auto stepDeadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(
		std::chrono::duration<float>(maxTimeSeconds));

	if (m_AsyncStage == EAsyncStage::WaitingBackground)
	{
		m_AsyncStage = EAsyncStage::LoadingResource;
		m_AsyncProgress = 0.35f;
		m_AsyncLoadStart = Clock::now();
	}

	if (m_AsyncStage == EAsyncStage::LoadingResource)
	{
		if (IsShaderGraphAssetPath(m_AsyncTargetPath))
		{
			const auto targetPath = std::exchange(m_AsyncTargetPath, {});
			m_AsyncStage = EAsyncStage::None;
			m_AsyncProgress = 1.0f;
			SetTargetResource(targetPath);
			return true;
		}
		const auto path = Engine::PlatformPath::ToProjectRelative(m_AsyncTargetPath).wstring();
		auto& manager = Engine::ResourceManager::Get();
		Engine::MissingResourceRecoveryContext recovery;
		auto candidate = manager.GetResourceHandle<Engine::MaterialInterface>(path);
		if (!candidate.IsValid())
		{
			Engine::MissingResourceRecoveryScope recoveryScope(&recovery);
			candidate = Engine::ResourceHandle<Engine::MaterialInterface>(manager.LoadFile(path));
		}
		if (!candidate.Get())
		{
			NotificationManager::Get().AddNotification(GetDisplayName(),
				LOCAL_FMT("Notification.ResourceLoadFailed", Engine::Unicode::WideToUtf8(m_AsyncTargetPath.filename().wstring())), ELogLevel::Error);
			m_AsyncPendingMaterial.Reset();
			m_AsyncPendingMissingResources.clear();
			m_AsyncTargetPath.clear();
			m_AsyncProgress = 0.0f;
			m_AsyncStage = m_Material ? EAsyncStage::None : EAsyncStage::Failed;
			return true;
		}

		m_AsyncPendingMaterial = std::move(candidate);
		m_AsyncPendingMissingResources = std::move(recovery.Entries);
		m_AsyncLoadDurationMs = Milliseconds(Clock::now() - m_AsyncLoadStart).count();
		m_AsyncStage = EAsyncStage::LoadingGraph;
		m_AsyncProgress = 0.70f;

		if (Clock::now() >= stepDeadline)
			return false;
	}

	if (m_AsyncStage == EAsyncStage::LoadingGraph)
	{
		if (!RestoreSavedChanges())
		{
			m_AsyncPendingMaterial.Reset();
			m_AsyncPendingMissingResources.clear();
			m_AsyncTargetPath.clear();
			m_AsyncProgress = 0.0f;
			m_AsyncStage = EAsyncStage::None;
			return true;
		}

		const auto graphStart = Clock::now();
		auto targetPath = std::move(m_AsyncTargetPath);
		auto candidate = std::move(m_AsyncPendingMaterial);
		auto missingResources = std::move(m_AsyncPendingMissingResources);
		ApplyLoadedMaterial(targetPath, std::move(candidate), std::move(missingResources));
		const auto graphEnd = Clock::now();
		const double graphMs = Milliseconds(graphEnd - graphStart).count();
		const double totalMs = Milliseconds(graphEnd - m_AsyncStartTime).count();

		EDITOR_LOG_INFO("[ResourceOpenTiming] Material {}: resource={:.2f}ms, graph={:.2f}ms, total={:.2f}ms (async)",
			Engine::Unicode::WideToUtf8(targetPath.wstring()), m_AsyncLoadDurationMs, graphMs, totalMs);

		m_AsyncProgress = 1.0f;
		m_AsyncStage = EAsyncStage::None;
		return true;
	}

	return true;
}

void MaterialEditor::CancelAsyncOpen()
{
	AsyncResourceOpenService::Get().CancelRequestsForEditor(this);
	m_AsyncStage = EAsyncStage::None;
	m_AsyncProgress = 0.0f;
	m_AsyncTargetPath.clear();
	m_AsyncPendingMaterial.Reset();
	m_AsyncPendingMissingResources.clear();
}

void MaterialEditor::DrawAsyncLoadingOverlay()
{
	DrawStandardAsyncLoadingOverlay(m_AsyncTargetPath, m_AsyncProgress,
		m_AsyncStage == EAsyncStage::WaitingBackground, m_AsyncStage == EAsyncStage::Failed);
}

void MaterialEditor::Update(f32 dt)
{
	if (IsAsyncLoading() || !m_Material || !m_IsVisibleOnScreen) return;

	// 1. 프리뷰 렌더러 프레임 갱신
	m_PreviewRenderer.Submit(m_Material, dt);

	// 2. 실시간 자동 컴파일 디바운스 틱
	if (m_AutoCompileEnabled && m_LiveCompileCooldown > 0.0f)
	{
		m_LiveCompileCooldown -= dt;
		if (m_LiveCompileCooldown <= 0.0f)
		{
			m_LiveCompileCooldown = 0.0f;
			LiveHotReloadShader();
		}
	}
}

void MaterialEditor::OnResourceWindowVisibility(bool visible)
{
	m_IsVisibleOnScreen = visible;
	if (visible && m_Focused) MarkActiveCanvas();
}

void MaterialEditor::ReleaseResourceDocument()
{
	CancelAsyncOpen();
	// 프리뷰 위젯은 패널 수명 동안 유지한다(생성자에서 한 번 초기화). 문서를 닫을 때는 머티리얼 참조만 놓는다.
	m_PreviewRenderer.ReleaseMaterial();
	m_Material = nullptr;
	m_MaterialHandle.Reset();
	m_MissingResources.clear();
	m_LiveVertexShader.Reset();
	m_LivePixelShader.Reset();
	m_History.Clear();
	m_ShaderGraph = {};
	m_InheritedGraph.reset();
	m_GraphReady = false;
	m_LiveCompileCooldown = 0.0f;
	m_SelectedNode = 0;
	m_SelectedLink = 0;
	m_SelectedNodes.clear();
	m_SelectedLinks.clear();
}

bool MaterialEditor::RestoreSavedResource()
{
	if (!m_Material) return false;
	archive::JsonArchive draft;
	if (!m_Material->WriteArchive(draft)) return false;
	Engine::MissingResourceRecoveryContext recovery;
	EResult reloadResult = EResult::Fail;
	{
		Engine::MissingResourceRecoveryScope recoveryScope(&recovery);
		reloadResult = m_Material->Reload(m_TargetResourcePath);
	}
	if (reloadResult != EResult::Success)
	{
		if (const auto restored = m_Material->ReadArchive(draft); !restored)
			EDITOR_LOG_ERROR("Could not restore the material draft: {}", restored.Field);
		return false;
	}
	m_MissingResources = std::move(recovery.Entries);
	NotifyMissingResources(m_TargetResourcePath, m_MissingResources);
	// 저장된 상태로 되돌렸으므로 그래프도 저장된 연결 기준으로 다시 읽은 뒤 통합 기준 스냅샷을 재설정한다.
	m_ShaderGraph = {};
	m_GraphReady = false;
	m_LiveCompileCooldown = 0.0f;
	TryLoadLinkedShaderGraph();
	if (auto initial = CaptureDocument()) m_History.Reset(std::move(*initial));
	else m_History.Clear();
	return true;
}

// 공통 3줄 헤더의 메뉴 줄(파일·보기·편집). 다른 리소스 편집기와 같은 구성을 유지한다.
void MaterialEditor::DrawCustomToolbar()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.File").c_str()))
	{
		DrawSaveMenuItem();
		if (ImGui::MenuItem((ICON_FA_CLONE " " + LOCAL_LABEL("MaterialEditor.CreateInstance")).c_str(), nullptr, false, CanCreateMaterialInstance()))
			CreateMaterialInstance();
		if (ImGui::MenuItem((ICON_FA_ROTATE_LEFT " " + LOCAL_LABEL("MaterialEditor.Revert")).c_str(), nullptr, false, CanSaveDocument() && HasUnsavedResourceChanges()))
			RunWithDiscardConfirmation([this] { RestoreSavedChanges(); }, false);
		DrawCloseMenuItem();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu(LOCAL_LABEL("MaterialEditor.ViewMenu").c_str()))
	{
		const auto& shortcuts = ShortcutManager::Get();
		if (ImGui::MenuItem((ICON_FA_CROSSHAIRS " " + LOCAL_LABEL("MaterialEditor.ResetCamera")).c_str(), shortcuts.GetShortcutHint("Viewport.Focus")))
			m_PreviewRenderer.GetWidget().FocusTarget(Engine::vec3(0.0f, 0.0f, 0.0f), 3.0f);
		if (ImGui::MenuItem((ICON_FA_BORDER_ALL " " + LOCAL_LABEL("MaterialEditor.ToggleGrid")).c_str(),
			shortcuts.GetShortcutHint("Viewport.ToggleGrid"), m_PreviewRenderer.GetWidget().IsGridVisible()))
			m_PreviewRenderer.GetWidget().ToggleGrid();

		ImGui::Separator();
		if (ImGui::BeginMenu(LOCAL_LABEL("MaterialEditor.PreviewMesh").c_str()))
		{
			const auto currentType = m_PreviewRenderer.GetPreviewMeshType();
			if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.MaterialBall").c_str(), nullptr, currentType == EPreviewMeshType::MaterialBall))
				m_PreviewRenderer.SetPreviewMeshType(EPreviewMeshType::MaterialBall);
			if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.Sphere").c_str(), nullptr, currentType == EPreviewMeshType::Sphere))
				m_PreviewRenderer.SetPreviewMeshType(EPreviewMeshType::Sphere);
			if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.Cube").c_str(), nullptr, currentType == EPreviewMeshType::Cube))
				m_PreviewRenderer.SetPreviewMeshType(EPreviewMeshType::Cube);
			if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.Quad").c_str(), nullptr, currentType == EPreviewMeshType::Quad))
				m_PreviewRenderer.SetPreviewMeshType(EPreviewMeshType::Quad);
			if (ImGui::MenuItem(LOCAL_LABEL("MaterialEditor.Plane").c_str(), nullptr, currentType == EPreviewMeshType::Plane))
				m_PreviewRenderer.SetPreviewMeshType(EPreviewMeshType::Plane);
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		DrawHistoryMenuItems("MaterialEditor");
		ImGui::EndMenu();
	}
}

// 공통 3줄 헤더의 빠른 실행 줄. 셰이더 그래프 액션은 등록된 단축키 액션을 그대로 실행한다.
void MaterialEditor::DrawCustomQuickAccess()
{
	if (!m_Material || IsAsyncLoading()) return;

	EditorUI::ToolbarLayout toolbar;
	DrawSaveButton(toolbar);
	if (toolbar.Icon("CreateInstance", ICON_FA_CLONE, "MaterialEditor.CreateInstance", { .Enabled = CanCreateMaterialInstance() }))
		CreateMaterialInstance();
	DrawHistoryButtons(toolbar, "MaterialEditor");
	if (toolbar.Icon("RevertMaterial", ICON_FA_ROTATE_LEFT, "MaterialEditor.Revert", { .Enabled = CanSaveDocument() && HasUnsavedResourceChanges() }))
		RunWithDiscardConfirmation([this] { RestoreSavedChanges(); }, false);

	auto& shortcuts = ShortcutManager::Get();
	const auto drawAction = [&](const char* id, const char* icon, const char* labelKey)
	{
		EditorUI::IconButtonOptions options;
		options.Enabled = shortcuts.CanExecuteAction(id);
		options.ShortcutHint = shortcuts.GetShortcutHint(id);
		if (toolbar.Icon(id, icon, labelKey, options))
			shortcuts.ExecuteAction(id);
	};
	drawAction("MaterialEditor.CompileHotReload", ICON_FA_BOLT, "MaterialEditor.CompileHotReload");
	// 화면 맞춤은 그래프 공용 액션이다. 공용 액션은 마지막으로 포커스된 그래프 편집기를 대상으로 하므로 이 버튼은 자기 캔버스를 직접 맞춘다.
	EditorUI::IconButtonOptions resetViewOptions;
	resetViewOptions.ShortcutHint = shortcuts.GetShortcutHint("Graph.ResetView");
	if (toolbar.Icon("MaterialEditor.ResetView", ICON_FA_DIAGRAM_PROJECT, "MaterialEditor.ResetView", resetViewOptions)) ResetCanvasView();

	if (toolbar.Icon("FocusMaterial", ICON_FA_CROSSHAIRS, "MaterialEditor.ResetCamera"))
		m_PreviewRenderer.GetWidget().FocusTarget(Engine::vec3(0.0f, 0.0f, 0.0f), 3.0f);

	EditorUI::IconButtonOptions gridOptions;
	gridOptions.Active = m_PreviewRenderer.GetWidget().IsGridVisible();
	if (toolbar.Icon("ToggleGridMaterial", ICON_FA_BORDER_ALL, "MaterialEditor.ToggleGrid", gridOptions))
		m_PreviewRenderer.GetWidget().ToggleGrid();

	// 파일 상태 배지
	const std::string fileName = m_TargetResourcePath.empty()
		? LOCAL("AnimatorGraph.Unsaved") : m_TargetResourcePath.filename().string();
	toolbar.Text(("[" + fileName + (HasUnsavedResourceChanges() ? " *]" : "]")).c_str());

	if (m_IsReadOnly)
	{
		const std::string label = ICON_FA_LOCK " " + LOCAL("ContentBrowser.EngineReadOnlyBadge");
		toolbar.Text(label.c_str());
	}
}

void MaterialEditor::DrawCustomContent()
{
	if (!m_Material)
	{
		EditorUI::EmptyState("MaterialEditor.NoResource");
		return;
	}

	const ImVec2 avail = ImGui::GetContentRegionAvail();
	const float availHeight = avail.y;
	constexpr float minSideWidth = 200.0f;
	constexpr float minCenterWidth = 260.0f;

	const float paneWidth = (std::max)(1.0f, avail.x - Editor::GetSplitterExtent() * 2.0f);
	float leftWidth = (std::max)(m_LeftPaneWidth, minSideWidth);
	float rightWidth = (std::max)(m_RightPaneWidth, minSideWidth);
	if (paneWidth >= minSideWidth * 2.0f + minCenterWidth)
	{
		const float maxSideSum = paneWidth - minCenterWidth;
		if (leftWidth + rightWidth > maxSideSum)
		{
			const float scale = maxSideSum / (leftWidth + rightWidth);
			leftWidth = std::clamp(leftWidth * scale, minSideWidth, maxSideSum - minSideWidth);
			rightWidth = maxSideSum - leftWidth;
		}
	}
	else
	{
		// 창이 좁으면 저장한 선호 폭은 유지하고 이번 프레임만 비율로 나눈다.
		leftWidth = paneWidth * 0.3f;
		rightWidth = paneWidth * 0.3f;
	}
	float centerWidth = (std::max)(1.0f, paneWidth - leftWidth - rightWidth);

	// 1. [좌측 패널]: 3D 프리뷰 + 머티리얼 설정
	DrawLeftPane(leftWidth, availHeight);

	// 수직 스플리터 1: 좌측 ↔ 중앙 (드래그했을 때만 선호 폭을 갱신)
	if (Editor::SplitterV("##SplitterLeftCenter", &leftWidth, &centerWidth, minSideWidth, minCenterWidth, availHeight))
		m_LeftPaneWidth = leftWidth;

	// 2. [중앙 패널]: 셰이더 그래프 캔버스. 그래프가 없는 머티리얼은 안내와 만들기 버튼을 보여 준다.
	if (m_GraphReady)
		DrawCenterCanvasPane(centerWidth, availHeight);
	else
		DrawNoShaderGraphState(centerWidth, availHeight);

	// 수직 스플리터 2: 중앙 ↔ 우측
	if (Editor::SplitterV("##SplitterCenterRight", &centerWidth, &rightWidth, minCenterWidth, minSideWidth, availHeight))
		m_RightPaneWidth = rightWidth;

	// 3. [우측 패널]: 선택한 노드 속성 + 셰이더 빌드 정보
	DrawRightInspectorPane(rightWidth, availHeight);

	if (!IsHistoryGestureActive()) CommitDocumentEdit();
}

void MaterialEditor::DrawLeftPane(float width, float height)
{
	// 1. 바깥 컨테이너 패딩 0 및 마우스 휠 스크롤/스크롤바 완전 차단 (가로 1칸 밀림 원천 방지)
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	if (ImGui::BeginChild("##MaterialLeftPane", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		const float minPreviewH = 120.0f;
		const float minSettingsH = 150.0f;
		const float usableHeight = (std::max)(1.0f, ImGui::GetContentRegionAvail().y - Editor::GetSplitterExtent());
		m_PreviewHeight = std::clamp(m_PreviewHeight, minPreviewH, (std::max)(minPreviewH, usableHeight - minSettingsH));
		const float settingsHeight = (std::max)(1.0f, usableHeight - m_PreviewHeight);

		// ── 1-A. 상단: 3D 머티리얼 프리뷰 위젯 (스크롤바 피드백 진동 및 매 프레임 RT 재생성 깜빡임 차단) ──
		if (ImGui::BeginChild("##MaterialPreviewContainer", ImVec2(0.0f, m_PreviewHeight), true,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			m_PreviewRenderer.DrawUI(m_Material);
		}
		ImGui::EndChild();

		// ── 수평 스플리터: 프리뷰 ↕ 파이프라인/셰이더 설정 ──
		float curSettingsH = settingsHeight;
		Editor::SplitterH("##SplitterPreviewSettings", &m_PreviewHeight, &curSettingsH, minPreviewH, minSettingsH);

		// ── 1-B. 하단: 파이프라인 / 셰이더 / 바인딩 / 파라미터 상세 설정 ──
		if (ImGui::BeginChild("##MaterialDetailsScroll", ImVec2(0.0f, curSettingsH), true))
		{
			ImGui::SetScrollX(0.0f); // 수평 1칸 밀림 방지: 가로 스크롤 위치 강제 0 고정
			auto autoFixCallback = m_IsReadOnly ? std::function<void()>{} : [this]()
			{
				if (!m_Material || m_IsReadOnly) return;
				auto& rm = Engine::ResourceManager::Get();
				bool anyFixed = false;
				std::vector<Engine::MissingResourceEntry> remaining;
				for (const auto& entry : m_MissingResources)
				{
					bool fixed = false;
					if (entry.ExpectedResourceType.find("Texture") != std::string::npos)
					{
						const auto found = FindNearbyReplacementAsset(m_TargetResourcePath, entry);
						if (!found.empty())
						{
							auto loaded = rm.GetResourceHandle<Engine::Texture>(found.wstring());
							if (!loaded.IsValid())
								loaded = Engine::ResourceHandle<Engine::Texture>(rm.LoadFile(found.wstring()));
							if (loaded.IsValid())
							{
								for (const auto& binding : m_Material->GetTextureBindings())
								{
									if (!binding.texture.IsValid())
									{
										m_Material->SetTextureBySlot(binding.slot, loaded);
										fixed = true;
										anyFixed = true;
										break;
									}
								}
							}
						}
					}
					if (!fixed) remaining.push_back(entry);
				}
				m_MissingResources = std::move(remaining);
				if (anyFixed)
				{
					m_Material->IncreaseVersion();
					m_History.MarkEdited();
				}
			};
			DrawMissingResourcesBanner(m_MissingResources, std::move(autoFixCallback));
			if (auto* instance = dynamic_cast<Engine::MaterialInstance*>(m_Material))
			{
				const bool canEdit = !m_IsReadOnly;
				auto baseHandle = instance->GetBaseMaterialHandle();
				auto tableStyle = EditorUI::InspectorPropertyTableStyle();
				const float availWidth = ImGui::GetContentRegionAvail().x;
				tableStyle.LabelWidth = std::clamp(availWidth * 0.42f, 110.0f, 145.0f);

				if (EditorUI::BeginPropertyTable("##BaseMaterialTable", tableStyle))
				{
					EditorUI::PropertyRow("MaterialEditor.BaseMaterialSlot");
					if (Editor::DrawInspectorResourcePicker(baseHandle, canEdit, true) && canEdit)
					{
						if (baseHandle != instance->GetBaseMaterialHandle())
						{
							instance->SetBaseMaterial(baseHandle);
							instance->IncreaseVersion();
							if (!instance->HasShaderGraph())
							{
								m_ShaderGraph = {};
								m_GraphReady = false;
								m_LiveCompileCooldown = 0.0f;
								TryLoadLinkedShaderGraph();
							}
							m_History.MarkEdited();
							m_PreviewDirtyTimer = 0.2f;
						}
					}
					EditorUI::EndPropertyTable();
				}

				if (!instance->GetBaseMaterial())
					ImGui::TextDisabled("%s", LOCAL_CSTR("MaterialEditor.BaseMaterialMissing"));
			}
			DrawPipelineSettings();
			DrawShaderSettings();
			DrawTextureBindings();
			DrawParameters();
			DrawOutputPreview();
			DrawCustomFunctions();
			DrawSubgraphs();
		}
		ImGui::EndChild();
		// 노드 인스펙터에서도 열 수 있으므로 함수 목록 접힘과 무관하게 그린다.
		DrawCustomFunctionEditor();
		DrawSubgraphInterfaceEditor();
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
}

void MaterialEditor::DrawPipelineSettings()
{
	if (!ImGui::CollapsingHeader(LOCAL_CSTR("MaterialEditor.PipelineSettings"), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const bool readOnly = m_IsReadOnly || !m_Material;
	ImGui::BeginDisabled(readOnly);

	// ── 라벨과 값의 비율 조정: 가용 폭의 42%를 라벨로 할당 (110px ~ 145px 범위 제한) ──
	auto tableStyle = EditorUI::InspectorPropertyTableStyle();
	const float availWidth = ImGui::GetContentRegionAvail().x;
	tableStyle.LabelWidth = std::clamp(availWidth * 0.42f, 110.0f, 145.0f);

	if (EditorUI::BeginPropertyTable("##PipelineSettingsTable", tableStyle))
	{
		// 0. 기본 렌더 패스 (Primary Pass Type)
		constexpr Engine::ERenderPassType primaryPassValues[] = {
			Engine::ERenderPassType::Geometry,
			Engine::ERenderPassType::ForwardTransparent,
			Engine::ERenderPassType::Distortion,
			Engine::ERenderPassType::Forward,
			Engine::ERenderPassType::UI,
			Engine::ERenderPassType::PostProcess,
			Engine::ERenderPassType::Custom
		};
		constexpr const char* const primaryPassKeys[] = {
			"MaterialOption.Geometry",
			"MaterialOption.ForwardTransparent",
			"MaterialOption.Distortion",
			"MaterialOption.Forward",
			"MaterialOption.UI",
			"MaterialOption.PostProcess",
			"MaterialOption.Custom"
		};
		int primaryPassIdx = -1;
		for (int i = 0; i < static_cast<int>(IM_ARRAYSIZE(primaryPassValues)); ++i)
		{
			if (primaryPassValues[i] == m_Material->GetPrimaryPassType())
			{
				primaryPassIdx = i;
				break;
			}
		}
		EditorUI::PropertyRow("MaterialEditor.PrimaryPassType");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (LocalizedCombo("###PrimaryPassType", &primaryPassIdx, primaryPassKeys) && primaryPassIdx >= 0)
		{
			const auto nextPass = primaryPassValues[primaryPassIdx];
			if (nextPass != m_Material->GetPrimaryPassType())
			{
				if (IsGraphShader(m_Material->GetVertexShaderHandle())) m_Material->SetVertexShaderHandle({});
				if (IsGraphShader(m_Material->GetPixelShaderHandle())) m_Material->SetPixelShaderHandle({});
			}
			m_Material->SetPrimaryPassType(nextPass);

			// PrimaryPassType과 BlendMode의 모순을 방지하기 위한 권장 프리셋 자동 보정
			const auto curBlend = m_Material->GetBlendMode();
			if (nextPass == Engine::ERenderPassType::Distortion)
			{
				m_Material->SetBlendMode(Engine::EBlendMode::Distortion);
			}
			else if (nextPass == Engine::ERenderPassType::ForwardTransparent &&
				(curBlend == Engine::EBlendMode::Opaque || curBlend == Engine::EBlendMode::Masked || curBlend == Engine::EBlendMode::Distortion))
			{
				m_Material->SetBlendMode(Engine::EBlendMode::AlphaBlend);
			}
			else if ((nextPass == Engine::ERenderPassType::Geometry || nextPass == Engine::ERenderPassType::Forward) &&
				(curBlend == Engine::EBlendMode::AlphaBlend || curBlend == Engine::EBlendMode::Additive || curBlend == Engine::EBlendMode::PureAdditive || curBlend == Engine::EBlendMode::NonPremultiplied || curBlend == Engine::EBlendMode::Distortion))
			{
				m_Material->SetBlendMode(Engine::EBlendMode::Opaque);
			}

			m_Material->IncreaseVersion();
			m_History.MarkEdited();
			m_PreviewDirtyTimer = 0.2f;
			if (m_GraphReady && HasLinkedShaderGraph())
			{
				InvalidateShaderBuild();
				if (m_AutoCompileEnabled) m_LiveCompileCooldown = 0.05f;
			}
		}

		EditorUI::PropertyRow("MaterialEditor.GraphPassRole");
		const char* graphPassKey = "MaterialEditor.GraphPassManual";
		if (HasLinkedShaderGraph())
		{
			if (HasInheritedShaderGraph()) graphPassKey = "MaterialEditor.GraphInherited";
			else if (SupportsGraphPass(m_Material->GetPrimaryPassType())) graphPassKey = "MaterialEditor.GraphPassGenerated";
			else graphPassKey = "MaterialEditor.GraphPassUnsupported";
		}
		ImGui::TextWrapped("%s", LOCAL_CSTR(graphPassKey));

		if (m_Material->GetPrimaryPassType() == Engine::ERenderPassType::Geometry &&
			m_Material->GetDomain() == Engine::EMaterialDomain::Surface)
		{
			constexpr const char* shadingKeys[] = {
				"MaterialEditor.ShadingDefaultLit", "MaterialEditor.ShadingUnlit",
				"MaterialEditor.ShadingToon", "MaterialEditor.ShadingSubsurface",
				"MaterialEditor.ShadingClearCoat", "MaterialEditor.ShadingCloth", "MaterialEditor.ShadingAnisotropic"
			};
			// 항목 = 엔진 모델 0~6, 프로젝트 모델 8~15(G13). 7은 엔진 예약이라 고를 수 없다.
			constexpr int engineModelCount = IM_ARRAYSIZE(shadingKeys);
			constexpr int projectModelFirst = static_cast<int>(Engine::EShadingModel::Project8);
			constexpr int projectModelCount = 8;
			std::array<std::string, engineModelCount + projectModelCount> shadingLabels;
			std::array<const char*, engineModelCount + projectModelCount> shadingItems{};
			for (int i = 0; i < static_cast<int>(shadingLabels.size()); ++i)
			{
				shadingLabels[i] = i < engineModelCount ? std::string(LOCAL_CSTR(shadingKeys[i]))
					: LOCAL_FMT("MaterialEditor.ShadingProject", projectModelFirst + i - engineModelCount);
				shadingItems[i] = shadingLabels[i].c_str();
			}
			const int shadingValue = static_cast<int>(m_Material->GetShadingModel());
			int shadingIndex = shadingValue < engineModelCount ? shadingValue
				: shadingValue >= projectModelFirst && shadingValue < projectModelFirst + projectModelCount
				? engineModelCount + shadingValue - projectModelFirst : 0;
			EditorUI::PropertyRow("PROP_MATERIAL_SHADING_MODEL");
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::BeginDisabled(dynamic_cast<const Engine::MaterialInstance*>(m_Material) != nullptr);
			if (ImGui::Combo("###ShadingModel", &shadingIndex, shadingItems.data(), static_cast<int>(shadingItems.size())) && shadingIndex >= 0)
			{
				const int nextValue = shadingIndex < engineModelCount ? shadingIndex : projectModelFirst + shadingIndex - engineModelCount;
				m_Material->SetShadingModel(static_cast<Engine::EShadingModel>(nextValue));
				m_History.MarkEdited();
			}
			ImGui::EndDisabled();
		}

		// 1. 블렌드 모드 (EBlendMode: 비트마스크 열거형 매핑)
		constexpr Engine::EBlendMode blendValues[] = {
			Engine::EBlendMode::Opaque,
			Engine::EBlendMode::Masked,
			Engine::EBlendMode::AlphaBlend,
			Engine::EBlendMode::Additive,
			Engine::EBlendMode::PureAdditive,
			Engine::EBlendMode::NonPremultiplied,
			Engine::EBlendMode::Distortion
		};
		constexpr const char* const blendKeys[] = {
			"MaterialOption.Opaque",
			"MaterialOption.Masked",
			"MaterialOption.Translucent",
			"MaterialOption.Additive",
			"MaterialOption.PureAdditive",
			"MaterialOption.NonPremultiplied",
			"MaterialOption.Distortion"
		};
		int blendIdx = -1;
		for (int i = 0; i < static_cast<int>(IM_ARRAYSIZE(blendValues)); ++i)
		{
			if (blendValues[i] == m_Material->GetBlendMode())
			{
				blendIdx = i;
				break;
			}
		}
		EditorUI::PropertyRow("MaterialEditor.BlendMode");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (LocalizedCombo("###BlendMode", &blendIdx, blendKeys) && blendIdx >= 0)
		{
			m_Material->SetBlendMode(blendValues[blendIdx]);
			m_History.MarkEdited();
		}

		// 1-1. Masked 알파 기준값 (GBuffer와 섀도맵이 같은 값으로 픽셀을 버린다)
		if (m_Material->GetBlendMode() == Engine::EBlendMode::Masked)
		{
			float alphaCutoff = m_Material->GetAlphaCutoff();
			EditorUI::PropertyRow("MaterialEditor.AlphaCutoff");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::SliderFloat("###AlphaCutoff", &alphaCutoff, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
			{
				m_Material->SetAlphaCutoff(alphaCutoff);
				m_Material->IncreaseVersion();
				m_History.MarkEdited();
				m_PreviewDirtyTimer = 0.2f;
			}
		}

		// 2. 컬링 모드 (ECullMode)
		constexpr Engine::ECullMode cullValues[] = {
			Engine::ECullMode::None,
			Engine::ECullMode::Front,
			Engine::ECullMode::Back
		};
		constexpr const char* const cullKeys[] = {
			"MaterialOption.None",
			"MaterialOption.Front",
			"MaterialOption.Back"
		};
		int cullIdx = -1;
		for (int i = 0; i < static_cast<int>(IM_ARRAYSIZE(cullValues)); ++i)
		{
			if (cullValues[i] == m_Material->GetCullMode())
			{
				cullIdx = i;
				break;
			}
		}
		EditorUI::PropertyRow("MaterialEditor.CullMode");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (LocalizedCombo("###CullMode", &cullIdx, cullKeys) && cullIdx >= 0)
		{
			m_Material->SetCullMode(cullValues[cullIdx]);
			m_History.MarkEdited();
		}

		// 3. 채우기 모드 (EFillMode: Solid=1, Wireframe=0)
		constexpr Engine::EFillMode fillValues[] = {
			Engine::EFillMode::Solid,
			Engine::EFillMode::Wireframe
		};
		constexpr const char* const fillKeys[] = {
			"MaterialOption.Solid",
			"MaterialOption.Wireframe"
		};
		int fillIdx = -1;
		for (int i = 0; i < static_cast<int>(IM_ARRAYSIZE(fillValues)); ++i)
		{
			if (fillValues[i] == m_Material->GetFillMode())
			{
				fillIdx = i;
				break;
			}
		}
		EditorUI::PropertyRow("MaterialEditor.FillMode");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (LocalizedCombo("###FillMode", &fillIdx, fillKeys) && fillIdx >= 0)
		{
			m_Material->SetFillMode(fillValues[fillIdx]);
			m_History.MarkEdited();
		}

		// 4. 깊이 모드 (EDepthMode)
		constexpr Engine::EDepthMode depthValues[] = {
			Engine::EDepthMode::None,
			Engine::EDepthMode::ReadOnly,
			Engine::EDepthMode::ReadWrite
		};
		constexpr const char* const depthKeys[] = {
			"MaterialOption.None",
			"MaterialOption.ReadOnly",
			"MaterialOption.ReadWrite"
		};
		int depthIdx = -1;
		for (int i = 0; i < static_cast<int>(IM_ARRAYSIZE(depthValues)); ++i)
		{
			if (depthValues[i] == m_Material->GetDepthMode())
			{
				depthIdx = i;
				break;
			}
		}
		EditorUI::PropertyRow("MaterialEditor.DepthMode");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (LocalizedCombo("###DepthMode", &depthIdx, depthKeys) && depthIdx >= 0)
		{
			m_Material->SetDepthMode(depthValues[depthIdx]);
			m_History.MarkEdited();
		}

		// 5. 깊이 비교 연산 (ECompareOp)
		constexpr Engine::ECompareOp compValues[] = {
			Engine::ECompareOp::Never,
			Engine::ECompareOp::Less,
			Engine::ECompareOp::Equal,
			Engine::ECompareOp::LessOrEqual,
			Engine::ECompareOp::Greater,
			Engine::ECompareOp::NotEqual,
			Engine::ECompareOp::GreaterOrEqual,
			Engine::ECompareOp::Always
		};
		constexpr const char* const compKeys[] = {
			"MaterialOption.Never",
			"MaterialOption.Less",
			"MaterialOption.Equal",
			"MaterialOption.LessEqual",
			"MaterialOption.Greater",
			"MaterialOption.NotEqual",
			"MaterialOption.GreaterEqual",
			"MaterialOption.Always"
		};
		int compIdx = -1;
		for (int i = 0; i < static_cast<int>(IM_ARRAYSIZE(compValues)); ++i)
		{
			if (compValues[i] == m_Material->GetDepthCompareOp())
			{
				compIdx = i;
				break;
			}
		}
		EditorUI::PropertyRow("MaterialEditor.DepthCompareOp");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (LocalizedCombo("###DepthCompareOp", &compIdx, compKeys) && compIdx >= 0)
		{
			m_Material->SetDepthCompareOp(compValues[compIdx]);
			m_History.MarkEdited();
		}

		EditorUI::EndPropertyTable();
	}

	ImGui::EndDisabled();
}

