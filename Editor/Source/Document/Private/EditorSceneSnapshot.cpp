#include "EditorSceneSnapshot.h"
#include "Functions.h"
#include "Scene.h"
#include "SceneManager.h"
#include "TerrainDataFile.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavigationSystem.h"
#endif
#include <archive/JsonArchive.h>

namespace Editor
{
    struct EditorSceneSnapshot::Data
    {
        archive::JsonArchive Archive;
        Engine::TerrainDataFile::MemorySnapshot Terrain;
#if BAM_WITH_NAVIGATION_MODULE
        // 저장하지 않은 베이크도 잃지 않도록 사본을 둔다. 실행 중 장애물·이동 링크 변경은 원본에만 남는다.
        std::shared_ptr<Engine::NavGrid> NavGrid;
        std::shared_ptr<Engine::NavMesh> NavMesh;
#endif
    };

    EditorSceneSnapshot::EditorSceneSnapshot() = default;
    EditorSceneSnapshot::~EditorSceneSnapshot() = default;

    Engine::EResult EditorSceneSnapshot::Capture(const Engine::Scene& scene)
    {
        auto next = std::make_unique<Data>();
        const auto written = scene.WriteArchive(next->Archive);
        if (!written)
        {
            BAM_LOG(Error, "Editor", "SceneSnapshot", "Capture failed: code={}, field={}",
                static_cast<int>(written.Code), written.Field);
            return Engine::EResult::Fail;
        }
        next->Terrain = Engine::TerrainDataFile::CaptureMemory(scene.GetRegistry());
#if BAM_WITH_NAVIGATION_MODULE
        if (const auto grid = Engine::NavigationSystem::GetSceneNavGrid(&scene))
            next->NavGrid = std::make_shared<Engine::NavGrid>(*grid);
        if (const auto mesh = Engine::NavigationSystem::GetSceneNavMesh(&scene))
            next->NavMesh = std::make_shared<Engine::NavMesh>(*mesh);
#endif
        m_Data = std::move(next);
        return Engine::EResult::Success;
    }

    void EditorSceneSnapshot::SetNavMesh(const Engine::NavMesh& navMesh)
    {
#if BAM_WITH_NAVIGATION_MODULE
        if (m_Data)
            m_Data->NavMesh = std::make_shared<Engine::NavMesh>(navMesh);
#else
        (void)navMesh;
#endif
    }

    Engine::EResult EditorSceneSnapshot::Restore(Engine::SceneManager& scenes)
    {
        if (!m_Data)
            return Engine::EResult::Fail;

        Engine::Scene* candidate = nullptr;
        const auto created = Engine::Scene::CreateFromArchive(m_Data->Archive, candidate);
        if (!created || !candidate)
        {
            Engine::Safe_Release(candidate);
            BAM_LOG(Error, "Editor", "SceneSnapshot", "Restore failed: code={}, field={}",
                static_cast<int>(created.Code), created.Field);
            return Engine::EResult::Fail;
        }

        const auto opened = scenes.OpenScene(candidate);
        Engine::Safe_Release(candidate);
        if (opened != Engine::EResult::Success)
            return opened;

        // OpenScene이 실패해도 다음 시도에 필요한 지형 사본을 잃지 않는다.
        Engine::Scene& restored = *scenes.GetCurrentScene();
        Engine::TerrainDataFile::RestoreMemory(restored.GetRegistry(), std::move(m_Data->Terrain));
#if BAM_WITH_NAVIGATION_MODULE
        // 씬 파일의 Nav 경로보다 캡처 시점의 메모리 상태가 최신이다.
        if (m_Data->NavGrid)
            Engine::NavigationSystem::SetSceneNavGrid(&restored, std::move(m_Data->NavGrid));
        if (m_Data->NavMesh)
        {
            restored.UpdateHierarchyFlags();
            Engine::NavigationSystem::SetSceneNavMesh(&restored, std::move(m_Data->NavMesh));
        }
#endif
        Reset();
        return Engine::EResult::Success;
    }

    void EditorSceneSnapshot::Reset()
    {
        m_Data.reset();
    }
}
