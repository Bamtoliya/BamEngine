#include "SpriteLighting2D.h"
#include "SpriteRendererComponent.h"
#include <cmath>
#include <iostream>
#include <vector>

namespace
{
	using namespace Engine;

	constexpr f32 kEps = 1e-4f;
	constexpr f32 kHalfPi = 1.57079632679f;

	int Fail(const char* message)
	{
		std::cerr << "[SpriteLighting2DCheck] FAIL: " << message << '\n';
		return 1;
	}

	bool Near(f32 a, f32 b, f32 eps = kEps)
	{
		return std::abs(a - b) <= eps;
	}

	bool NearVec2(const vec2& a, const vec2& b, f32 eps = kEps)
	{
		return Near(a.x, b.x, eps) && Near(a.y, b.y, eps);
	}

	bool NearVec3(const vec3& a, const vec3& b, f32 eps = kEps)
	{
		return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
	}

	// AF-02-V01: flipX/flipY/rotation 노멀 정합성 및 폴백 검증
	int CheckTangentNormal()
	{
		// 평탄 노멀 (0.5, 0.5, 1.0) -> (0, 0, 1)
		const vec3 flat = EvaluateSpriteTangentNormal(vec3(0.5f, 0.5f, 1.0f), false, false, 0.0f);
		if (!NearVec3(flat, vec3(0.0f, 0.0f, 1.0f)))
			return Fail("AF-02-V01: flat normal should map to (0, 0, 1).");

		// 영벡터 (0.5, 0.5, 0.5) -> (0, 0, 1) 안전 폴백
		const vec3 zeroFallback = EvaluateSpriteTangentNormal(vec3(0.5f, 0.5f, 0.5f), true, true, kHalfPi);
		if (!NearVec3(zeroFallback, vec3(0.0f, 0.0f, 1.0f)))
			return Fail("AF-02-V01: zero tangent normal should fallback to (0, 0, 1).");

		// +X 노멀 (1.0, 0.5, 0.5) -> flipX 시 (-1, 0, 0)
		const vec3 flippedX = EvaluateSpriteTangentNormal(vec3(1.0f, 0.5f, 0.5f), true, false, 0.0f);
		if (!NearVec3(flippedX, vec3(-1.0f, 0.0f, 0.0f)))
			return Fail("AF-02-V01: flipX should invert tangent X sign.");

		// +Y 노멀 (0.5, 1.0, 0.5) -> flipY 시 (0, -1, 0)
		const vec3 flippedY = EvaluateSpriteTangentNormal(vec3(0.5f, 1.0f, 0.5f), false, true, 0.0f);
		if (!NearVec3(flippedY, vec3(0.0f, -1.0f, 0.0f)))
			return Fail("AF-02-V01: flipY should invert tangent Y sign.");

		// +X 노멀을 Z축 +90도 회전 -> (0, 1, 0)
		const vec3 rotated = EvaluateSpriteTangentNormal(vec3(1.0f, 0.5f, 0.5f), false, false, kHalfPi);
		if (!NearVec3(rotated, vec3(0.0f, 1.0f, 0.0f)))
			return Fail("AF-02-V01: +90deg Z rotation of +X normal should yield +Y.");

		// flipX + flipY + 90도 회전 조합: (1, 1, 0) -> flip -> (-1, -1, 0) -> rot +90 -> (1, -1, 0) normalized
		const vec3 combined = EvaluateSpriteTangentNormal(vec3(1.0f, 1.0f, 0.5f), true, true, kHalfPi);
		const vec3 expectedCombined = glm::normalize(vec3(1.0f, -1.0f, 0.0f));
		if (!NearVec3(combined, expectedCombined))
			return Fail("AF-02-V01: combined flipX/flipY/rotation normal mismatch.");

		return 0;
	}

	// AF-02-V02: 2D 점광원/방향광 heightZ 기반 N·L 및 거리 감쇠 경계 검증
	int CheckPointAndDirectionalLighting()
	{
		Light2DDesc point{};
		point.type = ELight2DType::Point;
		point.positionXY = vec2(0.0f, 0.0f);
		point.color = vec3(1.0f, 0.5f, 0.25f);
		point.intensity = 2.0f;
		point.radius = 10.0f;
		point.falloff = 1.0f;
		point.heightZ = 3.0f;

		// 거리 0 (광원 바로 아래): L = (0, 0, 1), N = (0, 0, 1) -> ndotl = 1, atten = 1
		const vec3 atCenter = EvaluatePointLight2D(point, vec2(0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f));
		if (!NearVec3(atCenter, point.color * point.intensity))
			return Fail("AF-02-V02: point light at center should have full intensity.");

		// 거리 4, heightZ 3 -> 3D 거리 5, L = (-4/5, 0, 3/5), N = (0, 0, 1) -> ndotl = 0.6, atten = 1 - 4/10 = 0.6
		const vec3 atMid = EvaluatePointLight2D(point, vec2(4.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f));
		const f32 expectedScale = 2.0f * 0.6f * 0.6f;
		if (!NearVec3(atMid, point.color * expectedScale))
			return Fail("AF-02-V02: point light heightZ N·L and attenuation mismatch.");

		// 반경 경계(dist == radius) 및 반경 초과(dist > radius) -> 0
		const vec3 atBoundary = EvaluatePointLight2D(point, vec2(10.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f));
		const vec3 beyondBoundary = EvaluatePointLight2D(point, vec2(12.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f));
		if (!NearVec3(atBoundary, vec3(0.0f)) || !NearVec3(beyondBoundary, vec3(0.0f)))
			return Fail("AF-02-V02: point light at or beyond radius must evaluate to zero.");

		// 방향광: directionXY = (-3, 0), heightZ = 4 -> L = (3/5, 0, 4/5)
		Light2DDesc dir{};
		dir.type = ELight2DType::Directional;
		dir.directionXY = vec2(-3.0f, 0.0f);
		dir.heightZ = 4.0f;
		dir.color = vec3(1.0f, 1.0f, 1.0f);
		dir.intensity = 1.0f;

		const vec3 dirFront = EvaluateDirectionalLight2D(dir, vec3(0.0f, 0.0f, 1.0f));
		if (!NearVec3(dirFront, vec3(0.8f)))
			return Fail("AF-02-V02: directional light heightZ N·L mismatch for flat normal.");

		const vec3 dirRight = EvaluateDirectionalLight2D(dir, vec3(1.0f, 0.0f, 0.0f));
		if (!NearVec3(dirRight, vec3(0.6f)))
			return Fail("AF-02-V02: directional light N·L mismatch for +X normal.");

		// 반대 방향 노멀은 음수 클램프되어 0
		const vec3 dirBack = EvaluateDirectionalLight2D(dir, vec3(-1.0f, 0.0f, 0.0f));
		if (!NearVec3(dirBack, vec3(0.0f)))
			return Fail("AF-02-V02: back-facing normal should clamp N·L to zero.");

		return 0;
	}

	// AF-02-V03: ShadowOccluder2D 차폐(내부/외부/layerMask 필터링) 검증
	int CheckOcclusion()
	{
		ShadowOccluder2D box{};
		box.vertices = {
			vec2(2.0f, -1.0f),
			vec2(4.0f, -1.0f),
			vec2(4.0f,  1.0f),
			vec2(2.0f,  1.0f)
		};
		box.layerMask = 0x00000001u;
		box.closed = true;

		const ShadowOccluder2D occluders[] = { box };

		// 광원(0,0) -> 대상(6,0): 박스를 가로지르므로 차폐
		if (!IsOccluded2D(vec2(0.0f, 0.0f), vec2(6.0f, 0.0f), 0x00000001u, occluders))
			return Fail("AF-02-V03: segment crossing occluder must be occluded.");

		// 광원(0,0) -> 대상(3,0) (닫힌 폴리곤 내부): 차폐
		if (!IsOccluded2D(vec2(0.0f, 0.0f), vec2(3.0f, 0.0f), 0x00000001u, occluders))
			return Fail("AF-02-V03: target inside closed occluder must be occluded.");

		// 광원(2.5,0) -> 대상(3.5,0) (양 끝점 모두 닫힌 폴리곤 내부): 차폐
		if (!SegmentIntersectsOccluder2D(vec2(2.5f, 0.0f), vec2(3.5f, 0.0f), box))
			return Fail("AF-02-V03: segment strictly inside closed occluder must intersect.");

		// 광원(0,0) -> 대상(6,4) (외부 통과): 비차폐
		if (IsOccluded2D(vec2(0.0f, 0.0f), vec2(6.0f, 4.0f), 0x00000001u, occluders))
			return Fail("AF-02-V03: clear segment outside occluder must not be occluded.");

		// layerMask 불일치 -> 비차폐
		if (IsOccluded2D(vec2(0.0f, 0.0f), vec2(6.0f, 0.0f), 0x00000002u, occluders))
			return Fail("AF-02-V03: disjoint layerMask must not be occluded.");

		// 점광원 평가와 차폐 연동 검증
		Light2DDesc shadowLight{};
		shadowLight.type = ELight2DType::Point;
		shadowLight.positionXY = vec2(0.0f, 0.0f);
		shadowLight.radius = 20.0f;
		shadowLight.heightZ = 1.0f;
		shadowLight.layerMask = 0xFFFFFFFFu;
		shadowLight.castShadows = true;

		const vec3 blocked = EvaluatePointLight2D(shadowLight, vec2(6.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), 0x00000001u, occluders);
		if (!NearVec3(blocked, vec3(0.0f)))
			return Fail("AF-02-V03: castShadows point light should evaluate to zero when occluded.");

		const vec3 unblockedMask = EvaluatePointLight2D(shadowLight, vec2(6.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), 0x00000002u, occluders);
		if (unblockedMask.r <= 0.0f)
			return Fail("AF-02-V03: disjoint spriteLayerMask should still receive light.");

		return 0;
	}

	// AF-02-V04: 픽셀 그리드 스냅 검증
	int CheckPixelGridSnap()
	{
		// PPU = 16 -> 1픽셀 = 0.0625
		const vec2 snapped = SnapLightPositionToPixelGrid(vec2(1.03f, -2.07f), 16.0f);
		const vec2 expected(std::round(1.03f * 16.0f) / 16.0f, std::round(-2.07f * 16.0f) / 16.0f);
		if (!NearVec2(snapped, expected))
			return Fail("AF-02-V04: SnapLightPositionToPixelGrid did not snap to 1/PPU grid.");

		// PPU <= 0이면 원본 좌표 유지
		const vec2 passthrough = SnapLightPositionToPixelGrid(vec2(1.234f, -5.678f), 0.0f);
		if (!NearVec2(passthrough, vec2(1.234f, -5.678f)))
			return Fail("AF-02-V04: non-positive PPU should keep original position.");

		// snapToPixelGrid 활성화 시 미세 서브픽셀 이동이 동일한 조명 결과를 생성
		Light2DDesc lightA{};
		lightA.type = ELight2DType::Point;
		lightA.positionXY = vec2(1.01f, 0.01f);
		lightA.radius = 10.0f;
		lightA.heightZ = 1.0f;
		lightA.snapToPixelGrid = true;
		lightA.pixelsPerUnit = 16.0f;

		Light2DDesc lightB = lightA;
		lightB.positionXY = vec2(1.02f, -0.01f); // 둘 다 (1.0, 0.0)으로 스냅됨

		const vec3 evalA = EvaluatePointLight2D(lightA, vec2(0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f));
		const vec3 evalB = EvaluatePointLight2D(lightB, vec2(0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f));
		if (!NearVec3(evalA, evalB))
			return Fail("AF-02-V04: sub-pixel shifts within same pixel cell should produce identical snapped lighting.");

		return 0;
	}

	// AF-02-V05: 광원 1/32/128개 필터링 및 합성 검증
	int CheckMultiLightFilteringAndComposite()
	{
		const uint32 counts[] = { 1u, 32u, 128u };
		for (const uint32 count : counts)
		{
			std::vector<Light2DDesc> lights;
			lights.reserve(count);
			for (uint32 i = 0; i < count; ++i)
			{
				Light2DDesc l{};
				l.type = ELight2DType::Point;
				l.positionXY = vec2(0.0f, 0.0f);
				l.color = vec3(1.0f, 1.0f, 1.0f);
				l.intensity = 0.01f;
				l.radius = 5.0f;
				l.heightZ = 1.0f;
				l.layerMask = 0xFFFFFFFFu;
				lights.push_back(l);
			}

			const std::vector<uint32> allAffecting = FilterAffectingLights2D(lights, vec2(0.0f, 0.0f));
			if (allAffecting.size() != count)
				return Fail("AF-02-V05: FilterAffectingLights2D count mismatch for active lights.");

			const vec3 ambient(0.1f, 0.2f, 0.3f);
			const vec3 composite = EvaluateCompositeLighting2D(
				lights, vec2(0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), 0xFFFFFFFFu, {}, ambient);
			const vec3 expected = ambient + vec3(0.01f * static_cast<f32>(count));
			if (!NearVec3(composite, expected, 1e-3f))
				return Fail("AF-02-V05: EvaluateCompositeLighting2D sum mismatch.");
		}

		// maxLights 제한 및 범위 밖/마스크 불일치 광원 제외 검증 (128개 중 활성 64개, maxLights 16개)
		std::vector<Light2DDesc> mixed;
		mixed.reserve(128);
		for (uint32 i = 0; i < 128; ++i)
		{
			Light2DDesc l{};
			l.type = ELight2DType::Point;
			l.color = vec3(1.0f);
			l.intensity = 1.0f + static_cast<f32>(i) * 0.01f;
			l.radius = 5.0f;
			l.heightZ = 1.0f;
			if (i < 64)
			{
				l.positionXY = vec2(0.0f, 0.0f);
				l.layerMask = 0x00000001u;
			}
			else if (i < 96)
			{
				l.positionXY = vec2(100.0f, 0.0f); // 범위 밖
				l.layerMask = 0x00000001u;
			}
			else
			{
				l.positionXY = vec2(0.0f, 0.0f);
				l.layerMask = 0x00000002u; // 레이어 불일치
			}
			mixed.push_back(l);
		}

		const std::vector<uint32> filteredAll = FilterAffectingLights2D(mixed, vec2(0.0f, 0.0f), 0x00000001u);
		if (filteredAll.size() != 64u)
			return Fail("AF-02-V05: expected 64 affecting lights after range/layer filtering.");

		const std::vector<uint32> capped = FilterAffectingLights2D(mixed, vec2(0.0f, 0.0f), 0x00000001u, 16u);
		if (capped.size() != 16u || capped.front() != 63u)
			return Fail("AF-02-V05: maxLights cap should keep top-16 strongest lights deterministically.");

		// SpriteRendererComponent 기본값 하위 호환 확인
		const SpriteRendererComponent defaultComp{};
		if (defaultComp.useLitMaterial || defaultComp.lightLayerMask != 0xFFFFFFFFu || defaultComp.normalTextureHandle.IsValid())
			return Fail("AF-02-V05: SpriteRendererComponent default lit fields mismatch.");

		return 0;
	}
}

int main()
{
	if (const int rc = CheckTangentNormal(); rc != 0) return rc;
	if (const int rc = CheckPointAndDirectionalLighting(); rc != 0) return rc;
	if (const int rc = CheckOcclusion(); rc != 0) return rc;
	if (const int rc = CheckPixelGridSnap(); rc != 0) return rc;
	if (const int rc = CheckMultiLightFilteringAndComposite(); rc != 0) return rc;

	std::cout << "[SpriteLighting2DCheck] All AF-02 checks passed.\n";
	return 0;
}
