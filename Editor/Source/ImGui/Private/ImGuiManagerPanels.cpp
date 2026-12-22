#include "ImGuiManager.h"
#include "EditorSettingsService.h"
#include "Functions.h"
#include "ModelImportModal.h"
#include "PhysicsMaterial.h"
#include "PlatformPath.h"
#include "ImGuiPanels.h"
#include "EditorPanelRegistry.h"
#include "ResourceEditors.h"
#include "PluginResourceEditor.h"
#include "TerrainEditor.h"
#include "WorldLandscapeMapPanel.h"
#include "TilePalettePanel.h"
#include "PluginManagerPanel.h"
#include "PluginDiscovery.h"
#include "imgui_internal.h"
#include <algorithm>

namespace
{
	bool InitializePanel(IImGui* panel, void* arg = nullptr)
	{
		const EResult result = panel->Initialize(arg);
		if (result == EResult::Success)
			return true;

		EDITOR_LOG_ERROR("Panel initialization failed: panel={}, result={}", Engine::Unicode::WideToUtf8(panel->GetName()),
			ResultToString(result));
		Safe_Release(panel);
		return false;
	}
}

EResult ImGuiManager::AddImGuiPanel(IImGui* panel)
{
	if (!panel)
		return EResult::InvalidArgument;

	if (std::find(m_ImGuiPanels.begin(), m_ImGuiPanels.end(), panel) != m_ImGuiPanels.end() ||
		std::find(m_PendingAddPanels.begin(), m_PendingAddPanels.end(), panel) != m_PendingAddPanels.end())
		return EResult::AlreadyInitialized;

	m_PendingAddPanels.push_back(panel);
	return EResult::Success;
}

IImGui* ImGuiManager::FindRegisteredPanel(const wstring& id) const
{
	const auto matches = [&id](const IImGui* panel) { return panel->GetName() == id; };
	const auto active = std::find_if(m_ImGuiPanels.begin(), m_ImGuiPanels.end(), matches);
	if (active != m_ImGuiPanels.end())
		return *active;

	const auto pending = std::find_if(m_PendingAddPanels.begin(), m_PendingAddPanels.end(), matches);
	return pending != m_PendingAddPanels.end() ? *pending : nullptr;
}

EResult ImGuiManager::RegisterImGuiPanel(const wstring& id, IImGui* (*createPanel)())
{
	if (id.empty() || !createPanel)
		return EResult::InvalidArgument;
	if (FindRegisteredPanel(id))
		return EResult::AlreadyInitialized;

	auto* panel = createPanel();
	if (!panel)
		return EResult::Fail;
	if (panel->GetName() != id)
	{
		Safe_Release(panel);
		return EResult::InvalidArgument;
	}

	return InitializePanel(panel) ? EResult::Success : EResult::Fail;
}

EResult ImGuiManager::RemoveImGuiPanel(IImGui* panel)
{
	if (!panel)
		return EResult::InvalidArgument;

	const bool isActive = std::find(m_ImGuiPanels.begin(), m_ImGuiPanels.end(), panel) != m_ImGuiPanels.end();
	const bool isPendingAdd = std::find(m_PendingAddPanels.begin(), m_PendingAddPanels.end(), panel) !=
		m_PendingAddPanels.end();
	if (!isActive && !isPendingAdd)
		return EResult::InvalidArgument;

	if (std::find(m_PendingRemovePanels.begin(), m_PendingRemovePanels.end(), panel) != m_PendingRemovePanels.end())
		return EResult::Success;

	std::erase(m_WorkspacePanels, panel);
	if (auto* plugin = dynamic_cast<PluginResourceEditor*>(panel))
		std::erase(m_PluginResourceEditors, plugin);
	m_PendingRemovePanels.push_back(panel);
	return EResult::Success;
}

IImGui* ImGuiManager::GetImGuiPanel(const wstring& name)
{
	auto it = std::find_if(m_ImGuiPanels.begin(), m_ImGuiPanels.end(),
		[&name](IImGui* panel) { return panel->GetName() == name; });
	if (it != m_ImGuiPanels.end())
	{
		return *it;
	}
	return nullptr;
}

vector<IImGui*> ImGuiManager::GetImGuiPanels(const wstring& name)
{
	vector<IImGui*> panels;
	for (const auto& panel : m_ImGuiPanels)
	{
		if (panel->GetName() == name)
		{
			panels.push_back(panel);
		}
	}
	return panels;
}

void ImGuiManager::ApplyPendingPanelChanges()
{
	for (auto* panel : m_PendingAddPanels)
		m_ImGuiPanels.push_back(panel);
	m_PendingAddPanels.clear();
	for (auto* panel : m_PendingRemovePanels)
	{
		auto it = std::find(m_ImGuiPanels.begin(), m_ImGuiPanels.end(), panel);
		if (it != m_ImGuiPanels.end())
		{
			m_ImGuiPanels.erase(it);
			Safe_Release(panel);
		}
	}
	m_PendingRemovePanels.clear();
}

void ImGuiManager::ReleasePanels()
{
	m_WorkspacePanels.clear();
	m_PluginResourceEditors.clear();
	m_PendingRemovePanels.clear();

	for (auto& panel : m_PendingAddPanels)
		Safe_Release(panel);
	m_PendingAddPanels.clear();

	for (auto& panel : m_ImGuiPanels)
		Safe_Release(panel);
	m_ImGuiPanels.clear();
	m_PluginHost.Clear();
}

EResult ImGuiManager::CreateDefaultPanels()
{
	SceneViewportPanelDesc scenePanelDesc;
	scenePanelDesc.Name = L"Scene View";
	scenePanelDesc.DisplayNameKey = "Viewport.SceneTitle";
	scenePanelDesc.RenderTargetWidth = g_WindowWidth;
	scenePanelDesc.RenderTargetHeight = g_WindowHeight;
	scenePanelDesc.IsSceneCamera = false;
	scenePanelDesc.IsPerspective = true;
	scenePanelDesc.CameraType = EViewportCameraType::Orthographic;
	if (!InitializePanel(new SceneViewportPanel(), &scenePanelDesc))
		return EResult::Fail;

	ViewportPanelDesc UIViewportPanelDesc;
	UIViewportPanelDesc.Name = L"UI View";
	UIViewportPanelDesc.DisplayNameKey = "Viewport.UITitle";
	UIViewportPanelDesc.RenderTargetWidth = g_WindowWidth;
	UIViewportPanelDesc.RenderTargetHeight = g_WindowHeight;
	if (!InitializePanel(new UIViewportPanel(), &UIViewportPanelDesc))
		return EResult::Fail;

	GameViewportPanelDesc gamePanelDesc;
	gamePanelDesc.Name = L"Game View";
	gamePanelDesc.DisplayNameKey = "Viewport.GameTitle";
	gamePanelDesc.RenderTargetWidth = g_WindowWidth;
	gamePanelDesc.RenderTargetHeight = g_WindowHeight;
	if (!InitializePanel(new GameViewportPanel(), &gamePanelDesc))
		return EResult::Fail;

	if (!InitializePanel(new InspectorPanel()) ||
		!InitializePanel(new HierarchyPanel()) ||
		!InitializePanel(new ContentBrowserPanel()) ||
		!InitializePanel(new GraphPanel()) ||
		!InitializePanel(new ResourceManagerInspector()) ||
		!InitializePanel(new TerrainEditor()) ||
		!InitializePanel(new WorldLandscapeMapPanel()) ||
		!InitializePanel(new PostProcessPanel()) ||
		!InitializePanel(new CameraManagerPanel()) ||
		!InitializePanel(new AnimatorGraphPanel()) ||
		!InitializePanel(new HistoryPanel()) ||
		!InitializePanel(new UnifiedSettingsPanel()) ||
		!InitializePanel(new BuildProfilePanel()) ||
		!InitializePanel(new RenderGraphViewerPanel()) ||
		!InitializePanel(new TimelineProfilerPanel()) ||
		!InitializePanel(new SizeMapPanel()) ||
		!InitializePanel(new AnimationTimelinePanel()) ||
		!InitializePanel(new TilePalettePanel()) ||
		!InitializePanel(new TerminalPanel()) ||
		!InitializePanel(new ModelImportModal()))
		return EResult::Fail;

	for (const auto& entry : EditorPanelRegistry::GetSnapshot())
	{
		if (!entry.Factory || FindRegisteredPanel(entry.Id))
			continue;
		IImGui* panel = entry.Factory();
		if (!panel)
			return EResult::Fail;
		if (!entry.DefaultOpen)
			panel->IImGui::SetOpen(false);
		if (!InitializePanel(panel))
			return EResult::Fail;
	}

	if (const EResult result = CreateResourceEditors(); result != EResult::Success)
		return result;

	const auto& settings = EditorSettingsService::Get();
	m_PluginHost.Initialize(Engine::PlatformPath::GetExecutableDirectory(), settings.GetProjectRoot(),
		settings.GetPreferencesPath());
	m_PluginHost.Update(*this);

	if (!InitializePanel(new PluginManagerPanel()))
		return EResult::Fail;

	m_WorkspacePanels = m_PendingAddPanels;
	return EResult::Success;
}

EResult ImGuiManager::CreateResourceEditors()
{
	const auto initializeClosed = [](IImGui* panel)
	{
		panel->IImGui::SetOpen(false);
		return InitializePanel(panel);
	};

	if (!initializeClosed(new ModelEditor()) ||
		!initializeClosed(new ShaderEditor()) ||
		!initializeClosed(new TextureEditor()) ||
		!initializeClosed(new SpriteEditor()) ||
		!initializeClosed(new MaterialEditor()) ||
		!initializeClosed(new PrefabEditorPanel()) ||
		!initializeClosed(new ParticleEditorPanel()) ||
		!initializeClosed(new VFXEditorPanel()) ||
		!initializeClosed(new TerrainLayerEditor()) ||
		!initializeClosed(new FoliageTypeEditor()) ||
		!initializeClosed(new PhysicsMaterialEditor()) ||
		!initializeClosed(new AIGraphEditor()) ||
		!initializeClosed(new DataTableEditor()))
		return EResult::Fail;

	const auto catalog = Engine::PlatformPath::GetExecutableDirectory() / "EditorResourcePlugins.txt";
	for (const auto& entry : ReadPluginDevelopmentList(catalog))
	{
		auto* plugin = new PluginResourceEditor(entry.Target, entry.SourceDirectory);
		if (initializeClosed(plugin))
			m_PluginResourceEditors.push_back(plugin);
	}

	return EResult::Success;
}

PluginResourceEditor* ImGuiManager::GetPluginResourceEditor(std::string_view target) const
{
	const auto found = std::find_if(m_PluginResourceEditors.begin(), m_PluginResourceEditors.end(),
		[target](const PluginResourceEditor* panel) { return panel->GetTarget() == target; });
	return found != m_PluginResourceEditors.end() ? *found : nullptr;
}

void ImGuiManager::RestoreWorkspace(const EditorWorkspace& workspace)
{
	if (!m_ImGuiContext)
		return;

	auto* previousContext = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(m_ImGuiContext);

	if (workspace.ImGuiLayout.empty() && workspace.PanelOpenStates.empty())
	{
		const EEditorLayoutPreset defaultPreset =
			EditorLayoutPresets::ResolveForProjectRoot(Engine::PlatformPath::GetProjectRoot());
		RequestLayoutPreset(defaultPreset, false);
		ImGui::SetCurrentContext(previousContext);
		return;
	}

	if (!workspace.ImGuiLayout.empty())
		ImGui::LoadIniSettingsFromMemory(workspace.ImGuiLayout.data(), workspace.ImGuiLayout.size());

	// 저장 당시 열려 있던 추가 콘텐츠 브라우저를 먼저 만들어 아래 복원 대상에 포함한다.
	for (int32 index = 1; index < ContentBrowserPanel::MaxInstances; ++index)
	{
		const auto saved = workspace.PanelOpenStates.find(L"Content Browser " + std::to_wstring(index + 1));
		if (saved != workspace.PanelOpenStates.end() && saved->second)
			ContentBrowserPanel::CreateInstance(index);
	}

	for (auto* panel : m_WorkspacePanels)
		panel->RestoreState(workspace);

	ImGui::SetCurrentContext(previousContext);
}

void ImGuiManager::CaptureWorkspace(EditorWorkspace& workspace)
{
	if (!m_ImGuiContext)
		return;

	auto* previousContext = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(m_ImGuiContext);

	for (const auto* panel : m_WorkspacePanels)
		panel->CaptureState(workspace);

	std::size_t size = 0;
	const char* layout = ImGui::SaveIniSettingsToMemory(&size);

	if (layout)
		workspace.ImGuiLayout.assign(layout, size);

	ImGui::SetCurrentContext(previousContext);
}

IImGui* ImGuiManager::GetFocusedClosablePanel() const
{
	const auto* context = ImGui::GetCurrentContext();
	if (!context || !context->NavWindow)
		return nullptr;

	const auto* window = context->NavWindow->RootWindow;
	if (window->LastFrameActive != ImGui::GetFrameCount() || !window->HasCloseButton)
		return nullptr;

	for (auto* panel : m_ImGuiPanels)
	{
		if (panel && panel->IsOpen() && panel->m_PanelWindowId == window->ID)
			return panel;
	}

	return nullptr;
}

void ImGuiManager::RequestCloseFocusedPanel()
{
	if (auto* panel = GetFocusedClosablePanel())
		panel->m_CloseRequestFrame = ImGui::GetFrameCount() + 1;
}
