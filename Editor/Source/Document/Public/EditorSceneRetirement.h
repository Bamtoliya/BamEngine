#pragma once

#include <memory>
#include <vector>

namespace Engine { class Scene; class SceneManager; }

namespace Editor
{
    // 씬 등록 해제 뒤에도 외부 참조가 남아 있으면 DLL을 유지하고 다음 요청에서 다시 확인한다.
    class EditorSceneRetirement final
    {
    public:
        [[nodiscard]] bool Begin(const Engine::SceneManager& scenes);
        void TrackRegistered(const Engine::SceneManager& scenes);
        void KeepDetachedOnly(const Engine::SceneManager& scenes);
        [[nodiscard]] bool TryRelease();

    private:
        struct ReleaseScene { void operator()(Engine::Scene* scene) const; };
        std::vector<std::unique_ptr<Engine::Scene, ReleaseScene>> m_Scenes;
    };
}
