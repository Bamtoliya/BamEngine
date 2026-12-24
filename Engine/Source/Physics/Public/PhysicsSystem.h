#pragma once

#include "System.h"
#include "TriggerEvent.h"
#include "CollisionCallbackComponent.h"
#include "HitResult.h"
#include "Ray.h"
#include "BoundingSphere.h"
#include "BoundingBox.h"
#include "Capsule.h"
#include "PhysicsSettings.h"
#include <cfloat>
#include <functional>
#include <span>

BEGIN(Engine)
class Entity;
class Scene;
struct ColliderComponent;
struct RigidBodyComponent;
struct ProjectSettings;

struct ENGINE_API SceneRaycastHit
{
	entt::entity Entity = entt::null;
	HitResult Hit;
};

struct ENGINE_API RaycastQuery
{
	f32 maxDistance = FLT_MAX;
	uint32 layerMask = 0xFFFFFFFFu;
	bool includeTrigger = false;
	entt::entity ignoreEntity = entt::null;
};

struct ENGINE_API SceneSweepHit
{
	entt::entity Entity = entt::null;
	HitResult Hit;
};
using SweepHit = SceneSweepHit;

struct ENGINE_API SweepQuery
{
	f32 maxDistance = FLT_MAX;
	uint32 layerMask = 0xFFFFFFFFu;
	bool includeTrigger = false;
	entt::entity ignoreEntity = entt::null;
};

struct ENGINE_API SceneOverlapHit
{
	entt::entity Entity = entt::null;
	HitResult Hit;
};
using OverlapHit = SceneOverlapHit;

struct ENGINE_API OverlapQuery
{
	uint32 layerMask = 0xFFFFFFFFu;
	bool includeTrigger = false;
	entt::entity ignoreEntity = entt::null;
};

enum class EPhysicsConstraint3DType : uint8
{
	Distance = 0,
	Fixed,
	Hinge,
	Slider,
	SixDOF,
	SwingTwist
};

enum class EPhysicsMotorMode : uint8
{
	Off = 0,
	Velocity,
	Position,
	PositionAndVelocity
};

struct ENGINE_API PhysicsConstraint3DDesc
{
	EPhysicsConstraint3DType type = EPhysicsConstraint3DType::Distance;
	entt::entity entityA = entt::null;
	entt::entity entityB = entt::null;
	vec3 anchorA = vec3(0.0f);
	vec3 anchorB = vec3(0.0f);
	vec3 axis = vec3(0.0f, 1.0f, 0.0f);
	vec3 normalAxis = vec3(1.0f, 0.0f, 0.0f);
	f32 minLimit = 0.0f;
	f32 maxLimit = 1.0f;
	vec3 linearLimitMin = vec3(0.0f);
	vec3 linearLimitMax = vec3(0.0f);
	vec3 angularLimitMin = vec3(-0.785398f);
	vec3 angularLimitMax = vec3(0.785398f);
	f32 swingNormalHalfConeAngle = 0.785398f;
	f32 swingPlaneHalfConeAngle = 0.785398f;
	f32 twistMinAngle = -0.785398f;
	f32 twistMaxAngle = 0.785398f;
	bool enableCollision = false;
};

struct ENGINE_API PhysicsJointMotorSettings
{
	EPhysicsMotorMode mode = EPhysicsMotorMode::Off;
	f32 frequency = 6.0f;
	f32 damping = 1.0f;
	f32 maxTorque = 100.0f;
	f32 maxForce = 0.0f;
};

struct ENGINE_API PhysicsJointMotorTarget
{
	f32 targetAngle = 0.0f;
	f32 targetAngularVelocity = 0.0f;
	quat targetOrientation = quat(1.0f, 0.0f, 0.0f, 0.0f);
	vec3 targetAngularVelocity3D = vec3(0.0f);
};

struct ENGINE_API PhysicsJointState3D
{
	bool valid = false;
	EPhysicsConstraint3DType type = EPhysicsConstraint3DType::Distance;
	f32 hingeAngle = 0.0f;
	f32 hingeAngularVelocity = 0.0f;
	quat relativeRotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
	vec3 relativeAngularVelocity = vec3(0.0f);
	vec3 motorTorqueImpulse = vec3(0.0f);
};

struct ENGINE_API CharacterVirtualStepResult
{
	vec3 position = vec3(0.0f);
	vec3 velocity = vec3(0.0f);
	vec3 groundNormal = vec3(0.0f, 1.0f, 0.0f);
	entt::entity groundEntity = entt::null;
	bool isGrounded = false;
	bool isOnSteepSlope = false;
};

struct ENGINE_API PhysicsSoftBodySphereDesc
{
	vec3 position = vec3(0.0f);
	f32 radius = 0.5f;
	f32 totalMass = 10.0f;
	f32 compliance = 0.0025f;
	f32 volumeCompliance = 0.0005f;
	f32 pressure = 2.0f;
	f32 friction = 0.45f;
	f32 restitution = 0.20f;
	f32 linearDamping = 0.40f;
	f32 vertexRadius = 0.03f;
	f32 gravityFactor = 1.0f;
	uint32 numIterations = 6u;
	uint32 subdivisions = 1u; // 1 -> 42 surface verts, 2 -> 162 surface verts
	bool allowSleeping = false;
	entt::entity ignoreEntity = entt::null; // 자기 코어 강체와 충돌 제외
};

class ENGINE_API PhysicsSystem : public ISystem
{
private:
	PhysicsSystem() {}
	virtual ~PhysicsSystem() = default;
	EResult Initialize(void* arg = nullptr);
public:
	static PhysicsSystem* Create(void* arg = nullptr);
	virtual void Free() override;
public:
	virtual void OnFixedUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual ComponentAccessDesc GetAccessDesc() const override;
public:
	static const PhysicsSettings& GetSettings();
	static void SetSettings(const PhysicsSettings& settings);
	static bool BeginProjectPhysics(const ProjectSettings& project);
	static void EndProjectPhysics();
public:
	// 콜라이더(Box·Sphere·Capsule)와 엔티티 스케일로 엔티티 원점 기준 로컬 역관성 텐서를 구한다(오프셋은 평행축 정리).
	// 콜라이더가 없거나 Mesh·트리거·비활성이면 예전과 같이 관성 = 질량(1/Mass 단위 행렬)이다.
	static mat3 ComputeInverseInertiaLocal3D(f32 mass, const ColliderComponent* collider, const vec3& scale);
	// body.InverseInertiaLocal을 월드로 돌려(R·I⁻¹·Rᵀ) 각속도를 갱신·감쇠하고, 회전을 쿼터니언으로 적분해 돌려준다.
	static quat IntegrateRotation3D(RigidBodyComponent& body, const quat& rotation, const vec3& torque, f32 dt);
public:
	static bool Overlap2D(const Entity& entityA, const Entity& entityB, HitResult& outHitResult);
	static bool Overlap3D(const Scene& scene, entt::entity entityA, entt::entity entityB, HitResult& outHitResult);
public:
	static std::span<const TriggerEvent> GetTriggerEvents2D(const Scene& scene);
	static std::span<const TriggerEvent> GetTriggerEvents3D(const Scene& scene);
	static void ResetTriggerState2D(Scene& scene);
	static void ResetTriggerState3D(Scene& scene);

	// 전역 트리거 리스너 등록
	using GlobalTriggerCallback = std::function<void(const TriggerEvent&)>;
	static void RegisterGlobalTriggerCallback(GlobalTriggerCallback callback);
	static void ClearGlobalTriggerCallbacks();

	// 상위 모듈(예: GraphSystem) 트리거 이벤트 브릿지
	using ExternalTriggerDispatchCallback = void (*)(Scene& scene, entt::entity self, entt::entity other, ETriggerEventType eventType);
	static void SetExternalTriggerDispatcher(ExternalTriggerDispatchCallback callback);

	// 2D & 3D 통합 이벤트 디스패처
	static void DispatchTriggerEvents(Scene& scene, const std::vector<TriggerEvent>& events);

	static std::span<const CollisionEvent> GetCollisionEvents2D(const Scene& scene);
	static std::span<const CollisionEvent> GetCollisionEvents3D(const Scene& scene);
	static void ResetCollisionState2D(Scene& scene);
	static void ResetCollisionState3D(Scene& scene);

	// 전역 3D 충돌 리스너 등록
	using GlobalCollisionCallback = std::function<void(const CollisionEvent&)>;
	static void RegisterGlobalCollisionCallback(GlobalCollisionCallback callback);
	static void ClearGlobalCollisionCallbacks();

	// 3D 충돌 이벤트 디스패처
	static void DispatchCollisionEvents(Scene& scene, const std::vector<CollisionEvent>& events);
public:
	static bool Raycast(const Scene& scene, const Ray& ray, SceneRaycastHit& outHit, const RaycastQuery& query);
	static std::vector<SceneRaycastHit> RaycastAll(const Scene& scene, const Ray& ray, const RaycastQuery& query);
	static bool Raycast(const Scene& scene, const Ray& ray, SceneRaycastHit& outHit, f32 maxDistance = FLT_MAX)
	{
		RaycastQuery query{};
		query.maxDistance = maxDistance;
		return Raycast(scene, ray, outHit, query);
	}
	static std::vector<SceneRaycastHit> RaycastAll(const Scene& scene, const Ray& ray, f32 maxDistance = FLT_MAX)
	{
		RaycastQuery query{};
		query.maxDistance = maxDistance;
		return RaycastAll(scene, ray, query);
	}
public:
	// ── 씬 레벨 3D 스윕(Sweep) API ──
	static bool Sweep(const Scene& scene, const BoundingSphere& sphere, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query);
	static bool Sweep(const Scene& scene, const BoundingBox& box, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query);
	static bool Sweep(const Scene& scene, const Capsule& capsule, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query);

	static std::vector<SceneSweepHit> SweepAll(const Scene& scene, const BoundingSphere& sphere, const vec3& direction, const SweepQuery& query);
	static std::vector<SceneSweepHit> SweepAll(const Scene& scene, const BoundingBox& box, const vec3& direction, const SweepQuery& query);
	static std::vector<SceneSweepHit> SweepAll(const Scene& scene, const Capsule& capsule, const vec3& direction, const SweepQuery& query);

	static bool SweepSphere(const Scene& scene, const vec3& center, f32 radius, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query)
	{
		return Sweep(scene, BoundingSphere(center, radius), direction, outHit, query);
	}
	static bool SweepBox(const Scene& scene, const vec3& center, const vec3& halfExtents, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query)
	{
		return Sweep(scene, BoundingBox(center - halfExtents, center + halfExtents), direction, outHit, query);
	}
	static bool SweepCapsule(const Scene& scene, const vec3& bottom, const vec3& top, f32 radius, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query)
	{
		return Sweep(scene, Capsule(bottom, top, radius), direction, outHit, query);
	}

	// ── 씬 레벨 3D 오버랩(OverlapAll) API ──
	static std::vector<SceneOverlapHit> OverlapAll(const Scene& scene, const BoundingSphere& sphere, const OverlapQuery& query);
	static std::vector<SceneOverlapHit> OverlapAll(const Scene& scene, const BoundingBox& box, const OverlapQuery& query);
	static std::vector<SceneOverlapHit> OverlapAll(const Scene& scene, const Capsule& capsule, const OverlapQuery& query);

	static std::vector<SceneOverlapHit> OverlapSphereAll(const Scene& scene, const vec3& center, f32 radius, const OverlapQuery& query)
	{
		return OverlapAll(scene, BoundingSphere(center, radius), query);
	}
	static std::vector<SceneOverlapHit> OverlapBoxAll(const Scene& scene, const vec3& center, const vec3& halfExtents, const OverlapQuery& query)
	{
		return OverlapAll(scene, BoundingBox(center - halfExtents, center + halfExtents), query);
	}
	static std::vector<SceneOverlapHit> OverlapCapsuleAll(const Scene& scene, const vec3& bottom, const vec3& top, f32 radius, const OverlapQuery& query)
	{
		return OverlapAll(scene, Capsule(bottom, top, radius), query);
	}

public:
	// ── 2D 질의 및 체인·One-Way 플랫폼 등록 (Box2D v3 백엔드) ──
	static bool Raycast2D(const Scene& scene, vec2 origin, vec2 direction, f32 maxDistance, SceneRaycastHit& outHit, const RaycastQuery& query = {});
	static std::vector<entt::entity> OverlapAABB2D(const Scene& scene, vec2 minPt, vec2 maxPt, const OverlapQuery& query = {});
	static bool RegisterChain2D(Scene& scene, entt::entity entity, const std::vector<vec2>& points, bool isLoop = false, f32 friction = 0.5f, f32 restitution = 0.0f);
	static void UnregisterChain2D(Scene& scene, entt::entity entity);
	static bool RegisterOneWayPlatform2D(Scene& scene, entt::entity entity, vec2 center, vec2 halfExtents, f32 friction = 0.5f, f32 restitution = 0.0f);
	static void UnregisterOneWayPlatform2D(Scene& scene, entt::entity entity);

	// ── 3D HeightField · Constraint · CharacterVirtual 어댑터 (Jolt 백엔드) ──
	static bool RegisterHeightField3D(Scene& scene, entt::entity entity, const vec3& origin, const vec3& scale, uint32 sampleCount, const f32* heightSamples, f32 friction = 0.5f, f32 restitution = 0.0f);
	static void UnregisterHeightField3D(Scene& scene, entt::entity entity);
	static bool HasRegisteredHeightField3D(const Scene& scene);
	static uint64 CreateConstraint3D(Scene& scene, const PhysicsConstraint3DDesc& desc);
	static void DestroyConstraint3D(Scene& scene, uint64 constraintHandle);
	static bool ConfigureJointMotor3D(Scene& scene, uint64 constraintHandle, const PhysicsJointMotorSettings& settings);
	static bool SetJointMotorTarget3D(Scene& scene, uint64 constraintHandle, const PhysicsJointMotorTarget& target);
	static bool GetJointState3D(const Scene& scene, uint64 constraintHandle, PhysicsJointState3D& outState);
	static bool HasEntityContact3D(const Scene& scene, entt::entity entity, vec3* outAverageNormal = nullptr);
	static bool StepCharacterVirtual3D(Scene& scene, entt::entity entity, const vec3& desiredVelocity, f32 dt, CharacterVirtualStepResult& outResult);

	// ── 3D SoftBody 실험 어댑터 (Jolt SoftBodyMotionProperties 백엔드) ──
	static uint64 CreateSoftBodySphere3D(Scene& scene, const PhysicsSoftBodySphereDesc& desc);
	static void DestroySoftBody3D(Scene& scene, uint64 softBodyHandle);
	static bool DriveSoftBody3D(Scene& scene, uint64 softBodyHandle, const vec3& targetCenter, const vec3& targetVelocity, f32 followStiffness, f32 followDamping, f32 gravityFactor, f32 dt);
	static bool TeleportSoftBody3D(Scene& scene, uint64 softBodyHandle, const vec3& position, const vec3& velocity = vec3(0.0f));
	static bool ReadSoftBodyVertices3D(const Scene& scene, uint64 softBodyHandle, vec3& outCenter, std::vector<vec3>& outLocalPositions, std::vector<vec3>& outRestPositions);
};
END
