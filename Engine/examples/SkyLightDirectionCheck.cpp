#include "LightSystem.h"
#include "LightComponent.h"
#include "SkyAtmosphereComponent.h"
#include "SceneEnvironment.h"
#include "FogComponent.h"
#include "WindComponent.h"
#include "SurfaceWetnessComponent.h"
#include "SceneWeatherComponent.h"
#include "RainVolumeComponent.h"
#include "VolumetricCloudComponent.h"
#include "UnderwaterVolumeComponent.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <entt/entt.hpp>
#include <glm/ext/matrix_transform.hpp>

using namespace Engine;

namespace
{
    int g_Failures = 0;

    void Expect(bool condition, const char* message)
    {
        if (condition) return;
        std::fprintf(stderr, "SkyLightDirectionCheck failed: %s\n", message);
        ++g_Failures;
    }

    bool Near(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 0.0001f; }

    bool HasDirection(ELightType type, const glm::mat4& world, const glm::vec3& expected)
    {
        entt::registry registry;
        const auto entity = registry.create();
        auto& light = registry.emplace<LightComponent>(entity);
        light.LightType = type;
        registry.emplace<WorldTransformComponent>(entity).worldMatrix = world;
        LightSystem::UpdateLights(registry);
        const auto gpuLight = registry.get<LightComponent>(entity).GetGPULightDesc();
        return gpuLight && Near(gpuLight->Direction, expected);
    }
}

int main()
{
    const glm::mat4 identity(1.0f);
    const glm::mat4 yaw = glm::rotate(identity, glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 roll = glm::rotate(identity, glm::radians(180.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    const glm::mat4 scaled = glm::scale(identity, glm::vec3(2.0f, 5.0f, 3.0f));
    glm::mat4 flat = identity;
    flat[1] = glm::vec4(0.0f);

    Expect(HasDirection(ELightType::Sky, identity, glm::vec3(0.0f, 1.0f, 0.0f)), "an unrotated sky light must point up");
    Expect(HasDirection(ELightType::Sky, yaw, glm::vec3(0.0f, 1.0f, 0.0f)), "yaw must not tilt the sky");
    Expect(HasDirection(ELightType::Sky, scaled, glm::vec3(0.0f, 1.0f, 0.0f)), "scale must not change the sky direction");
    Expect(HasDirection(ELightType::Sky, roll, glm::vec3(0.0f, -1.0f, 0.0f)), "rotation must still be able to flip the sky");
    Expect(HasDirection(ELightType::Sky, flat, glm::vec3(0.0f, 1.0f, 0.0f)), "a degenerate up axis must fall back to world up");

    // 다른 광원은 계속 전방을 사용한다.
    Expect(HasDirection(ELightType::Directional, identity, glm::vec3(0.0f, 0.0f, 1.0f)), "directional lights must keep the forward axis");
    Expect(HasDirection(ELightType::Directional, yaw, glm::vec3(yaw[2])), "directional lights must follow yaw");
    Expect(HasDirection(ELightType::Spot, yaw, glm::vec3(yaw[2])), "spot lights must keep the forward axis");

    entt::registry registry;
    const auto sun = registry.create();
    auto& sunLight = registry.emplace<LightComponent>(sun);
    sunLight.LightType = ELightType::Directional;
    sunLight.Flags |= ELightFlags::CastShadows;
    registry.emplace<WorldTransformComponent>(sun).worldMatrix = yaw;

    const auto skyEntity = registry.create();
    auto& sky = registry.emplace<SkyAtmosphereComponent>(skyEntity);
    sky.TimeOfDay = 12.0f;
    sky.AutoSyncDirectionalLight = true;
    const auto inactiveSky = registry.create();
    registry.emplace<SkyAtmosphereComponent>(inactiveSky).IsEnabled = false;

    const auto fog = registry.create();
    const auto wind = registry.create();
    const auto clouds = registry.create();
    auto& wetness = registry.emplace<SurfaceWetnessComponent>(registry.create());
    wetness.Wetness = 1.25f;
    registry.emplace<FogComponent>(fog);
    auto& sceneWind = registry.emplace<WindComponent>(wind);
    sceneWind.Direction = vec2(3.0f, 4.0f);
    sceneWind.Speed = 8.0f;
    sceneWind.Strength = 0.5f;
    registry.emplace<VolumetricCloudComponent>(clouds);
    registry.emplace<WindComponent>(registry.create()).IsEnabled = false;

    const auto environment = ResolveSceneEnvironment(registry);
    Expect(environment.Sky == &sky && environment.Celestial.Sun == sun, "scene environment must choose the active sky and sun");
    Expect(environment.Fog == &registry.get<FogComponent>(fog) && environment.Wind == &registry.get<WindComponent>(wind) &&
        environment.Clouds == &registry.get<VolumetricCloudComponent>(clouds), "scene environment must resolve enabled components");
    const entt::registry preview;
    const auto previewEnvironment = ResolveSceneEnvironment(preview);
    Expect(!previewEnvironment.Sky && previewEnvironment.Celestial.Sun == entt::null && !previewEnvironment.Fog &&
        !previewEnvironment.Wind && !previewEnvironment.Clouds, "an empty preview must not inherit another scene's environment");
    const vec4 motion = ReadSceneWindMotion(FindSceneWind(registry));
    Expect(glm::length(motion - vec4(0.6f, 0.8f, 8.0f, 0.5f)) < 0.0001f,
        "scene wind must normalize direction and preserve speed and strength");
    Expect(glm::length(ReadSceneWindMotion(FindSceneWind(preview))) == 0.0f,
        "a scene without wind must contribute zero wind motion");
    Expect(environment.SurfaceWetness == 1.0f && previewEnvironment.SurfaceWetness == 0.0f,
        "surface wetness must be clamped and isolated to the owning scene");
    wetness.IsEnabled = false;
    Expect(ResolveSceneEnvironment(registry).SurfaceWetness == 0.0f, "a disabled wetness component must restore dry surfaces");

    {
        entt::registry weatherScene;
        auto& weather = weatherScene.emplace<SceneWeatherComponent>(weatherScene.create());
        Expect(!ReadSceneWeather(weatherScene).RenderRain, "scene rain rendering must be opt-in for existing authored emitters");
        weather.RenderRain = true;
        weather.TransitionSeconds = 4.0f;
        UpdateSceneWeather(weatherScene, 1.0f);
        weather.Condition = ESceneWeather::Rain;
        UpdateSceneWeather(weatherScene, 2.0f);
        const auto midRain = ReadSceneWeather(weatherScene);
        Expect(midRain.Overcast == 0.5f && midRain.Rain == 0.5f && midRain.Wetness > 0.0f && midRain.Wetness < midRain.Rain,
            "rain and clouds must blend while surface wetness accumulates separately");
        Expect(midRain.RenderRain, "scene rain rendering must respect the authored switch during a transition");
        UpdateSceneWeather(weatherScene, 8.0f);
        Expect(ResolveSceneEnvironment(weatherScene).SurfaceWetness == 1.0f && ReadSceneWeather(preview).Rain == 0.0f,
            "rain must wet its owning scene only");
        weather.Condition = ESceneWeather::Clearing;
        UpdateSceneWeather(weatherScene, 4.0f);
        const auto clearing = ReadSceneWeather(weatherScene);
        Expect(clearing.Rain == 0.0f && clearing.Wetness > 0.0f && clearing.Wetness < 1.0f,
            "surfaces must stay wet after rain stops and then dry gradually");
        UpdateSceneWeather(weatherScene, 24.0f);
        Expect(ReadSceneWeather(weatherScene).Wetness == 0.0f, "the clearing weather must finish drying surfaces");
        weather.IsEnabled = false;
        UpdateSceneWeather(weatherScene, 1.0f);
        Expect(ReadSceneWeather(weatherScene).Overcast == 0.0f, "disabled weather must contribute no cloud cover");
    }

    {
        entt::registry rainScene;
        const auto addBox = [&](f32 x, f32 intensity, bool enabled = true)
        {
            const auto entity = rainScene.create();
            auto& rain = rainScene.emplace<RainVolumeComponent>(entity);
            rain.HalfExtents = vec3(2.0f);
            rain.Intensity = intensity;
            rain.IsEnabled = enabled;
            rainScene.emplace<WorldTransformComponent>(entity).worldMatrix = glm::translate(mat4(1.0f), vec3(x, 0.0f, 0.0f));
        };
        addBox(10.0f, 0.25f);
        addBox(11.0f, 0.5f);
        addBox(10.0f, 1.0f, false);
        addBox(20.0f, 0.0f);
        const auto boxes = CollectSceneRainBoxes(rainScene);
        Expect(boxes.size() == 3 && ResolveSceneRainAt(vec3(9.0f, 0.0f, 0.0f), 0.0f, boxes) == 0.5f,
            "active world boxes must use the strongest overlapping local rain once");
        Expect(ResolveSceneRainAt(vec3(8.0f, 0.0f, 0.0f), 0.8f, boxes) == 0.25f &&
            ResolveSceneRainAt(vec3(20.0f, 0.0f, 0.0f), 0.8f, boxes) == 0.0f &&
            ResolveSceneRainAt(vec3(0.0f), 0.8f, boxes) == 0.8f,
            "local rain, including a dry box, must override scene rain only within its world bounds");

        auto& weather = rainScene.emplace<SceneWeatherComponent>(rainScene.create());
        weather.Condition = ESceneWeather::Rain;
        weather.UseImpactWetness = true;
        weather.RainIntensity = 16.0f;
        UpdateSceneWeather(rainScene, 8.0f);
        Expect(ResolveSceneEnvironment(rainScene).SurfaceWetness == 0.0f && ReadSceneWeather(rainScene).Rain == 16.0f,
            "impact mode must preserve rain while omitting the weather's automatic global wetness");
        addBox(30.0f, 12.0f);
        addBox(40.0f, 17.0f);
        const auto stormBoxes = CollectSceneRainBoxes(rainScene);
        Expect(ResolveSceneRainAt(vec3(30.0f, 0.0f, 0.0f), 16.0f, stormBoxes) == 12.0f &&
            ResolveSceneRainAt(vec3(40.0f, 0.0f, 0.0f), 16.0f, stormBoxes) == 16.0f,
            "strong local rain must exceed one and respect the configured limit");
        const vec3 normal(0.0f, 1.0f, 0.0f);
        AddRainWetnessImpact(rainScene, vec3(20.0f, 0.0f, 0.0f), normal, ResolveSceneRainAt(vec3(20.0f, 0.0f, 0.0f), 1.0f, boxes));
        Expect(ReadRainImpactWetness(rainScene) == nullptr, "a dry box must not create a wetness patch");
        AddRainWetnessImpact(rainScene, vec3(0.0f), normal, 1.0f);
        AddRainWetnessImpact(rainScene, vec3(0.1f, 0.0f, 0.0f), normal, 1.0f);
        auto* impacts = ReadRainImpactWetness(rainScene);
        Expect(impacts && impacts->Count == 1 && std::abs(impacts->Patches[0].PositionAndStrength.w - 0.64f) < 1e-5f,
            "nearby rain hits must accumulate in one patch");
        UpdateSceneWeather(rainScene, 1.0f);
        impacts = ReadRainImpactWetness(rainScene);
        Expect(impacts && impacts->Count == 1 && std::abs(impacts->Patches[0].PositionAndStrength.w - 0.64f) < 1e-5f,
            "a fresh impact must stay wet for the hold period");
        for (uint32 i = 1; i < RainImpactWetness::Capacity; ++i)
            AddRainWetnessImpact(rainScene, vec3(static_cast<f32>(i), 0.0f, 0.0f), normal, 1.0f);
        AddRainWetnessImpact(rainScene, vec3(100.0f, 0.0f, 0.0f), normal, 16.0f);
        const bool preserved = impacts && impacts->Count == RainImpactWetness::Capacity &&
            std::ranges::none_of(impacts->Patches, [](const RainWetnessPatch& patch) { return patch.PositionAndStrength.x == 100.0f; });
        Expect(preserved,
            "a new impact must not replace a visible patch when the buffer is full");
        UpdateSceneWeather(rainScene, 14.0f);
        impacts = ReadRainImpactWetness(rainScene);
        Expect(impacts && impacts->Count == 0, "impact wetness must expire without more hits");
    }

    LightSystem::UpdateLights(registry);
    const auto noon = sunLight.GetGPULightDesc();
    const auto noonShadow = sunLight.GetDirectionalShadowSettings();
    Expect(noon && Near(noon->Direction, -sky.GetSunDirection()), "the active sky must drive the sun at noon");
    Expect(noonShadow && Near(noonShadow->Direction, -sky.GetSunDirection()), "sun shadow direction must match direct light");

    sky.TimeOfDay = 17.8f;
    LightSystem::UpdateLights(registry);
    const auto evening = sunLight.GetGPULightDesc();
    Expect(evening && Near(evening->Direction, -sky.GetSunDirection()), "a manual time edit must update the light direction");
    Expect(evening && evening->Intensity > 0.0f && evening->Intensity < sunLight.Intensity,
        "the synchronized sun must fade near the horizon");

    sky.TimeOfDay = 18.1f;
    LightSystem::UpdateLights(registry);
    Expect(!sunLight.GetGPULightDesc() && !sunLight.GetDirectionalShadowSettings(),
        "a synchronized sun below the horizon must provide neither direct light nor a shadow");
    Expect(ReadSceneCelestialLighting(registry).SunIntensity == sunLight.Intensity,
        "the atmosphere must retain the authored sun intensity for scattering after sunset");
    Expect(registry.get<WorldTransformComponent>(sun).worldMatrix == yaw, "sun sync must preserve the authored transform");

    sky.AutoSyncDirectionalLight = false;
    LightSystem::UpdateLights(registry);
    const auto manual = sunLight.GetGPULightDesc();
    Expect(manual && Near(manual->Direction, glm::vec3(yaw[2])), "disabling sun sync must restore the authored direction");

    const auto markedSun = registry.create();
    auto& markedSunLight = registry.emplace<LightComponent>(markedSun);
    markedSunLight.AtmosphereRole = EAtmosphereLightRole::Sun;
    markedSunLight.Color = glm::vec3(0.9f, 0.8f, 0.7f);
    registry.emplace<WorldTransformComponent>(markedSun).worldMatrix = identity;

    const auto moon = registry.create();
    auto& moonLight = registry.emplace<LightComponent>(moon);
    moonLight.AtmosphereRole = EAtmosphereLightRole::Moon;
    moonLight.Flags |= ELightFlags::CastShadows;
    moonLight.Intensity = 0.2f;
    moonLight.Color = glm::vec3(0.7f, 0.8f, 1.0f);
    registry.emplace<WorldTransformComponent>(moon).worldMatrix = identity;

    sky.AutoSyncDirectionalLight = true;
    sky.TimeOfDay = 12.0f;
    LightSystem::UpdateLights(registry);
    const auto day = ReadSceneCelestialLighting(registry);
    Expect(day.Sun == markedSun && day.Moon == moon, "explicit sun and moon must override the legacy sun fallback");
    Expect(Near(day.SunColor, markedSunLight.Color), "sky and flare must receive the selected sun color");
    Expect(!moonLight.GetGPULightDesc(), "the synchronized moon must be inactive at noon");

    sky.TimeOfDay = 0.0f;
    Expect(Near(ReadSceneCelestialLighting(registry).SunDirection, day.SunDirection),
        "render consumers must retain the lighting update snapshot");
    LightSystem::UpdateLights(registry);
    const auto night = ReadSceneCelestialLighting(registry);
    const auto gpuMoon = moonLight.GetGPULightDesc();
    Expect(!markedSunLight.GetGPULightDesc() && night.SunVisibility == 0.0f,
        "the explicitly assigned sun must be inactive at midnight");
    Expect(Near(night.MoonColor, moonLight.Color) && night.MoonIntensity == moonLight.Intensity,
        "cloud lighting must receive the authored moon color and intensity");
    Expect(gpuMoon && Near(gpuMoon->Direction, night.SunDirection) && std::abs(gpuMoon->Intensity - 0.2f) < 0.0001f,
        "at midnight the moon must shine opposite the sun at the authored intensity");

    sky.MoonOrbitOffsetHours = 9.0f;
    sky.MoonOrbitTilt = 10.0f;
    sky.MoonPhase = 0.25f;
    LightSystem::UpdateLights(registry);
    const auto quarter = ReadSceneCelestialLighting(registry);
    const auto quarterLight = moonLight.GetGPULightDesc();
    const auto quarterShadow = moonLight.GetDirectionalShadowSettings();
    Expect(Near(quarter.SunDirection, night.SunDirection) && !Near(quarter.MoonDirection, -quarter.SunDirection),
        "lunar orbit controls must move the moon independently of the sun");
    Expect(std::abs(glm::dot(quarter.MoonTangent, quarter.MoonDirection)) < 0.0001f && quarter.MoonPhaseLight.x > 0.99f,
        "quarter moon must have a perpendicular phase axis and light one side of the disc");
    Expect(quarterLight && Near(quarterLight->Direction, -quarter.MoonDirection) &&
        std::abs(quarterLight->Intensity - 0.1f) < 0.0001f, "quarter moon must use the common direction and half the full-moon intensity");

    Expect(quarterShadow && Near(quarterShadow->Direction, -quarter.MoonDirection),
        "the moon shadow must use the same direction as the light");

    sky.MoonPhase = 0.75f;
    LightSystem::UpdateLights(registry);
    const auto lastQuarter = ReadSceneCelestialLighting(registry);
    Expect(lastQuarter.MoonPhaseLight.x < -0.99f &&
        std::abs(lastQuarter.MoonVisibility - quarter.MoonVisibility) < 0.0001f, "last quarter must light the other side at equal intensity");

    sky.MoonPhase = 0.0f;
    LightSystem::UpdateLights(registry);
    Expect(!moonLight.GetGPULightDesc(), "new moon must provide no direct light");

    sky.MoonPhase = 0.5f;
    sky.MoonOrbitOffsetHours = 0.0f;
    LightSystem::UpdateLights(registry);
    Expect(!moonLight.GetGPULightDesc() && !moonLight.GetDirectionalShadowSettings(),
        "a synchronized full moon below the horizon must provide neither direct light nor a shadow");
    sky.MoonOrbitOffsetHours = 12.0f;
    sky.MoonOrbitTilt = 0.0f;

    markedSunLight.IsEnabled = false;
    LightSystem::UpdateLights(registry);
    Expect(ReadSceneCelestialLighting(registry).Sun == sun, "disabling the marked sun must restore an automatic sun");
    moonLight.IsEnabled = false;
    LightSystem::UpdateLights(registry);
    Expect(ReadSceneCelestialLighting(registry).MoonIntensity == 0.0f, "disabled moon must stop illuminating clouds");
    moonLight.IsEnabled = true;
    sunLight.AtmosphereRole = EAtmosphereLightRole::None;
    LightSystem::UpdateLights(registry);
    Expect(ReadSceneCelestialLighting(registry).Sun == entt::null, "a moon or unrelated directional light must not become the sun");

    entt::registry waterScene;
    const auto water = waterScene.create();
    auto& volume = waterScene.emplace<UnderwaterVolumeComponent>(water);
    volume.HalfExtents = vec3(4.0f, 2.0f, 3.0f);
    waterScene.emplace<WorldTransformComponent>(water).worldMatrix = glm::translate(identity, vec3(2.0f, -2.0f, 1.0f));
    const auto underwater = ResolveUnderwaterView(waterScene, vec3(2.0f, -1.0f, 1.0f));
    Expect(Near(vec3(underwater.MaximumAndDensity), vec3(6.0f, 0.0f, 4.0f)) && underwater.MinimumAndImmersion.w == 1.0f,
        "an immersed camera must receive the translated water bounds");
    const auto crossing = ResolveUnderwaterView(waterScene, vec3(2.0f, -0.09f, 1.0f));
    Expect(crossing.MinimumAndImmersion.w > 0.0f && crossing.MinimumAndImmersion.w < 1.0f,
        "crossing the waterline must blend the underwater effect");
    Expect(ResolveUnderwaterView(waterScene, vec3(2.0f, 0.1f, 1.0f)).MinimumAndImmersion.w == 0.0f &&
        ResolveUnderwaterView(waterScene, vec3(6.1f, -1.0f, 1.0f)).MinimumAndImmersion.w == 0.0f,
        "cameras above or beside the water must keep the clear-air view");
    volume.IsEnabled = false;
    Expect(ResolveUnderwaterView(waterScene, vec3(2.0f, -1.0f, 1.0f)).MinimumAndImmersion.w == 0.0f,
        "disabled water must stop affecting the camera");

    return g_Failures == 0 ? 0 : 1;
}
