#include "Application.h"
#include "EditorSceneSnapshot.h"
#include "EditorSettingsService.h"
#include "HotReloadManager.h"
#include "ModuleHotReloadManager.h"
#include "ImGuiManager.h"
#include "PIEManager.h"
#include "PickingManager.h"
#include "Renderer.h"
#include "SceneDocument.h"
#include "SceneManager.h"
#include "SceneTransitionManager.h"
#include "SelectionManager.h"
#include <archive/JsonArchive.h>

void Application::RememberEditedScene(const std::filesystem::path& path)
{
    if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
        return;

    EditorSettingsService::Get().RememberEditedScene(path);
}

#pragma region Document
SceneDocument* Application::GetSceneDocument()
{
    return m_Documents.GetSceneDocument();
}

void Application::AdoptSceneDocument(const std::filesystem::path& path, bool rememberScene)
{
    if (!PIEManager::Get().IsEditing())
        return;

    m_Documents.AdoptCurrentScene(SceneManager::Get(), GetEditHistory(), path);

    if (rememberScene)
        RememberEditedScene(path);
}

struct Application::ModuleReloadSnapshot
{
    EditorSceneSnapshot Scene;
    std::filesystem::path Path;
    std::filesystem::path ProjectRoot;
    EditorDocumentId Placeholder = InvalidEditorDocumentId;
    uint64 PlaceholderRevision = 0;
    bool Modified = false;
};

Application::Application() = default;
Application::~Application() = default;

#pragma region Module Hot Reload
bool Application::PrepareSceneForModuleReload()
{
    if (!SceneManager::IsCreated())
        return true;

    const auto* scene = SceneManager::Get().GetCurrentScene();
    if (!scene)
        return true;

    // 복원 실패 후 같은 임시 문서에서 재시도할 때 원본을 빈 씬으로 덮어쓰지 않는다.
    if (m_ModuleReload && m_ModuleReload->Placeholder != InvalidEditorDocumentId &&
        m_ModuleReload->Placeholder == GetSceneDocumentId())
        return m_ModuleReload->PlaceholderRevision == GetEditHistory().Revision() && !GetEditHistory().HasUnsavedChanges();

    auto snapshot = std::make_unique<ModuleReloadSnapshot>();
    if (snapshot->Scene.Capture(*scene) != EResult::Success)
        return false;
    if (const auto* document = GetSceneDocument())
        snapshot->Path = document->GetPath();
    snapshot->ProjectRoot = EditorSettingsService::Get().GetProjectRoot();
    snapshot->Modified = GetEditHistory().HasUnsavedChanges();
    m_ModuleReload = std::move(snapshot);
    return true;
}

bool Application::ReleaseSceneForModuleUnload()
{
    if (!SceneManager::IsCreated())
        return m_RetiredScenes.TryRelease();

    auto& scenes = SceneManager::Get();
    if (!m_RetiredScenes.Begin(scenes))
        return false;

    const bool reloading = HotReloadManager::Get().GetModuleReloader().GetState() == EHotReloadState::Reloading;
    if (!reloading)
        m_ModuleReload.reset();

    if (SelectionManager::IsCreated())
        SelectionManager::Get().ClearSelection(true);
    if (PickingManager::IsCreated())
        PickingManager::Get().ClearState();
    if (ImGuiManager::IsCreated())
        ImGuiManager::Get().NotifyBeforeSceneUnload();

    scenes.CancelAsyncLoadScene();
    if (scenes.UnloadAllAdditiveScenes() != EResult::Success || scenes.NewScene() != EResult::Success)
    {
        m_RetiredScenes.KeepDetachedOnly(scenes);
        return false;
    }
    Engine::SceneTransitionManager::Destroy();
    AdoptSceneDocument({}, false);
    if (m_ModuleReload)
    {
        m_ModuleReload->Placeholder = GetSceneDocumentId();
        m_ModuleReload->PlaceholderRevision = GetEditHistory().Revision();
    }

    if (Renderer::IsCreated())
        Renderer::Get().ClearAllRenderQueues();

    return m_RetiredScenes.TryRelease();
}

void Application::RestoreSceneAfterModuleReload()
{
    if (!m_ModuleReload || !HotReloadManager::Get().GetModuleReloader().IsLoaded())
        return;

    // 재시도 전에 프로젝트나 편집 문서가 교체되었으면 이전 내용을 새 문서에 적용하지 않는다.
    if (m_ModuleReload->ProjectRoot != EditorSettingsService::Get().GetProjectRoot() ||
        m_ModuleReload->Placeholder != GetSceneDocumentId())
    {
        m_ModuleReload.reset();
        return;
    }
    if (m_ModuleReload->PlaceholderRevision != GetEditHistory().Revision() || GetEditHistory().HasUnsavedChanges())
    {
        BAM_LOG(Warn, "Editor", "HotReload", "The temporary document changed. Skipping scene restore.");
        return;
    }

    const auto result = m_ModuleReload->Scene.Restore(SceneManager::Get());
    if (result != EResult::Success)
    {
        BAM_LOG(Error, "Editor", "HotReload", "Scene restore failed. Snapshot retained for retry: {}", ResultToString(result));
        return;
    }

    auto restored = std::move(m_ModuleReload);
    AdoptSceneDocument(restored->Path, false);
    if (restored->Modified)
        GetEditHistory().NotifyUntrackedChange();
}
#pragma endregion

void Application::RebindSceneDocumentAfterPlay()
{
    if (auto* document = GetSceneDocument())
    {
        const auto result = document->RebindRestoredScene();
        document->SetReadOnly(result != EResult::Success);

        if (result != EResult::Success)
            BAM_LOG(Error, "Editor", "Document", "Cannot rebind restored scene document");

        return;
    }

    GetEditHistory().Synchronize(SceneManager::Get().GetCurrentScene(), true);
}
#pragma endregion
