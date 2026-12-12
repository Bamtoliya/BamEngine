#include "EditorSceneRetirement.h"
#include "Scene.h"
#include "SceneManager.h"
#include "Unicode.h"
#include "Logger.h"
#include <algorithm>

namespace Editor
{
    void EditorSceneRetirement::ReleaseScene::operator()(Engine::Scene* scene) const
    {
        scene->Release();
    }

    bool EditorSceneRetirement::Begin(const Engine::SceneManager& scenes)
    {
        if (!TryRelease())
            return false;
        TrackRegistered(scenes);
        return true;
    }

    void EditorSceneRetirement::TrackRegistered(const Engine::SceneManager& scenes)
    {
        const auto registered = scenes.GetAllScenes();
        m_Scenes.reserve(m_Scenes.size() + registered.size());
        for (auto* scene : registered)
        {
            if (!scene) continue;
            scene->AddRef();
            m_Scenes.emplace_back(scene);
        }
    }

    void EditorSceneRetirement::KeepDetachedOnly(const Engine::SceneManager& scenes)
    {
        // 일부 추가 씬만 닫힌 경우 남은 등록 참조가 재시도를 영구 차단하지 않도록 한다.
        const auto registered = scenes.GetAllScenes();
        std::erase_if(m_Scenes, [&registered](const auto& scene)
        {
            return std::find(registered.begin(), registered.end(), scene.get()) != registered.end();
        });
    }

    bool EditorSceneRetirement::TryRelease()
    {
        std::erase_if(m_Scenes, [](const auto& scene) { return scene->GetRefCount() == 1; });
        if (m_Scenes.empty())
            return true;

        const auto& scene = m_Scenes.front();
        BAM_LOG(Warn, "Editor", "HotReload", "Scene '{}' still has {} external reference(s). Keeping the module loaded.",
            Engine::Unicode::WideToUtf8(scene->GetName()), scene->GetRefCount() - 1);
        return false;
    }
}
