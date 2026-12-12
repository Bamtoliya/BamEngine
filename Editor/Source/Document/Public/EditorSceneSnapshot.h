#pragma once

#include "Result.h"
#include <memory>

namespace Engine
{
    class Scene;
    class SceneManager;
    class NavMesh;
}

namespace Editor
{
    // PIE와 모듈 교체가 각각 소유한다. 디스크에 저장하지 않은 지형과 NavGrid·NavMesh도 사본으로 보관한다.
    class EditorSceneSnapshot final
    {
    public:
        EditorSceneSnapshot();
        ~EditorSceneSnapshot();

        Engine::EResult Capture(const Engine::Scene& scene);
        Engine::EResult Restore(Engine::SceneManager& scenes);
        // 캡처 뒤 완료된 에디터 베이크를 복원할 씬에 넘긴다. 캡처가 없으면 무시한다.
        void SetNavMesh(const Engine::NavMesh& navMesh);
        void Reset();

    private:
        struct Data;
        std::unique_ptr<Data> m_Data;
    };
}
