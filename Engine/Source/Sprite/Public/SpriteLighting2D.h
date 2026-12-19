#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <span>
#include <vector>

namespace Engine
{
	enum class ELight2DType : uint8
	{
		Point = 0,
		Directional
	};

	struct Light2DDesc
	{
		ELight2DType type = ELight2DType::Point;
		vec2 positionXY = vec2(0.0f);
		// 광선이 진행하는 2D 방향 (표면->광원 방향 L.xy는 -directionXY).
		vec2 directionXY = vec2(0.0f, -1.0f);
		vec3 color = vec3(1.0f);
		f32 intensity = 1.0f;
		f32 radius = 5.0f;
		f32 falloff = 1.0f;
		f32 heightZ = 1.0f;
		uint32 layerMask = 0xFFFFFFFFu;
		bool castShadows = false;
		bool snapToPixelGrid = false;
		f32 pixelsPerUnit = 100.0f;
	};

	struct ShadowOccluder2D
	{
		std::vector<vec2> vertices;
		uint32 layerMask = 0xFFFFFFFFu;
		bool closed = true;
	};

	// [0, 1] 노멀 맵 샘플을 [-1, 1] 탄젠트 노멀로 변환하고 flipX/flipY 및 Z축 회전을 적용한 뒤 정규화한다.
	// 영벡터 또는 비유한 입력 시 (0, 0, 1)로 폴백한다.
	[[nodiscard]] ENGINE_API vec3 EvaluateSpriteTangentNormal(
		const vec3& normalMapSample01,
		bool flipX = false,
		bool flipY = false,
		f32 rotationRad = 0.0f) noexcept;

	// pixelsPerUnit > 0일 때 광원 2D 좌표를 픽셀 그리드(1 / pixelsPerUnit 단위)로 스냅한다.
	[[nodiscard]] ENGINE_API vec2 SnapLightPositionToPixelGrid(
		const vec2& posXY,
		f32 pixelsPerUnit) noexcept;

	// 선분 [a, b]가 2D 차폐체(변 교차 또는 닫힌 폴리곤 내부)와 교차하는지 판정한다.
	[[nodiscard]] ENGINE_API bool SegmentIntersectsOccluder2D(
		const vec2& a,
		const vec2& b,
		const ShadowOccluder2D& occluder) noexcept;

	// spriteLayerMask와 비트 교집합이 있는 차폐체만 대상으로 광원->대상 선분의 차폐 여부를 판정한다.
	[[nodiscard]] ENGINE_API bool IsOccluded2D(
		const vec2& lightPosXY,
		const vec2& targetPosXY,
		uint32 spriteLayerMask,
		std::span<const ShadowOccluder2D> occluders) noexcept;

	// 단일 2D 점광원 기여도 평가 (heightZ 포함 3D L 벡터, N·L 램버트, 거리 감쇠, 차폐 반영).
	[[nodiscard]] ENGINE_API vec3 EvaluatePointLight2D(
		const Light2DDesc& light,
		const vec2& spritePosXY,
		const vec3& spriteNormal,
		uint32 spriteLayerMask = 0xFFFFFFFFu,
		std::span<const ShadowOccluder2D> occluders = {}) noexcept;

	// 단일 2D 방향광 기여도 평가 (heightZ 포함 3D L 벡터, N·L 램버트 반영).
	[[nodiscard]] ENGINE_API vec3 EvaluateDirectionalLight2D(
		const Light2DDesc& light,
		const vec3& spriteNormal,
		uint32 spriteLayerMask = 0xFFFFFFFFu) noexcept;

	// 대상 스프라이트에 영향을 주는 광원 인덱스를 필터링한다. maxLights > 0이면 기여도 상위 maxLights개로 제한한다.
	[[nodiscard]] ENGINE_API std::vector<uint32> FilterAffectingLights2D(
		std::span<const Light2DDesc> lights,
		const vec2& spritePosXY,
		uint32 spriteLayerMask = 0xFFFFFFFFu,
		uint32 maxLights = 0u) noexcept;

	// 다중 2D 광원(1/32/128개 등)을 필터링하여 환경광과 합성한 최종 조명 색상을 계산한다.
	[[nodiscard]] ENGINE_API vec3 EvaluateCompositeLighting2D(
		std::span<const Light2DDesc> lights,
		const vec2& spritePosXY,
		const vec3& spriteNormal,
		uint32 spriteLayerMask = 0xFFFFFFFFu,
		std::span<const ShadowOccluder2D> occluders = {},
		const vec3& ambientColor = vec3(0.0f),
		uint32 maxLights = 0u) noexcept;
}
