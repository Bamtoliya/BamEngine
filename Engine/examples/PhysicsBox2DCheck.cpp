#include "Collider2DComponent.h"
#include "PhysicsSystem.h"
#include "RigidBody2DComponent.h"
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

	entt::entity AddBox2D(
		Scene& scene,
		vec2 position,
		vec2 size,
		ERigidBodyType type,
		vec2 velocity = vec2(0.0f),
		f32 gravityScale = 1.0f,
		bool isTrigger = false)
	{
		auto& world = scene.GetRegistry();
		const auto entity = scene.CreateEntity().GetEntityHandle();
		auto& tr = world.emplace<TransformComponent>(entity);
		auto& wtr = world.emplace<WorldTransformComponent>(entity);
		(void)tr.SetLocalPosition(vec3(position, 0.0f));
		TransformSystem::UpdateRootWorld(tr, wtr);

		auto& col = world.emplace<Collider2DComponent>(entity);
		(void)col.SetShape(Box2DShape{ size });
		ColliderSettings settings = col.GetSettings();
		settings.IsTrigger = isTrigger;
		(void)col.SetSettings(settings);

		auto& rb = world.emplace<RigidBody2DComponent>(entity);
		rb.BodyType = type;
		rb.GravityScale = gravityScale;
		rb.LinearVelocity = velocity;
		return entity;
	}

	entt::entity AddCircle2D(
		Scene& scene,
		vec2 position,
		f32 radius,
		ERigidBodyType type,
		vec2 velocity = vec2(0.0f),
		f32 gravityScale = 1.0f)
	{
		auto& world = scene.GetRegistry();
		const auto entity = scene.CreateEntity().GetEntityHandle();
		auto& tr = world.emplace<TransformComponent>(entity);
		auto& wtr = world.emplace<WorldTransformComponent>(entity);
		(void)tr.SetLocalPosition(vec3(position, 0.0f));
		TransformSystem::UpdateRootWorld(tr, wtr);

		auto& col = world.emplace<Collider2DComponent>(entity);
		(void)col.SetShape(Circle2DShape{ radius });

		auto& rb = world.emplace<RigidBody2DComponent>(entity);
		rb.BodyType = type;
		rb.GravityScale = gravityScale;
		rb.LinearVelocity = velocity;
		return entity;
	}

	void Step(PhysicsSystem& system, Scene& scene, f32 dt)
	{
		system.OnFixedUpdate(scene.GetRegistry(), { &scene }, dt);
	}

	// 1) 2D 동적 강체 적층 안정성
	int CheckDynamicStack2D(PhysicsSystem& system)
	{
		SceneOwner scene(Scene::Create());
		if (!scene) return Fail("Scene creation failed for 2D stack.");
		scene->SetActive(true);

		AddBox2D(*scene, vec2(0.0f, -1.0f), vec2(40.0f, 2.0f), ERigidBodyType::Static, vec2(0.0f), 0.0f);

		std::vector<entt::entity> boxes;
		for (int col = 0; col < 4; ++col)
		{
			for (int row = 0; row < 5; ++row)
			{
				const f32 x = (static_cast<f32>(col) - 1.5f) * 1.4f;
				const f32 y = 0.51f + static_cast<f32>(row) * 1.02f;
				boxes.push_back(AddBox2D(*scene, vec2(x, y), vec2(1.0f, 1.0f), ERigidBodyType::Dynamic));
			}
		}

		constexpr f32 dt = 1.0f / 60.0f;
		for (int i = 0; i < 180; ++i)
			Step(system, *scene, dt);

		const auto& world = scene->GetRegistry();
		for (entt::entity e : boxes)
		{
			const auto& pos = world.get<TransformComponent>(e).position;
			const auto& vel = world.get<RigidBody2DComponent>(e).LinearVelocity;
			if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(vel.x) || !std::isfinite(vel.y))
				return Fail("2D dynamic stack produced NaN.");
			if (pos.y < 0.35f)
				return Fail("2D dynamic body tunneled into floor.");
			if (glm::length(vel) > 0.5f)
				return Fail("2D dynamic stack did not settle.");
		}

		std::cout << "[PASS] 2D 20-body dynamic stack settled cleanly.\n";
		return 0;
	}

	// 2) Box2D v3 Pre-Solve 필터 기반 One-Way Platform (아래->위 통과, 위->아래 착지, DropThrough)
	int CheckOneWayPlatform2D(PhysicsSystem& system)
	{
		SceneOwner scene(Scene::Create());
		if (!scene) return Fail("Scene creation failed for One-Way Platform test.");
		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		// 플랫폼 상단 y = 2.0 + 0.1 = 2.1
		const auto platform = scene->CreateEntity().GetEntityHandle();
		if (!PhysicsSystem::RegisterOneWayPlatform2D(*scene, platform, vec2(0.0f, 2.0f), vec2(5.0f, 0.1f)))
			return Fail("RegisterOneWayPlatform2D failed.");

		// 아래(y = 0.5)에서 위로 점프해 플랫폼을 통과해야 한다.
		const auto jumper = AddBox2D(*scene, vec2(0.0f, 0.5f), vec2(0.8f, 1.0f), ERigidBodyType::Dynamic, vec2(0.0f, 11.0f), 1.0f);
		world.get<RigidBody2DComponent>(jumper).FreezeRotation = true;

		constexpr f32 dt = 1.0f / 60.0f;
		f32 peakY = 0.0f;
		for (int i = 0; i < 40; ++i)
		{
			Step(system, *scene, dt);
			peakY = std::max(peakY, world.get<TransformComponent>(jumper).position.y);
		}
		if (peakY < 3.2f)
		{
			std::cerr << "One-way pass-through peakY=" << peakY << '\n';
			return Fail("Dynamic body was blocked from below by one-way platform.");
		}

		// 중력으로 낙하하여 플랫폼 윗면(y = 2.1 + 0.5 = 2.6)에 착지해야 한다.
		for (int i = 0; i < 120; ++i)
			Step(system, *scene, dt);

		const f32 landedY = world.get<TransformComponent>(jumper).position.y;
		const f32 landedVy = world.get<RigidBody2DComponent>(jumper).LinearVelocity.y;
		if (std::abs(landedY - 2.6f) > 0.08f || std::abs(landedVy) > 0.25f)
		{
			std::cerr << "One-way landing y=" << landedY << " vy=" << landedVy << '\n';
			return Fail("Dynamic body failed to land on one-way platform from above.");
		}

		// DropThrough 활성화 시 플랫폼을 통과해 아래로 내려가야 한다.
		auto& rb = world.get<RigidBody2DComponent>(jumper);
		rb.DropThroughOneWayPlatforms = true;
		rb.LinearVelocity.y = -2.0f;
		for (int i = 0; i < 30; ++i)
			Step(system, *scene, dt);

		const f32 droppedY = world.get<TransformComponent>(jumper).position.y;
		if (droppedY > 1.5f)
		{
			std::cerr << "One-way drop-through y=" << droppedY << '\n';
			return Fail("DropThroughOneWayPlatforms did not pass through one-way platform.");
		}

		std::cout << "[PASS] Box2D v3 One-Way Platform passed (peakY=" << peakY
			<< ", landedY=" << landedY << ", droppedY=" << droppedY << ")\n";
		return 0;
	}

	// 3) Tilemap 체인 충돌(b2CreateChain) + 2D Raycast + OverlapAABB + Sensor Trigger
	int CheckChainRaycastAndSensors2D(PhysicsSystem& system)
	{
		SceneOwner scene(Scene::Create());
		if (!scene) return Fail("Scene creation failed for Chain/Raycast/Sensor test.");
		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		// Box2D v3 체인 법선은 진행 방향의 오른쪽(+Y 위쪽을 향하려면 우->좌 순서)
		const auto chainEntity = scene->CreateEntity().GetEntityHandle();
		const std::vector<vec2> terrainChain = {
			vec2(10.0f, 0.0f),
			vec2(2.0f, 0.0f),
			vec2(0.0f, 1.0f),
			vec2(-10.0f, 1.0f)
		};
		if (!PhysicsSystem::RegisterChain2D(*scene, chainEntity, terrainChain, false, 0.6f, 0.0f))
			return Fail("RegisterChain2D failed.");

		const auto leftBall = AddCircle2D(*scene, vec2(-4.0f, 3.5f), 0.5f, ERigidBodyType::Dynamic);
		const auto rightBall = AddCircle2D(*scene, vec2(6.0f, 3.5f), 0.5f, ERigidBodyType::Dynamic);

		constexpr f32 dt = 1.0f / 60.0f;
		for (int i = 0; i < 120; ++i)
			Step(system, *scene, dt);

		const f32 leftY = world.get<TransformComponent>(leftBall).position.y;
		const f32 rightY = world.get<TransformComponent>(rightBall).position.y;
		if (std::abs(leftY - 1.5f) > 0.08f || std::abs(rightY - 0.5f) > 0.08f)
		{
			std::cerr << "Chain collision leftY=" << leftY << " rightY=" << rightY << '\n';
			return Fail("Dynamic circles did not rest on Box2D v3 tilemap chain.");
		}

		// 2D Raycast 검증 (체인 위에서 아래로 발사)
		SceneRaycastHit rayHit{};
		RaycastQuery rq{};
		rq.maxDistance = 10.0f;
		if (!PhysicsSystem::Raycast2D(*scene, vec2(-7.0f, 4.0f), vec2(0.0f, -1.0f), 10.0f, rayHit, rq) ||
			rayHit.Entity != chainEntity || std::abs(rayHit.Hit.distance - 3.0f) > 0.05f || rayHit.Hit.normal.y < 0.98f)
			return Fail("Raycast2D missed Box2D v3 chain.");

		// 2D AABB Overlap 검증
		OverlapQuery oq{};
		const auto overlaps = PhysicsSystem::OverlapAABB2D(*scene, vec2(-5.0f, 0.8f), vec2(-3.0f, 2.2f), oq);
		const bool foundLeftBall = std::find(overlaps.begin(), overlaps.end(), leftBall) != overlaps.end();
		if (!foundLeftBall)
			return Fail("OverlapAABB2D did not find dynamic circle.");

		// 2D Sensor Trigger Enter / Stay / Exit 검증
		const auto sensor = AddBox2D(*scene, vec2(0.0f, 6.0f), vec2(2.0f, 2.0f), ERigidBodyType::Static, vec2(0.0f), 0.0f, true);
		const auto mover = AddBox2D(*scene, vec2(-3.0f, 6.0f), vec2(1.0f, 1.0f), ERigidBodyType::Dynamic, vec2(6.0f, 0.0f), 0.0f, false);

		bool sawEnter = false;
		bool sawStay = false;
		bool sawExit = false;
		for (int i = 0; i < 90; ++i)
		{
			Step(system, *scene, dt);
			for (const auto& ev : PhysicsSystem::GetTriggerEvents2D(*scene))
			{
				const bool match = (ev.entityA == sensor && ev.entityB == mover) || (ev.entityA == mover && ev.entityB == sensor);
				if (!match) continue;
				if (ev.type == ETriggerEventType::Enter) sawEnter = true;
				else if (ev.type == ETriggerEventType::Stay) sawStay = true;
				else if (ev.type == ETriggerEventType::Exit) sawExit = true;
			}
		}

		if (!sawEnter || !sawStay || !sawExit)
		{
			std::cerr << "Sensor events enter=" << sawEnter << " stay=" << sawStay << " exit=" << sawExit << '\n';
			return Fail("2D sensor did not emit Enter -> Stay -> Exit events.");
		}

		std::cout << "[PASS] Tilemap chain + Raycast2D + OverlapAABB2D + Sensor triggers passed.\n";
		return 0;
	}

	// 4) 2D 일반 강체 충돌 이벤트 (Enter -> Stay -> Exit 및 CollisionCallbackComponent 디스패치)
	int CheckCollisionEvents2D(PhysicsSystem& system)
	{
		SceneOwner scene(Scene::Create());
		if (!scene) return Fail("Scene creation failed for 2D collision events.");
		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		const auto floor = AddBox2D(*scene, vec2(0.0f, -0.5f), vec2(10.0f, 1.0f), ERigidBodyType::Static, vec2(0.0f), 0.0f);
		const auto box = AddBox2D(*scene, vec2(0.0f, 1.2f), vec2(1.0f, 1.0f), ERigidBodyType::Dynamic);

		bool cbEnter = false;
		bool cbStay = false;
		bool cbExit = false;
		auto& cb = world.emplace<CollisionCallbackComponent>(box);
		cb.SetOnCollisionEnter([&](entt::entity, entt::entity other, const CollisionEvent&) { if (other == floor) cbEnter = true; });
		cb.SetOnCollisionStay([&](entt::entity, entt::entity other, const CollisionEvent&) { if (other == floor) cbStay = true; });
		cb.SetOnCollisionExit([&](entt::entity, entt::entity other, const CollisionEvent&) { if (other == floor) cbExit = true; });

		constexpr f32 dt = 1.0f / 60.0f;
		bool qEnter = false;
		bool qStay = false;
		for (int i = 0; i < 60; ++i)
		{
			Step(system, *scene, dt);
			for (const auto& ev : PhysicsSystem::GetCollisionEvents2D(*scene))
			{
				if ((ev.entityA == floor && ev.entityB == box) || (ev.entityA == box && ev.entityB == floor))
				{
					if (ev.type == ECollisionEventType::Enter) qEnter = true;
					else if (ev.type == ECollisionEventType::Stay) qStay = true;
				}
			}
		}

		// 위쪽으로 강제 분리 후 Exit 발생 확인
		(void)world.get<TransformComponent>(box).SetLocalPosition(vec3(0.0f, 5.0f, 0.0f));
		TransformSystem::UpdateRootWorld(world.get<TransformComponent>(box), world.get<WorldTransformComponent>(box));
		world.get<RigidBody2DComponent>(box).LinearVelocity = vec2(0.0f, 2.0f);
		Step(system, *scene, dt);

		bool qExit = false;
		for (const auto& ev : PhysicsSystem::GetCollisionEvents2D(*scene))
		{
			if (((ev.entityA == floor && ev.entityB == box) || (ev.entityA == box && ev.entityB == floor)) &&
				ev.type == ECollisionEventType::Exit)
			{
				qExit = true;
			}
		}

		if (!cbEnter || !cbStay || !cbExit || !qEnter || !qStay || !qExit)
			return Fail("2D rigid-body collision did not dispatch Enter -> Stay -> Exit.");

		std::cout << "[PASS] 2D rigid-body CollisionEvent Enter -> Stay -> Exit passed.\n";
		return 0;
	}
}

int main()
{
	std::unique_ptr<PhysicsSystem, ReleaseObject> system(PhysicsSystem::Create());
	if (!system)
		return Fail("PhysicsSystem creation failed.");

	if (const int r = CheckDynamicStack2D(*system); r != 0)
		return r;
	if (const int r = CheckOneWayPlatform2D(*system); r != 0)
		return r;
	if (const int r = CheckChainRaycastAndSensors2D(*system); r != 0)
		return r;
	if (const int r = CheckCollisionEvents2D(*system); r != 0)
		return r;

	std::cout << "PhysicsBox2DCheck: ALL PASSED.\n";
	return 0;
}
