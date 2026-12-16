#include "MaterialEditor.h"
#include "GraphCanvas.h"
#include "EditorAssetFactory.h"
#include "TextureMapRole.h"
#include "NodeEditorUI.h"
#include "AsyncResourceOpenService.h"
#include "EditorUI.h"
#include "ShortcutManager.h"
#include "Material.h"
#include "MaterialInstance.h"
#include "ResourceManager.h"
#include "AssetPathRelocation.h"
#include "PlatformPath.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "Logger.h"
#include "LocalizationManager.h"
#include "ResourcePicker.h"
#include "AssetCache.h"
#include "NotificationManager.h"
#include "Graph.h"
#include "GraphFile.h"
#include "GraphMessageLocalization.h"
#include "GraphRegistry.h"
#include "ShaderGraphCompiler.h"
#include "ReflectionRegistry.h"
#include "IconsFontAwesome7.h"
#include "AssetPathPicker.h"
#include "ReflectionPropertyDrawer.h"
#include <reflection/Metadata.h>
#include <archive/JsonArchive.h>
#include <functional>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <unordered_set>
#include <fmt/ranges.h>

namespace
{
// 머티리얼 상수와 값을 주고받는 표면 출력(MaterialOutput·SurfaceOutput). 여럿이면 active가 켜진 노드를 우선한다.
const Engine::GraphNode* FindSurfaceOutputNode(const Engine::Graph& graph)
{
	const Engine::GraphNode* fallback = nullptr;
	for (const auto& node : graph.GetNodes())
	{
		if (node.Type != "Shader.MaterialOutput" && node.Type != "Shader.SurfaceOutput") continue;
		const auto value = node.InputValues.find("active");
		const auto* active = value == node.InputValues.end() ? nullptr : std::get_if<bool>(&value->second);
		if (!active || *active) return &node;
		if (!fallback) fallback = &node;
	}
	return fallback;
}

std::pair<Engine::EGraphPinType, Engine::GraphValue> ReadGraphParameterDefault(const Engine::MaterialParameter& param)
{
	using Type = Engine::EGraphPinType;
	const auto read = [&]<typename T>(T value)
	{
		if (param.defaultValue.size() >= sizeof(T))
			std::memcpy(&value, param.defaultValue.data(), sizeof(T));
		return value;
	};
	switch (param.type)
	{
	case Engine::EMaterialParameterType::Float: return { Type::Float, read(0.0f) };
	case Engine::EMaterialParameterType::Float2: return { Type::Float2, read(std::array<float, 2>{}) };
	case Engine::EMaterialParameterType::Float3: return { Type::Float3, read(std::array<float, 3>{}) };
	case Engine::EMaterialParameterType::Float4: return { Type::Float4, read(std::array<float, 4>{}) };
	case Engine::EMaterialParameterType::Int: return { Type::Int, static_cast<std::int64_t>(read(int32{})) };
	case Engine::EMaterialParameterType::Bool: return { Type::Bool, read(false) };
	default: return { Type::Execution, {} };
	}
}

template<size_t N>
bool LocalizedCombo(const char* label, int* selected, const char* const (&keys)[N])
{
	std::array<std::optional<Engine::LocalizedText>, N> labels;
	std::array<const char*, N> items{};
	auto& localization = Engine::LocalizationManager::Get();

	for (size_t i = 0; i < N; ++i)
	{
		labels[i].emplace(localization.GetTextForDisplay(keys[i]));
		items[i] = labels[i]->c_str();
	}

	return ImGui::Combo(label, selected, items.data(), static_cast<int>(N));
}

bool IsShaderGraphFile(const std::filesystem::path& path)
{
	return Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring())).ends_with(".bamgraph.json");
}

// 셰이더 그래프 연결 피커. 그래프 패널·콘텐츠 브라우저의 그래프 표시와 같은 아이콘을 쓴다.
const Editor::AssetPathPickerDesc ShaderGraphPicker{ { ICON_FA_DIAGRAM_PROJECT, ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "GRAPH" }, IsShaderGraphFile };

std::string GetResourceDisplayName(const Engine::Resource* res)
{
	if (!res) return LOCAL("MaterialEditor.NoResource");
	const std::wstring& key = res->GetKey();
	if (key.empty()) return LOCAL("MaterialEditor.EmptyResourceKey");
	return std::filesystem::path(key).filename().string();
}
}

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

		// ── 1-A. 상단: 3D 머티리얼 프리뷰 위젯 ──
		if (ImGui::BeginChild("##MaterialPreviewContainer", ImVec2(0.0f, m_PreviewHeight), true))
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
