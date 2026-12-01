#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"
#include "ParticleEffect.h"
#include "MeshSurfaceSampler.h"
#include "SplineDistanceTable.h"
#include <random>
#include <optional>
#include <vector>

namespace Engine
{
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
