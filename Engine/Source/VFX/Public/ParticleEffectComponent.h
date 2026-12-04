#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"
#include "ParticleEffect.h"
#include "MeshSurfaceSampler.h"
#include "SplineDistanceTable.h"
#include "BoundingBox.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <random>
#include <optional>
#include <utility>
#include <vector>

namespace Engine
{
	// 메시→파티클 변환의 경계. 표면 점 UV의 노이즈(R)가 threshold 아래로 내려가면 그 점은 사라진(풀려난) 것이다.
	// 디졸브 셰이더(opacityMask = step(customData.x, noise))와 같은 텍스처·같은 threshold를 써야 위치가 맞는다.
	// 노이즈 텍스처가 없으면 UV 해시를 순서로 쓴다.
	struct ParticleSurfaceEdgeFilter
	{
		std::shared_ptr<const std::vector<uint8>> noise; // width*height, R 채널
		uint32 width = 0;
		uint32 height = 0;
		f32 threshold = 0.0f;
		bool hold = false; // 즉시 교체: started가 되면 표면 점 전부에 입자를 만들어 멈춰 두고, 경계가 지나간 입자부터 날린다
		bool started = false; // 즉시 교체의 교체 시점. 경계(threshold)와 따로 둬서 교체 뒤 잠시 머무를 수 있다
		// 스킨드 소스의 교체 순간 본 행렬(global × offset). 있으면 표면 점을 이 포즈로 스키닝한다(스냅샷). 없으면 메시 원본 위치
		std::shared_ptr<const std::vector<mat4>> skinPose;
		f32 orderScale = 1.0f; // 노이즈 × orderScale < threshold인 점이 지나간 점이다. 조각화는 ParticleSystem::MeshFragmentOrderScale
		vec4 surfaceColor = vec4(1.0f); // 표면 입자 색 = surfaceColor × 디퓨즈 텍셀. 소스 머티리얼의 baseColor
		std::shared_ptr<const std::vector<uint8>> albedo; // albedoWidth*albedoHeight*4(RGBA). 소스 머티리얼 슬롯 0(디퓨즈). 없으면 surfaceColor만
		uint32 albedoWidth = 0;
		uint32 albedoHeight = 0;
		uint32 maxPoints = 0; // 표면 점(입자) 수 상한. 0이면 이미터 maxParticles. 프로젝트 예산이 채운다
		f32 autoSize = 0.0f; // 0보다 크면 표면 입자 크기를 √(표면적 ÷ 입자 수) × autoSize로 맞춘다(수명 크기 곡선의 비율은 유지)
		f32 colorBlendTime = 0.0f; // 풀린 뒤 이 시간(초)에 걸쳐 표면 색에서 이미터 수명 색으로 넘어간다. 0이면 바로 수명 색
		// 교체(started) 뒤 threshold를 움직이는 시간표: 멈춤 초, 풀림 기간 초. GPU 입자가 풀리는 시각을 스스로 계산할 때 쓴다(CPU 입자는 threshold를 쓴다).
		f32 releaseHold = 0.0f;
		f32 releaseDuration = 0.0f;
		// 소스 머티리얼의 노이즈·알베도(슬롯 0) 텍스처. GPU 입자는 그대로 읽고, CPU 입자가 처음 돌 때 noise·albedo로 디코딩한다.
		ResourceHandle<Texture> noiseTexture;
		ResourceHandle<Texture> albedoTexture;
		bool cpuTexturesLoaded = false; // noise·albedo를 디코딩해 봤다(PrepareMeshToParticles가 지운다)
		// GPU 입자 추종: 매 프레임 지금 본 행렬(global × offset). 있으면 멈춘 입자가 이 포즈를 따라간다. 없으면 skinPose(시작 포즈)
		std::shared_ptr<const std::vector<mat4>> followPose;

		bool IsValid() const { return noise && width > 0 && height > 0 && noise->size() == static_cast<size_t>(width) * height; }
		// shortcut: 최근접 표본·Wrap 주소만 쓴다(셰이더는 쌍선형·밉), 경계와 입자 위치가 눈에 띄게 어긋나면 쌍선형으로 바꾼다.
		static size_t Texel(vec2 uv, uint32 w, uint32 h)
		{
			const f32 u = uv.x - std::floor(uv.x);
			const f32 v = uv.y - std::floor(uv.y);
			return static_cast<size_t>(std::min(static_cast<uint32>(v * h), h - 1)) * w + std::min(static_cast<uint32>(u * w), w - 1);
		}
		f32 Noise(vec2 uv) const
		{
			if (!IsValid()) return glm::fract(std::sin(glm::dot(uv, vec2(12.9898f, 78.233f))) * 43758.5453f);
			return (*noise)[Texel(uv, width, height)] / 255.0f;
		}
		// PNG는 UNORM(비 sRGB)으로 올라가므로 셰이더와 같게 0~255를 그대로 0~1로 쓴다.
		vec4 SurfaceColorAt(vec2 uv) const
		{
			if (!albedo || albedoWidth == 0 || albedoHeight == 0 || albedo->size() != static_cast<size_t>(albedoWidth) * albedoHeight * 4) return surfaceColor;
			const uint8* texel = albedo->data() + Texel(uv, albedoWidth, albedoHeight) * 4;
			return surfaceColor * vec4(texel[0], texel[1], texel[2], texel[3]) / 255.0f;
		}
	};

	// 개별 이미터의 런타임 시뮬레이션 상태 인스턴스
	struct ParticleEmitterInstance
	{
		std::vector<Particle> particles;
		std::vector<ParticleCollisionEvent> collisionEvents;
		std::vector<ParticleCollisionEvent> deathEvents; // 수명이 끝난 입자(월드 위치·속도). OnParentDeath 자식 이미터가 읽는다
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
		const std::vector<mat4>* surfacePose = nullptr; // 샘플러를 만든 스킨 포즈(바뀌면 다시 만든다)
		size_t edgeCursor = 0;
		f32 edgeSizeScale = 1.0f; // autoSize가 정한 표면 입자 크기 배율(매 갱신 다시 계산)
		// Spline 형상용 거리 표 캐시. 제어점이나 닫힘 여부가 바뀌면 다시 만든다.
		SplineDistanceTable splineTable;
		std::vector<vec3> splinePoints;
		bool splineClosed = false;
		bool splineValid = false;
		// GPU 입자(ParticleEmitterData::gpuSimulation): 입자 칸 버퍼. 있으면 이 이미터는 CPU 입자(particles)를 쓰지 않는다.
		// gpuClock: 연속 방출은 이미터 경과 초, 즉시 교체는 교체 뒤 경과 초. gpuEmitEnd: 방출이 멈춘 시계(음수면 아직)
		std::shared_ptr<class RHIBuffer> gpuState;
		std::shared_ptr<class RHIBuffer> gpuSurface; // 표면 표(메시 캐시와 공유)
		uint32 gpuCount = 0;
		uint32 gpuSeed = 0;
		f32 gpuClock = 0.0f;
		f32 gpuEmitEnd = -1.0f;
		f32 gpuSurfaceArea = 0.0f;
		bool gpuReset = true; // 다음 생성 Compute가 모든 칸을 다시 쓴다
		bool gpuVisible = false; // 이번 갱신에 그릴 입자가 있을 수 있다
		// GPU 그리기 경계(월드, 프러스텀 컬링용). 즉시 교체(hold)는 두지 않는다(항상 그린다).
		// 월드 시뮬레이션 입자는 태어난 자리에 남으므로 최근 두 수명 구간의 이미터 위치를 모은다([0] 이전 구간, [1] 지금 구간).
		std::optional<BoundingBox> gpuWorldBounds;
		vec3 gpuTrailMin[2]{};
		vec3 gpuTrailMax[2]{};
		f32 gpuTrailWindSpeed[2]{};
		f32 gpuTrailStart = -1.0f;

		void Reset()
		{
			gpuTrailStart = -1.0f;
			gpuWorldBounds.reset();
			gpuClock = 0.0f; // 칸 버퍼는 두고(되감기마다 다시 만들지 않는다) 다음 Compute가 모두 다시 쓴다
			gpuEmitEnd = -1.0f;
			gpuReset = true;
			gpuVisible = false;
			particles.clear();
			collisionEvents.clear();
			deathEvents.clear();
			emissionAccumulator = 0.0f;
			burstTimer = 0.0f;
			elapsedTime = 0.0;
			edgeCursor = 0;
		}

		void ClearEvents()
		{
			collisionEvents.clear();
			deathEvents.clear();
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
		// 게임플레이 인스턴스 배율(런타임 값, 저장하지 않음). 같은 에셋을 상황마다 다르게 쓴다. 그래프 노드 VFX.SetParameters가 채운다.
		f32 emissionScale = 1.0f; // 0~1. 연속 방출의 방출률·버스트 개수에 곱한다(GPU는 입자 번호별로 솎아 같은 비율을 낸다)
		vec4 colorScale = vec4(1.0f); // 수명 색에 곱한다
		f32 sizeScale = 1.0f; // 수명 크기에 곱한다
		bool allowGpu = true; // false면 gpuSimulation 이미터도 CPU로 돈다(복합 VFX 트랙은 GPU 입자를 그리지 않는다)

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
