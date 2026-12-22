#include "PIEManager.h"
#include "Application.h"
#include "SceneManager.h"
#include "SceneTransitionManager.h"
#include "SelectionManager.h"
#include "AudioManager.h"
#include "ImGuiManager.h"
#include "ImGuiInterface.h"
#include "EditorSettingsService.h"
#include "InputActionSettings.h"
#include "InputManager.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavigationSystem.h"
#endif
#include "PhysicsSystem.h"
#include "GraphGameplayApi.h"
#include "Renderer.h"
#include <chrono>

IMPLEMENT_SINGLETON(PIEManager)

PIEManager::PIEManager() = default;
PIEManager::~PIEManager() = default;

void PIEManager::Free()
{
    if (m_State != EPlayState::Edit)
        Engine::PhysicsSystem::EndProjectPhysics();
    m_Snapshot.Reset();
}

void PIEManager::StartPlay()
{
    if (m_State != EPlayState::Edit) return;
    if (ImGuiManager::IsCreated() && ImGuiManager::Get().IsSceneLoading()) return;

    using Clock = std::chrono::steady_clock;
    const auto requested = Clock::now();

    //Input Settings
    {
        Engine::InputActionSettings inputSettings;
        if (!EditorSettingsService::Get().LoadInputActionSettings(inputSettings) ||
            !Engine::InputManager::Get().SetInputActionSettings(inputSettings))
        {
            return;
        }
    }

    const auto inputReady = Clock::now();
    auto* scene = SceneManager::Get().GetCurrentScene();
    const EResult snapResult = scene ? m_Snapshot.Capture(*scene) : EResult::Fail;
    const auto snapshotReady = Clock::now();
    if (snapResult != EResult::Success)
    {
        EDITOR_LOG_ERROR("[PIE] Start failed: Could not snapshot scene.");
        return;
    }

    if (!Engine::PhysicsSystem::BeginProjectPhysics(EditorSettingsService::Get().GetProjectSettings()))
    {
        m_Snapshot.Reset();
        EDITOR_LOG_ERROR("[PIE] Could not apply project physics settings.");
        return;
    }

    // 스냅샷 저장에 성공한 뒤 에디터의 프리뷰와 선택을 정리한다.
    scene->UpdateHierarchyFlags();
#if BAM_WITH_NAVIGATION_MODULE
    Engine::NavigationSystem::RefreshSceneMovementLinks(*scene);
#endif
    Engine::AudioManager::Get().StopAllSounds();
    SelectionManager::Get().ClearSelection(true);
    m_State = EPlayState::Play;
    m_SingleStepRequested = false;
    if (auto* gameView = ImGuiManager::Get().GetImGuiPanel(L"Game View"))
    {
        gameView->Open();
        gameView->Focus();
    }
    const auto started = Clock::now();
    using Milliseconds = std::chrono::duration<double, std::milli>;
    EDITOR_LOG_INFO("[PIE] Started Play Mode: input={:.2f} ms, snapshot={:.2f} ms, transition={:.2f} ms",
        Milliseconds(inputReady - requested).count(), Milliseconds(snapshotReady - inputReady).count(),
        Milliseconds(started - snapshotReady).count());
}
void PIEManager::Pause()
{
    if (m_State != EPlayState::Play) return;
    m_State = EPlayState::Pause;
    EDITOR_LOG_INFO("[PIE] Paused");
}
void PIEManager::Resume()
{
    if (m_State != EPlayState::Pause) return;
    m_State = EPlayState::Play;
    m_SingleStepRequested = false;
    EDITOR_LOG_INFO("[PIE] Resumed");
}
void PIEManager::RequestSingleStep()
{
    if (m_State != EPlayState::Pause) return;
    m_SingleStepRequested = true;
}
bool PIEManager::ConsumeSingleStepRequest()
{
    if (m_State != EPlayState::Pause || !m_SingleStepRequested)
        return false;
    m_SingleStepRequested = false;
    return true;
}
void PIEManager::Stop()
{
    if (m_State == EPlayState::Edit) return;

    Engine::AudioManager::Get().StopAllSounds();
    SelectionManager::Get().ClearSelection(true);

    const EResult restoreResult = m_Snapshot.Restore(SceneManager::Get());
    if (restoreResult != EResult::Success)
    {
        EDITOR_LOG_WARN("[PIE] Stop aborted; PIE state is unchanged. Scene restore failed: {}",
            ResultToString(restoreResult));
        return;
    }

    FinishPlaySession();
    Application::Get().RebindSceneDocumentAfterPlay();

    // 에디터 복귀 시 씬 뷰포트(Scene View)로 포커스 복원
    IImGui* sceneView = ImGuiManager::Get().GetImGuiPanel(L"Scene View");
    if (!sceneView)
        sceneView = ImGuiManager::Get().GetImGuiPanel(L"Scene Viewport");
    if (sceneView)
    {
        sceneView->Focus();
    }

    EDITOR_LOG_INFO("[PIE] Stopped — scene restored");
}

void PIEManager::ForceStopForShutdown()
{
    if (m_State == EPlayState::Edit) return;

    Engine::AudioManager::Get().StopAllSounds();
    SelectionManager::Get().ClearSelection(true);
    m_Snapshot.Reset();
    FinishPlaySession();
    EDITOR_LOG_WARN("[PIE] Force-stopped during application shutdown (scene restore skipped).");
}

void PIEManager::FinishPlaySession()
{
    Engine::PhysicsSystem::EndProjectPhysics();
    Engine::SceneTransitionManager::Destroy();
    Engine::GraphGameplayLibrary::ResetSessionState();
    if (Engine::Renderer::IsCreated())
        Engine::Renderer::Get().ResetGlobalMaterialParams();
    m_State = EPlayState::Edit;
    m_SingleStepRequested = false;
}
