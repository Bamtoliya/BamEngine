#pragma once

#include "ImGuiInterface.h"
#include "EditorAssetFactory.h"
#include "ToolBar.h"
#include "ProjectHubModal.h"
#include "CommandPaletteModal.h"
#include "RingMenuOverlay.h"
#include "EditorLayoutPreset.h"
#include "ConsoleOverlay.h"
#include <SDL3/SDL.h>
#include "EditorSettings.h"
#include "EditorDocumentController.h"
#include <memory>
#include <functional>
#include <unordered_set>
#include <string_view>
#include "PluginHost.h"

BEGIN(Engine)
class RHITexture;
END

BEGIN(Editor)
class ResourceEditorInterface;
class AssetPathRelocation;
struct AssetMoveBlock;
class PluginResourceEditor;
struct EditorSettingsChangeResult;
class EditorSceneLoader;
struct ImGuiManagerDesc
{
	SDL_Window* Window = { nullptr };
	class RHI* RHI = { nullptr };
};

class ImGuiManager final : public Base
{
	DECLARE_SINGLETON(ImGuiManager)
	using DESC = ImGuiManagerDesc;
#pragma region Constructor&Destructor
private:
	ImGuiManager();
	virtual ~ImGuiManager();
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free()override;
#pragma endregion

#pragma region Loop
public:
	void Update(f32 dt);
	void SubmitSceneAndGameViews(f32 dt);
	void PublishBroadcastViews();
	void NotifyBeforeSceneUnload();
	bool HasUnsavedResourceChanges() const;
	void CancelResourceOpens();
	// 프로젝트 전환의 미저장 확인을 마친 뒤, 기존 프로젝트 리소스를 해제하기 전에 호출한다.
	[[nodiscard]] bool CloseProjectResourceDocuments();
public:
	void Begin();
	void End();
	void RenderPlatformWindows();
	void ProcessEvent(const SDL_Event* event);
	void Draw();
#pragma endregion

#pragma region ImGui Management
private:
	EResult InitializeImGui();
	friend class IImGui;
public:
	EResult AddImGuiPanel(IImGui* panel);
	EResult RemoveImGuiPanel(IImGui* panel);
	// 시작 후 동적으로 만든 패널을 워크스페이스 저장·복원 대상에 포함한다.
	void AddWorkspacePanel(IImGui* panel) { m_WorkspacePanels.push_back(panel); }
public:
	IImGui* FindRegisteredPanel(const wstring& id) const;
	EResult RegisterImGuiPanel(const wstring& id, IImGui* (*createPanel)());
public:
	IImGui* GetImGuiPanel(const wstring& name);
	vector<IImGui*> GetImGuiPanels(const wstring& name);
	const vector<IImGui*>& GetImGuiPanels() const { return m_ImGuiPanels; }
	const vector<PluginResourceEditor*>& GetPluginResourceEditors() const { return m_PluginResourceEditors; }
	PluginResourceEditor* GetPluginResourceEditor(std::string_view target) const;
	std::filesystem::path ResolveResourceEditorTarget(const std::filesystem::path& path) const;
	bool CanOpenResourceEditor(const std::filesystem::path& path) const;
	bool RequestOpenResourceEditor(const std::filesystem::path& path);
	IImGui* GetFocusedClosablePanel() const;
	void RequestCloseFocusedPanel();
	PluginHost& GetPluginHost() { return m_PluginHost; }
private:
	EResult CreateDefaultPanels();
	EResult CreateResourceEditors();
	void ApplyPendingPanelChanges();
	void ReleasePanels();
	std::filesystem::path FindOpenableResource(const std::filesystem::path& path) const;
	static void FocusResourceEditor(ResourceEditorInterface* editor);
	ResourceEditorInterface* FindResourceEditor(const std::filesystem::path& path) const;
	void OpenPendingResourceEditor();
#pragma endregion

#pragma region SDLGPU3
private:
	EResult InitializeImGuiSDLGPU3();
	void SDLGPU3Begin();
	void SDLGPU3End();
	void ShutdownImGuiSDLGPU3();
#pragma endregion

#pragma region DirectX12
private:
	EResult InitializeImGuiDirectX12();
	void DirectX12Begin();
	void DirectX12End();
	void ShutdownImGuiDirectX12();
#pragma endregion

#pragma region Vulkan
private:
	EResult InitializeImGuiVulkan();
	void VulkanBegin();
	void VulkanEnd();
	void ShutdownImGuiVulkan();
	ImTextureID GetVulkanImGuiTextureID(Engine::RHITexture* texture);
	void PruneVulkanImGuiTextures();
	void ClearVulkanImGuiTextures();
#pragma endregion

#pragma region Metal
private:
	EResult InitializeImGuiMetal();
	void MetalBegin();
	void MetalEnd();
	void ShutdownImGuiMetal();
#pragma endregion

#pragma region DrawUI
private:
	void MainDockspace();
#pragma endregion

#pragma region Style
public:
	void SetUIScale(float scale);
	[[nodiscard]] float GetUIScale() const { return m_UIScale; }
	void ApplyDisplayScale(float displayScale);
	[[nodiscard]] float GetDisplayScale() const { return m_DisplayScale; }
	[[nodiscard]] float GetEffectiveScale() const { return m_UIScale * m_DisplayScale; }
	void UpdateFontScale(float fontSize);
	void RebuildFonts(float fontSize);
	void SetCustomStyle();
	void ApplyDefaultDarkStyle();
	void ApplyTheme(const std::string& theme);
	[[nodiscard]] bool SaveCustomStyle(const std::filesystem::path& path);
	[[nodiscard]] bool SaveCustomStyle(const std::filesystem::path& path, const ImGuiStyle& style, float styleScale);
	[[nodiscard]] ImGuiStyle GetBaseStyle() const { return m_BaseStyle; }
	[[nodiscard]] bool LoadCustomStyle(const std::filesystem::path& path);
	[[nodiscard]] std::filesystem::path GetCustomStylePath() const;
#pragma endregion

#pragma region Helper
public:
	ImTextureID GetImGuiTextureID(Engine::RHITexture* texture);
	ImFont* GetMonospaceFont() const { return m_MonospaceFont; }
	SDL_Window* GetMainWindow() const { return m_Window; }
	bool IsMainWindowDragArea(const SDL_Point& point) const { return m_ToolBar.IsMainWindowDragArea(point); }
private:
	void ReleaseFrameTextures();
#pragma endregion

#pragma region Settings
public:
	void NotifySettingsChange(const EditorSettingsChangeResult& result);
	void ApplyCameraPreferences(float speed, float fov);
	void ApplyCameraClipPlanes(float nearPlane, float farPlane);
#pragma endregion


#pragma region Workspace
public:
	void RestoreWorkspace(const EditorWorkspace& workspace);
	void CaptureWorkspace(EditorWorkspace& workspace);
	void RequestLayoutPreset(EEditorLayoutPreset preset, bool showNotification = true);
	[[nodiscard]] std::filesystem::path GetCustomLayoutsDirectory() const;
	void EnsureCustomLayoutsLoaded();
	void RefreshCustomLayouts();
	[[nodiscard]] const std::vector<CustomEditorLayoutInfo>& GetCustomLayouts() const { return m_CustomLayouts; }
	bool SaveCurrentLayoutAs(std::string_view name, bool showNotification = true);
	void RequestCustomLayout(std::string_view name, bool showNotification = true);
	bool DeleteCustomLayout(std::string_view name, bool showNotification = true);
private:
	void ApplyLayoutPanelVisibility(EEditorLayoutPreset preset);
	void ApplyPendingLayoutPreset(ImGuiID dockspaceId, ImVec2 dockSize);
	void ApplyPendingCustomLayout(ImGuiID dockspaceId);
#pragma endregion

#pragma region Document
public:
	using ESceneTemplate = Editor::ESceneTemplate;

	bool RequestNewScene();
	bool ExecuteNewScene(ESceneTemplate templateType);
	bool RequestOpenScene(const std::filesystem::path& path);
	bool RequestCloseScene();
	// true는 요청 접수다. 완료 콜백은 메인 스레드에서 로딩 상태 해제 후 실행하며 종료 시 폐기한다.
	bool RestoreSceneOnStartup(const std::filesystem::path& path, std::function<void(bool)> onFinished = {});
	bool RequestQuit();
	// 종료와 같은 미저장 확인(리소스 편집기·씬 문서)을 거쳐 승인되면 action을 실행한다. 거부되면 false.
	bool RequestGuardedAction(std::function<void()> action);
	void OpenProjectHub();
	void OpenCommandPalette();
	bool IsCommandPaletteOpen() const { return m_CommandPaletteModal.IsOpen(); }
	void OpenRingMenu();
	bool IsRingMenuOpen() const { return m_RingMenuOverlay.IsOpen(); }
	bool CanOpenRingMenu() const;
	RingMenuConfig& GetRingMenuConfig() { return m_RingMenuOverlay.GetConfig(); }
	const RingMenuConfig& GetRingMenuConfig() const { return m_RingMenuOverlay.GetConfig(); }
	IImGui* FindHoveredPanel() const;
	void ToggleConsoleOverlay() { m_ConsoleOverlay.Toggle(); }
	bool IsConsoleOverlayOpen() const { return m_ConsoleOverlay.IsOpen(); }
	void ShowProjectStartupError(const std::string& message) { m_ProjectHubModal.ShowStartupError(message); }
	bool RequestProjectSwitch(const std::filesystem::path& projectFileOrRoot);
	void OpenProjectHubOnStartup();
	bool HasMissingResources() const;
	std::size_t GetUnresolvedMissingResourceCount() const;
	bool OpenMissingResourceRecoveryModal();
	bool IsSceneLoading() const;
	EditorDocumentController& GetDocumentController() { return *m_DocumentController; }
	// outBlock receives the first refusal reason so the caller can explain it; it is reset on success.
	bool PrepareAssetFileChanges(AssetPathRelocation& relocation, AssetMoveBlock* outBlock = nullptr) const;
	bool CanRepairAssetReferenceSource(const std::filesystem::path& sourceFile) const;
	bool PreparePendingSceneSave();
private:
	enum class ESceneDocumentAction
	{
		Create,
		Open,
		Close
	};

	bool CanRequestSceneAction() const;
	bool RequestSceneAction(ESceneDocumentAction action, std::filesystem::path path = {},
		ESceneTemplate templateType = ESceneTemplate::Empty);
	void ProcessPendingDocumentActions();
	bool RequestAfterUnsavedCheck(std::function<void()> action);
	bool ConfirmSceneDocuments(std::function<void()> action);
	vector<ResourceEditorInterface*> CollectUnsavedResourceEditors() const;
	void DrawResourceQuitConfirmation();
	void DrawDocumentConfirmation();
	void DrawNewSceneDialog();
	void DrawUnbuiltProjectModuleModal();
	void SynchronizeSceneDocumentAccess();
	void UpdateImeTextInputArea();
	void DrawImeCompositionOverlay();
#pragma endregion


#pragma region Variables
private:
	SDL_Window* m_Window = { nullptr };
	class RHI* m_RHI = { nullptr };
	ERHIType m_RHIType = ERHIType::Unknown;
	ImGuiContext* m_ImGuiContext = nullptr;
	bool m_PlatformBackendInitialized = false;
	bool m_RendererBackendInitialized = false;
	bool m_PlatformWindowsPending = false;
	std::unique_ptr<EditorDocumentController> m_DocumentController;
	std::unique_ptr<EditorSceneLoader> m_SceneLoader;
	std::unordered_set<Engine::RHITexture*> m_FrameTextures;
private:
	PluginHost m_PluginHost;
#pragma region DirectX12
	struct ID3D12DescriptorHeap* m_ImGuiSrvDescHeap = nullptr;
	uint32 m_ImGuiSrvDescriptorSize = 0;
	uint32 m_ImGuiSrvDescriptorCursor = 0;
	uint32 m_ImGuiSrvDescriptorCapacity = 1024;
	bool m_ImGuiOwnsSrvHeap = false; // 공유 heap이면 false
#pragma endregion
#pragma region VulkanData
	struct VulkanImGuiTextureEntry
	{
		void* ImageViewHandle = nullptr;
		void* DescriptorSetHandle = nullptr;
		uint64 LastUsedFrame = 0;
	};
	std::unordered_map<Engine::RHITexture*, VulkanImGuiTextureEntry> m_VulkanTextureCache;
	uint64 m_VulkanFrameCounter = 0;
#pragma endregion

#pragma region ImGui
private:
	ToolBar m_ToolBar;
	ProjectHubModal m_ProjectHubModal;
	CommandPaletteModal m_CommandPaletteModal;
	RingMenuOverlay m_RingMenuOverlay;
	std::optional<EEditorLayoutPreset> m_PendingLayoutPreset;
	bool m_NotifyPendingLayoutPreset = false;
	std::optional<std::string> m_PendingCustomLayoutName;
	bool m_NotifyPendingCustomLayout = false;
	std::vector<CustomEditorLayoutInfo> m_CustomLayouts;
	bool m_CustomLayoutsLoaded = false;
	ConsoleOverlay m_ConsoleOverlay;
	std::string m_ImeCompositionText;
	int32_t m_ImeCompositionCursor = 0;
	int32_t m_ImeCompositionLength = 0;
	bool m_EditorOwnsTextInput = false;
	SDL_Rect m_LastImeInputArea{};
	int32_t m_LastImeCursorOffset = -1;
	SDL_Window* m_LastImeWindow = nullptr;
	EShortcutContext m_LastShortcutContext = EShortcutContext::Global;
	std::wstring m_LastShortcutPanelName;
	vector<IImGui*> m_ImGuiPanels;
	vector<IImGui*> m_PendingAddPanels;
	vector<IImGui*> m_PendingRemovePanels;
	std::filesystem::path m_PendingResourceEditorPath;
	bool m_ShowNewSceneDialog = false;
	ESceneTemplate m_SelectedSceneTemplate = ESceneTemplate::Basic;
	ImGuiStyle m_BaseStyle{};
	ImFont* m_MonospaceFont = nullptr;
	float m_UIScale = 1.0f;
	float m_DisplayScale = 1.0f;
	float m_FontSize = 18.0f;
	float m_LoadedFontPixelSize = 0.0f;
	bool m_PendingFontRebuild = false;
	std::filesystem::path m_PrimaryFontPath;
	vector<IImGui*> m_WorkspacePanels;
	vector<PluginResourceEditor*> m_PluginResourceEditors;
#pragma endregion
#pragma endregion
};

END
