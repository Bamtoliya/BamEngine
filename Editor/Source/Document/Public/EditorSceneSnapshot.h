#pragma once

#include "Result.h"
#include <memory>

namespace Engine
{
    class Scene;
    class SceneManager;
}

namespace Editor
{
    // PIE와 모듈 교체가 각각 소유한다. 디스크에 저장하지 않은 지형도 함께 보관한다.
    class EditorSceneSnapshot final
    {
    public:
        EditorSceneSnapshot();
        ~EditorSceneSnapshot();

        Engine::EResult Capture(const Engine::Scene& scene);
        Engine::EResult Restore(Engine::SceneManager& scenes);
        void Reset();

    private:
        struct Data;
        std::unique_ptr<Data> m_Data;
    };
}
