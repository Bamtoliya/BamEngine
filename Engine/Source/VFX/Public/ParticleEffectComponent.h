#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"
#include "ParticleEffect.h"
#include "MeshSurfaceSampler.h"
#include "SplineDistanceTable.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <random>
#include <optional>
#include <utility>
#include <vector>

namespace Engine
{
	// 메시→파티클 변환의 디졸브 경계. 표면 점 UV의 노이즈(R)가 threshold 아래로 내려가면 그 점은 사라진 것이다.
	// 셰이더(opacityMask = step(customData.x, noise))와 같은 텍스처·같은 threshold를 써야 위치가 맞는다.
	struct ParticleSurfaceEdgeFilter
	{
		std::shared_ptr<const std::vector<uint8>> noise; // width*height, R 채널
		uint32 width = 0;
		uint32 height = 0;
		f32 threshold = 0.0f;
		vec4 surfaceColor = vec4(1.0f); // 경계에서 나온 입자의 색에 곱한다. 소스 머티리얼의 baseColor

		bool IsValid() const { return noise && width > 0 && height > 0 && noise->size() == static_cast<size_t>(width) * height; }
		// shortcut: 최근접 표본·Wrap 주소만 쓴다(셰이더는 쌍선형·밉), 경계와 입자 위치가 눈에 띄게 어긋나면 쌍선형으로 바꾼다.
		f32 Noise(vec2 uv) const
		{
			const f32 u = uv.x - std::floor(uv.x);
			const f32 v = uv.y - std::floor(uv.y);
			const uint32 x = std::min(static_cast<uint32>(u * width), width - 1);
			const uint32 y = std::min(static_cast<uint32>(v * height), height - 1);
			return (*noise)[static_cast<size_t>(y) * width + x] / 255.0f;
		}
	};

	// 개별 이미터의 런타임 시뮬레이션 상태 인스턴스
	struct ParticleEmitterInstance
	{
		std::vector<Particle> particles;
		std::vector<ParticleCollisionEvent> collisionEvents;
		f32 emissionAccumulator = 0.0f;
		f32 burstTimer = 0.0f;
		f64 elapsedTime = 0.0;
		std::mt19937 rng;
		bool rngInitialized = false;
		// MeshSurface 형상용 표면 샘플러 캐시. 메시나 지오메트리 버전이 바뀔 때만 다시 만든다. Reset으로 지우지 않는다.
		// shortcut: 메시 주소로 비교하므로 해제된 주소에 같은 버전의 다른 메시가 생기면 갱신되지 않는다, 필요하면 리소스 ID로 바꾼다.
		MeshSurfaceSampler surfaceSampler;
		const Mesh* surfaceMesh = nullptr;
		uint64 surfaceGeometryVersion = 0;
		// MeshSurface 형상이 emitterData.spawnSurfaceMesh 대신 쓰는 메시. 메시→파티클 변환이 소스 메시를 넘긴다. 컴포넌트가 매 갱신마다 채운다.
		const Mesh* surfaceMeshOverride = nullptr;
		// 있으면 MeshSurface 형상은 방출률 대신 경계가 지나간 표면 점에서만 생성한다. 컴포넌트가 매 갱신마다 채운다.
		const ParticleSurfaceEdgeFilter* surfaceEdge = nullptr;
		// 경계 방출용 표면 점(maxParticles개)을 노이즈 오름차순으로 둔 것. edgeCursor 앞은 이미 내보낸 점이다. 샘플러를 다시 만들면 지운다.
		std::vector<std::pair<f32, MeshSurfaceSample>> edgePoints;
		size_t edgeCursor = 0;
		// Spline 형상용 거리 표 캐시. 제어점이나 닫힘 여부가 바뀌면 다시 만든다.
		SplineDistanceTable splineTable;
		std::vector<vec3> splinePoints;
		bool splineClosed = false;
		bool splineValid = false;

		void Reset()
		{
			particles.clear();
			collisionEvents.clear();
			emissionAccumulator = 0.0f;
			burstTimer = 0.0f;
			elapsedTime = 0.0;
			edgeCursor = 0;
		}

		void ClearEvents()
		{
			collisionEvents.clear();
		}
	};

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_PARTICLE_EFFECT"), CATEGORY("CATEGORY_RENDER"))
	struct ParticleEffectComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_EFFECT_HANDLE"))
		ResourceHandle<ParticleEffect> effectHandle;

		PROPERTY(EDITABLE, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_PLAY_STATE"))
		EParticlePlayState playState = EParticlePlayState::Playing;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_PLAY_RATE"))
		f32 playRate = 1.0f;

		// 런타임 이미터 인스턴스 배열 (effectHandle의 m_Emitters 크기와 1:1 동기화)
		std::vector<ParticleEmitterInstance> instances;
		bool isInitialized = false;
		std::optional<uint32> previewSeed;
		// 비어 있지 않으면 MeshSurface 형상 이미터가 이 메시의 표면에서 생성한다(저장하지 않는 런타임 값).
		ResourceHandle<Mesh> surfaceMesh;
		// 메시→파티클 변환의 디졸브 경계 필터(런타임 값). noise가 없으면 표면 전체에서 생성한다.
		ParticleSurfaceEdgeFilter surfaceEdge;
		bool stopEmission = false;

		// 런타임 제어 API
		void Play() { playState = EParticlePlayState::Playing; }
		void Pause() { playState = EParticlePlayState::Paused; }
		void Stop() { playState = EParticlePlayState::Stopped; }
		void Reset()
		{
			for (auto& inst : instances)
				inst.Reset();
		}
	};
}
