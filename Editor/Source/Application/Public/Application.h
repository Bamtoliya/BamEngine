#pragma once

#include "Editor_Includes.h"
#include "RendererDesc.h"
#include "SceneEditHistory.h"
#include "Config.h"
#include "EditorSettings.h"
#include <reflection/Registry.h>
#include "EditorEditContext.h"
#include "EditorDocumentManager.h"
#include "EditorSceneRetirement.h"
#if BAM_WITH_EDITOR_AUTOMATION
#include "EditorBridgeService.h"
#endif
#include <memory>
#include <vector>

namespace Engine { class Scene; }

BEGIN(Editor)
class SceneDocument;
struct ApplicationCreateInfo
{
	// 필요한 초기화 정보를 여기에 추가
	uint32 width = 1280;
	uint32 height = 720;
	const char* AppName = "BamEngine Editor";
	Engine::ERHIType RequestedRHI = Engine::DefaultHostRHIType();
	bool HasCliRHIOverride = false;
};

class Application final : public Base
{
	DECLARE_SINGLETON(Application)
	using DESC = ApplicationCreateInfo;
#pragma region Constructor&Destructor
private:
	Application();
	virtual ~Application();
	EResult Initialize(void* arg);
public:
	void Free() override;
#pragma endregion

#pragma region Initialize
private:
	void SelectStartupProject(std::filesystem::path& selectedProjectFile);
	EResult InitializeWindow(const ApplicationCreateInfo& createInfo);
	EResult InitializeProjectSession(const std::filesystem::path& selectedProjectFile);
	EResult InitializeRuntime();
	EResult InitializeShortcuts();
	EResult InitializeRenderer();
	EResult InitializeSystem();
	EResult InitializeImGui();
	EResult InitializeHotReload();
	void OpenStartupScene(bool moduleReady);
	EResult InitializeLogger();
	EResult InitializeLocalization();
#pragma endregion

#pragma region Shutdown
private:
	void ShutdownEditorServices();
	void ShutdownProjectModules();
	void ShutdownRuntimeAndHost();
#pragma endregion

#pragma region Resource
private:
	bool InitializeResources();
	void InitializeMeshes();
#pragma endregion

#pragma region Settings
public:
	[[nodiscard]] EditorApplicationState CaptureApplicationState() const;

	void GetWindowSize(int32* w, int32* h) const { if (m_Window) SDL_GetWindowSize(m_Window, w, h); }
	bool IsFullscreen() const { return (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN) != 0; }

	void RememberEditedScene(const std::filesystem::path& path);
	// 프로젝트 허브를 취소했을 때 기본 프로젝트의 마지막 씬을 불러온다.
	void RestoreLastEditedScene();
	void CaptureAndSaveEditorWorkspace();

private:
	EResult SubmitWindowRequest(const EditorWindowRequest& request);
	void CaptureEditorWindowState();
#pragma endregion

#pragma region Command History
public:
	CommandHistory& GetCommandHistory() { return m_EditContext.History().Commands(); }
	const CommandHistory& GetCommandHistory() const { return m_EditContext.History().Commands(); }
	SceneEditHistory& GetEditHistory() { return m_EditContext.History(); }
#pragma endregion

#pragma region Documents
public:
	EditorDocumentManager& GetDocuments() { return m_Documents; }
	EditorSceneRetirement& GetSceneRetirement() { return m_RetiredScenes; }
	EditorDocumentId GetSceneDocumentId() const { return m_Documents.GetSceneDocumentId(); }
	SceneDocument* GetSceneDocument();

	void AdoptSceneDocument(const std::filesystem::path& path, bool rememberScene = true);
	void RebindSceneDocumentAfterPlay();
	void CompleteQuitRequest() { m_QuitApproved = true; }
#pragma endregion

#pragma region Module Hot Reload
private:
	bool PrepareSceneForModuleReload();
	bool ReleaseSceneForModuleUnload();
	void RestoreSceneAfterModuleReload();
#pragma endregion

#pragma region Loop
public:
	void Run(int argc, char* argv[]);
private:
	void UpdateTitle(f32 dt);
#pragma endregion

#pragma region Member Variables
private:	
	struct SDL_Window* m_Window = { nullptr };
private: //Caching pointers to managers for easy access
	class Runtime* m_Runtime = { nullptr };
	class SelectionManager* m_SelectionManager = { nullptr };
	class PIEManager* m_PIEManager = { nullptr };
	class ImGuiManager* m_ImGuiManager = { nullptr };
private:
	EditorEditContext m_EditContext;
	EditorDocumentManager m_Documents;
#if BAM_WITH_EDITOR_AUTOMATION
	EditorBridgeService m_BridgeService;
	bool m_ForceEnableAIBridge = false;
#endif
	bool m_QuitApproved = false;
private:
	// 게임 모듈 핫 리로드 동안 보관하는 편집 씬(저장하지 않은 편집 포함). 새 모듈 로드 후 복원하고 비운다.
	struct ModuleReloadSnapshot;
	std::unique_ptr<ModuleReloadSnapshot> m_ModuleReload;
	EditorSceneRetirement m_RetiredScenes;
private:
	bool m_SDLInitialized = false;
	bool m_LoggerInitialized = false;
private:
	bool m_InitializationCompleted = false;
	bool m_ExitBeforeLaunch = false;
	bool m_HasCliRHIOverride = false;
	Engine::ERHIType m_RequestedRHI = Engine::DefaultHostRHIType();
	std::int32_t m_StartupWindowWidth = 0;
	std::int32_t m_StartupWindowHeight = 0;
	std::int32_t m_StartupWindowMode = 0;
#pragma endregion
};

END
