#include "Scene.h"

namespace SDKConsumerCheck
{
    // Only this consumer knows the component type. Both template bodies must be visible here.
    struct Score
    {
        int points = 0;
    };

    int CreateScoredEntity(Engine::Scene& scene)
    {
        auto& entity = scene.CreateEntity();
        entity.AddComponent<Score>().points = 10;
        return entity.GetComponent<Score>().points;
    }
}
