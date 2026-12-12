#include "EditorSceneSnapshot.h"
#include "Functions.h"
#include "Scene.h"
#include "SceneManager.h"
#include "TerrainDataFile.h"
#include <archive/JsonArchive.h>

namespace Editor
{
    struct EditorSceneSnapshot::Data
    {
        archive::JsonArchive Archive;
        Engine::TerrainDataFile::MemorySnapshot Terrain;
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
        m_Data = std::move(next);
        return Engine::EResult::Success;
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
        Engine::TerrainDataFile::RestoreMemory(scenes.GetCurrentScene()->GetRegistry(), std::move(m_Data->Terrain));
        Reset();
        return Engine::EResult::Success;
    }

    void EditorSceneSnapshot::Reset()
    {
        m_Data.reset();
    }
}
