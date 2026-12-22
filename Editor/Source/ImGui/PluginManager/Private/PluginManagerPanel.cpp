#include "PluginManagerPanel.h"
#include "EditorPanelPluginApi.h"
#include "PanelPluginGenerator.h"
#include "EditorUI.h"
#include "EditorSettings.h"
#include "ImGuiSplitter.h"
#include "ImGuiManager.h"
#include "HotReloadManager.h"
#include "ModuleHotReloadManager.h"
#include "PIEManager.h"
#include "ModuleBuildManager.h"
#include "ShaderHotReloadManager.h"
#include "AssetHotReloadManager.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "ProjectSessionManager.h"
#include "RuntimePluginManager.h"
#include "Scene.h"
#include "SceneManager.h"
#include "IconsFontAwesome7.h"
#include "Logger.h"
#include "PlatformPath.h"
#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <iterator>
#include <optional>
#include <sstream>
#include <unordered_set>
#include "PluginResourceEditor.h"
#if BAM_WITH_EDITOR_AUTOMATION
#include "EditorBridgeCommandRegistry.h"
#endif
#if defined(_WIN32)
#include <Windows.h>
#include <shellapi.h>
#endif

namespace
{
	ModuleBuildManager* FindBuilderForPluginItem(const PluginModuleItem& item)
	{
		if (!HotReloadManager::IsCreated())
			return nullptr;

		auto& reloadManager = HotReloadManager::Get();
		if (item.IsGameModule)
			return &reloadManager.GetModuleBuilder();

		if (item.HostIndex)
		{
			const auto& host = ImGuiManager::Get().GetPluginHost();
			if (*item.HostIndex >= host.GetCount())
				return nullptr;
			const auto& entry = host.GetEntry(*item.HostIndex);
			return entry.Development ? reloadManager.GetPluginBuilder(entry.Development->Target) : nullptr;
		}

		return item.IsResourcePlugin ? reloadManager.GetPluginBuilder(item.Id) : nullptr;
	}

	void AssignStandardLocalizationKeys(PluginModuleItem& item)
	{
		struct EntryKeys { std::string_view Id; const char* NameKey; const char* DescKey; };
		static constexpr EntryKeys kKnownEntries[] = {
			{ "com.bam.avatar", "PluginManager.Name.Avatar", "PluginManager.Desc.Avatar" },
			{ "com.bam.gameplay", "PluginManager.Name.Gameplay", "PluginManager.Desc.Gameplay" },
			{ "com.bam.tilemap", "PluginManager.Name.Tilemap", "PluginManager.Desc.Tilemap" },
			{ "com.bam.timeline", "PluginManager.Name.Timeline", "PluginManager.Desc.Timeline" },
			{ "com.bam.ai", "PluginManager.Name.AI", "PluginManager.Desc.AI" },
			{ "com.bam.navigation", "PluginManager.Name.Navigation", "PluginManager.Desc.Navigation" },
			{ "com.bam.network", "PluginManager.Name.Network", "PluginManager.Desc.Network" },
			{ "com.bam.spline", "PluginManager.Name.Spline", "PluginManager.Desc.Spline" },
			{ "com.bam.terrain", "PluginManager.Name.Terrain", "PluginManager.Desc.Terrain" },
			{ "com.bam.simulation", "PluginManager.Name.Simulation", "PluginManager.Desc.Simulation" },
			{ "Projects/GameModule", "PluginManager.Name.GameModule", "PluginManager.Desc.GameModule" },
			{ "EditorConsolePanel", "PluginManager.Name.ConsolePanel", "PluginManager.Desc.ConsolePanel" },
			{ "EditorMetricsPanel", "PluginManager.Name.MetricsPanel", "PluginManager.Desc.MetricsPanel" },
			{ "EditorAssetReferencePanel", "PluginManager.Name.AssetReferencePanel", "PluginManager.Desc.AssetReferencePanel" },
			{ "EditorNetworkProfilerPanel", "PluginManager.Name.NetworkProfilerPanel", "PluginManager.Desc.NetworkProfilerPanel" },
			{ "EditorPanelLifecycleProbe", "PluginManager.Name.PanelLifecycleProbe", "PluginManager.Desc.PanelLifecycleProbe" },
			{ "ShaderHotReload", "PluginManager.Name.ShaderHotReload", "PluginManager.Desc.ShaderHotReload" },
			{ "AssetHotReload", "PluginManager.Name.AssetHotReload", "PluginManager.Desc.AssetHotReload" }
		};

		for (const auto& entry : kKnownEntries)
		{
			if (entry.Id == item.Id)
			{
				item.DisplayNameKey = entry.NameKey;
				item.DescriptionKey = entry.DescKey;
				return;
			}
		}
	}
}

BEGIN(Editor)

PluginManagerPanel::PluginManagerPanel()
{
	m_Name = L"PluginManager";
	m_DisplayNameKey = "PluginManager.Title";
	m_Open = false;
}

EResult PluginManagerPanel::OnInitialize(void* arg)
{
	InitModuleList();
	return EResult::Success;
}

void PluginManagerPanel::InitModuleList()
{
	m_Modules.clear();
	std::unordered_set<std::string> runtimePluginIds;

	// 0. 내장 및 프로젝트 런타임 플러그인 DLL (com.bam.avatar, com.bam.gameplay 등)
	{
		std::vector<std::filesystem::path> runtimeRoots;
		const auto exeDir = Engine::PlatformPath::GetExecutableDirectory();
		if (!exeDir.empty())
		{
			runtimeRoots.push_back(exeDir / L"Plugins");
			runtimeRoots.push_back(exeDir / L"BuiltinPlugins");
		}
		const auto defaultRoots = Engine::RuntimePluginManager::BuildDefaultSearchRoots(Engine::PlatformPath::GetProjectRoot());
		runtimeRoots.insert(runtimeRoots.end(), defaultRoots.begin(), defaultRoots.end());

		std::vector<Engine::RuntimePluginManifest> discoveredRuntime;
		Engine::RuntimePluginManager::DiscoverPlugins(runtimeRoots, discoveredRuntime);
		for (auto& manifest : discoveredRuntime)
		{
			if (!manifest.HasRuntimeModules())
				continue;
			runtimePluginIds.insert(manifest.Id);
			PluginModuleItem item;
			item.Id = manifest.Id;
			item.DisplayName = manifest.Name.empty() ? manifest.Id : manifest.Name;
			item.Version = manifest.Version.empty() ? "1.0.0" : manifest.Version;
			item.Icon = ICON_FA_PLUG;
			item.Category = EPluginCategory::RuntimePlugins;
			const auto parentDirName = manifest.RootDirectory.has_parent_path() ? manifest.RootDirectory.parent_path().filename() : std::filesystem::path{};
			const bool isBuiltinRuntime = manifest.Id.starts_with("com.bam.") || parentDirName == L"BuiltinPlugins";
			item.Origin = isBuiltinRuntime ? EPluginOrigin::Builtin : EPluginOrigin::Custom;
			item.HasRuntimeModule = true;
			item.HasEditorModule = manifest.HasEditorModules() ||
				!manifest.Provides.Panels.empty() ||
				!ProjectSessionManager::GetAssociatedEditorPanelNames(item.Id).empty();
			item.IsRuntimePlugin = true;
			item.PackageDirectory = manifest.RootDirectory;
			item.RuntimeManifest = std::move(manifest);
			AssignStandardLocalizationKeys(item);
			m_Modules.push_back(std::move(item));
		}
	}

	// 0-B. 엔진 내장 선택형 모듈 (P4 장르 모듈 7종 + Simulation)
	for (const auto& builtinMod : Engine::RuntimePluginManager::GetBuiltinEngineModules())
	{
		PluginModuleItem item;
		item.Id = std::string(builtinMod.Id);
		item.DisplayName = std::string(builtinMod.DisplayName);
		item.Version = "1.0.0";
		item.Description = std::string(builtinMod.Description);
		item.Icon = ICON_FA_CUBES;
		item.Category = EPluginCategory::EngineModules;
		item.Origin = EPluginOrigin::Builtin;
		item.HasRuntimeModule = true;
		item.HasEditorModule = !ProjectSessionManager::GetAssociatedEditorPanelNames(item.Id).empty();
		item.IsBuiltinEngineModule = true;
		item.IsCompiledIn = builtinMod.CompiledIn;
		AssignStandardLocalizationKeys(item);
		m_Modules.push_back(std::move(item));
	}

	// 1. GameModule (C++ 게임플레이 모듈)
	PluginModuleItem gameModule;
	gameModule.Id = "Projects/GameModule";
	gameModule.DisplayName = "Game Module (C++)";
	gameModule.Icon = ICON_FA_GAMEPAD;
	gameModule.Category = EPluginCategory::GameLogic;
	gameModule.Origin = EPluginOrigin::Custom;
	gameModule.HasRuntimeModule = true;
	gameModule.IsGameModule = true;
	AssignStandardLocalizationKeys(gameModule);
	m_Modules.push_back(std::move(gameModule));

	for (const auto* panel : ImGuiManager::Get().GetPluginResourceEditors())
	{
		PluginModuleItem item;
		item.Id = panel->GetTarget();
		item.DisplayName = item.Id;
		item.Icon = ICON_FA_PUZZLE_PIECE;
		item.Category = EPluginCategory::EditorTools;
		item.Origin = EPluginOrigin::Custom;
		item.HasEditorModule = true;
		item.IsResourcePlugin = true;
		AssignStandardLocalizationKeys(item);
		m_Modules.push_back(std::move(item));
	}

	const auto& host = ImGuiManager::Get().GetPluginHost();
	m_SyncedHostEntries.clear();
	m_SyncedHostEntries.reserve(host.GetCount());
	for (std::size_t index = 0; index < host.GetCount(); ++index)
	{
		const auto& entry = host.GetEntry(index);
		m_SyncedHostEntries.push_back({ entry.Id, entry.DisplayName, entry.Version, entry.PackageDirectory, static_cast<int>(entry.Origin) });

		// 멀티 모듈 패키지(Runtime + Editor DLL)는 동일 ID의 런타임 항목에 통합해 중복 카드 없이 표시한다.
		if (runtimePluginIds.contains(entry.Id))
		{
			if (entry.HasEditorModule)
			{
				for (auto& existing : m_Modules)
				{
					if (existing.IsRuntimePlugin && existing.Id == entry.Id)
					{
						existing.HostIndex = index;
						existing.HasEditorModule = true;
						break;
					}
				}
			}
			continue;
		}

		PluginModuleItem item;
		item.Id = entry.Id;
		item.DisplayName = entry.DisplayName;
		item.Version = entry.Version;
		item.Icon = ICON_FA_PUZZLE_PIECE;
		item.Category = EPluginCategory::EditorTools;
		item.Origin = entry.Origin;
		item.HasEditorModule = entry.HasEditorModule || entry.Development.has_value() || entry.ModuleEnvironment == "Editor";
		item.HasRuntimeModule = entry.HasRuntimeModule;
		item.HostIndex = index;
		item.PackageDirectory = entry.PackageDirectory;
		AssignStandardLocalizationKeys(item);
		m_Modules.push_back(std::move(item));
	}

	// 2. ShaderHotReload (셰이더 리로드 모듈)
	PluginModuleItem shaderModule;
	shaderModule.Id = "ShaderHotReload";
	shaderModule.DisplayName = "Shader Hot Reload";
	shaderModule.Icon = ICON_FA_FIRE;
	shaderModule.Category = EPluginCategory::EditorTools;
	shaderModule.Origin = EPluginOrigin::Builtin;
	shaderModule.HasEditorModule = true;
	shaderModule.IsShaderModule = true;
	AssignStandardLocalizationKeys(shaderModule);
	m_Modules.push_back(std::move(shaderModule));

	// 3. AssetHotReload (에셋 리로드 모듈)
	PluginModuleItem assetModule;
	assetModule.Id = "AssetHotReload";
	assetModule.DisplayName = "Asset Hot Reload";
	assetModule.Icon = ICON_FA_FOLDER;
	assetModule.Category = EPluginCategory::EditorTools;
	assetModule.Origin = EPluginOrigin::Builtin;
	assetModule.HasEditorModule = true;
	assetModule.IsAssetModule = true;
	AssignStandardLocalizationKeys(assetModule);
	m_Modules.push_back(std::move(assetModule));

	m_SyncedProjectRoot = Engine::PlatformPath::GetProjectRoot();
	m_SyncedPluginDirectory = host.GetProjectPluginDirectory();
	m_ModuleListSynced = true;
}

bool PluginManagerPanel::NeedsPackageSync() const
{
	if (!m_ModuleListSynced)
		return true;

	const auto& host = ImGuiManager::Get().GetPluginHost();
	if (m_SyncedProjectRoot != Engine::PlatformPath::GetProjectRoot() ||
		m_SyncedPluginDirectory != host.GetProjectPluginDirectory())
		return true;

	const std::size_t count = host.GetCount();
	if (m_SyncedHostEntries.size() != count)
		return true;

	for (std::size_t index = 0; index < count; ++index)
	{
		const auto& entry = host.GetEntry(index);
		const auto& cached = m_SyncedHostEntries[index];
		if (cached.Id != entry.Id || cached.DisplayName != entry.DisplayName ||
			cached.Version != entry.Version || cached.PackageDirectory != entry.PackageDirectory ||
			cached.Origin != static_cast<int>(entry.Origin))
			return true;
	}

	return false;
}

void PluginManagerPanel::SyncModuleListPreservingSelection()
{
	const auto selected = m_SelectedIndex >= 0 && m_SelectedIndex < static_cast<int>(m_Modules.size())
		? std::optional<PluginModuleItem>(m_Modules[m_SelectedIndex]) : std::nullopt;
	InitModuleList();
	m_SelectedIndex = -1;
	if (!selected)
		return;

	const auto it = std::find_if(m_Modules.begin(), m_Modules.end(), [&selected](const PluginModuleItem& item)
	{
		if (selected->HostIndex)
			return item.HostIndex && item.Id == selected->Id && item.PackageDirectory == selected->PackageDirectory;
		return !item.HostIndex && item.Id == selected->Id &&
			item.IsRuntimePlugin == selected->IsRuntimePlugin &&
			item.IsBuiltinEngineModule == selected->IsBuiltinEngineModule &&
			item.IsGameModule == selected->IsGameModule && item.IsResourcePlugin == selected->IsResourcePlugin &&
			item.IsShaderModule == selected->IsShaderModule && item.IsAssetModule == selected->IsAssetModule;
	});
	if (it != m_Modules.end())
		m_SelectedIndex = static_cast<int>(std::distance(m_Modules.begin(), it));
}

void PluginManagerPanel::RefreshPackages()
{
	ImGuiManager::Get().GetPluginHost().RefreshInstalledPackages();
	SyncModuleListPreservingSelection();
}

EPluginStatus PluginManagerPanel::DetermineModuleStatus(const PluginModuleItem& item) const
{
	if (item.IsRuntimePlugin)
	{
		const bool runtimeLoaded = Engine::RuntimePluginManager::Get().IsPluginLoaded(item.Id);
		const bool projectEnabled = ProjectSessionManager::IsCreated() && ProjectSessionManager::Get().IsPluginEnabled(item.Id);
		return (runtimeLoaded || projectEnabled) ? EPluginStatus::Loaded : EPluginStatus::Unloaded;
	}

	if (item.IsBuiltinEngineModule)
	{
		if (!item.IsCompiledIn)
			return EPluginStatus::Unloaded;
		const bool projectEnabled = ProjectSessionManager::IsCreated() && ProjectSessionManager::Get().IsPluginEnabled(item.Id);
		return projectEnabled ? EPluginStatus::Loaded : EPluginStatus::Unloaded;
	}

	if (item.HostIndex)
	{
		const auto& host = ImGuiManager::Get().GetPluginHost();
		if (*item.HostIndex >= host.GetCount())
			return EPluginStatus::Unloaded;
		const auto& entry = host.GetEntry(*item.HostIndex);
		if (host.IsPluginSourceBuilding() && host.GetBuildingPluginId() == entry.Id)
			return EPluginStatus::Compiling;

		const auto* builder = FindBuilderForPluginItem(item);
		if (builder && builder->IsCompiling())
			return EPluginStatus::Compiling;
		if (builder && builder->GetStatus() == EModuleBuildStatus::Failed)
			return EPluginStatus::Failed;

		const auto status = host.GetStatus(*item.HostIndex);
		if (status.LastActionFailed)
			return EPluginStatus::Failed;
		return status.IsLoaded ? EPluginStatus::Loaded : EPluginStatus::Unloaded;
	}

	if (item.IsResourcePlugin)
	{
		const auto* builder = HotReloadManager::Get().GetPluginBuilder(item.Id);
		if (builder && builder->IsCompiling())
			return EPluginStatus::Compiling;
		if (builder && builder->GetStatus() == EModuleBuildStatus::Failed)
			return EPluginStatus::Failed;

		const auto* panel = ImGuiManager::Get().GetPluginResourceEditor(item.Id);
		if (panel && panel->ReloadFailed())
			return EPluginStatus::Failed;
		return panel && panel->IsLoaded() ? EPluginStatus::Loaded : EPluginStatus::Unloaded;
	}

	if (item.IsGameModule)
	{
		auto& buildMgr = HotReloadManager::Get().GetModuleBuilder();
		if (buildMgr.IsCompiling())
			return EPluginStatus::Compiling;
		if (buildMgr.GetStatus() == EModuleBuildStatus::Failed)
			return EPluginStatus::Failed;

		auto& reloadMgr = HotReloadManager::Get().GetModuleReloader();
		if (reloadMgr.GetState() == EHotReloadState::Failed)
			return EPluginStatus::Failed;
		if (reloadMgr.IsLoaded())
			return EPluginStatus::Loaded;

		return EPluginStatus::Unloaded;
	}

	return EPluginStatus::Unloaded;
}

std::string PluginManagerPanel::ResolveDisplayName(const PluginModuleItem& item) const
{
	if (item.IsResourcePlugin)
	{
		if (const auto* panel = ImGuiManager::Get().GetPluginResourceEditor(item.Id))
			return panel->GetDisplayName();
	}
	if (!item.DisplayNameKey.empty())
		return LOCAL(item.DisplayNameKey);
	return item.DisplayName;
}

std::string PluginManagerPanel::ResolveDescription(const PluginModuleItem& item) const
{
	if (item.IsResourcePlugin)
	{
		if (const auto* panel = ImGuiManager::Get().GetPluginResourceEditor(item.Id))
			return panel->GetDescription();
	}
	if (!item.DescriptionKey.empty())
		return LOCAL(item.DescriptionKey);
	return item.Description;
}

void PluginManagerPanel::DrawStatusBadge(EPluginStatus status)
{
	ImVec4 bgCol, textCol;
	std::string text;

	switch (status)
	{
	case EPluginStatus::Loaded:
		bgCol = ImVec4(0.15f, 0.55f, 0.25f, 0.85f);
		textCol = ImVec4(0.85f, 1.0f, 0.85f, 1.0f);
		text = LOCAL("PluginManager.StatusLoaded");
		break;
	case EPluginStatus::Unloaded:
		bgCol = ImVec4(0.35f, 0.35f, 0.35f, 0.85f);
		textCol = ImVec4(0.80f, 0.80f, 0.80f, 1.0f);
		text = LOCAL("PluginManager.StatusUnloaded");
		break;
	case EPluginStatus::Compiling:
		bgCol = ImVec4(0.75f, 0.60f, 0.10f, 0.85f);
		textCol = ImVec4(1.0f, 1.0f, 0.85f, 1.0f);
		text = LOCAL("PluginManager.StatusCompiling");
		break;
	case EPluginStatus::Failed:
		bgCol = ImVec4(0.75f, 0.20f, 0.20f, 0.85f);
		textCol = ImVec4(1.0f, 0.85f, 0.85f, 1.0f);
		text = LOCAL("PluginManager.StatusFailed");
		break;
	}

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const ImVec2 pos = ImGui::GetCursorScreenPos();
	const ImVec2 textSize = ImGui::CalcTextSize(text.c_str());
	const ImVec2 padding(6.0f, 2.0f);
	const ImVec2 badgeSize(textSize.x + padding.x * 2.0f, textSize.y + padding.y * 2.0f);

	drawList->AddRectFilled(pos, ImVec2(pos.x + badgeSize.x, pos.y + badgeSize.y),
		ImGui::ColorConvertFloat4ToU32(bgCol), 4.0f);

	ImGui::SetCursorScreenPos(ImVec2(pos.x + padding.x, pos.y + padding.y));
	ImGui::PushStyleColor(ImGuiCol_Text, textCol);
	ImGui::TextUnformatted(text.c_str());
	ImGui::PopStyleColor();

	ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + badgeSize.y + 2.0f));
}

void PluginManagerPanel::Draw()
{
	// 플러그인 DLL 재빌드로 자동 재로드가 승인을 요구하면, 승인 창이 이 창 안에 있으므로 창이 닫혀 있어도 연다(안 열면 승인 요청이 보이지 않고 이후 재로드가 막힌다).
	if (!m_Open && ImGuiManager::Get().GetPluginHost().GetApprovalPrompt())
		m_Open = true;
	if (!m_Open)
		return;

	if (NeedsPackageSync())
		RefreshPackages();

	ImGui::SetNextWindowSize(ImVec2(880.0f, 580.0f), ImGuiCond_FirstUseEver);

	const std::string title = LOCAL("PluginManager.Title") + "###PluginManager";
	if (BeginPanelWindow(title.c_str(), m_Open, ImGuiWindowFlags_None))
	{
		auto& host = ImGuiManager::Get().GetPluginHost();
		EditorUI::ToolbarLayout toolbar;
		ImGui::BeginDisabled(host.GetApprovalPrompt() != nullptr);
		if (toolbar.Icon("RefreshPackages", ICON_FA_ARROWS_ROTATE, "PluginManager.RefreshPackages"))
			RefreshPackages();
		if (toolbar.Icon("CreatePanelPlugin", ICON_FA_PLUS, "PluginManager.NewPanelPlugin"))
		{
			m_CreateErrorKey = nullptr;
			m_PartialPluginDirectory.clear();
			ImGui::OpenPopup("###CreatePanelPlugin");
		}
		if (toolbar.Icon("ExternalPluginFolders", ICON_FA_FOLDER_PLUS, "PluginManager.ExternalFolders"))
		{
			m_ExternalFolderInput[0] = '\0';
			m_ExternalFolderError = false;
			ImGui::OpenPopup("###ExternalPluginFolders");
		}
		ImGui::EndDisabled();

		if (toolbar.Icon("PluginInfo", ICON_FA_CIRCLE_INFO, "PluginManager.PackageInformation"))
			ImGui::OpenPopup("##PluginInformation");
		if (ImGui::BeginPopup("##PluginInformation"))
		{
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 30.0f);
			const auto pluginDirectory = host.GetProjectPluginDirectory();
			if (pluginDirectory.empty())
				ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.ProjectDirectoryUnavailable"));
			else
				ImGui::TextUnformatted(LOCAL_FMT("PluginManager.AddPackageHelp",
					Engine::Unicode::WideToUtf8(pluginDirectory.wstring())).c_str());
			if (*PluginSdkCompatibility)
				ImGui::TextUnformatted(LOCAL_FMT("PluginManager.SdkCompatibility", PluginSdkCompatibility).c_str());
			else
				ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.SdkUnavailable"));
			ImGui::PopTextWrapPos();
			ImGui::EndPopup();
		}
		ImGui::Separator();

		const float paneWidth = ImGui::GetContentRegionAvail().x - Editor::GetSplitterExtent();
		if (paneWidth > 2.0f)
		{
			const float minWidth = std::min(ImGui::GetFontSize() * 9.0f, paneWidth * 0.5f);
			const float sidebarWidth = std::clamp(m_PreferredSidebarWidth, minWidth, paneWidth - minWidth);
			DrawMasterList(sidebarWidth);
			const float delta = Editor::SplitterBar("##PluginManagerSplitter", ImGuiAxis_X);
			if (delta != 0.0f)
				m_PreferredSidebarWidth = std::clamp(sidebarWidth + delta, minWidth, paneWidth - minWidth);
			DrawDetailView();
		}
		else
		{
			DrawDetailView();
		}
		DrawApprovalDialog();
		DrawCreatePluginDialog();
		DrawExternalFoldersDialog();
	}
	ImGui::End();
}

void PluginManagerPanel::DrawExternalFoldersDialog()
{
	if (!ImGui::IsPopupOpen("###ExternalPluginFolders"))
		return;

	const auto title = LOCAL("PluginManager.ExternalFoldersTitle") + "###ExternalPluginFolders";
	ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 38.0f, 0.0f), ImGuiCond_FirstUseEver);
	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	auto& host = ImGuiManager::Get().GetPluginHost();
	ImGui::TextWrapped("%s", LOCAL_CSTR("PluginManager.ExternalFoldersDesc"));
	ImGui::Spacing();

	const auto dirs = host.GetExternalPluginDirectories();
	if (dirs.empty())
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("PluginManager.ExternalFoldersEmpty"));
	}
	else if (ImGui::BeginChild("##ExternalPluginDirList", ImVec2(0.0f, ImGui::GetFontSize() * 10.0f), ImGuiChildFlags_Borders))
	{
		for (std::size_t i = 0; i < dirs.size(); ++i)
		{
			ImGui::PushID(static_cast<int>(i));
			const std::string utf8Path = Engine::Unicode::WideToUtf8(dirs[i].wstring());
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(utf8Path.c_str());
			ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight());
			if (ImGui::Button("X", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())))
			{
				if (host.RemoveExternalPluginDirectory(dirs[i]))
					SyncModuleListPreservingSelection();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", LOCAL_CSTR("PluginManager.RemoveExternalFolder"));
			ImGui::PopID();
		}
		ImGui::EndChild();
	}

	ImGui::Spacing();
	ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 6.0f);
	ImGui::InputTextWithHint("##ExternalFolderPath", LOCAL_CSTR("PluginManager.ExternalFolderPathHint"),
		m_ExternalFolderInput, sizeof(m_ExternalFolderInput));
	ImGui::SameLine();
	if (ImGui::Button(LOCAL_CSTR("PluginManager.AddExternalFolder"), ImVec2(ImGui::GetFontSize() * 5.5f, 0.0f)))
	{
		const auto targetPath = Engine::Utf8ToPath(m_ExternalFolderInput);
		if (host.AddExternalPluginDirectory(targetPath))
		{
			m_ExternalFolderInput[0] = '\0';
			m_ExternalFolderError = false;
			SyncModuleListPreservingSelection();
		}
		else
		{
			m_ExternalFolderError = true;
		}
	}

	if (m_ExternalFolderError)
	{
		ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s", LOCAL_CSTR("PluginManager.ExternalFolderInvalid"));
	}

	ImGui::Spacing();
	ImGui::Separator();
	const float closeWidth = ImGui::GetFontSize() * 6.0f;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - closeWidth));
	if (ImGui::Button(LOCAL_CSTR("EditorCommon.Close"), ImVec2(closeWidth, 0.0f)))
		ImGui::CloseCurrentPopup();

	ImGui::EndPopup();
}

void PluginManagerPanel::DrawCreatePluginDialog()
{
	if (!ImGui::IsPopupOpen("###CreatePanelPlugin"))
		return;
	const auto title = LOCAL("PluginManager.CreatePanelTitle") + "###CreatePanelPlugin";
	ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36.0f, 0.0f), ImGuiCond_FirstUseEver);
	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	ImGui::TextWrapped("%s", LOCAL_CSTR("PluginManager.CreatePanelDescription"));
	if (EditorUI::BeginPropertyTable("CreatePanelFields"))
	{
		EditorUI::PropertyRow("PluginManager.NewIdentifier");
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputText("##Identifier", m_NewPluginId, sizeof(m_NewPluginId));
		EditorUI::PropertyRow("PluginManager.NewDisplayName");
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputText("##Name", m_NewPluginName, sizeof(m_NewPluginName));
		EditorUI::PropertyRow("PluginManager.NewVersion");
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputText("##Version", m_NewPluginVersion, sizeof(m_NewPluginVersion));
		EditorUI::PropertyRow("PluginManager.NewWidth");
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputInt("##Width", &m_NewPanelWidth);
		EditorUI::PropertyRow("PluginManager.NewHeight");
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputInt("##Height", &m_NewPanelHeight);
		EditorUI::EndPropertyTable();
	}

	auto& host = ImGuiManager::Get().GetPluginHost();
	const auto pluginDirectory = host.GetProjectPluginDirectory();
	if (!pluginDirectory.empty())
	{
		const auto destination = Engine::Unicode::WideToUtf8(pluginDirectory.wstring()) + "\\UserPanel_" + m_NewPluginId;
		ImGui::TextWrapped("%s", LOCAL_FMT("PluginManager.CreatePanelDirectory", destination).c_str());
	}
	else
		ImGui::TextWrapped("%s", LOCAL_CSTR("PluginManager.ProjectDirectoryUnavailable"));
	if (m_CreateErrorKey)
		ImGui::TextWrapped("%s", LOCAL_CSTR(m_CreateErrorKey));
	if (!m_PartialPluginDirectory.empty())
		ImGui::TextWrapped("%s", LOCAL_FMT("PluginManager.CreatePanelPartial",
			Engine::Unicode::WideToUtf8(m_PartialPluginDirectory.wstring())).c_str());

	const EditorUI::DialogAction actions[] = {{"EditorCommon.Cancel"}, {"PluginManager.CreatePanelAction"}};
	const int action = EditorUI::DialogButtonBar("CreatePanelActions", actions, IM_ARRAYSIZE(actions));
	if (action == 0)
		ImGui::CloseCurrentPopup();
	else if (action == 1)
	{
		m_CreateErrorKey = nullptr;
		m_PartialPluginDirectory.clear();
		RefreshPackages();
		const std::string packageId = std::string("user.panel.") + m_NewPluginId;
		bool duplicate = false;
		for (std::size_t i = 0; i < host.GetCount(); ++i)
		{
			const auto& entry = host.GetEntry(i);
			if (entry.Id == packageId && entry.Status != EPluginCatalogStatus::MissingPackage)
				duplicate = true;
		}
		if (duplicate)
			m_CreateErrorKey = "PluginManager.CreateDuplicateId";
		else
		{
			const PanelPluginOptions options{m_NewPluginId, m_NewPluginName, m_NewPluginVersion,
				m_NewPanelWidth, m_NewPanelHeight};
			const auto root = pluginDirectory.empty() ? std::filesystem::path{} : pluginDirectory.parent_path();
			const auto result = CreatePanelPlugin(root, options, m_PartialPluginDirectory);
			switch (result)
			{
			case EPanelPluginCreateResult::Success:
			{
				const auto created = m_PartialPluginDirectory;
				m_PartialPluginDirectory.clear();
				RefreshPackages();
				for (std::size_t i = 0; i < m_Modules.size(); ++i)
				{
					if (m_Modules[i].HostIndex && *m_Modules[i].HostIndex < host.GetCount() &&
						host.GetEntry(*m_Modules[i].HostIndex).PackageDirectory == created)
					{
						m_SelectedIndex = static_cast<int>(i);
						break;
					}
				}
				ImGui::CloseCurrentPopup();
				break;
			}
			case EPanelPluginCreateResult::InvalidIdentifier: m_CreateErrorKey = "PluginManager.CreateInvalidId"; break;
			case EPanelPluginCreateResult::InvalidName: m_CreateErrorKey = "PluginManager.CreateInvalidName"; break;
			case EPanelPluginCreateResult::InvalidVersion: m_CreateErrorKey = "PluginManager.CreateInvalidVersion"; break;
			case EPanelPluginCreateResult::InvalidSize: m_CreateErrorKey = "PluginManager.CreateInvalidSize"; break;
			case EPanelPluginCreateResult::UnsupportedEnvironment: m_CreateErrorKey = "PluginManager.CreateUnsupported"; break;
			case EPanelPluginCreateResult::DirectoryExists: m_CreateErrorKey = "PluginManager.CreateDirectoryExists"; break;
			case EPanelPluginCreateResult::FileSystemError: m_CreateErrorKey = "PluginManager.CreateFileError"; break;
			}
		}
	}
	ImGui::EndPopup();
}

void PluginManagerPanel::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);
	workspace.SetSplitter("PluginManager.SidebarWidth", m_PreferredSidebarWidth);
}

void PluginManagerPanel::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	m_PreferredSidebarWidth = workspace.GetSplitter("PluginManager.SidebarWidth", 270.0f);
}

void PluginManagerPanel::DrawApprovalDialog()
{
	auto& host = ImGuiManager::Get().GetPluginHost();
	const auto* prompt = host.GetApprovalPrompt();
	if (!prompt)
		return;

	const auto title = LOCAL("PluginManager.ApprovePluginTitle") + "###PluginApproval";
	if (!ImGui::IsPopupOpen(title.c_str()))
		ImGui::OpenPopup(title.c_str());
	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 38.0f);
	ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.ApprovePluginWarning"));
	ImGui::TextUnformatted(prompt->DisplayName.c_str());
	ImGui::TextUnformatted(prompt->Approval.binary.c_str());
	ImGui::TextUnformatted(prompt->Approval.sha256.c_str());
	ImGui::PopTextWrapPos();

	const EditorUI::DialogAction actions[] = {{"EditorCommon.Cancel"}, {"PluginManager.ApproveAndLoad"}};
	const int action = EditorUI::DialogButtonBar("PluginApprovalActions", actions, IM_ARRAYSIZE(actions));
	if (action >= 0)
	{
		host.ResolveApproval(action == 1);
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void PluginManagerPanel::DrawMasterList(float width)
{
	ImGui::BeginChild("##PluginMasterListChild", ImVec2(width, 0.0f), true);

	// 1. 검색창
	EditorUI::SearchBar("PluginSearch", m_SearchFilter, sizeof(m_SearchFilter), "PluginManager.SearchPlaceholder");

	// 2. 카테고리 필터
	const auto allCategory = LOCAL("PluginManager.CategoryAll");
	const auto runtimeCategory = LOCAL("PluginManager.CategoryRuntimePlugins");
	const auto engineModulesCategory = LOCAL("PluginManager.CategoryEngineModules");
	const auto gameCategory = LOCAL("PluginManager.CategoryGameLogic");
	const auto editorCategory = LOCAL("PluginManager.CategoryEditorTools");
	const char* categoryNames[] = {
		allCategory.c_str(),
		runtimeCategory.c_str(),
		engineModulesCategory.c_str(),
		gameCategory.c_str(),
		editorCategory.c_str()
	};
	int currentCategory = static_cast<int>(m_FilterCategory);
	ImGui::PushItemWidth(-1.0f);
	if (ImGui::Combo("##PluginCategoryCombo", &currentCategory, categoryNames, IM_ARRAYSIZE(categoryNames)))
		m_FilterCategory = static_cast<EPluginCategory>(currentCategory);

	const auto originAll = LOCAL("PluginManager.OriginFilterAll");
	const auto originBuiltin = LOCAL("PluginManager.OriginFilterBuiltin");
	const auto originThirdParty = LOCAL("PluginManager.OriginFilterThirdParty");
	const char* originNames[] = { originAll.c_str(), originBuiltin.c_str(), originThirdParty.c_str() };
	int currentOrigin = static_cast<int>(m_OriginFilter);
	if (ImGui::Combo("##PluginOriginCombo", &currentOrigin, originNames, IM_ARRAYSIZE(originNames)))
		m_OriginFilter = static_cast<EPluginOriginFilter>(currentOrigin);
	ImGui::PopItemWidth();

	ImGui::Separator();

	// 3. 모듈 목록 카드 렌더링
	std::string searchLower = m_SearchFilter;
	const auto toLower = [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); };
	std::transform(searchLower.begin(), searchLower.end(), searchLower.begin(), toLower);

	int visibleCount = 0;
	for (size_t i = 0; i < m_Modules.size(); ++i)
	{
		const auto& item = m_Modules[i];

		// 카테고리 필터
		if (m_FilterCategory != EPluginCategory::All && item.Category != m_FilterCategory)
			continue;

		// 출처 필터 (내장 vs 서드파티·프로젝트)
		if (m_OriginFilter == EPluginOriginFilter::Builtin && item.Origin == EPluginOrigin::Custom)
			continue;
		if (m_OriginFilter == EPluginOriginFilter::ThirdParty && item.Origin != EPluginOrigin::Custom)
			continue;

		// 검색어 필터
		const auto displayName = ResolveDisplayName(item);
		if (!searchLower.empty())
		{
			std::string nameLower = displayName;
			std::transform(nameLower.begin(), nameLower.end(), nameLower.begin(), toLower);
			std::string rawNameLower = item.DisplayName;
			std::transform(rawNameLower.begin(), rawNameLower.end(), rawNameLower.begin(), toLower);
			std::string idLower = item.Id;
			std::transform(idLower.begin(), idLower.end(), idLower.begin(), toLower);

			if (nameLower.find(searchLower) == std::string::npos &&
				rawNameLower.find(searchLower) == std::string::npos &&
				idLower.find(searchLower) == std::string::npos)
				continue;
		}

		visibleCount++;

		const bool isSelected = (m_SelectedIndex == static_cast<int>(i));
		ImGui::PushID(static_cast<int>(i));
		const EPluginStatus status = DetermineModuleStatus(item);
		const auto statusStr = (status == EPluginStatus::Loaded) ? LOCAL("PluginManager.StatusLoaded") :
			(status == EPluginStatus::Compiling) ? LOCAL("PluginManager.StatusCompiling") :
			(status == EPluginStatus::Failed) ? LOCAL("PluginManager.StatusFailed") : LOCAL("PluginManager.StatusUnloaded");
		const float padding = ImGui::GetStyle().FramePadding.x;
		const float lineHeight = ImGui::GetTextLineHeight();
		const float itemHeight = lineHeight * 2.0f + padding * 2.0f + 4.0f;
		const ImVec2 startPos = ImGui::GetCursorScreenPos();
		const float contentWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);

		if (ImGui::Selectable("##ModuleCard", isSelected, ImGuiSelectableFlags_None, ImVec2(contentWidth, itemHeight)))
			m_SelectedIndex = static_cast<int>(i);

		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const char* icon = item.Icon ? item.Icon : ICON_FA_PUZZLE_PIECE;
		const float titleX = startPos.x + padding * 2.0f + ImGui::CalcTextSize(icon).x;
		const float right = startPos.x + contentWidth - padding;
		const float titleWidth = std::max(0.0f, right - titleX);
		drawList->PushClipRect(startPos, ImVec2(startPos.x + contentWidth, startPos.y + itemHeight), true);
		drawList->AddText(ImVec2(startPos.x + padding, startPos.y + padding), ImGui::GetColorU32(ImGuiCol_Text), icon);
		drawList->PushClipRect(ImVec2(titleX, startPos.y), ImVec2(std::max(titleX, right), startPos.y + itemHeight), true);
		drawList->AddText(ImVec2(titleX, startPos.y + padding), ImGui::GetColorU32(ImGuiCol_Text), displayName.c_str());
		drawList->PopClipRect();

		const bool isService = item.IsShaderModule || item.IsAssetModule;
		const float badgeWidth = ImGui::CalcTextSize(statusStr.c_str()).x + 12.0f;
		const bool showBadge = !isService && contentWidth >= badgeWidth + padding * 2.0f;
		if (showBadge)
		{
			ImGui::SetCursorScreenPos(ImVec2(right - badgeWidth, startPos.y + padding + lineHeight));
			DrawStatusBadge(status);
		}
		if (!item.Version.empty())
		{
			const auto version = LOCAL_FMT("PluginManager.VersionFormat", item.Version);
			const float versionRight = showBadge ? right - badgeWidth - padding : right;
			drawList->PushClipRect(ImVec2(startPos.x + padding, startPos.y),
				ImVec2(std::max(startPos.x + padding, versionRight), startPos.y + itemHeight), true);
			drawList->AddText(ImVec2(startPos.x + padding, startPos.y + padding + lineHeight + 2.0f),
				ImGui::GetColorU32(ImGuiCol_TextDisabled), version.c_str());
			drawList->PopClipRect();
		}
		drawList->PopClipRect();

		if (hovered && (ImGui::CalcTextSize(displayName.c_str()).x > titleWidth || (!isService && !showBadge)))
		{
			if (isService)
				ImGui::SetTooltip("%s", displayName.c_str());
			else
				ImGui::SetTooltip("%s\n%s", displayName.c_str(), statusStr.c_str());
		}

		ImGui::SetCursorScreenPos(ImVec2(startPos.x, startPos.y + itemHeight + 4.0f));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
		ImGui::PopID();
	}

	if (visibleCount == 0)
	{
		EditorUI::EmptyState("PluginManager.NoMatchingPlugins");
	}

	ImGui::EndChild();
}

void PluginManagerPanel::DrawDetailView()
{
	ImGui::BeginChild("##PluginDetailChild", ImVec2(0.0f, 0.0f), false);

	if (m_SelectedIndex < 0 || m_SelectedIndex >= static_cast<int>(m_Modules.size()))
	{
		// 빈 상태 표시 (Empty State)
		ImGui::Spacing();
		ImGui::Spacing();
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.6f, 0.6f, 0.6f, 1.0f));
		ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.SelectModuleHint"));
		ImGui::PopStyleColor();
		ImGui::EndChild();
		return;
	}

	const auto& item = m_Modules[m_SelectedIndex];

	// 1. 헤더 (아이콘 + 이름 + 버전 + 설명)
	ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[0]);
	const auto displayName = ResolveDisplayName(item);
	ImGui::TextWrapped("%s  %s", item.Icon ? item.Icon : ICON_FA_PUZZLE_PIECE, displayName.c_str());
	ImGui::PopFont();

	if (!item.Version.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.55f, 0.55f, 1.0f));
		ImGui::TextWrapped("%s", LOCAL_FMT("PluginManager.VersionFormat", item.Version).c_str());
		ImGui::PopStyleColor();
	}

	const auto description = ResolveDescription(item);
	if (!description.empty())
	{
		ImGui::Spacing();
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
		ImGui::TextUnformatted(description.c_str());
		ImGui::PopTextWrapPos();
	}

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	// 2. 툴바
	DrawHeaderToolbar(item);

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	// 3. 메타데이터 속성표
	DrawMetadataTable(item);

	ImGui::Spacing();

	// 4. 제공 컴포넌트 / 에디터 패널 목록
	DrawProvidedFeatures(item);

	ImGui::Spacing();

	if (item.IsGameModule || item.IsResourcePlugin || item.HostIndex)
	{
		DrawBuildConsole(item);
	}

	ImGui::EndChild();
}

void PluginManagerPanel::DrawHeaderToolbar(const PluginModuleItem& item)
{
	EditorUI::ToolbarLayout toolbar;
	if (item.IsRuntimePlugin || item.IsBuiltinEngineModule)
	{
		const bool hasProject = ProjectSessionManager::IsCreated() && !ProjectSessionManager::Get().GetActiveProjectRoot().empty();
		const bool canToggle = hasProject && (!item.IsBuiltinEngineModule || item.IsCompiledIn);
		bool enabledInProject = ProjectSessionManager::IsCreated() && ProjectSessionManager::Get().IsPluginEnabled(item.Id);

		ImGui::BeginDisabled(!canToggle);
		if (ImGui::Checkbox(LOCAL_LABEL("PluginManager.EnableInProject").c_str(), &enabledInProject))
		{
			std::string err;
			if (ProjectSessionManager::Get().SetPluginEnabled(item.Id, enabledInProject, &err))
			{
				NotificationManager::Get().AddNotification(
					LOCAL("PluginManager.Title"),
					LOCAL_FMT(enabledInProject ? "PluginManager.PluginEnabledNotice" : "PluginManager.PluginDisabledNotice", item.Id),
					ELogLevel::Info);
			}
			else
			{
				NotificationManager::Get().AddNotification(
					LOCAL("PluginManager.Title"),
					LOCAL_FMT("PluginManager.PluginToggleFailed", item.Id, err),
					ELogLevel::Error);
			}
		}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("PluginManager.EnableInProjectTip"));

		if (item.IsRuntimePlugin && item.RuntimeManifest)
		{
			auto& runtimeMgr = Engine::RuntimePluginManager::Get();
			const bool isLoaded = runtimeMgr.IsPluginLoaded(item.Id);
			ImGui::SameLine();
			if (isLoaded)
			{
				if (toolbar.Icon("RuntimeUnload", ICON_FA_EJECT, "PluginManager.Unload"))
				{
					auto* currentScene = Engine::SceneManager::IsCreated() ? Engine::SceneManager::Get().GetCurrentScene() : nullptr;
					entt::registry* activeWorld = currentScene ? &currentScene->GetRegistry() : nullptr;
					runtimeMgr.UnloadPlugin(item.Id, activeWorld);
				}
			}
			else if (toolbar.Icon("RuntimeLoad", ICON_FA_PLAY, "PluginManager.Load"))
			{
				std::string loadErr;
				if (!runtimeMgr.LoadPlugin(*item.RuntimeManifest, Engine::PlatformPath::GetProjectRoot(), &loadErr))
				{
					NotificationManager::Get().AddNotification(
						LOCAL("PluginManager.Title"),
						LOCAL_FMT("PluginManager.RuntimeLoadFailed", item.Id, loadErr),
						ELogLevel::Error);
				}
			}
#if defined(_WIN32)
			if (!item.PackageDirectory.empty() && toolbar.Icon("OpenRuntimePackageDir", ICON_FA_FOLDER_OPEN, "EditorCommon.ShowInExplorer"))
			{
				const auto result = ShellExecuteW(nullptr, L"open", item.PackageDirectory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
				if (reinterpret_cast<INT_PTR>(result) <= 32)
				{
					NotificationManager::Get().AddNotification(LOCAL("EditorCommon.ShowInExplorer"),
						LOCAL_FMT("PluginManager.OpenFolderFailed", Engine::Unicode::WideToUtf8(item.PackageDirectory.wstring())), ELogLevel::Warn);
				}
			}
#endif
		}

		if (!hasProject)
		{
			ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.30f, 1.0f), "%s", LOCAL_CSTR("PluginManager.NoActiveProjectWarning"));
		}
		else if (item.IsBuiltinEngineModule && !item.IsCompiledIn)
		{
			ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.45f, 1.0f), "%s", LOCAL_CSTR("PluginManager.ModuleNotCompiledIn"));
		}
		return;
	}
	if (item.HostIndex)
	{
		auto& host = ImGuiManager::Get().GetPluginHost();
		const auto index = *item.HostIndex;
		if (index >= host.GetCount())
			return;
		const auto& entry = host.GetEntry(index);
		const auto status = host.GetStatus(index);
		const bool hasSource = !entry.PackageDirectory.empty() &&
			std::filesystem::exists(entry.PackageDirectory / "CMakeLists.txt");
		const bool isBuildingThis = host.IsPluginSourceBuilding() && host.GetBuildingPluginId() == entry.Id;
		const bool isAnySourceBuilding = host.IsPluginSourceBuilding();

#if defined(_WIN32)
		if (!entry.PackageDirectory.empty() && toolbar.Icon("OpenPackageDirectory", ICON_FA_FOLDER_OPEN, "EditorCommon.ShowInExplorer"))
		{
			const auto result = ShellExecuteW(nullptr, L"open", entry.PackageDirectory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			if (reinterpret_cast<INT_PTR>(result) <= 32)
			{
				NotificationManager::Get().AddNotification(LOCAL("EditorCommon.ShowInExplorer"),
					LOCAL_FMT("PluginManager.OpenFolderFailed", Engine::Unicode::WideToUtf8(entry.PackageDirectory.wstring())), ELogLevel::Warn);
			}
		}
#endif
		if (!entry.Development && entry.Status != EPluginCatalogStatus::Ready && entry.Status != EPluginCatalogStatus::NeedsApproval)
		{
			if (status.IsLoaded && toolbar.Icon("Unload", ICON_FA_EJECT, "PluginManager.Unload"))
				host.Request(index, EPluginHostAction::Unload);

			if (hasSource)
			{
				ImGui::BeginDisabled(isAnySourceBuilding);
				if (status.LastActionFailed)
				{
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 0.9f));
					if (toolbar.Icon("RetrySourceBuild", ICON_FA_HAMMER, "PluginManager.RetryBuild"))
						host.BuildAndReloadPluginSource(entry.Id);
					ImGui::PopStyleColor();
				}
				else
				{
					const char* buildLabel = status.IsLoaded ? "PluginManager.RebuildAndReload" : "PluginManager.BuildAndLoad";
					if (toolbar.Icon("SourceBuild", ICON_FA_HAMMER, buildLabel))
						host.BuildAndReloadPluginSource(entry.Id);
				}
				ImGui::EndDisabled();

				if (isBuildingThis)
					ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.StatusCompiling"));
				else if (status.LastActionFailed)
				{
					const auto buildErr = host.GetPluginBuildError(entry.Id);
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
					if (!buildErr.empty())
						ImGui::TextWrapped("%s", LOCAL_FMT("PluginManager.BuildErrorDetail", buildErr).c_str());
					else
						ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.BuildFailed"));
					ImGui::PopStyleColor();
				}
				else
					ImGui::TextWrapped("%s", LOCAL_CSTR("PluginManager.PackageMissingBinary"));
				return;
			}

			// Content-only plugin without binary
			const bool hasContent = !entry.PackageDirectory.empty() &&
				(std::filesystem::exists(entry.PackageDirectory / "Content") ||
				 std::filesystem::exists(entry.PackageDirectory / "plugin.json"));
			if (hasContent && entry.BinaryPath.empty())
			{
				if (!status.IsLoaded && toolbar.Icon("Load", ICON_FA_PLAY, "PluginManager.Load"))
					host.Request(index, EPluginHostAction::Load);
				return;
			}

			const char* messageKey = "PluginManager.PackageUnavailable";
			switch (entry.Status)
			{
			case EPluginCatalogStatus::Ready:
			case EPluginCatalogStatus::NeedsApproval:
				break;
			case EPluginCatalogStatus::InvalidManifest:
				messageKey = "PluginManager.PackageInvalidManifest";
				break;
			case EPluginCatalogStatus::IncompatibleSdk:
				messageKey = "PluginManager.PackageIncompatibleSdk";
				break;
			case EPluginCatalogStatus::UnsupportedEditorModules:
				messageKey = "PluginManager.PackageUnsupportedModules";
				break;
			case EPluginCatalogStatus::MissingBinary:
				messageKey = "PluginManager.PackageMissingBinary";
				break;
			case EPluginCatalogStatus::MissingPackage:
				messageKey = "PluginManager.PackageMissing";
				break;
			case EPluginCatalogStatus::UnsafeBinaryPath:
				messageKey = "PluginManager.PackageUnsafePath";
				break;
			case EPluginCatalogStatus::DuplicatePackageId:
				messageKey = "PluginManager.PackageDuplicateId";
				break;
			}

			ImGui::TextWrapped("%s", LOCAL_CSTR(messageKey));
			return;
		}
		auto* builder = FindBuilderForPluginItem(item);
		const bool compiling = (builder && builder->IsCompiling()) || isBuildingThis;

		ImGui::BeginDisabled(compiling || isAnySourceBuilding);
		if (status.IsLoaded)
		{
			if (toolbar.Icon("Reload", ICON_FA_ARROWS_ROTATE, "PluginManager.Reload"))
				host.Request(index, EPluginHostAction::Reload);
		}
		else if (toolbar.Icon("Load", ICON_FA_PLAY, "PluginManager.Load"))
		{
			host.Request(index, EPluginHostAction::Load);
		}

		if (builder)
		{
			const char* label = status.IsLoaded ? "PluginManager.RebuildAndReload" : "PluginManager.Build";
			if (toolbar.Icon("Build", ICON_FA_HAMMER, label))
				builder->RequestBuild();
		}
		else if (hasSource)
		{
			if (status.LastActionFailed)
			{
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 0.9f));
				if (toolbar.Icon("RetrySourceBuild", ICON_FA_HAMMER, "PluginManager.RetryBuild"))
					host.BuildAndReloadPluginSource(entry.Id);
				ImGui::PopStyleColor();
			}
			else
			{
				const char* label = status.IsLoaded ? "PluginManager.RebuildAndReload" : "PluginManager.BuildAndLoad";
				if (toolbar.Icon("SourceBuild", ICON_FA_HAMMER, label))
					host.BuildAndReloadPluginSource(entry.Id);
			}
		}
		ImGui::EndDisabled();

		if (status.IsLoaded && toolbar.Icon("Unload", ICON_FA_EJECT, "PluginManager.Unload"))
			host.Request(index, EPluginHostAction::Unload);

		// 사용자 프로젝트 플러그인: DLL을 다시 빌드하면 자동으로 다시 로드된다. 승인 창 없이 로드할지는 여기서 정한다.
		if (host.SupportsAutoApprove(index))
		{
			bool autoApprove = host.IsAutoApproveEnabled(index);
			if (ImGui::Checkbox(LOCAL_LABEL("PluginManager.AutoApproveRebuilds").c_str(), &autoApprove))
				host.SetAutoApproveEnabled(index, autoApprove);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", LOCAL_CSTR("PluginManager.AutoApproveRebuildsTip"));
		}

		if (host.SupportsAutoBuild(index))
		{
			bool autoBuild = host.IsAutoBuildEnabled(index);
			if (ImGui::Checkbox(LOCAL_LABEL("PluginManager.AutoBuildOnSave").c_str(), &autoBuild))
				host.SetAutoBuildEnabled(index, autoBuild);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", LOCAL_CSTR("PluginManager.AutoBuildOnSaveTip"));
		}

		if (builder)
		{
			bool autoCompile = builder->IsAutoCompileEnabled();
			if (ImGui::Checkbox(LOCAL_LABEL("PluginManager.AutoCompileOnSave").c_str(), &autoCompile))
				builder->SetAutoCompileEnabled(autoCompile);

			const auto buildStatus = builder->GetStatus();
			if (buildStatus == EModuleBuildStatus::Compiling)
				ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.StatusCompiling"));
			else if (buildStatus == EModuleBuildStatus::Failed)
				ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.BuildFailed"));
			else if (buildStatus == EModuleBuildStatus::Succeeded)
				ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.BuildSucceeded"));
		}
		else if (hasSource)
		{
			if (isBuildingThis)
				ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.StatusCompiling"));
			else if (status.LastActionFailed)
			{
				const auto buildErr = host.GetPluginBuildError(entry.Id);
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
				if (!buildErr.empty())
					ImGui::TextWrapped("%s", LOCAL_FMT("PluginManager.BuildErrorDetail", buildErr).c_str());
				else
					ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.BuildFailed"));
				ImGui::PopStyleColor();
			}
		}

		if (status.LastActionFailed && !builder && !hasSource)
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.LastPluginOperationFailed"));

		return;
	}
	if (item.IsResourcePlugin)
	{
		auto* builder = HotReloadManager::Get().GetPluginBuilder(item.Id);
		auto* panel = ImGuiManager::Get().GetPluginResourceEditor(item.Id);
		const bool compiling = builder && builder->IsCompiling();

		ImGui::BeginDisabled(compiling || !panel);
		if (toolbar.Icon("ResourcePluginReload", ICON_FA_ARROWS_ROTATE, "PluginManager.Reload"))
			panel->RequestReload();
		ImGui::EndDisabled();

		if (builder)
		{
			ImGui::BeginDisabled(compiling);
			if (toolbar.Icon("ResourcePluginBuild", ICON_FA_HAMMER, "PluginManager.RebuildAndReload"))
				builder->RequestBuild();
			ImGui::EndDisabled();

			bool autoCompile = builder->IsAutoCompileEnabled();
			if (ImGui::Checkbox(LOCAL_LABEL("PluginManager.AutoCompileOnSave").c_str(), &autoCompile))
				builder->SetAutoCompileEnabled(autoCompile);
		}
		return;
	}

	if (item.IsGameModule)
	{
		auto& reloadMgr = HotReloadManager::Get().GetModuleReloader();
		auto& buildMgr = HotReloadManager::Get().GetModuleBuilder();

		const bool compiling = buildMgr.IsCompiling();

		// [Reload]
		if (compiling) ImGui::BeginDisabled();
		if (toolbar.Icon("PluginManager.Reload", ICON_FA_ARROWS_ROTATE, "PluginManager.Reload"))
		{
			reloadMgr.RequestReload();
		}
		if (compiling) ImGui::EndDisabled();

		// [Rebuild & Reload]
		if (compiling) ImGui::BeginDisabled();
		if (toolbar.Icon("PluginManager.RebuildAndReload", ICON_FA_HAMMER, "PluginManager.RebuildAndReload"))
		{
			buildMgr.RequestBuild();
		}
		if (compiling) ImGui::EndDisabled();

		// [Load / Unload]
		const bool isLoaded = reloadMgr.IsLoaded();
		const bool moduleBusy = compiling || ImGuiManager::Get().IsSceneLoading() ||
			(PIEManager::IsCreated() && !PIEManager::Get().IsEditing());
		if (moduleBusy) ImGui::BeginDisabled();
		if (toolbar.Icon("ModuleLoad", isLoaded ? ICON_FA_EJECT : ICON_FA_PLAY,
			isLoaded ? "PluginManager.Unload" : "PluginManager.Load"))
		{
			// Draw 중 DLL을 교체하지 않는다. 다음 Update에서 씬 정리와 복원 콜백까지 처리한다.
			if (isLoaded)
				reloadMgr.RequestUnload();
			else
				reloadMgr.RequestReload();
		}
		if (moduleBusy) ImGui::EndDisabled();

		// [Auto-Reload on Save]
		bool autoReload = reloadMgr.IsAutoReloadEnabled();
		if (ImGui::Checkbox(LOCAL_CSTR("PluginManager.AutoReloadOnSave"), &autoReload))
			reloadMgr.SetAutoReload(autoReload);

		// [Auto-Compile]
		bool autoCompile = buildMgr.IsAutoCompileEnabled();
		if (ImGui::Checkbox(LOCAL_CSTR("PluginManager.AutoCompileOnSave"), &autoCompile))
			buildMgr.SetAutoCompileEnabled(autoCompile);
	}
	else if (item.IsShaderModule)
	{
		auto& shaderReloader = HotReloadManager::Get().GetShaderReloader();
		if (toolbar.Icon("PluginManager.RecompileAllShaders", ICON_FA_FIRE, "PluginManager.RecompileAllShaders"))
		{
			shaderReloader.RequestRecompileAll();
		}

		bool autoReload = shaderReloader.IsAutoReloadEnabled();
		if (ImGui::Checkbox(LOCAL_CSTR("PluginManager.AutoReloadShaders"), &autoReload))
			shaderReloader.SetAutoReload(autoReload);
	}
	else if (item.IsAssetModule)
	{
		auto& assetReloader = HotReloadManager::Get().GetAssetReloader();
		bool autoReload = assetReloader.IsAutoReloadEnabled();
		if (ImGui::Checkbox(LOCAL_CSTR("PluginManager.AutoReloadAssets"), &autoReload))
			assetReloader.SetAutoReload(autoReload);
	}
}

void PluginManagerPanel::DrawMetadataTable(const PluginModuleItem& item)
{
	if (!ImGui::CollapsingHeader(LOCAL_CSTR("PluginManager.MetadataHeader"), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	if (EditorUI::BeginSettingsTable("##PluginMetadataTable", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg))
	{
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Property"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 10.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Value"), ImGuiTableColumnFlags_WidthStretch);

		// 1. 식별자
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropIdentifier"));
		ImGui::TableSetColumnIndex(1);
		EditorUI::TextEllipsis(item.Id.c_str());
		if (item.HasRuntimeModule || item.HasEditorModule)
		{
			const char* modulesKey = (item.HasRuntimeModule && item.HasEditorModule)
				? "PluginManager.ModulesRuntimeAndEditor"
				: (item.HasRuntimeModule ? "PluginManager.ModulesRuntimeOnly" : "PluginManager.ModulesEditorOnly");
			EditorUI::PropertyRow("PluginManager.PropModules");
			EditorUI::TextEllipsis(LOCAL_CSTR(modulesKey));
		}
		if (item.IsRuntimePlugin)
		{
			const bool enabledInProject = ProjectSessionManager::IsCreated() && ProjectSessionManager::Get().IsPluginEnabled(item.Id);
			const bool runtimeLoaded = Engine::RuntimePluginManager::Get().IsPluginLoaded(item.Id);
			const char* originKey = (item.Origin == EPluginOrigin::Builtin) ? "PluginManager.OriginBuiltin" : "PluginManager.OriginCustom";

			EditorUI::PropertyRow("PluginManager.PropOrigin");
			EditorUI::TextEllipsis(LOCAL_CSTR(originKey));

			EditorUI::PropertyRow("PluginManager.PropModuleType");
			EditorUI::TextEllipsis(LOCAL_CSTR("PluginManager.ModuleTypeRuntimePlugin"));

			EditorUI::PropertyRow("PluginManager.PropProjectEnabled");
			EditorUI::TextEllipsis(LOCAL_CSTR(enabledInProject ? "PluginManager.StatusEnabled" : "PluginManager.StatusDisabled"));

			EditorUI::PropertyRow("PluginManager.PropRuntimeLoaded");
			EditorUI::TextEllipsis(LOCAL_CSTR(runtimeLoaded ? "PluginManager.ValueYes" : "PluginManager.ValueNo"));

			if (item.RuntimeManifest)
			{
				if (!item.RuntimeManifest->ManifestPath.empty())
				{
					EditorUI::PropertyRow("PluginManager.PropManifestPath");
					const auto manifestUtf8 = Engine::Unicode::WideToUtf8(item.RuntimeManifest->ManifestPath.wstring());
					EditorUI::TextEllipsis(manifestUtf8.c_str());
				}
				const auto runtimeMods = item.RuntimeManifest->FindRuntimeModules();
				if (!runtimeMods.empty())
				{
					const auto binPath = item.RuntimeManifest->ResolveModuleBinaryPath(*runtimeMods.front());
					EditorUI::PropertyRow("PluginManager.PropOriginalDll");
					const auto binUtf8 = Engine::Unicode::WideToUtf8(binPath.wstring());
					EditorUI::TextEllipsis(binUtf8.empty() ? "-" : binUtf8.c_str());

					EditorUI::PropertyRow("PluginManager.PropSdkCompatibility");
					EditorUI::TextEllipsis(runtimeMods.front()->SdkCompatibility.empty() ? "-" : runtimeMods.front()->SdkCompatibility.c_str());
				}
			}
		}
		else if (item.IsBuiltinEngineModule)
		{
			const bool enabledInProject = ProjectSessionManager::IsCreated() && ProjectSessionManager::Get().IsPluginEnabled(item.Id);

			EditorUI::PropertyRow("PluginManager.PropOrigin");
			EditorUI::TextEllipsis(LOCAL_CSTR("PluginManager.OriginBuiltin"));

			EditorUI::PropertyRow("PluginManager.PropModuleType");
			EditorUI::TextEllipsis(LOCAL_CSTR("PluginManager.ModuleTypeEngineModule"));

			EditorUI::PropertyRow("PluginManager.PropCompiledIn");
			EditorUI::TextEllipsis(LOCAL_CSTR(item.IsCompiledIn ? "PluginManager.ValueYes" : "PluginManager.ValueNo"));

			EditorUI::PropertyRow("PluginManager.PropProjectEnabled");
			EditorUI::TextEllipsis(LOCAL_CSTR(enabledInProject ? "PluginManager.StatusEnabled" : "PluginManager.StatusDisabled"));
		}
		else if (item.HostIndex)
		{
			const auto& host = ImGuiManager::Get().GetPluginHost();
			if (*item.HostIndex < host.GetCount())
			{
				const auto& entry = host.GetEntry(*item.HostIndex);
				const char* originKey = "PluginManager.OriginDevelopment";
				if (entry.Origin == EPluginOrigin::Builtin)
					originKey = "PluginManager.OriginBuiltin";
				else if (entry.Origin == EPluginOrigin::Custom)
					originKey = "PluginManager.OriginCustom";

				EditorUI::PropertyRow("PluginManager.PropOrigin");
				EditorUI::TextEllipsis(LOCAL_CSTR(originKey));
				if (!entry.PackageDirectory.empty())
				{
					EditorUI::PropertyRow("PluginManager.PropPackageDirectory");
					const auto packageDirectory = Engine::Unicode::WideToUtf8(entry.PackageDirectory.wstring());
					EditorUI::TextEllipsis(packageDirectory.c_str());
				}
				if (entry.Development)
				{
					EditorUI::PropertyRow("PluginManager.PropSourceDir");
					const auto source = Engine::Unicode::WideToUtf8(entry.Development->SourceDirectory.wstring());
					EditorUI::TextEllipsis(source.c_str());
				}

				EditorUI::PropertyRow("PluginManager.PropOriginalDll");
				const auto binary = Engine::Unicode::WideToUtf8(entry.BinaryPath.wstring());
				EditorUI::TextEllipsis(binary.empty() ? "-" : binary.c_str());

				if (Engine::PlatformPath::HasPluginMount(entry.Id))
				{
					EditorUI::PropertyRow("EditorCommon.CopyUri");
					const std::string uri = "Plugin://" + entry.Id + "/";
					EditorUI::TextEllipsis(uri.c_str());
				}
			}
		}
		else if (item.IsGameModule)
		{
			auto& reloadMgr = HotReloadManager::Get().GetModuleReloader();
			auto& buildMgr = HotReloadManager::Get().GetModuleBuilder();

			// 2. 원본 DLL 경로
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropOriginalDll"));
			ImGui::TableSetColumnIndex(1);
			const std::string origDll = reloadMgr.GetOriginalDllPath().string();
			EditorUI::TextEllipsis(origDll.empty() ? "-" : origDll.c_str());

			// 3. 섀도우 복사본 경로
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropShadowDll"));
			ImGui::TableSetColumnIndex(1);
			const std::string shadowDll = reloadMgr.GetCurrentShadowDllPath().string();
			EditorUI::TextEllipsis(shadowDll.empty() ? "-" : shadowDll.c_str());

			// 4. 소스 디렉터리
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropSourceDir"));
			ImGui::TableSetColumnIndex(1);
			const std::string srcDir = buildMgr.GetSourceDirectory().string();
			EditorUI::TextEllipsis(srcDir.empty() ? "-" : srcDir.c_str());

			// 5. 리로드 인덱스
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropReloadCount"));
			ImGui::TableSetColumnIndex(1);
			ImGui::Text("%u", reloadMgr.GetReloadIndex());

			// 6. 빌드 상태
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropBuildStatus"));
			ImGui::TableSetColumnIndex(1);
			const char* statusStr = buildMgr.IsCompiling() ? LOCAL_CSTR("PluginManager.StatusCompiling") :
				(buildMgr.GetStatus() == EModuleBuildStatus::Succeeded ? "Succeeded" :
				(buildMgr.GetStatus() == EModuleBuildStatus::Failed ? "Failed" : "Idle"));
			ImGui::TextUnformatted(statusStr);
		}
		else if (item.IsResourcePlugin)
		{
			if (const auto* builder = HotReloadManager::Get().GetPluginBuilder(item.Id))
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropSourceDir"));
				ImGui::TableSetColumnIndex(1);
				const auto path = Engine::Unicode::WideToUtf8(builder->GetSourceDirectory().wstring());
				EditorUI::TextEllipsis(path.c_str());
			}
		}
		else if (item.IsShaderModule)
		{
			auto& shaderMgr = HotReloadManager::Get().GetShaderReloader();
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.PropWatchPaths"));
			ImGui::TableSetColumnIndex(1);
			const auto& paths = shaderMgr.GetWatchPaths();
			if (paths.empty())
				ImGui::TextUnformatted("-");
			else
			{
				for (const auto& p : paths)
					EditorUI::TextEllipsis(p.string().c_str());
			}
		}
		EditorUI::EndSettingsTable();
	}
}

void PluginManagerPanel::DrawProvidedFeatures(const PluginModuleItem& item)
{
	auto appendUniqueStr = [](std::vector<std::string>& dst, const std::vector<std::string>& src)
	{
		for (const auto& s : src)
		{
			if (!s.empty() && std::ranges::find(dst, s) == dst.end())
				dst.push_back(s);
		}
	};
	auto appendUniqueWstr = [](std::vector<std::wstring>& dst, const std::vector<std::string>& src)
	{
		for (const auto& s : src)
		{
			if (s.empty())
				continue;
			std::wstring ws = Engine::Unicode::Utf8ToWide(s);
			if (std::ranges::find(dst, ws) == dst.end())
				dst.push_back(std::move(ws));
		}
	};

	// 1) 라이브 레지스트리(Reflection / RuntimeSystem / EditorPanel / EditorBridgeCommand) 동적 조회
	std::vector<std::string> associatedComponents = ProjectSessionManager::GetAssociatedComponentNames(item.Id);
	std::vector<std::string> associatedSystems = ProjectSessionManager::GetAssociatedSystemNames(item.Id);
	std::vector<std::wstring> associatedPanels = ProjectSessionManager::GetAssociatedEditorPanelNames(item.Id);
	std::vector<std::string> associatedMcpCommands;
#if BAM_WITH_EDITOR_AUTOMATION
	if (!item.Id.empty())
	{
		const auto allBridgeCommands = EditorBridgeCommandRegistry::GetSnapshot({}, true);
		for (const auto& cmd : allBridgeCommands)
		{
			if (cmd.OwnerPluginId == item.Id && std::ranges::find(associatedMcpCommands, cmd.Method) == associatedMcpCommands.end())
				associatedMcpCommands.push_back(cmd.Method);
		}
	}
#endif

	// 2) 미로드 플러그인을 위한 매니페스트 provides 메타데이터 폴백 병합
	if (item.RuntimeManifest)
	{
		appendUniqueStr(associatedComponents, item.RuntimeManifest->Provides.Components);
		appendUniqueStr(associatedSystems, item.RuntimeManifest->Provides.Systems);
		appendUniqueWstr(associatedPanels, item.RuntimeManifest->Provides.Panels);
		appendUniqueStr(associatedMcpCommands, item.RuntimeManifest->Provides.McpCommands);
	}
	if (item.HostIndex)
	{
		auto& host = ImGuiManager::Get().GetPluginHost();
		if (*item.HostIndex < host.GetCount())
		{
			const auto& entry = host.GetEntry(*item.HostIndex);
			appendUniqueStr(associatedComponents, entry.Provides.components);
			appendUniqueStr(associatedSystems, entry.Provides.systems);
			appendUniqueWstr(associatedPanels, entry.Provides.panels);
			appendUniqueStr(associatedMcpCommands, entry.Provides.mcpCommands);
		}
	}

	if (!item.HostIndex && !item.IsResourcePlugin &&
		associatedPanels.empty() && associatedComponents.empty() &&
		associatedSystems.empty() && associatedMcpCommands.empty())
		return;

	if (!ImGui::CollapsingHeader(LOCAL_CSTR("PluginManager.FeaturesHeader"), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	if (!associatedComponents.empty())
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("PluginManager.ProvidedComponentsLabel"));
		for (const auto& componentName : associatedComponents)
			ImGui::BulletText("%s", componentName.c_str());
		if (!associatedSystems.empty() || !associatedPanels.empty() || !associatedMcpCommands.empty() || item.HostIndex || item.IsResourcePlugin)
			ImGui::Spacing();
	}

	if (!associatedSystems.empty())
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("PluginManager.ProvidedSystemsLabel"));
		for (const auto& systemName : associatedSystems)
			ImGui::BulletText("%s", systemName.c_str());
		if (!associatedPanels.empty() || !associatedMcpCommands.empty() || item.HostIndex || item.IsResourcePlugin)
			ImGui::Spacing();
	}

	if (!associatedMcpCommands.empty())
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("PluginManager.ProvidedMcpCommandsLabel"));
		for (const auto& mcpCommand : associatedMcpCommands)
			ImGui::BulletText("%s", mcpCommand.c_str());
		if (!associatedPanels.empty() || item.HostIndex || item.IsResourcePlugin)
			ImGui::Spacing();
	}

	if (!associatedPanels.empty())
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("PluginManager.ProvidedPanelsLabel"));
		auto& gui = ImGuiManager::Get();
		for (const auto& panelName : associatedPanels)
		{
			IImGui* targetPanel = nullptr;
			for (IImGui* p : gui.GetImGuiPanels())
			{
				if (p && p->GetName() == panelName)
				{
					targetPanel = p;
					break;
				}
			}
			if (!targetPanel)
			{
				ImGui::BeginDisabled(true);
				ImGui::BulletText("%s", Engine::Unicode::WideToUtf8(panelName).c_str());
				ImGui::EndDisabled();
				continue;
			}
			const bool panelEnabled = !ProjectSessionManager::IsCreated() ||
				ProjectSessionManager::Get().IsEditorPanelEnabledByProject(panelName);
			ImGui::BeginDisabled(!panelEnabled);
			const std::string label = targetPanel->GetDisplayName() + "###AssocPanel_" + Engine::Unicode::WideToUtf8(panelName);
			if (ImGui::Selectable(label.c_str()))
				targetPanel->SetOpen(true);
			ImGui::EndDisabled();
		}
		if (!item.HostIndex && !item.IsResourcePlugin)
			return;
		ImGui::Spacing();
	}

	if ((!associatedComponents.empty() || !associatedSystems.empty() || !associatedMcpCommands.empty()) && !item.HostIndex && !item.IsResourcePlugin)
		return;

	if (item.HostIndex)
	{
		auto& gui = ImGuiManager::Get();
		auto& host = gui.GetPluginHost();
		const auto index = *item.HostIndex;
		if (index >= host.GetCount())
			return;
		const auto panels = host.GetPanels(index);

		if (panels.empty() && associatedPanels.empty())
			ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.NoRegisteredPanels"));

		for (const auto& panel : panels)
		{
			const auto label = LOCAL(panel.TitleKey) + "###" + Engine::Unicode::WideToUtf8(panel.Id);
			if (ImGui::Selectable(label.c_str()))
				host.FocusPanel(index, panel.Id, gui);
		}
	}
	else if (item.IsResourcePlugin)
	{
		if (const auto* panel = ImGuiManager::Get().GetPluginResourceEditor(item.Id))
			ImGui::TextUnformatted(panel->GetDisplayName().c_str());
	}
}

void PluginManagerPanel::DrawBuildConsole(const PluginModuleItem& item)
{
	auto* builder = FindBuilderForPluginItem(item);
	auto& host = ImGuiManager::Get().GetPluginHost();
	const bool isHostPlugin = item.HostIndex.has_value() && *item.HostIndex < host.GetCount();
	const bool hasSource = isHostPlugin &&
		!host.GetEntry(*item.HostIndex).PackageDirectory.empty() &&
		std::filesystem::exists(host.GetEntry(*item.HostIndex).PackageDirectory / "CMakeLists.txt");
	const std::string hostLogs = isHostPlugin ? host.GetPluginBuildLogs(host.GetEntry(*item.HostIndex).Id) : std::string{};
	const bool hasHostLogs = !hostLogs.empty();

	if (!builder && !hasSource && !hasHostLogs)
		return;

	if (!ImGui::CollapsingHeader(LOCAL_CSTR("PluginManager.BuildConsoleHeader"), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	EditorUI::ToolbarLayout toolbar;
	std::string outputText;
	bool isCompiling = false;
	bool isFailed = false;

	if (builder)
	{
		outputText = builder->GetLastBuildOutput();
		isCompiling = builder->IsCompiling();
		isFailed = (builder->GetStatus() == EModuleBuildStatus::Failed);
	}
	else if (isHostPlugin)
	{
		outputText = hostLogs;
		isCompiling = host.IsPluginSourceBuilding() && (host.GetBuildingPluginId() == host.GetEntry(*item.HostIndex).Id);
		isFailed = host.GetStatus(*item.HostIndex).LastActionFailed;
	}

	// 상단 제어 바: [Copy Log], [Retry Compile / Retry Build] (실패 시), [Auto-scroll]
	if (toolbar.Icon("EditorCommon.Copy", ICON_FA_COPY, "EditorCommon.Copy"))
	{
		ImGui::SetClipboardText(outputText.c_str());
	}

	if (isFailed && !isCompiling)
	{
		const char* retryKey = builder ? "PluginManager.RetryCompile" : "PluginManager.RetryBuild";
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 0.9f));
		if (toolbar.Icon(retryKey, ICON_FA_HAMMER, retryKey))
		{
			if (builder)
				builder->RequestBuild();
			else if (isHostPlugin)
				host.BuildAndReloadPluginSource(host.GetEntry(*item.HostIndex).Id);
		}
		ImGui::PopStyleColor();
	}

	ImGui::Checkbox(LOCAL_CSTR("PluginManager.AutoScroll"), &m_AutoScrollLog);

	ImGui::Spacing();

	// 콘솔 텍스트 차일드 윈도우
	ImGui::BeginChild("##BuildOutputLog", ImVec2(0.0f, 180.0f), true, ImGuiWindowFlags_HorizontalScrollbar);

	if (outputText.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));
		ImGui::TextUnformatted(LOCAL_CSTR("PluginManager.NoBuildOutput"));
		ImGui::PopStyleColor();
	}
	else
	{
		std::istringstream stream(outputText);
		std::string line;
		while (std::getline(stream, line))
		{
			// 에러 라인 감지
			if (line.find("error") != std::string::npos || line.find("FAILED") != std::string::npos || line.find("Error") != std::string::npos)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
				ImGui::TextUnformatted(line.c_str());
				ImGui::PopStyleColor();
			}
			// 경고 라인 감지
			else if (line.find("warning") != std::string::npos || line.find("Warning") != std::string::npos)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.9f, 0.3f, 1.0f));
				ImGui::TextUnformatted(line.c_str());
				ImGui::PopStyleColor();
			}
			else
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 0.85f, 0.85f, 1.0f));
				ImGui::TextUnformatted(line.c_str());
				ImGui::PopStyleColor();
			}
		}

		if (m_AutoScrollLog && ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
			ImGui::SetScrollHereY(1.0f);
	}

	ImGui::EndChild();
}

END
