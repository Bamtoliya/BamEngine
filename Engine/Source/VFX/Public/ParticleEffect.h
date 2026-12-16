#pragma once

#include "Resource.h"
#include "ResourceHandle.h"
#include "ParticleEmitterComponent.h"
#include "FloatCurve.h"
#include "SplineComponent.h"
#include <string>
#include <vector>

BEGIN(Engine)

class Texture;
class MaterialInterface;
class Mesh;

// 이미터 발화 조건 (트리거)
ENUM()
enum class EParticleEmitterTrigger : uint8
{
	Continuous = 0,     // 시간 경과에 따른 지속 방출 (emissionRate 또는 burstInterval)
	OnParentCollision,  // 부모 이미터의 입자가 충돌했을 때 (hitPosition, hitNormal에서 스폰)
	OnParentDeath       // 부모 이미터의 입자가 수명 만료로 사망했을 때 (deathPosition에서 스폰)
};

// 파티클 생성 위치 형상. 초기 속도 방향은 형상과 무관하게 direction/spreadAngleDegrees가 정한다.
ENUM()
enum class EParticleSpawnShape : uint8
{
	Cone = 0, // 이미터 원점 한 점에서 생성 (기존 동작)
	Sphere,   // 반지름 안의 부피에서 균일 생성
	Box,      // 상자 안(이미터 로컬 축 기준)에서 균일 생성
	MeshSurface, // 지정한 메시의 표면에서 면적 비례로 생성 (메시 로컬 좌표를 이미터 로컬로 본다)
	Spline       // 에셋에 담긴 스플라인 위에서 거리 균등으로 생성 (제어점은 이미터 로컬 좌표)
};

// 개별 이미터 모듈 데이터 정의
STRUCT()
struct ENGINE_API ParticleEmitterData
{
	REFLECT_BODY()

	// ── 식별 및 트리거 체이닝 ──
	PROPERTY(EDITABLE, DISPLAY_NAME("PROP_NAME"))
	std::string name = "Emitter";

	PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"))
	bool enabled = true;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_TRIGGER"), DISPLAY_NAME("PROP_TRIGGER_MODE"))
	EParticleEmitterTrigger triggerMode = EParticleEmitterTrigger::Continuous;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_TRIGGER"), EDITCONDITION(triggerMode != Continuous), DISPLAY_NAME("PROP_PARENT_EMITTER_INDEX"))
	int32 parentEmitterIndex = -1; // -1: 없음 (독립 이미터)

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_TRIGGER"), EDITCONDITION(triggerMode != Continuous), RANGE(1, 100), DISPLAY_NAME("PROP_TRIGGER_BURST_COUNT"))
	uint32 triggerBurstCount = 5;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_TRIGGER"), EDITCONDITION(triggerMode != Continuous), DISPLAY_NAME("PROP_INHERIT_PARENT_VELOCITY"))
	bool inheritParentVelocity = false;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_TRIGGER"), EDITCONDITION(triggerMode != Continuous && inheritParentVelocity), RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_INHERIT_VELOCITY_RATIO"))
	f32 inheritVelocityRatio = 0.3f;

	// ── 방출 및 수량 ──
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_EMISSION"), RANGE(10, 200000, 10), DISPLAY_NAME("PROP_MAX_PARTICLES"))
	uint32 maxParticles = 500;

	// 켜면 입자를 GPU Compute가 만들고 매 프레임 적분한다(중력, 항력, 바람, 컬 노이즈, 바닥·화면 깊이 충돌. CPU 갱신·제출 비용 없음). 연속 방출과 메시→파티클 즉시 교체에 쓴다.
	// 커스텀 메시, 스플라인 형상, 연속이 아닌 트리거, 방출률+버스트 동시 사용, 물리 레이캐스트 충돌, 충돌 이벤트·이벤트 자식, DX12가 아닌 장치에서는 CPU로 돌린다.
	// 칸(maxParticles)이 모자라면 CPU처럼 생성을 멈추지 않고 가장 오래된 입자를 덮어쓴다.
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), DISPLAY_NAME("PROP_GPU_SIMULATION"))
	bool gpuSimulation = false;

	// 켜면 GPU 시뮬레이션 입자가 카메라 중심 BoxExtents 영역을 무한 순환(랩어라운드)한다. 눈·재·먼지 등 환경 파티클용.
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(gpuSimulation), DISPLAY_NAME("PROP_PARTICLE_CAMERA_WRAP_BOX"))
	bool cameraWrapBox = false;

	// 켜면 탑다운 날씨 차폐 깊이 맵(WeatherOcclusion)을 참조해 지붕·다리 아래 입자를 숨긴다.
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(gpuSimulation), DISPLAY_NAME("PROP_PARTICLE_WEATHER_OCCLUSION"))
	bool weatherOcclusion = false;

	// Zero duration preserves the unbounded emission of existing assets.
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), RANGE(0.0, 30.0, 0.02), DISPLAY_NAME("PROP_EMISSION_START_TIME"))
	f32 emissionStartTime = 0.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), RANGE(0.0, 30.0, 0.02), DISPLAY_NAME("PROP_EMISSION_DURATION"))
	f32 emissionDuration = 0.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(triggerMode == Continuous), RANGE(0.0, 2000.0, 1.0), DISPLAY_NAME("PROP_EMISSION_RATE"))
	f32 emissionRate = 20.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(triggerMode == Continuous), DISPLAY_NAME("PROP_PARTICLE_USE_SCENE_RAIN"))
	bool useSceneRain = false;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(triggerMode == Continuous), RANGE(0, 500), DISPLAY_NAME("PROP_BURST_COUNT"))
	uint32 burstCount = 0;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(triggerMode == Continuous && burstCount != 0), RANGE(0.1, 10.0, 0.05), DISPLAY_NAME("PROP_BURST_INTERVAL"))
	f32 burstInterval = 1.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_EMISSION"), DISPLAY_NAME("PROP_SIM_SPACE"))
	EParticleSimulationSpace simulationSpace = EParticleSimulationSpace::World;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), DISPLAY_NAME("PROP_SPAWN_SHAPE"))
	EParticleSpawnShape spawnShape = EParticleSpawnShape::Cone;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(spawnShape == Sphere), RANGE(0.0, 50.0, 0.05), DISPLAY_NAME("PROP_SPAWN_SHAPE_RADIUS"))
	f32 spawnShapeRadius = 1.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(spawnShape == Box), RANGE(0.0, 50.0, 0.05), DISPLAY_NAME("PROP_SPAWN_SHAPE_EXTENTS"))
	vec3 spawnShapeExtents = vec3(1.0f); // 반변 길이(중심에서 각 축 방향 거리)

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(spawnShape == MeshSurface), DISPLAY_NAME("PROP_SPAWN_SURFACE_MESH"))
	ResourceHandle<Mesh> spawnSurfaceMesh;

	// 켜면 표면 법선이 방출 방향의 기준축이 된다(direction은 무시, 퍼짐 각은 유지).
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(spawnShape == MeshSurface), DISPLAY_NAME("PROP_SPAWN_ALIGN_TO_SURFACE"))
	bool spawnAlignToSurfaceNormal = true;

	// 제어점 2~64개. 범위를 벗어나면(또는 닫힌 곡선이 3점 미만이면) 이미터 원점에서 생성한다.
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(spawnShape == Spline), DISPLAY_NAME("PROP_SPAWN_SPLINE_POINTS"))
	std::vector<SplinePoint> spawnSplinePoints{ SplinePoint{ vec3(0.0f) }, SplinePoint{ vec3(2.0f, 0.0f, 2.0f) }, SplinePoint{ vec3(4.0f, 0.0f, 0.0f) } };

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_EMISSION"), EDITCONDITION(spawnShape == Spline), DISPLAY_NAME("PROP_SPAWN_SPLINE_CLOSED"))
	bool spawnSplineClosed = false;

	// ── 수명 및 초기 운동 ──
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_MOTION"), RANGE(0.01, 30.0, 0.05), DISPLAY_NAME("PROP_LIFETIME_MIN"))
	f32 lifetimeMin = 1.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_MOTION"), RANGE(0.01, 30.0, 0.05), DISPLAY_NAME("PROP_LIFETIME_MAX"))
	f32 lifetimeMax = 1.5f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_MOTION"), RANGE(0.0, 100.0, 0.1), DISPLAY_NAME("PROP_SPEED_MIN"))
	f32 speedMin = 1.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_MOTION"), RANGE(0.0, 100.0, 0.1), DISPLAY_NAME("PROP_SPEED_MAX"))
	f32 speedMax = 3.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_MOTION"), RANGE(-1.0, 1.0, 0.05), DISPLAY_NAME("PROP_EMIT_DIRECTION"))
	vec3 direction = vec3(0.0f, 1.0f, 0.0f);

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_MOTION"), RANGE(0.0, 180.0, 0.5), DISPLAY_NAME("PROP_SPREAD_ANGLE"))
	f32 spreadAngleDegrees = 30.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_TRIGGER"), EDITCONDITION(triggerMode != Continuous), DISPLAY_NAME("PROP_ALIGN_TO_SURFACE_NORMAL"))
	bool alignToSurfaceNormal = true; // 이벤트 스폰 시 법선 방향을 기준축으로 사용

	// ── 환경 역학 (중력, 부력, 저항, 바람, 컬 노이즈) ──
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), RANGE(-50.0, 50.0, 0.1), DISPLAY_NAME("PROP_GRAVITY_MODIFIER"))
	vec3 gravity = vec3(0.0f, -9.81f, 0.0f);

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), RANGE(-50.0, 50.0, 0.1), DISPLAY_NAME("PROP_BUOYANCY"))
	f32 buoyancy = 0.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), RANGE(0.0, 5.0, 0.01), DISPLAY_NAME("PROP_DRAG"))
	f32 drag = 0.1f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), RANGE(-50.0, 50.0, 0.1), DISPLAY_NAME("PROP_WIND_FORCE"))
	vec3 wind = vec3(0.0f);

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_FORCES"), DISPLAY_NAME("PROP_PARTICLE_USE_SCENE_WIND"))
	bool useSceneWind = false;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), DISPLAY_NAME("PROP_ENABLE_CURL_NOISE"))
	bool enableCurlNoise = false;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), EDITCONDITION(enableCurlNoise), RANGE(0.0, 10.0, 0.01), DISPLAY_NAME("PROP_CURL_NOISE_STRENGTH"))
	f32 curlNoiseStrength = 1.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), EDITCONDITION(enableCurlNoise), RANGE(0.01, 5.0, 0.01), DISPLAY_NAME("PROP_CURL_NOISE_FREQUENCY"))
	f32 curlNoiseFrequency = 0.5f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_FORCES"), EDITCONDITION(enableCurlNoise), RANGE(0.0, 5.0, 0.01), DISPLAY_NAME("PROP_CURL_NOISE_SCROLL_SPEED"))
	f32 curlNoiseScrollSpeed = 0.5f;

	// ── 물리 및 충돌 ──
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_COLLISION"), DISPLAY_NAME("PROP_COLLISION_MODE"))
	EParticleCollisionMode collisionMode = EParticleCollisionMode::None;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode != None), DISPLAY_NAME("PROP_COLLISION_RESPONSE"))
	EParticleCollisionResponse collisionResponse = EParticleCollisionResponse::Bounce;

	// 물리 레이캐스트는 입자마다 질의하므로 프레임당 상한을 둔다(넘은 입자는 이번 프레임 충돌 없이 움직인다)
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode == PhysicsRaycast || collisionMode == SceneDepth), DISPLAY_NAME("PROP_MAX_COLLISION_CHECKS"))
	uint32 maxCollisionChecksPerFrame = 100;

	// 이펙트 엔티티의 EventBindingComponent에 Particle.Collision을 보낸다(파편이 땅에 닿을 때 소리·데칼 등). CPU 이미터만(GPU는 충돌 이벤트를 만들지 않는다)
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode != None), DISPLAY_NAME("PROP_SEND_COLLISION_EVENTS"))
	bool sendCollisionEvents = false;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode != None && sendCollisionEvents), RANGE(1, 128), DISPLAY_NAME("PROP_MAX_COLLISION_EVENTS"))
	uint32 maxCollisionEventsPerFrame = 4;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode != None && collisionResponse == Bounce), RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_RESTITUTION"))
	f32 restitution = 0.5f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_COLLISION"), RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_FRICTION"),
	    EDITCONDITION(collisionMode != None && (collisionResponse == Bounce || collisionResponse == Slide)))
	f32 friction = 0.2f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode == FloorPlane), RANGE(-100.0, 100.0, 0.05), DISPLAY_NAME("PROP_FLOOR_HEIGHT"))
	f32 floorHeight = 0.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode != None), RANGE(0.001, 2.0, 0.01), DISPLAY_NAME("PROP_COLLISION_RADIUS"))
	f32 collisionRadius = 0.05f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode != None && collisionResponse == Bounce), RANGE(0.0, 2.0, 0.01), DISPLAY_NAME("PROP_MIN_BOUNCE_SPEED"))
	f32 minBounceSpeed = 0.15f;

	// 화면 깊이 충돌에서 표면 뒤로 이만큼(m)까지만 부딪힌 것으로 본다. 너무 크면 기둥 뒤를 지나는 입자가 기둥 앞면에 막힌다
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_COLLISION"), EDITCONDITION(collisionMode == SceneDepth), RANGE(0.01, 10.0, 0.01), DISPLAY_NAME("PROP_SCENE_DEPTH_THICKNESS"))
	f32 sceneDepthThickness = 0.5f;

	// ── 크기 및 회전 ──
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_SIZE"), RANGE(0.01, 20.0, 0.02), DISPLAY_NAME("PROP_SIZE_START"))
	vec2 sizeStart = vec2(0.5f);

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_SIZE"), RANGE(0.01, 20.0, 0.02), DISPLAY_NAME("PROP_SIZE_END"))
	vec2 sizeEnd = vec2(0.1f);

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_SIZE"), RANGE(-20.0, 20.0, 0.1), DISPLAY_NAME("PROP_ROTATION_SPEED_MIN"))
	f32 rotationSpeedMin = -1.0f;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARTICLE_SIZE"), RANGE(-20.0, 20.0, 0.1), DISPLAY_NAME("PROP_ROTATION_SPEED_MAX"))
	f32 rotationSpeedMax = 1.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_SIZE"), DISPLAY_NAME("PROP_ALIGN_TO_VELOCITY"))
	bool alignToVelocity = false;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PARTICLE_SIZE"), EDITCONDITION(alignToVelocity), RANGE(0.0, 10.0, 0.05), DISPLAY_NAME("PROP_VELOCITY_STRETCH_FACTOR"))
	f32 velocityStretchFactor = 0.0f;

	// ── 색상 ──
	PROPERTY(EDITABLE, COLOR_PROPERTY, CATEGORY("CATEGORY_PARTICLE_COLOR"), DISPLAY_NAME("PROP_COLOR_START"))
	vec4 colorStart = vec4(1.0f, 0.8f, 0.2f, 1.0f);

	PROPERTY(EDITABLE, COLOR_PROPERTY, CATEGORY("CATEGORY_PARTICLE_COLOR"), DISPLAY_NAME("PROP_COLOR_END"))
	vec4 colorEnd = vec4(1.0f, 0.1f, 0.0f, 0.0f);

	// ── 수명 중 변화 커브 (정규화 수명 0~1에 대한 배율. 꺼져 있으면 기존 선형 보간 그대로) ──
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_VFX_CURVES"), DISPLAY_NAME("PROP_USE_SCALE_CURVE"))
	bool useSizeCurve = false;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_VFX_CURVES"), EDITCONDITION(useSizeCurve), DISPLAY_NAME("PROP_SCALE_CURVE"))
	FloatCurve sizeCurve = FloatCurve::CreateLinear(1.0f, 1.0f);

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_VFX_CURVES"), DISPLAY_NAME("PROP_USE_ALPHA_CURVE"))
	bool useAlphaCurve = false;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_VFX_CURVES"), EDITCONDITION(useAlphaCurve), DISPLAY_NAME("PROP_ALPHA_CURVE"))
	FloatCurve alphaCurve = FloatCurve::CreateLinear(1.0f, 1.0f);

	// 정규화 수명 t에서의 크기: 선형 보간 결과에 크기 커브 배율을 곱한다.
	vec2 EvaluateSize(f32 t) const
	{
		const vec2 size = glm::mix(sizeStart, sizeEnd, t);
		return useSizeCurve ? size * sizeCurve.Evaluate(t, 1.0f) : size;
	}

	// 정규화 수명 t에서의 색: 선형 보간 결과의 알파에 알파 커브 배율을 곱한다.
	vec4 EvaluateColor(f32 t) const
	{
		vec4 color = glm::mix(colorStart, colorEnd, t);
		if (useAlphaCurve) color.a *= alphaCurve.Evaluate(t, 1.0f);
		return color;
	}

	// ── 렌더링 리소스 ──
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_TEXTURE_HANDLE"))
	ResourceHandle<Texture> textureHandle;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_MATERIAL_HANDLE"))
	ResourceHandle<MaterialInterface> materialHandle;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_MESH_HANDLE"))
	ResourceHandle<Mesh> meshHandle;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_BILLBOARD_MODE"))
	ESpriteBillboardMode billboardMode = ESpriteBillboardMode::CameraFacing;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_ALIGN_TO_SURFACE_DISK"))
	bool alignToSurfaceDisk = false; // 충격파 링처럼 표면 법선에 밀착된 디스크로 렌더링

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), RANGE(1, 256), DISPLAY_NAME("PROP_SUBUV_COLUMNS"))
	uint32 subUVColumns = 1;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), RANGE(1, 256), DISPLAY_NAME("PROP_SUBUV_ROWS"))
	uint32 subUVRows = 1;

	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), RANGE(0.0, 100.0, 0.05), DISPLAY_NAME("PROP_SUBUV_CYCLES"),
	    EDITCONDITION(subUVColumns != 1 || subUVRows != 1))
	f32 subUVCycles = 1.0f;
};

struct ParticleEffectCreateDesc : public ResourceCreateDesc
{
	std::vector<ParticleEmitterData> emitters;
};

CLASS()
class ENGINE_API ParticleEffect final : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(ParticleEffect)
	using DESC = ParticleEffectCreateDesc;

private:
	ParticleEffect() : Resource(EResourceType::ParticleEffect) {}
	virtual ~ParticleEffect() = default;
	EResult Initialize(void* arg = nullptr) override;

public:
	static ParticleEffect* Create(void* arg = nullptr);
	virtual void Free() override;

public:
	const std::vector<ParticleEmitterData>& GetEmitters() const { return m_Emitters; }
	std::vector<ParticleEmitterData>& GetEmitters() { return m_Emitters; }
	int32 GetEmitterCount() const { return static_cast<int32>(m_Emitters.size()); }
	const ParticleEmitterData* GetEmitter(int32 index) const;
	ParticleEmitterData* GetEmitter(int32 index);

	void AddEmitter(const ParticleEmitterData& emitterData);
	void InsertEmitter(int32 index, const ParticleEmitterData& emitterData);
	void RemoveEmitter(int32 index);
	void ClearEmitters();
	f32 GetPlaybackDuration() const;
	void SetPlaybackDuration(f32 duration);

	bool SaveToFile(const std::wstring& filePath) const;
	bool LoadFromFile(const std::wstring& filePath);

private:
	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TOTAL_DURATION"))
	f32 m_PlaybackDuration = 0.0f;

	PROPERTY(EDITABLE, DISPLAY_NAME("PROP_EMITTERS"))
	std::vector<ParticleEmitterData> m_Emitters;
};

END
