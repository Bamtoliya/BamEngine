#pragma once

#include "ImGuiInterface.h"
#include "PluginCatalog.h"
#include "RuntimePluginManifest.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <memory>

BEGIN(Editor)
enum class EPluginCategory : uint8
{
	All,
	RuntimePlugins,
	EngineModules,
	GameLogic,
	EditorTools
};

enum class EPluginOriginFilter : uint8
{
	All,
	Builtin,
	ThirdParty
};

enum class EPluginStatus : uint8
{
	Loaded,
	Unloaded,
	Compiling,
	Failed
};

struct PluginModuleItem
{
	std::string Id;
	std::string DisplayName;
	std::string DisplayNameKey;
	std::string Version;
	std::string Description;
	std::string DescriptionKey;
	const char* Icon = nullptr;
	EPluginCategory Category = EPluginCategory::GameLogic;
	EPluginOrigin Origin = EPluginOrigin::Builtin;
	bool HasRuntimeModule = false;
	bool HasEditorModule = false;
	bool IsGameModule = false;
	bool IsShaderModule = false;
	bool IsAssetModule = false;
	bool IsResourcePlugin = false;
	bool IsRuntimePlugin = false;
	bool IsBuiltinEngineModule = false;
	bool IsCompiledIn = true;
	std::optional<std::size_t> HostIndex;
	std::optional<Engine::RuntimePluginManifest> RuntimeManifest;
	std::filesystem::path PackageDirectory;
};

class PluginManagerPanel final : public IImGui
{
public:
	PluginManagerPanel();
	virtual ~PluginManagerPanel() = default;

	void Draw() override;
	void CaptureState(EditorWorkspace& workspace) const override;
	void RestoreState(const EditorWorkspace& workspace) override;
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::Diagnostics; }
protected:
	EResult OnInitialize(void* arg) override;

private:
	struct HostEntrySnapshot
	{
		std::string Id;
		std::string DisplayName;
		std::string Version;
		std::filesystem::path PackageDirectory;
		int Origin = 0;

		bool operator==(const HostEntrySnapshot&) const = default;
	};

	void InitModuleList();
	bool NeedsPackageSync() const;
	void SyncModuleListPreservingSelection();
	void RefreshPackages();
	void DrawMasterList(float width);
	void DrawDetailView();
	void DrawApprovalDialog();
	void DrawCreatePluginDialog();
	void DrawExternalFoldersDialog();
	void DrawHeaderToolbar(const PluginModuleItem& item);
	void DrawMetadataTable(const PluginModuleItem& item);
	void DrawProvidedFeatures(const PluginModuleItem& item);
	void DrawBuildConsole(const PluginModuleItem& item);
	void DrawStatusBadge(EPluginStatus status);
	EPluginStatus DetermineModuleStatus(const PluginModuleItem& item) const;
	std::string ResolveDisplayName(const PluginModuleItem& item) const;
	std::string ResolveDescription(const PluginModuleItem& item) const;

private:
	std::vector<PluginModuleItem> m_Modules;
	int m_SelectedIndex = 0;
	EPluginCategory m_FilterCategory = EPluginCategory::All;
	EPluginOriginFilter m_OriginFilter = EPluginOriginFilter::All;
	char m_SearchFilter[128] = "";
	bool m_AutoScrollLog = true;
	float m_PreferredSidebarWidth = 270.0f;
	char m_NewPluginId[49] = "";
	char m_NewPluginName[128] = "";
	char m_NewPluginVersion[33] = "1.0.0";
	int m_NewPanelWidth = 640;
	int m_NewPanelHeight = 480;
	const char* m_CreateErrorKey = nullptr;
	std::filesystem::path m_PartialPluginDirectory;
	char m_ExternalFolderInput[512] = "";
	bool m_ExternalFolderError = false;
	bool m_ModuleListSynced = false;
	std::filesystem::path m_SyncedProjectRoot;
	std::filesystem::path m_SyncedPluginDirectory;
	std::vector<HostEntrySnapshot> m_SyncedHostEntries;
};

END
