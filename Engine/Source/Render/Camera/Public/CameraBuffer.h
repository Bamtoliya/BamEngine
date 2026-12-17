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
	Engine::vec4 groundWetnessCenterAndWidth{ 0.0f };
	Engine::uint32 groundWetnessTextureIndex = 0xFFFFFFFFu;
	Engine::uint32 groundWetnessPadding[3]{};
	// Phase W1: 공간 날씨·눈/재 퇴적 공용 상수
	Engine::vec4 weatherParams{ 0.0f };    // x: Accumulation (0..1), y: Type (0=None, 1=Snow, 2=Ash), z: RainIntensity, w: MinAltitude (m)
	Engine::vec4 weatherMapParams{ 0.0f }; // xy: Wind drift XZ (m), z: 1/Scale (0=disabled), w: Contrast (0..1)
	// Phase W3: 탑다운 날씨 차폐 깊이 맵(64m x 64m, 깊이 범위 120m)
	Engine::vec4 weatherOcclusionBounds{ 0.0f }; // xy: centerXZ, z: topY, w: 1/Span (0=disabled)
	Engine::uint32 weatherOcclusionTextureIndex = 0xFFFFFFFFu;
	Engine::uint32 weatherOcclusionPadding[3]{};
	// Phase E3: 범용 전역 머티리얼 파라미터 채널 (MPC, 16 x vec4 = 256B)
	static constexpr Engine::uint32 MaxGlobalMaterialParams = 16u;
	std::array<Engine::vec4, MaxGlobalMaterialParams> globalMaterialParams{};
	// Phase E4: 범용 월드 스탬프 맵(64m x 64m, 512x512 R16G16_FLOAT)
	Engine::vec4 worldStampBounds{ 0.0f }; // xy: originXZ (m), z: 1/Span (0=disabled), w: texelSize (m)
	Engine::uint32 worldStampTextureIndex = 0xFFFFFFFFu;
	Engine::uint32 worldStampPadding[3]{};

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
static_assert(offsetof(CameraBuffer, groundWetnessCenterAndWidth) == 1392 &&
	offsetof(CameraBuffer, groundWetnessTextureIndex) == 1408 &&
	offsetof(CameraBuffer, weatherParams) == 1424 &&
	offsetof(CameraBuffer, weatherOcclusionBounds) == 1456 &&
	offsetof(CameraBuffer, globalMaterialParams) == 1488 &&
	offsetof(CameraBuffer, worldStampBounds) == 1744 &&
	sizeof(CameraBuffer) == 1776);
