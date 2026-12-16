#pragma once

#include "Types.h"
#include "RainImpactWetness.h"
#include <cstddef>

namespace Engine
{
	struct FoliageWindData
	{
		static constexpr uint32 MaxInteractors = 8u;
		vec4 directionSpeedStrength{ 0.0f }; // xy: normalized world XZ, z: speed, w: strength
		vec4 gustTurbulenceCount{ 0.0f }; // x: gust Hz, y: gust strength, z: turbulence, w: interactor count
		vec4 interactors[MaxInteractors]{}; // xyz: world position, w: radius
		vec4 trailOriginAndInvSpan{ 0.0f }; // xy: world XZ origin, z: 1 / worldSpan, w: enabled (1 or 0)
		vec4 interactorStrengths[2]{};      // 각 인터랙터별 눌림 강도 [0..1] (index i -> [i>>2][i&3])
	};
	static_assert(sizeof(FoliageWindData) == 208 && offsetof(FoliageWindData, interactors) == 32 &&
		offsetof(FoliageWindData, trailOriginAndInvSpan) == 160 && offsetof(FoliageWindData, interactorStrengths) == 176);
}

struct CameraBuffer
{
	Engine::mat4 viewMatrix;
	Engine::mat4 invViewMatrix;
	Engine::mat4 projMatrix;
	Engine::mat4 invProjMatrix;
	Engine::mat4 viewProjMatrix;
	Engine::mat4 invViewProjMatrix;
	Engine::vec3 cameraPosition;
	Engine::f32 time;
	Engine::FoliageWindData foliageWind{};
	Engine::f32 surfaceWetness = 0.0f;
	Engine::uint32 rainWetnessCount = 0;
	Engine::f32 environmentPadding[2]{};
	std::array<Engine::RainWetnessPatch, Engine::RainImpactWetness::Capacity> rainWetnessPatches{};
	Engine::GroundWetnessGrid groundWetness{};

    static CameraBuffer FromMatrices(const Engine::mat4& view, const Engine::mat4& proj,
        const Engine::vec3& position, Engine::f32 frameTime)
    {
        CameraBuffer buffer{};
        buffer.viewMatrix = view;
        buffer.invViewMatrix = glm::inverse(view);
        buffer.projMatrix = proj;
        buffer.invProjMatrix = glm::inverse(proj);
        buffer.viewProjMatrix = proj * view;
        buffer.invViewProjMatrix = glm::inverse(buffer.viewProjMatrix);
        buffer.cameraPosition = position;
        buffer.time = frameTime;
        return buffer;
    }
};
static_assert(offsetof(CameraBuffer, foliageWind) == 400 && offsetof(CameraBuffer, surfaceWetness) == 608);
static_assert(offsetof(CameraBuffer, rainWetnessCount) == 612 && offsetof(CameraBuffer, rainWetnessPatches) == 624);
static_assert(offsetof(CameraBuffer, groundWetness) == 1392 && sizeof(CameraBuffer) == 17792);
