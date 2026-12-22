#include "CharacterControllerComponent.h"
#include "ColliderComponent.h"
#include "PhysicsSystem.h"
#include "RigidBodyComponent.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

namespace
{
	using namespace Engine;

	struct ReleaseObject
	{
		void operator()(Base* object) const { if (object) object->Release(); }
	};

	using SceneOwner = std::unique_ptr<Scene, ReleaseObject>;

	int Fail(const char* message)
	{
		std::cerr << "[FAIL] " << message << '\n';
		return 1;
	}

	bool IsFiniteVec3(const vec3& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	entt::entity AddBox3D(
		Scene& scene,
		const vec3& position,
		const vec3& size,
		ERigidBodyType type,
		f32 mass = 1.0f,
		f32 friction = 0.6f,
		f32 restitution = 0.0f)
	{
		auto& world = scene.GetRegistry();
		const auto entity = scene.CreateEntity().GetEntityHandle();
		auto& tr = world.emplace<TransformComponent>(entity);
		auto& wtr = world.emplace<WorldTransformComponent>(entity);
		(void)tr.SetLocalPosition(position);
		TransformSystem::UpdateRootWorld(tr, wtr);

		auto& col = world.emplace<ColliderComponent>(entity);
		(void)col.SetShape(BoxShape{ size });
		ColliderSettings settings = col.GetSettings();
		settings.Friction = friction;
		settings.Restitution = restitution;
		(void)col.SetSettings(settings);

		auto& rb = world.emplace<RigidBodyComponent>(entity);
		rb.BodyType = type;
		rb.Mass = mass;
		return entity;
	}

	void Step(PhysicsSystem& system, Scene& scene, f32 dt)
	{
		system.OnFixedUpdate(scene.GetRegistry(), { &scene }, dt);
	}

	// 1) 1,000-body 3D rigid body stack (20x5x10 = 1,000 bodies) stepped 300 frames
	int CheckThousandBodyStack(PhysicsSystem& system)
	{
		SceneOwner scene(Scene::Create());
		if (!scene) return Fail("Scene creation failed for 1,000-body stack.");
		scene->SetActive(true);

		// 바닥 (윗면 y = 0)
		AddBox3D(*scene, vec3(0.0f, -1.0f, 0.0f), vec3(100.0f, 2.0f, 100.0f), ERigidBodyType::Static, 1.0f, 0.8f, 0.0f);

		constexpr int kGridX = 20;
		constexpr int kGridY = 5;
		constexpr int kGridZ = 10;
		constexpr f32 kBoxSize = 0.8f;
		constexpr f32 kSpacingXZ = 1.15f;
		constexpr f32 kSpacingY = kBoxSize;

		std::vector<entt::entity> bodies;
		bodies.reserve(kGridX * kGridY * kGridZ);

		auto& mutWorld = scene->GetRegistry();
		for (int iy = 0; iy < kGridY; ++iy)
		{
			for (int iz = 0; iz < kGridZ; ++iz)
			{
				for (int ix = 0; ix < kGridX; ++ix)
				{
					const f32 x = (static_cast<f32>(ix) - 9.5f) * kSpacingXZ;
					const f32 y = kBoxSize * 0.5f + static_cast<f32>(iy) * kSpacingY;
					const f32 z = (static_cast<f32>(iz) - 4.5f) * kSpacingXZ;
					const entt::entity bodyEntity = AddBox3D(*scene, vec3(x, y, z), vec3(kBoxSize), ERigidBodyType::Dynamic, 1.0f, 0.7f, 0.0f);
					auto& rb = mutWorld.get<RigidBodyComponent>(bodyEntity);
					rb.LinearDamping = 0.05f;
					rb.AngularDamping = 0.05f;
					bodies.push_back(bodyEntity);
				}
			}
		}

		constexpr f32 dt = 1.0f / 60.0f;
		for (int frame = 0; frame < 300; ++frame)
		{
			Step(system, *scene, dt);
		}

		const auto& world = scene->GetRegistry();
		f32 speedSum = 0.0f;
		f32 maxSpeed = 0.0f;
		f32 minY = 1.0e9f;
		f32 maxAbsXZ = 0.0f;
		int sleepingCount = 0;

		for (entt::entity e : bodies)
		{
			const auto& tr = world.get<TransformComponent>(e);
			const auto& rb = world.get<RigidBodyComponent>(e);

			if (!IsFiniteVec3(tr.position) || !IsFiniteVec3(rb.LinearVelocity) || !IsFiniteVec3(rb.AngularVelocity))
				return Fail("1,000-body stack produced NaN or Inf.");

			const f32 speed = glm::length(rb.LinearVelocity);
			speedSum += speed;
			maxSpeed = std::max(maxSpeed, speed);
			minY = std::min(minY, tr.position.y);
			maxAbsXZ = std::max(maxAbsXZ, std::max(std::abs(tr.position.x), std::abs(tr.position.z)));
			if (rb.IsSleeping)
				++sleepingCount;

			if (tr.position.y < 0.25f)
				return Fail("1,000-body stack tunneled into floor.");
			if (tr.position.y > 20.0f || std::abs(tr.position.x) > 30.0f || std::abs(tr.position.z) > 30.0f)
				return Fail("1,000-body stack exploded out of bounds.");
		}

		const f32 avgSpeed = speedSum / static_cast<f32>(bodies.size());
		if (avgSpeed > 0.2f || maxSpeed > 1.5f)
		{
			std::cerr << "avgSpeed=" << avgSpeed << " maxSpeed=" << maxSpeed << " sleeping=" << sleepingCount << '\n';
			return Fail("1,000-body stack did not settle to stable rest.");
		}

		std::cout << "[PASS] 1,000-body 10x10x10 stack settled (avgSpeed=" << avgSpeed
			<< ", minY=" << minY << ", maxAbsXZ=" << maxAbsXZ << ", sleeping=" << sleepingCount << "/1000)\n";
		return 0;
	}

	// 2) 100 m/s fast projectile with CCD vs 0.1m thin wall -> 0 tunneling
	int CheckFastProjectileCCD(PhysicsSystem& system)
	{
		SceneOwner scene(Scene::Create());
		if (!scene) return Fail("Scene creation failed for CCD test.");
		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		// 0.1m 얇은 벽 (z in [9.95, 10.05])
		const auto wall = AddBox3D(*scene, vec3(0.0f, 0.0f, 10.0f), vec3(10.0f, 10.0f, 0.1f), ERigidBodyType::Static, 1.0f, 0.5f, 0.2f);

		// 100 m/s 고속 투사체 (UseCCD = true, 반지름 0.15m)
		const auto projectile = scene->CreateEntity().GetEntityHandle();
		auto& tr = world.emplace<TransformComponent>(projectile);
		auto& wtr = world.emplace<WorldTransformComponent>(projectile);
		(void)tr.SetLocalPosition(vec3(0.0f, 0.0f, 0.0f));
		TransformSystem::UpdateRootWorld(tr, wtr);

		auto& col = world.emplace<ColliderComponent>(projectile);
		(void)col.SetShape(SphereShape{ 0.15f });
		ColliderSettings settings = col.GetSettings();
		settings.Restitution = 0.2f;
		(void)col.SetSettings(settings);

		auto& rb = world.emplace<RigidBodyComponent>(projectile);
		rb.BodyType = ERigidBodyType::Dynamic;
		rb.Mass = 1.0f;
		rb.GravityScale = 0.0f;
		rb.UseCCD = true;
		rb.LinearVelocity = vec3(0.0f, 0.0f, 100.0f);

		bool sawWallCollision = false;
		constexpr f32 dt = 1.0f / 60.0f;
		for (int frame = 0; frame < 30; ++frame)
		{
			Step(system, *scene, dt);
			const auto& pos = world.get<TransformComponent>(projectile).position;
			if (!IsFiniteVec3(pos))
				return Fail("CCD projectile produced NaN.");
			if (pos.z > 10.05f)
			{
				std::cerr << "CCD tunneled at frame " << frame << " z=" << pos.z << '\n';
				return Fail("100 m/s CCD projectile tunneled through 0.1m thin wall.");
			}
			for (const auto& ev : PhysicsSystem::GetCollisionEvents3D(*scene))
			{
				if ((ev.entityA == projectile && ev.entityB == wall) || (ev.entityA == wall && ev.entityB == projectile))
					sawWallCollision = true;
			}
		}

		if (!sawWallCollision)
			return Fail("CCD projectile did not raise collision event against thin wall.");
		if (world.get<RigidBodyComponent>(projectile).LinearVelocity.z > 1.0f)
			return Fail("CCD projectile kept positive velocity through wall.");

		std::cout << "[PASS] 100 m/s CCD projectile blocked by 0.1m wall (final z="
			<< world.get<TransformComponent>(projectile).position.z << ")\n";
		return 0;
	}

	// 3) Terrain HeightField + KCC ramp/stair traversal + Raycast/Sweep/Trigger + Constraint
	int CheckHeightFieldKccQueriesAndTriggers(PhysicsSystem& system)
	{
		SceneOwner scene(Scene::Create());
		if (!scene) return Fail("Scene creation failed for HeightField/KCC test.");
		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		// 3a. 16x16 Jolt HeightField (z <= 0은 평지 y = 0, z > 0은 완만한 오르막)
		constexpr uint32 kSamples = 16u;
		std::vector<f32> heights(kSamples * kSamples, 0.0f);
		for (uint32 z = 0u; z < kSamples; ++z)
		{
			const f32 worldZ = -15.0f + static_cast<f32>(z) * 2.0f;
			const f32 h = (worldZ > 0.0f) ? (worldZ * 0.15f) : 0.0f;
			for (uint32 x = 0u; x < kSamples; ++x)
				heights[z * kSamples + x] = h;
		}
		const auto hfEntity = scene->CreateEntity().GetEntityHandle();
		if (!PhysicsSystem::RegisterHeightField3D(*scene, hfEntity, vec3(-15.0f, 0.0f, -15.0f), vec3(2.0f, 1.0f, 2.0f), kSamples, heights.data(), 0.6f, 0.0f))
			return Fail("RegisterHeightField3D failed.");

		// HeightField 위로 낙하하는 동적 구체
		const auto ball = scene->CreateEntity().GetEntityHandle();
		{
			auto& tr = world.emplace<TransformComponent>(ball);
			auto& wtr = world.emplace<WorldTransformComponent>(ball);
			(void)tr.SetLocalPosition(vec3(-6.0f, 4.0f, -4.0f));
			TransformSystem::UpdateRootWorld(tr, wtr);
			(void)world.emplace<ColliderComponent>(ball).SetShape(SphereShape{ 0.5f });
			auto& rb = world.emplace<RigidBodyComponent>(ball);
			rb.BodyType = ERigidBodyType::Dynamic;
			rb.Mass = 1.0f;
		}

		constexpr f32 dt = 1.0f / 60.0f;
		for (int i = 0; i < 120; ++i)
			Step(system, *scene, dt);

		const f32 ballY = world.get<TransformComponent>(ball).position.y;
		if (!std::isfinite(ballY) || std::abs(ballY - 0.5f) > 0.08f)
		{
			std::cerr << "HeightField ballY=" << ballY << '\n';
			return Fail("Dynamic sphere did not rest cleanly on Jolt HeightField.");
		}

		// HeightField 대상 Raycast & Sweep 검증
		SceneRaycastHit rayHit{};
		RaycastQuery rq{};
		rq.maxDistance = 20.0f;
		rq.ignoreEntity = ball;
		if (!PhysicsSystem::Raycast(*scene, Ray(vec3(-6.0f, 10.0f, -4.0f), vec3(0.0f, -1.0f, 0.0f)), rayHit, rq) ||
			rayHit.Entity != hfEntity || std::abs(rayHit.Hit.distance - 10.0f) > 0.05f || rayHit.Hit.normal.y < 0.98f)
			return Fail("Raycast against Jolt HeightField failed.");

		SceneSweepHit sweepHit{};
		SweepQuery sq{};
		sq.maxDistance = 10.0f;
		sq.ignoreEntity = ball;
		if (!PhysicsSystem::SweepSphere(*scene, vec3(-6.0f, 5.0f, -4.0f), 0.5f, vec3(0.0f, -1.0f, 0.0f), sweepHit, sq) ||
			sweepHit.Entity != hfEntity || std::abs(sweepHit.Hit.distance - 4.5f) > 0.08f)
			return Fail("SweepSphere against Jolt HeightField failed.");

		// 3b. 계단 + 트리거 볼륨 + Jolt CharacterVirtual (KCC) 등반 검증
		for (int i = 0; i < 3; ++i)
		{
			const f32 h = 0.2f * static_cast<f32>(i + 1);
			const f32 z = -6.0f + static_cast<f32>(i) * 1.0f;
			AddBox3D(*scene, vec3(0.0f, h * 0.5f, z), vec3(3.0f, h, 1.0f), ERigidBodyType::Static);
		}
		// 계단 꼭대기 연장 플랫폼
		AddBox3D(*scene, vec3(0.0f, 0.3f, -2.0f), vec3(3.0f, 0.6f, 3.0f), ERigidBodyType::Static);

		// 꼭대기에 배치한 3D 트리거 볼륨
		const auto triggerBox = AddBox3D(*scene, vec3(0.0f, 1.4f, -2.0f), vec3(2.5f, 2.0f, 2.5f), ERigidBodyType::Static);
		{
			auto& trigCol = world.get<ColliderComponent>(triggerBox);
			ColliderSettings ts = trigCol.GetSettings();
			ts.IsTrigger = true;
			(void)trigCol.SetSettings(ts);
		}

		const auto kccEntity = scene->CreateEntity().GetEntityHandle();
		{
			auto& tr = world.emplace<TransformComponent>(kccEntity);
			auto& wtr = world.emplace<WorldTransformComponent>(kccEntity);
			(void)tr.SetLocalPosition(vec3(0.0f, 0.05f, -8.0f));
			TransformSystem::UpdateRootWorld(tr, wtr);
			auto& kcc = world.emplace<CharacterControllerComponent>(kccEntity);
			kcc.Height = 1.8f;
			kcc.Radius = 0.35f;
			kcc.Center = vec3(0.0f, 0.9f, 0.0f);
			kcc.StepOffset = 0.35f;
			kcc.SlopeLimitDegrees = 45.0f;
			kcc.AutoUpdateAnimator = false;
		}

		bool enteredTrigger = false;
		f32 peakY = 0.0f;
		bool groundedAtTop = false;
		for (int frame = 0; frame < 180; ++frame)
		{
			auto& kcc = world.get<CharacterControllerComponent>(kccEntity);
			const f32 vy = kcc.IsGrounded ? (kcc.Gravity * dt) : (kcc.Velocity.y + kcc.Gravity * dt);
			const vec3 desiredVel(0.0f, vy, 4.0f);
			CharacterVirtualStepResult res{};
			if (!PhysicsSystem::StepCharacterVirtual3D(*scene, kccEntity, desiredVel, dt, res))
				return Fail("StepCharacterVirtual3D failed.");
			peakY = std::max(peakY, res.position.y);
			if (res.position.y >= 0.55f && res.isGrounded)
				groundedAtTop = true;

			Step(system, *scene, dt);
			for (const auto& tev : PhysicsSystem::GetTriggerEvents3D(*scene))
			{
				if (((tev.entityA == kccEntity && tev.entityB == triggerBox) ||
					 (tev.entityA == triggerBox && tev.entityB == kccEntity)) &&
					tev.type == ETriggerEventType::Enter)
				{
					enteredTrigger = true;
				}
			}
		}

		if (peakY < 0.55f || !groundedAtTop)
		{
			std::cerr << "KCC peakY=" << peakY << " groundedAtTop=" << groundedAtTop << '\n';
			return Fail("Jolt CharacterVirtual failed to traverse stairs and remain grounded.");
		}
		if (!enteredTrigger)
			return Fail("3D Trigger Enter event did not fire for CharacterVirtual.");

		// 3c. 3D Hinge 제약 조건 검증
		const auto anchor = AddBox3D(*scene, vec3(6.0f, 4.0f, 0.0f), vec3(0.5f), ERigidBodyType::Static);
		const auto pendulum = AddBox3D(*scene, vec3(7.5f, 4.0f, 0.0f), vec3(0.5f), ERigidBodyType::Dynamic, 2.0f);
		PhysicsConstraint3DDesc hingeDesc{};
		hingeDesc.type = EPhysicsConstraint3DType::Hinge;
		hingeDesc.entityA = anchor;
		hingeDesc.entityB = pendulum;
		hingeDesc.anchorA = vec3(0.0f);
		hingeDesc.anchorB = vec3(-1.5f, 0.0f, 0.0f);
		hingeDesc.axis = vec3(0.0f, 0.0f, 1.0f);
		hingeDesc.normalAxis = vec3(1.0f, 0.0f, 0.0f);
		const uint64 hingeHandle = PhysicsSystem::CreateConstraint3D(*scene, hingeDesc);
		if (hingeHandle == 0u)
			return Fail("CreateConstraint3D (Hinge) failed.");

		for (int i = 0; i < 60; ++i)
			Step(system, *scene, dt);

		const vec3 pendPos = world.get<TransformComponent>(pendulum).position;
		const f32 pivotDist = glm::length(pendPos - vec3(6.0f, 4.0f, 0.0f));
		if (!IsFiniteVec3(pendPos) || std::abs(pivotDist - 1.5f) > 0.15f)
		{
			std::cerr << "Hinge pivotDist=" << pivotDist << '\n';
			return Fail("3D Hinge constraint failed to hold pendulum radius.");
		}
		PhysicsSystem::DestroyConstraint3D(*scene, hingeHandle);

		std::cout << "[PASS] HeightField + CharacterVirtual stairs/trigger + Hinge constraint passed (peakY=" << peakY << ")\n";
		return 0;
	}
}

int main()
{
	std::unique_ptr<PhysicsSystem, ReleaseObject> system(PhysicsSystem::Create());
	if (!system)
		return Fail("PhysicsSystem creation failed.");

	if (const int r = CheckThousandBodyStack(*system); r != 0)
		return r;
	if (const int r = CheckFastProjectileCCD(*system); r != 0)
		return r;
	if (const int r = CheckHeightFieldKccQueriesAndTriggers(*system); r != 0)
		return r;

	std::cout << "PhysicsJoltCheck: ALL PASSED.\n";
	return 0;
}
