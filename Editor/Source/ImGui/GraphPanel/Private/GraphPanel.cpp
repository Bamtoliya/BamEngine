#include "GraphPanel.h"
#include "GraphCanvas.h"
#include "EditorUI.h"
#include "EditorSettings.h"
#include "ImGuiSplitter.h"
#include "NodeEditorUI.h"
#include "AssetPathRelocation.h"
#include "AssetFileActions.h"
#include "AssetPathPicker.h"
#include "GraphMessageLocalization.h"
#include "GraphSystem.h"
#include "ReflectionPropertyDrawer.h"
#include "PlatformPath.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include "LocalizationManager.h"
#include "ReflectionRegistry.h"
#include "FileDialogs.h"
#include "PIEManager.h"
#include "Logger.h"
#include "HotReloadManager.h"
#include "ModuleHotReloadManager.h"
#include <imgui_node_editor.h>
#include "NotificationManager.h"

namespace ed = ax::NodeEditor;

namespace
{
	template<typename T>
	bool IsGraphResourceFile(const std::filesystem::path& path)
	{
		const auto filename = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return Editor::Detail::IsResourceExtensionCompatible<T>(filename);
	}

	Editor::AssetPathPickerDesc GraphAssetPicker(Engine::EGraphPinAsset asset)
	{
		using Asset = Engine::EGraphPinAsset;
		switch (asset)
		{
		case Asset::Audio:
			return { Editor::Detail::GetResourceVisual<Engine::AudioClip>({}), IsGraphResourceFile<Engine::AudioClip> };
		case Asset::ParticleEffect:
			return { Editor::Detail::GetResourceVisual<Engine::ParticleEffect>({}), IsGraphResourceFile<Engine::ParticleEffect> };
		case Asset::CompositeEffect:
			return { Editor::Detail::GetResourceVisual<Engine::CompositeEffect>({}), IsGraphResourceFile<Engine::CompositeEffect> };
		case Asset::Prefab:
			return { { ICON_FA_CUBES }, Editor::AssetFileActions::IsPrefabFile };
		case Asset::Scene:
			return { { ICON_FA_CLAPPERBOARD }, Editor::AssetFileActions::IsSceneFile };
		case Asset::Csv:
			return { { ICON_FA_TABLE }, [](const std::filesystem::path& path)
				{ return Engine::ToLowerWStr(path.extension().wstring()) == L".csv"; } };
		default: return {};
		}
	}

	auto FindGraphBreakpointSet(auto& breakpoints, const std::filesystem::path& path)
	{
		const auto exact = breakpoints.find(path.wstring());
		if (exact != breakpoints.end()) return exact;
		return std::ranges::find_if(breakpoints, [&path](const auto& entry)
		{
			return Engine::PlatformPath::IsSamePath(entry.first, path);
		});
	}
}

bool GraphPanel::PrepareAssetPathRelocation(AssetPathRelocation& relocation)
{
	// Graph values can contain paths without resource handles; only a filename change is supported here.
	if (relocation.Rewrites(m_Logic.FilePath) || !PrepareTargetPathRelocation(relocation))
		return false;
	relocation.Add(m_Logic.FilePath);
	decltype(m_Breakpoints) movedBreakpoints;
	for (const auto& [key, nodes] : m_Breakpoints)
	{
		const auto path = Engine::PlatformPath::Normalize(key);
		const auto mapped = Engine::PlatformPath::RemapFilePath(path, relocation.Changes());
		if (mapped != path) movedBreakpoints.emplace(mapped.wstring(), nodes);
	}
	if (!movedBreakpoints.empty())
	{
		auto updated = m_Breakpoints;
		std::erase_if(updated, [&relocation, &movedBreakpoints](const auto& entry)
		{
			const auto path = Engine::PlatformPath::Normalize(entry.first);
			return Engine::PlatformPath::RemapFilePath(path, relocation.Changes()) != path ||
				FindGraphBreakpointSet(movedBreakpoints, path) != movedBreakpoints.end();
		});
		updated.merge(movedBreakpoints);
		relocation.AfterCommit([this, updated = std::move(updated)]() mutable { m_Breakpoints.swap(updated); });
	}
	return true;
}

#pragma region Constructor&Destructor
GraphPanel::GraphPanel()
{
	m_Name = L"Graph"; m_DisplayNameKey = "GraphPanel.Title";
	m_LogicHistory.Reset(m_Logic.Data);
	m_LastDiagnostic = m_Registry.RegisterBuiltins();

	m_Ready = m_LastDiagnostic.Succeeded();
	if (m_Ready && ReflectionRegistry::IsCreated())
	{
		m_ExecutionReflection = ReflectionRegistry::Get().GetRegistry();
		m_LastDiagnostic = RegisterReflectedGraphNodes(m_Registry, m_ExecutionReflection);
	}

	Engine::GraphSystem::SetNodeExecuteHook([this](const std::wstring& path, Engine::GraphNodeId node)
		{
			auto it = FindGraphBreakpointSet(m_Breakpoints, path);
			if (it != m_Breakpoints.end() && it->second.contains(node))
			{
				m_HitBreakpointNode = node;
				if (PIEManager::IsCreated())
				{
					PIEManager::Get().Pause(); // 에디터가 게임을 즉시 일시정지!
				}
				BAM_LOG(Warn, "Editor", "Breakpoint", "Breakpoint HIT at node #{}! Game paused.", node);
			}
		});

	if (HotReloadManager::IsCreated())
	{
		HotReloadManager::Get().GetModuleReloader().RegisterPostReloadCallback([this]()
			{
				if (ReflectionRegistry::IsCreated())
				{
					m_ExecutionReflection = ReflectionRegistry::Get().GetRegistry();
					m_Registry.ClearReflectedNodes();
					(void)RegisterReflectedGraphNodes(m_Registry, m_ExecutionReflection);
				}
				m_NodeCandidates.clear(); // 우클릭 검색 팔레트 목록 즉시 갱신

				m_Logic.Data.Reconcile(m_Registry);

				BuildDocumentViews(m_Logic); // 캔버스 노드의 신규 핀 실시간 갱신
				BAM_LOG(Info, "GraphPanel", "HotReload", "Graph nodes and pins synchronized with hot-reloaded module.");
			});
	}
}

GraphPanel::~GraphPanel()
{
	Free();
	Engine::GraphSystem::SetNodeExecuteHook(nullptr);
}

void GraphPanel::Free()
{
	if (s_ActiveGraphPanel == this)
		s_ActiveGraphPanel = nullptr;
	InvalidateExecution();
	m_ExecutionReflection = {};
	if (m_Logic.Context)
	{
		ed::DestroyEditor(m_Logic.Context);
		m_Logic.Context = nullptr;
	}
	m_Ready = false;
	__super::Free();
}
#pragma endregion

#pragma region Loop
void GraphPanel::OnResourceWindowVisibility(bool visible)
{
	if (visible)
	{
		if (m_Focused)
		{
			s_ActiveGraphPanel = this;
			MarkActiveCanvas();
		}
		return;
	}

	auto* previousContext = ed::GetCurrentEditor();
	SuspendDocument();
	if (m_Open || previousContext != m_Logic.Context)
		ed::SetCurrentEditor(previousContext);
}

void GraphPanel::ReleaseResourceDocument()
{
	auto* current = ed::GetCurrentEditor();
	auto* previous = (current == m_Logic.Context) ? nullptr : current;
	SuspendDocument();
	InvalidateExecution();
	if (s_ActiveGraphPanel == this) s_ActiveGraphPanel = nullptr;
	if (m_Logic.Context) ed::DestroyEditor(m_Logic.Context);
	m_Logic = GraphDocument(EGraphDomain::Logic);
	m_LogicHistory.Reset(m_Logic.Data);
	ed::SetCurrentEditor(previous);
	m_DebugEntity = entt::null;
	m_LinkPulseTimers.clear();
	m_LastDebugTraceSequence = 0;
	m_HitBreakpointNode = 0;
	m_EditingCommentNode = 0;
	m_LastDiagnostic = {};
	m_NodeCandidates.clear();
	m_NodeSearch[0] = '\0';
}

void GraphPanel::DrawResourceFrame()
{
	auto* previousContext = ed::GetCurrentEditor();
	const bool restorePrevious = (previousContext && previousContext == m_Logic.Context);
	if (m_Ready) ActivateDocument();
	ResourceEditorInterface::DrawResourceFrame();
	if (!IsHistoryGestureActive())
		CommitDocumentEdit(m_Logic);
	ed::SetCurrentEditor(restorePrevious ? m_Logic.Context : previousContext);
}

bool GraphPanel::IsDocumentDirty(const GraphDocument& document) const
{
	return document.Data.GetRevision() != document.RecordedRevision || m_LogicHistory.IsDirty();
}

bool GraphPanel::CommitDocumentEdit(GraphDocument& document)
{
	if (document.RecordedRevision == document.Data.GetRevision()) return true;
	m_LogicHistory.MarkEdited();
	if (!m_LogicHistory.Record(document.Data, [this](const auto& graph) { return ApplyDocumentSnapshot(graph); },
		LOCAL("History.Command.EditProperty")))
		return false;
	document.RecordedRevision = document.Data.GetRevision();
	return true;
}

bool GraphPanel::ApplyDocumentSnapshot(const Engine::Graph& graph)
{
	auto& document = GetDocument();
	if (graph.GetDomain() != document.Data.GetDomain()) return false;
	GraphDocument candidate(graph.GetDomain());
	candidate.Data = graph;
	candidate.FilePath = document.FilePath;
	candidate.FileResult = document.FileResult;
	if (!InitializeDocumentCanvas(candidate)) return false;
	ReplaceDocument(std::move(candidate));
	return true;
}

bool GraphPanel::CanUndoDocument() const
{
	const auto& document = GetDocument();
	if (document.RecordedRevision != document.Data.GetRevision()) return !IsHistoryGestureActive();
	return m_LogicHistory.CanUndo();
}

bool GraphPanel::CanRedoDocument() const
{
	const auto& document = GetDocument();
	return document.RecordedRevision == document.Data.GetRevision() && m_LogicHistory.CanRedo();
}

void GraphPanel::UndoDocument()
{
	if (CanUndoDocument() && CommitDocumentEdit(GetDocument())) m_LogicHistory.Undo();
}

void GraphPanel::RedoDocument()
{
	if (CanRedoDocument()) m_LogicHistory.Redo();
}

void GraphPanel::DrawCustomContent()
{
	if (m_Ready)
	{
		UpdateExecution();
		UpdateLiveDebugging();

		const auto avail = ImGui::GetContentRegionAvail();
		const auto& style = ImGui::GetStyle();
		const float footerHeight = ImGui::GetTextLineHeightWithSpacing() * 2 +
			style.CellPadding.y * 2 + style.ItemSpacing.y;
		const float height = avail.y - footerHeight;
		const float paneWidth = avail.x - GetSplitterExtent();
		ImGui::PushID(static_cast<int>(EGraphDomain::Logic));
		if (paneWidth >= 2.0f && height > GetSplitterExtent() + 2.0f)
		{
			const float fontSize = ImGui::GetFontSize();
			const float minDetails = std::min(fontSize * 16.0f, paneWidth * 0.5f);
			const float minCanvas = std::min(fontSize * 14.0f, paneWidth * 0.5f);
			const float maxDetails = paneWidth - minCanvas;
			const float detailsWidth = std::clamp(m_DetailsWidthInFonts * fontSize, minDetails, maxDetails);

			constexpr ImGuiWindowFlags containerFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
			if (ImGui::BeginChild("##GraphCanvasPane", ImVec2(paneWidth - detailsWidth, height),
				ImGuiChildFlags_None, containerFlags))
				DrawCanvas(ImGui::GetContentRegionAvail().y);
			else
			{
				SuspendDocument();
				m_Executor.Pause();
			}
			ImGui::EndChild();

			if (const float drag = SplitterBar("##GraphCanvasSplitter", ImGuiAxis_X, height); drag != 0.0f)
				m_DetailsWidthInFonts = std::clamp(detailsWidth - drag, minDetails, maxDetails) / fontSize;
			if (ImGui::BeginChild("##GraphDetailsPane", ImVec2(0.0f, height), ImGuiChildFlags_None, containerFlags))
				DrawDetails();
			ImGui::EndChild();
		}
		else
		{
			SuspendDocument();
			m_Executor.Pause();
		}
		ImGui::PopID();
	}
	DrawStatus();
}

void GraphPanel::DrawDetails()
{
	const auto avail = ImGui::GetContentRegionAvail();
	const float height = avail.y - GetSplitterExtent();
	if (height < 2.0f) return;

	const float fontSize = ImGui::GetFontSize();
	const float minProperties = std::min(fontSize * 6.0f, height * 0.5f);
	const float minTools = std::min(fontSize * 5.0f, height * 0.5f);
	const float maxProperties = height - minTools;
	const float propertiesHeight = std::clamp(m_PropertiesHeightInFonts * fontSize, minProperties, maxProperties);

	if (ImGui::BeginChild("##GraphProperties", ImVec2(0.0f, propertiesHeight), ImGuiChildFlags_Borders))
	{
		ImGui::SeparatorText(LOCAL_CSTR("GraphPanel.Properties"));
		DrawProperties();
	}
	ImGui::EndChild();

	if (const float drag = SplitterBar("##GraphDetailsSplitter", ImGuiAxis_Y, avail.x); drag != 0.0f)
		m_PropertiesHeightInFonts = std::clamp(propertiesHeight + drag, minProperties, maxProperties) / fontSize;

	if (ImGui::BeginChild("##GraphDetailsTools", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
	{
		DrawVariables();
		ImGui::Separator();
		DrawDiagnostics();
		ImGui::Separator();
		DrawExecutionTrace();
	}
	ImGui::EndChild();
}

void GraphPanel::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);
	workspace.SetSplitter("Graph.DetailsWidthInFonts", m_DetailsWidthInFonts);
	workspace.SetSplitter("Graph.PropertiesHeightInFonts", m_PropertiesHeightInFonts);
}

void GraphPanel::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	const float width = workspace.GetSplitter("Graph.DetailsWidthInFonts", 24.0f);
	const float height = workspace.GetSplitter("Graph.PropertiesHeightInFonts", 17.0f);
	if (std::isfinite(width) && width > 0.0f) m_DetailsWidthInFonts = width;
	if (std::isfinite(height) && height > 0.0f) m_PropertiesHeightInFonts = height;
}
#pragma endregion

#pragma region DrawUI
void GraphPanel::DrawCustomToolbar()
{
	if (!m_Ready) return;
	// 1. [파일 (File)] 메뉴
	auto& sm = ShortcutManager::Get();
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.File").c_str()))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.Open").c_str(), sm.GetShortcutHint("Graph.Open")))
			RequestOpenDocument();
		DrawSaveMenuItem();
		if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.SaveAs").c_str(), sm.GetShortcutHint("Graph.SaveAs")))
			SaveDocument(true);
		DrawCloseMenuItem();
		ImGui::EndMenu();
	}
	// 2. [편집 (Edit)] 메뉴
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		DrawHistoryMenuItems("Graph");
		ImGui::Separator();
		ACTION_MENU_ITEM(LOCAL_LABEL("GraphPanel.AddNode").c_str(), "Graph.AddNode");
		ACTION_MENU_ITEM(LOCAL_LABEL("GraphPanel.Delete").c_str(), "Graph.Delete");
		ImGui::Separator();
		ACTION_MENU_ITEM(LOCAL_LABEL("GraphPanel.Validate").c_str(), "Graph.Validate");
		ImGui::EndMenu();
	}
	// 3. [보기 (View)] 메뉴
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.View").c_str()))
	{
		ACTION_MENU_ITEM(LOCAL_LABEL("GraphPanel.ResetView").c_str(), "Graph.ResetView");
		ImGui::Separator();
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphPanel.Connection").c_str()))
		{
			if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.WireElectronic").c_str(), nullptr, m_WireStyle == EWireStyle::ElectronicHybrid))
				m_WireStyle = EWireStyle::ElectronicHybrid;
			if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.WireStraight").c_str(), nullptr, m_WireStyle == EWireStyle::Straight))
				m_WireStyle = EWireStyle::Straight;
			if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.WireCurved").c_str(), nullptr, m_WireStyle == EWireStyle::Curved))
				m_WireStyle = EWireStyle::Curved;
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}
	DrawExecutionMenu();
}

void GraphPanel::DrawCustomQuickAccess()
{
	if (!m_Ready) return;

	EditorUI::ToolbarLayout toolbar;
	DrawExecutionToolbar(toolbar);
	DrawDebugToolbar(toolbar);
	DrawFileToolbar(toolbar);
	if (GraphCommon::DrawResetViewToolbarIcon(toolbar, "GraphPanel.ResetView"))
		ResetCanvasView();
	int wireStyleIndex = static_cast<int>(m_WireStyle);
	if (GraphCommon::DrawWireStyleToolbarIcon(toolbar, wireStyleIndex))
		m_WireStyle = static_cast<EWireStyle>(wireStyleIndex);
}

bool GraphPanel::SaveDocument(bool saveAs)
{
	auto& document = GetDocument();
	auto path = document.FilePath;

	if (saveAs || path.empty())
	{
		const std::wstring defaultName = path.empty()
			? L"LogicGraph.bamgraph.json"
			: path.filename().wstring();

		std::wstring selectedPath;
		const std::vector<FileDialogFilter> filters{
			{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.GraphFiles")), L"*.bamgraph.json;*.json" }
		};

		if (!FileDialogs::SaveFileDialog(selectedPath, filters, defaultName, L"bamgraph.json", EFileDialogContext::GraphSave))
			return false;
		path = std::filesystem::path(selectedPath);
	}

	if (!ReflectionRegistry::IsCreated())
	{
		document.FileResult = {
			EGraphFileStage::Serialize,
			{ archive::ArchiveErrorCode::UnsupportedType, "ReflectionRegistry" }
		};
		return false;
	}

	if (!CommitDocumentEdit(document)) return false;
	const auto& reflection = ReflectionRegistry::Get();
	document.FileResult = SaveGraphJson(path, document.Data, m_Registry,
		reflection.GetRegistry(), reflection.GetPropertyCodecs());

	if (document.FileResult.Succeeded())
	{
		document.FilePath = std::move(path);
		m_LogicHistory.MarkSaved();
	}
	return document.FileResult.Succeeded();
}

bool GraphPanel::SavePendingResourceChanges()
{
	if (IsDocumentDirty(m_Logic) && !SaveDocument(false))
		return false;
	return true;
}

bool GraphPanel::FocusRetainedResource(const std::filesystem::path& path)
{
	if (m_Logic.FilePath.empty()) return false;
	std::error_code error;
	const auto retained = Engine::PlatformPath::ResolveProjectRelative(m_Logic.FilePath);
	if (retained != path && !std::filesystem::equivalent(retained, path, error)) return false;
	m_TargetResourcePath = m_Logic.FilePath;
	return true;
}

bool GraphPanel::IsSupported(const std::filesystem::path& assetPath) const
{
	const auto ext = assetPath.extension().wstring();
	const std::string lower = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(assetPath.filename().wstring()));
	return ext == L".bamgraph" || ext == L".graph" ||
		lower.ends_with(".bamgraph.json") || lower.ends_with(".graph.json");
}

void GraphPanel::SetTargetResource(const std::filesystem::path& assetPath)
{
	// 로드에 성공해야 대상이 바뀐다(LoadDocument가 m_TargetResourcePath를 갱신). 실패하면 기존 문서와 제목을 유지한다.
	LoadDocument(assetPath);
}

void GraphPanel::ReportLoadFailure(const std::filesystem::path& path, const Engine::GraphFileResult& result)
{
	// 어느 단계(읽기·역직렬화·검증)에서 무엇 때문에 실패했는지 알려야 사용자가 원인을 알 수 있다.
	const std::string detail = !result.ArchiveError.Field.empty() ?
		result.ArchiveError.Field : LocalizeGraphMessage(result.GraphError.Message);
	NotificationManager::Get().AddNotification(LOCAL("GraphPanel.Title"),
		LOCAL_FMT("GraphPanel.LoadFailed", Engine::Unicode::WideToUtf8(path.filename().wstring()), static_cast<int>(result.Stage), detail), ELogLevel::Warn);
}

bool GraphPanel::LoadDocument(const std::filesystem::path& path)
{
	if (!ReflectionRegistry::IsCreated())
	{
		auto& document = GetDocument();
		document.FileResult = {
			EGraphFileStage::Deserialize,
			{ archive::ArchiveErrorCode::UnsupportedType, "ReflectionRegistry" }
		};
		ReportLoadFailure(path, document.FileResult);
		return false;
	}

	GraphDocument candidate(EGraphDomain::Logic);
	candidate.FilePath = path;

	const auto& reflection = ReflectionRegistry::Get();
	const auto loaded = LoadGraphJson(candidate.FilePath, candidate.Data, m_Registry,
		reflection.GetRegistry(), reflection.GetPropertyCodecs());

	if (!loaded.Succeeded())
	{
		auto& document = GetDocument();
		document.FileResult = loaded;
		ReportLoadFailure(path, document.FileResult);
		return false;
	}

	if (candidate.Data.GetDomain() != EGraphDomain::Logic)
	{
		auto& document = GetDocument();
		document.FileResult = {
			EGraphFileStage::Validate,
			{},
			{ EGraphError::UnsupportedDomain, 0, {}, 0, "GraphPanel.FileDomainMismatch" }
		};
		ReportLoadFailure(path, document.FileResult);
		return false;
	}

	if (!InitializeDocumentCanvas(candidate))
	{
		GetDocument().FileResult = candidate.FileResult;
		ReportLoadFailure(path, candidate.FileResult);
		return false;
	}

	ReplaceDocument(std::move(candidate));
	m_LogicHistory.Reset(m_Logic.Data);
	m_TargetResourcePath = path;
	m_LastDiagnostic = {};
	m_AddPosition = ImVec2(40.0f, 40.0f);
	m_DragPin = 0;
	m_AddSource = {};
	m_NodeCandidates.clear();
	m_NodeSearch[0] = '\0';
	m_NodeMenuActive = false;
	m_FocusNodeSearch = false;
	m_OpenNodePopup = false;
	return true;
}

bool GraphPanel::InitializeDocumentCanvas(GraphDocument& candidate)
{
	auto previousRegistry = m_Registry;
	candidate.Data.RegisterDocumentNodes(m_Registry);
	const auto views = BuildDocumentViews(candidate);
	if (!views.Succeeded())
	{
		m_Registry = std::move(previousRegistry);
		candidate.FileResult = { EGraphFileStage::Validate, {}, views };
		return false;
	}

	candidate.Diagnostics = candidate.Data.Validate(m_Registry);
	auto* previous = ed::GetCurrentEditor();
	candidate.Context = CreateEditorContext();
	if (!candidate.Context)
	{
		m_Registry = std::move(previousRegistry);
		candidate.FileResult = { EGraphFileStage::Validate, {}, { EGraphError::InvalidDocument, 0, {}, 0, "EditorDocument.OperationFailed" } };
		return false;
	}
	ed::SetCurrentEditor(candidate.Context);
	ed::EnableShortcuts(false);

	// 저장된 위치를 복원한다. 위치가 없는 예전 노드는 격자에 배치하고 그 위치를 문서에도 기록해, 저장 기준에 포함시킨다(열자마자 미저장이 되지 않도록).
	std::vector<std::pair<GraphNodeId, ImVec2>> layout;
	std::size_t gridIndex = 0;
	for (const auto& node : candidate.Data.GetNodes())
	{
		ImVec2 position(node.PositionX, node.PositionY);
		if (!node.HasPosition)
		{
			position = ImVec2(40.0f + static_cast<float>(gridIndex % 3) * 420.0f, 40.0f + static_cast<float>(gridIndex / 3) * 360.0f);
			++gridIndex;
		}
		layout.emplace_back(node.Id, position);
	}
	for (const auto& [nodeId, position] : layout)
	{
		ed::SetNodePosition(candidate.Nodes.at(nodeId).Id, position);
		(void)candidate.Data.SetNodePosition(nodeId, position.x, position.y);
	}

	// 주석 박스의 그룹 영역 크기를 문서 값으로 맞춘다(없으면 핀 기본값). SetGroupSize는 노드 위치를 기준으로 하므로 위치 적용 뒤에 호출한다.
	for (const auto& node : candidate.Data.GetNodes())
	{
		if (node.Type != "Core.Comment") continue;
		ImVec2 groupSize(400.0f, 250.0f);
		if (const auto size = node.InputValues.find("Size"); size != node.InputValues.end())
			if (const auto* value = std::get_if<std::array<float, 2>>(&size->second)) groupSize = ImVec2((*value)[0], (*value)[1]);
		ed::SetGroupSize(candidate.Nodes.at(node.Id).Id, groupSize);
	}

	ed::SetCurrentEditor(previous);
	return true;
}

void GraphPanel::ReplaceDocument(GraphDocument&& candidate)
{
	auto& document = GetDocument();
	const bool wasCurrent = document.Context && ed::GetCurrentEditor() == document.Context;
	InvalidateExecution();
	m_EntryNode = 0;
	candidate.RecordedRevision = candidate.Data.GetRevision();
	std::swap(document, candidate);
	if (wasCurrent) ed::SetCurrentEditor(document.Context);
	if (candidate.Context) ed::DestroyEditor(candidate.Context);
	m_LastDiagnostic = {};
	m_DragPin = 0;
	m_AddSource = {};
	m_EditingCommentNode = 0;
	m_NodeCandidates.clear();
}

void GraphPanel::RequestOpenDocument()
{
	// 열린 파일의 도메인에 해당하는 문서만 교체한다.
	RunWithDiscardConfirmation([this] { OpenDocument(); });
}

void GraphPanel::OpenDocument()
{
	std::wstring selectedPath;
	const std::vector<FileDialogFilter> filters{
		{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.GraphFiles")), L"*.bamgraph.json;*.json" }
	};

	if (!FileDialogs::OpenFileDialog(selectedPath, filters, L"", EFileDialogContext::GraphOpen))
		return;

	LoadDocument(std::filesystem::path(selectedPath));
}

GraphDiagnostic GraphPanel::BuildDocumentViews(GraphDocument& document)
{
	document.Nodes.clear();
	document.Pins.clear();
	document.Links.clear();
	document.NextId = 1;

	const auto maximum = static_cast<std::uint64_t>(std::numeric_limits<int>::max());
	const auto allocateId = [&]() -> int
		{
			if (document.NextId > maximum) return 0;
			return static_cast<int>(document.NextId++);
		};

	for (const auto& node : document.Data.GetNodes())
	{
		const auto* definition = m_Registry.Find(node.Type);
		if (!definition)
		{
			return { EGraphError::InvalidDefinition, node.Id, {}, 0,
				"GraphPanel.UnregisteredNode" };
		}

		NodeView view;
		view.Id = allocateId();
		if (view.Id == 0)
			return { EGraphError::IdExhausted, node.Id, {}, 0, "GraphPanel.IdExhausted" };

		for (const auto& pin : definition->Pins)
		{
			const int pinId = allocateId();
			if (pinId == 0)
				return { EGraphError::IdExhausted, node.Id, pin.Key, 0, "GraphPanel.IdExhausted" };

			view.Pins.emplace(pin.Key, pinId);
			document.Pins.emplace(pinId, GraphPinReference{ node.Id, pin.Key });
		}

		document.Nodes.emplace(node.Id, std::move(view));
	}

	for (const auto& link : document.Data.GetLinks())
	{
		const int linkId = allocateId();
		if (linkId == 0)
			return { EGraphError::IdExhausted, 0, {}, link.Id, "GraphPanel.IdExhausted" };

		document.Links.emplace(link.Id, linkId);
	}

	return {};
}

void GraphPanel::DrawFileToolbar(EditorUI::ToolbarLayout& toolbar)
{
	DrawSaveButton(toolbar);
	DrawHistoryButtons(toolbar, "Graph");
	const auto& document = GetDocument();
	const std::string filenameText = document.FilePath.empty()
		? LOCAL("GraphPanel.NoFile")
		: Engine::Unicode::WideToUtf8(document.FilePath.filename().wstring());
	toolbar.Text(("[" + filenameText + "]").c_str());
	if (ImGui::IsItemHovered())
	{
		const std::string fullPathText = document.FilePath.empty()
			? LOCAL("GraphPanel.NoFile")
			: LOCAL_FMT("GraphPanel.FilePath", Engine::Unicode::WideToUtf8(document.FilePath.wstring()));
		ImGui::SetTooltip("%s", fullPathText.c_str());
	}
}

void GraphPanel::PrepareNodeMenu(GraphPinReference source)
{
	m_AddSource = std::move(source);

	// ── GameModule 등 외부 모듈에서 새로 등록된 리플렉션 노드를 항상 최신 동기화 ──
	if (ReflectionRegistry::IsCreated())
	{
		m_ExecutionReflection = ReflectionRegistry::Get().GetRegistry();
		m_Registry.ClearReflectedNodes();
		(void)RegisterReflectedGraphNodes(m_Registry, m_ExecutionReflection);
	}

	m_NodeCandidates = FindGraphNodeCandidates(GetDocument().Data, m_Registry, m_AddSource);
	m_NodeSearch[0] = '\0';
	m_NodeMenuActive = true;
	m_FocusNodeSearch = true;
}

void GraphPanel::DrawNodeMenu()
{
	if (!m_NodeMenuActive)
	{
		ImGui::CloseCurrentPopup();
		return;
	}
	if (m_AddSource.Node != 0)
	{
		const auto* node = GetDocument().Data.FindNode(m_AddSource.Node);
		const auto* pin = node ? m_Registry.FindPin(node->Type, m_AddSource.Pin) : nullptr;
		if (!pin) { ImGui::CloseCurrentPopup(); return; }
		const char* key = pin->Direction == EGraphPinDirection::Output ?
			"GraphPanel.ConnectFrom" : "GraphPanel.ConnectTo";
		ImGui::TextDisabled("%s: %s / %s", LOCAL_CSTR(key), pin->Key.c_str(),
			pin->Type == EGraphPinType::Object ? pin->ObjectType.c_str() : LOCAL_CSTR(NodeEditorUI::PinTypeNameKey(pin->Type)));
	}
	EditorUI::SearchBarOptions searchOptions;
	searchOptions.Width = ImGui::GetFontSize() * 28.0f;
	searchOptions.FocusOnDraw = m_FocusNodeSearch;
	EditorUI::DrawSearchBar("NodeSearch", m_NodeSearch, IM_ARRAYSIZE(m_NodeSearch), "GraphPanel.SearchNodes", searchOptions);
	m_FocusNodeSearch = false;
	ImGui::Separator();

	NodeEditorUI::DrawNodePalette(m_Registry, m_NodeCandidates, m_NodeSearch,
		[this](const GraphNodeCandidate& candidate) { return AddNode(candidate); });
}

void GraphPanel::DrawProperties()
{
	auto& document = GetDocument();
	if (document.SelectedNodes.size() + document.SelectedLinks.size() > 1)
	{
		ImGui::TextWrapped("%s", LOCAL_CSTR("GraphPanel.MultipleSelection"));
		return;
	}
	const auto selectedNode = document.SelectedNodes.empty() ? 0 : document.SelectedNodes.front();
	const auto* node = document.Data.FindNode(selectedNode);
	if (node)
	{
		const auto* definition = m_Registry.Find(node->Type);
		if (definition && !definition->Tooltip.empty()) ImGui::TextWrapped("%s", LOCAL_CSTR(definition->Tooltip));
		auto tableStyle = EditorUI::InspectorPropertyTableStyle();
		tableStyle.LabelWidth = (std::min)(tableStyle.LabelWidth, ImGui::GetContentRegionAvail().x * 0.4f);
		if (EditorUI::BeginPropertyTable("##GraphNodeProperties", tableStyle))
		{
			EditorUI::PropertyRow("EditorCommon.Type");
			ImGui::TextWrapped("%s", node->Type.c_str());
			EditorUI::PropertyRow("GraphPanel.NodeId");
			ImGui::TextDisabled("%llu", static_cast<unsigned long long>(node->Id));
			if (definition)
			{
				ImGui::PushID(std::to_string(node->Id).c_str());
				for (const auto& pin : definition->Pins)
				{
					if (pin.Direction == EGraphPinDirection::Input && pin.Type != EGraphPinType::Execution)
						DrawInputValue(*node, pin);
				}
				ImGui::PopID();
			}
			EditorUI::EndPropertyTable();
		}
	}
	else if (document.SelectedNodes.empty() && document.SelectedLinks.size() == 1)
	{
		for (const auto& link : document.Data.GetLinks())
		{
			if (link.Id != document.SelectedLinks.front()) continue;
			ImGui::TextUnformatted(LOCAL_CSTR("GraphPanel.Connection"));
			if (EditorUI::BeginPropertyTable("##GraphLinkProperties", EditorUI::InspectorPropertyTableStyle()))
			{
				EditorUI::PropertyRow("GraphPanel.LinkSource");
				ImGui::TextWrapped("%s", fmt::format("{} / {}", link.From.Node, link.From.Pin).c_str());
				EditorUI::PropertyRow("GraphPanel.LinkTarget");
				ImGui::TextWrapped("%s", fmt::format("{} / {}", link.To.Node, link.To.Pin).c_str());
				EditorUI::EndPropertyTable();
			}
			break;
		}
		if (ImGui::Button(LOCAL_CSTR("GraphPanel.Disconnect"))) DeleteSelection();
	}
	else
	{
		ImGui::TextWrapped("%s", LOCAL_CSTR("GraphPanel.SelectHint"));
	}
}

void GraphPanel::DrawVariables()
{
	auto& document = GetDocument();
	ImGui::TextUnformatted(LOCAL_CSTR("GraphPanel.Variables"));
	ImGui::Separator();

	// 1. 기존 변수 목록 표시 및 Get/Set 노드 생성
	const auto& vars = document.Data.GetVariables();
	if (vars.empty())
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("GraphPanel.NoVariables"));
	}
	else if (EditorUI::BeginPropertyTable("##GraphVariableList", EditorUI::InspectorPropertyTableStyle()))
	{
		for (size_t i = 0; i < vars.size(); ++i)
		{
			const auto& var = vars[i];
			ImGui::PushID(static_cast<int>(i));

			const auto label = fmt::format("{} ({})", var.Name, LOCAL_CSTR(NodeEditorUI::PinTypeNameKey(var.Type)));
			EditorUI::PropertyLabel(label.c_str());
			EditorUI::PropertyValue();
			if (ImGui::SmallButton(LOCAL_LABEL("GraphPanel.AddVariableGet").c_str()))
			{
				m_AddSource = {};

				const auto mouse = InputManager::Get().GetScreenMousePosition();
				m_AddPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
				GraphNodeCandidate candidate;
				candidate.Type = "Variable.Get." + var.Name;
				AddNode(candidate);
			}
			EditorUI::SameLineIfFits(ImGui::CalcTextSize(LOCAL_CSTR("GraphPanel.AddVariableSet")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
			if (ImGui::SmallButton(LOCAL_LABEL("GraphPanel.AddVariableSet").c_str()))
			{
				m_AddSource = {};
				const auto mouse = InputManager::Get().GetScreenMousePosition();
				m_AddPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
				GraphNodeCandidate candidate;
				candidate.Type = "Variable.Set." + var.Name;
				AddNode(candidate);
			}
			EditorUI::SameLineIfFits(EditorUI::GetIconButtonSize(ICON_FA_XMARK, true).x);

			if (EditorUI::SmallIconButton("RemoveVariable", ICON_FA_XMARK, "GraphPanel.RemoveVariable"))
			{
				(void)document.Data.RemoveVariable(m_Registry, var.Name);
				ImGui::PopID();
				break;
			}

			ImGui::PopID();
		}
		EditorUI::EndPropertyTable();
	}

	ImGui::Spacing();
	ImGui::Separator();

	// 2. 새 변수 추가 UI
	ImGui::TextUnformatted(LOCAL_CSTR("GraphPanel.AddVariable"));

	const Engine::EGraphPinType typeValues[] = {
		Engine::EGraphPinType::Bool, Engine::EGraphPinType::Int, Engine::EGraphPinType::Float,
		Engine::EGraphPinType::Float2, Engine::EGraphPinType::Float3, Engine::EGraphPinType::Float4
	};

	std::string typeLabels[IM_ARRAYSIZE(typeValues)];
	const char* typeNames[IM_ARRAYSIZE(typeValues)];
	for (std::size_t i = 0; i < IM_ARRAYSIZE(typeValues); ++i)
	{
		typeLabels[i] = LOCAL(NodeEditorUI::PinTypeNameKey(typeValues[i]));
		typeNames[i] = typeLabels[i].c_str();
	}

	if (EditorUI::BeginPropertyTable("##GraphNewVariable", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("EditorCommon.Name");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::InputText("##GraphNewVarName", m_NewVarName, sizeof(m_NewVarName));
		EditorUI::PropertyRow("EditorCommon.Type");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::Combo("##GraphNewVarType", &m_NewVarType, typeNames, IM_ARRAYSIZE(typeNames));
		EditorUI::EndPropertyTable();
	}

	if (ImGui::Button(LOCAL_LABEL("GraphPanel.CreateVariable").c_str()) && m_NewVarName[0] != '\0')
	{
		Engine::GraphVariable newVar;
		newVar.Name = m_NewVarName;
		newVar.Type = typeValues[m_NewVarType];
		newVar.DefaultValue = MakeDefaultValue(newVar.Type);

		if (document.Data.AddVariable(m_Registry, std::move(newVar)).Succeeded())
		{
			m_NewVarName[0] = '\0';
		}
	}
}

void GraphPanel::DrawInputValue(const GraphNode& node, const GraphPin& pin)
{
	auto& graph = GetDocument().Data;
	const GraphPinReference reference{ node.Id, pin.Key };
	const bool connected = std::any_of(graph.GetLinks().begin(), graph.GetLinks().end(),
		[&](const GraphLink& link) { return link.To == reference; });
	const auto found = node.InputValues.find(pin.Key);
	const bool overridden = found != node.InputValues.end();
	GraphValue value = overridden ? found->second : pin.DefaultValue;
	const bool missing = std::holds_alternative<std::monostate>(value);
	if (missing) value = MakeDefaultValue(pin.Type);

	ImGui::PushID(pin.Key.c_str());
	const auto label = pin.DisplayName.empty() ? pin.Key : LOCAL(pin.DisplayName);
	EditorUI::PropertyLabel(label.c_str(), connected ? LOCAL_CSTR("GraphPanel.Connected") : nullptr);
	EditorUI::PropertyValue();
	if (connected)
	{
		ImGui::TextDisabled("%s", ICON_FA_LINK);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("GraphPanel.Connected"));
	}

	if (pin.Type == EGraphPinType::Object)
	{
		ImGui::TextDisabled("%s", pin.ObjectType.c_str());
		ImGui::TextWrapped("%s", LOCAL_CSTR("GraphPanel.ObjectLinkOnly"));
		ImGui::PopID();
		return;
	}

	ImGui::BeginDisabled(connected);
	const char* actionIcon = overridden ? ICON_FA_ROTATE_LEFT : ICON_FA_CHECK;
	const bool hasAction = !connected && (overridden || missing);
	const float actionWidth = hasAction ? EditorUI::GetIconButtonSize(actionIcon, true).x : 0.0f;
	const float spacing = ImGui::GetStyle().ItemSpacing.x;
	const bool vectorPin = pin.Type == EGraphPinType::Float2 || pin.Type == EGraphPinType::Float3 ||
		pin.Type == EGraphPinType::Float4;
	const bool inlineAction = hasAction && !vectorPin &&
		ImGui::GetContentRegionAvail().x >= actionWidth + spacing + ImGui::GetFrameHeight();
	const float valueWidth = inlineAction ? -actionWidth - spacing : -FLT_MIN;
	bool changed = false;
	if (pin.Asset != EGraphPinAsset::None)
	{
		if (!connected)
			changed = DrawAssetPinValue(pin, value, valueWidth, false);
	}
	else
	{
		if (!vectorPin) ImGui::SetNextItemWidth(valueWidth);
		changed = std::visit([](auto& item)
		{
			if constexpr (requires { ReflectionPropertyDrawer::DrawValue(item); })
				return ReflectionPropertyDrawer::DrawValue(item);
			return false;
		}, value);
	}
	if (changed) ApplyResult(graph.SetInputValue(m_Registry, reference, value));
	ImGui::EndDisabled();
	if (hasAction)
	{
		if (inlineAction) ImGui::SameLine();
		if (EditorUI::SmallIconButton("DefaultValue", actionIcon, overridden ? "GraphPanel.ResetValue" : "GraphPanel.UseValue"))
		{
			if (overridden) ApplyResult(graph.ResetInputValue(m_Registry, reference));
			else ApplyResult(graph.SetInputValue(m_Registry, reference, value));
		}
	}
	ImGui::PopID();
}

bool GraphPanel::DrawAssetPinValue(const GraphPin& pin, GraphValue& value, float width, bool inCanvas)
{
	const auto desc = GraphAssetPicker(pin.Asset);
	auto* path = std::get_if<std::string>(&value);
	if (!path || !desc.Accepts) return false;

	AssetPathPickerOptions options{ width, "GraphAsset" };
	if (inCanvas)
	{
		options.SetPopupOverlay = [](bool active)
		{
			if (active) ed::Suspend();
			else ed::Resume();
		};
	}
	std::string selected;
	if (!DrawInspectorAssetPathPicker(*path, selected, desc, true, options) || selected == *path) return false;
	*path = std::move(selected);
	return true;
}

bool GraphPanel::DrawValue(EGraphPinType type, GraphValue& value)
{
	switch (type)
	{
	case EGraphPinType::Bool: return ReflectionPropertyDrawer::DrawValue(std::get<bool>(value));
	case EGraphPinType::Int: return ReflectionPropertyDrawer::DrawValue(std::get<std::int64_t>(value));
	case EGraphPinType::Float: return ReflectionPropertyDrawer::DrawValue(std::get<float>(value), "%.6g");
	case EGraphPinType::Float2: return ImGui::InputFloat2("##Value", std::get<std::array<float, 2>>(value).data(), "%.6g");
	case EGraphPinType::Float3: return ImGui::InputFloat3("##Value", std::get<std::array<float, 3>>(value).data(), "%.6g");
	case EGraphPinType::Float4: return ImGui::InputFloat4("##Value", std::get<std::array<float, 4>>(value).data(), "%.6g");
	case EGraphPinType::String:
	{
		auto& str = std::get<std::string>(value);
		char buffer[256];
		strncpy_s(buffer, str.c_str(), sizeof(buffer));
		if (ImGui::InputText("##Value", buffer, sizeof(buffer)))
		{
			str = buffer;
			return true;
		}
		return false;
	}
	default: return false;
	}
}

GraphValue GraphPanel::MakeDefaultValue(EGraphPinType type)
{
	switch (type)
	{
	case EGraphPinType::Bool: return false;
	case EGraphPinType::Int: return std::int64_t{ 0 };
	case EGraphPinType::Float: return 0.0f;
	case EGraphPinType::Float2: return std::array<float, 2>{};
	case EGraphPinType::Float3: return std::array<float, 3>{};
	case EGraphPinType::Float4: return std::array<float, 4>{};
	case EGraphPinType::String: return std::string{};
	default: return {};
	}
}

void GraphPanel::DrawDiagnostics()
{
	const auto& document = GetDocument();
	const string title = LOCAL("GraphPanel.Validation") + "###GraphValidation";
	if (!ImGui::CollapsingHeader(title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
	if (document.Diagnostics.empty()) EditorUI::TextWrappedDisabled(LOCAL_CSTR("GraphPanel.Valid"));
	for (const auto& diagnostic : document.Diagnostics)
	{
		const string location = fmt::format("{} / {}", diagnostic.Node, diagnostic.Pin);
		ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "%s", location.c_str());
		ImGui::TextWrapped("%s", LocalizeGraphMessage(diagnostic.Message).c_str());
	}
}

void GraphPanel::DrawStatus()
{
	if (!m_LastDiagnostic.Succeeded())
	{
		const string message = fmt::format("{} / {}: {}", m_LastDiagnostic.Node,
			m_LastDiagnostic.Pin, LocalizeGraphMessage(m_LastDiagnostic.Message));
		EditorUI::TextWrappedColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), message.c_str());
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", message.c_str());
	}
	else
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("GraphPanel.SaveScope"));
	}
	EditorUI::TextWrappedDisabled(LOCAL_CSTR("GraphPanel.Controls"));
}
#pragma endregion

#pragma region Debugging
void GraphPanel::ToggleBreakpoint(Engine::GraphNodeId node)
{
	if (node == 0 || GetDocument().FilePath.empty()) return;
	const auto path = Engine::PlatformPath::ResolveUri(GetDocument().FilePath);
	auto it = FindGraphBreakpointSet(m_Breakpoints, path);
	if (it == m_Breakpoints.end()) it = m_Breakpoints.try_emplace(path.wstring()).first;

	auto& set = it->second;
	if (set.erase(node) == 0) set.insert(node);
	if (set.empty()) m_Breakpoints.erase(it);
}

bool GraphPanel::HasBreakpoint(Engine::GraphNodeId node) const
{
	if (node == 0 || m_Breakpoints.empty() || GetDocument().FilePath.empty()) return false;
	const auto path = Engine::PlatformPath::ResolveUri(GetDocument().FilePath);

	auto it = FindGraphBreakpointSet(m_Breakpoints, path);
	return it != m_Breakpoints.end() && it->second.contains(node);
}
#pragma endregion

#pragma region Editing
GraphPanel::GraphDocument& GraphPanel::GetDocument()
{
	return m_Logic;
}

const GraphPanel::GraphDocument& GraphPanel::GetDocument() const
{
	return m_Logic;
}

const Graph& GraphPanel::GetGraph() const
{
	return GetDocument().Data;
}

GraphDiagnostic GraphPanel::RegisterNode(GraphNodeDefinition definition)
{
	auto result = m_Registry.Register(std::move(definition));
	if (result.Succeeded()) InvalidateExecution();
	return result;
}

GraphDiagnostic GraphPanel::RegisterReflectionNodes(const reflection::Registry& registry)
{
	auto combined = m_ExecutionReflection;
	auto incoming = registry;
	const auto merged = combined.TryMerge(std::move(incoming));
	if (!merged.Succeeded())
		return { EGraphError::InvalidDefinition, 0, {}, 0,
			LOCAL_FMT("GraphPanel.ReflectionConflict", merged.Owner, merged.Member) };
	auto result = RegisterReflectedGraphNodes(m_Registry, registry);
	m_LastDiagnostic = result;
	if (result.Succeeded())
	{
		InvalidateExecution();
		m_ExecutionReflection = std::move(combined);
		m_Logic.Diagnostics = m_Logic.Data.Validate(m_Registry);
	}
	return result;
}

bool GraphPanel::AddNode(const GraphNodeCandidate& candidate)
{
	auto& document = GetDocument();
	const auto* definition = m_Registry.Find(candidate.Type);
	const auto count = definition ? definition->Pins.size() + 1 + (m_AddSource.Node != 0 ? 1 : 0) : 0;
	if (!definition || !ReserveEditorIds(count)) return false;
	const auto result = AddGraphNodeCandidate(document.Data, m_Registry, candidate, m_AddSource);
	if (!ApplyResult(result)) return false;
	NodeView view;
	view.Id = static_cast<int>(document.NextId++);
	for (const auto& pin : definition->Pins)
	{
		const int pinId = static_cast<int>(document.NextId++);
		view.Pins.emplace(pin.Key, pinId);
		document.Pins.emplace(pinId, GraphPinReference{ result.Node, pin.Key });
	}
	ed::SetNodePosition(view.Id, m_AddPosition);
	document.Nodes.emplace(result.Node, std::move(view));
	if (result.Link != 0) document.Links.emplace(result.Link, static_cast<int>(document.NextId++));
	document.PendingSelection = result.Node;
	return true;
}

void GraphPanel::DeleteSelection()
{
	auto& document = GetDocument();
	ed::ClearSelection();
	for (auto id : document.SelectedLinks)
	{
		if (ApplyResult(document.Data.Disconnect(id))) document.Links.erase(id);
	}
	for (auto id : document.SelectedNodes)
	{
		if (!ApplyResult(document.Data.RemoveNode(id))) continue;
		const auto found = document.Nodes.find(id);
		if (found == document.Nodes.end()) continue;
		for (const auto& [key, pinId] : found->second.Pins) document.Pins.erase(pinId);
		document.Nodes.erase(found);
	}
	std::erase_if(document.Links, [&](const auto& item)
	{
		const auto links = document.Data.GetLinks();
		return std::none_of(links.begin(), links.end(), [&](const GraphLink& link) { return link.Id == item.first; });
	});
	document.SelectedNodes.clear();
	document.SelectedLinks.clear();
	document.PendingSelection = 0;
	// Rebuild only the UI context before the next frame, retaining node positions and panning in memory.
	document.ResetContext = true;
	m_DragPin = 0;
	m_NodeMenuActive = false;
	m_AddSource = {};
}

void GraphPanel::RefreshValidation()
{
	auto& document = GetDocument();
	document.Diagnostics = document.Data.Validate(m_Registry);
}

void GraphPanel::ToggleBreakpointOnSelected()
{
	auto& document = GetDocument();
	if (!document.SelectedNodes.empty())
		ToggleBreakpoint(document.SelectedNodes.front());
}

bool GraphPanel::ApplyResult(GraphDiagnostic result)
{
	m_LastDiagnostic = std::move(result);
	if (!m_LastDiagnostic.Succeeded()) return false;
	InvalidateExecution();
	RefreshValidation();
	return true;
}
#pragma endregion
