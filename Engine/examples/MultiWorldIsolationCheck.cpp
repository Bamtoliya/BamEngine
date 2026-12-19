#include "Entity.h"
#include "JobSystem.h"
#include "Scene.h"
#include "System.h"
#include "SystemManager.h"
#include "TransformSystem.h"
#include "World.h"
#include "WorldComponents.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

namespace
{
	void Require(bool condition, const char* message)
	{
		if (!condition)
		{
			std::fprintf(stderr, "[MultiWorldIsolationCheck] FAILED: %s\n", message);
			std::exit(1);
		}
	}

	struct WorldTag
	{
		Engine::uint64 WorldId = 0;
		Engine::f32 Speed = 1.0f;
	};

	struct VelocityComponent
	{
		Engine::vec3 Linear{ 0.0f };
	};

	class GameplayMotionSystem final : public Engine::ISystem
	{
	public:
		static GameplayMotionSystem* Create() { return new GameplayMotionSystem(); }
		void Free() override {}

		Engine::uint8 GetExecutionPhases() const override
		{
			return static_cast<Engine::uint8>(Engine::ESystemPhase::Gameplay);
		}

		void OnFixedUpdate(entt::registry&, const std::vector<Engine::Scene*>& activeScenes, Engine::f32 dt) override
		{
			++FixedCount;
			for (Engine::Scene* scene : activeScenes)
			{
				if (!scene || scene->IsPaused()) continue;
				auto& world = scene->GetRegistry();
				for (auto [entity, transform, velocity] : world.view<Engine::TransformComponent, VelocityComponent>().each())
				{
					transform.position += velocity.Linear * dt;
				}
			}
		}

		void OnUpdate(entt::registry&, const std::vector<Engine::Scene*>&, Engine::f32 dt) override
		{
			++UpdateCount;
			AccumulatedUpdateDt += dt;
			if (!Engine::SystemManager::IsGameplayUpdateAllowed())
				SawDisallowedGameplay = true;
		}

		int FixedCount = 0;
		int UpdateCount = 0;
		double AccumulatedUpdateDt = 0.0;
		bool SawDisallowedGameplay = false;
	};

	class PresentationProbeSystem final : public Engine::ISystem
	{
	public:
		static PresentationProbeSystem* Create() { return new PresentationProbeSystem(); }
		void Free() override {}

		Engine::uint8 GetExecutionPhases() const override
		{
			return static_cast<Engine::uint8>(Engine::ESystemPhase::Presentation);
		}

		void OnUpdate(entt::registry&, const std::vector<Engine::Scene*>&, Engine::f32) override
		{
			++UpdateCount;
			const bool allowed = Engine::SystemManager::IsGameplayUpdateAllowed();
			if (allowed) ++ObservedGameplayAllowedCount;
			else ++ObservedGameplayDisallowedCount;
		}

		int UpdateCount = 0;
		int ObservedGameplayAllowedCount = 0;
		int ObservedGameplayDisallowedCount = 0;
	};
}

int main()
{
	using namespace Engine;

	// 1. 3-world isolation with host-injected phase masks (presentation-only vs full gameplay vs paused)
	{
		const uint8 kPresentationOnly = static_cast<uint8>(ESystemPhase::Presentation);
		const uint8 kAllPhases = static_cast<uint8>(ESystemPhase::All);

		World presentationWorld(L"PresentationWorld", kPresentationOnly);
		World gameplayWorld(L"GameplayWorld", kAllPhases);
		World pausedWorld(L"PausedWorld", kPresentationOnly);

		Require(presentationWorld.GetId() != gameplayWorld.GetId() && gameplayWorld.GetId() != pausedWorld.GetId(),
			"Each World must have a unique ID.");
		Require(!presentationWorld.IsGameplayPhaseEnabled() && gameplayWorld.IsGameplayPhaseEnabled() && !pausedWorld.IsGameplayPhaseEnabled(),
			"World phase masks must classify gameplay vs presentation correctly.");

		presentationWorld.GetContext().emplace<WorldTag>(presentationWorld.GetId(), 1.0f);
		gameplayWorld.GetContext().emplace<WorldTag>(gameplayWorld.GetId(), 2.0f);
		pausedWorld.GetContext().emplace<WorldTag>(pausedWorld.GetId(), 0.5f);

		Require(presentationWorld.GetContext().get<WorldTag>().WorldId == presentationWorld.GetId(), "Presentation context isolated.");
		Require(gameplayWorld.GetContext().get<WorldTag>().WorldId == gameplayWorld.GetId(), "Gameplay context isolated.");
		Require(pausedWorld.GetContext().get<WorldTag>().WorldId == pausedWorld.GetId(), "Paused context isolated.");

		Scene* editorScene = presentationWorld.CreateScene(L"SceneA");
		Scene* pieScene = gameplayWorld.CreateScene(L"SceneB");
		Scene* previewScene = pausedWorld.CreateScene(L"SceneC");
		Require(editorScene && pieScene && previewScene, "All three worlds must create independent scenes.");
		Require(editorScene->GetSceneHandle() != pieScene->GetSceneHandle(), "SceneHandles must be distinct across worlds.");

		auto* editorMotion = presentationWorld.AddSystem<GameplayMotionSystem>();
		auto* editorProbe = presentationWorld.AddSystem<PresentationProbeSystem>();
		auto* editorTransform = presentationWorld.AddSystem<TransformSystem>();
		auto* pieMotion = gameplayWorld.AddSystem<GameplayMotionSystem>();
		auto* pieProbe = gameplayWorld.AddSystem<PresentationProbeSystem>();
		auto* pieTransform = gameplayWorld.AddSystem<TransformSystem>();
		auto* previewMotion = pausedWorld.AddSystem<GameplayMotionSystem>();
		auto* previewProbe = pausedWorld.AddSystem<PresentationProbeSystem>();
		Require(editorMotion && editorProbe && editorTransform && pieMotion && pieProbe && pieTransform && previewMotion && previewProbe,
			"Independent system instances must be created per World.");
		presentationWorld.InitializeSystems();
		gameplayWorld.InitializeSystems();
		pausedWorld.InitializeSystems();

		const auto spawnMover = [](Scene& scene, const vec3& velocity) -> EntityHandle
		{
			const EntityHandle e = scene.CreateEntity();
			e.AddComponent<FlagComponent>();
			e.AddComponent<HierarchyComponent>();
			e.AddComponent<TransformComponent>();
			e.AddComponent<WorldTransformComponent>();
			e.AddComponent<VelocityComponent>(velocity);
			return e;
		};

		const EntityHandle editorEnt = spawnMover(*editorScene, vec3(10.0f, 0.0f, 0.0f));
		const EntityHandle pieEnt = spawnMover(*pieScene, vec3(10.0f, 0.0f, 0.0f));
		const EntityHandle previewEnt = spawnMover(*previewScene, vec3(10.0f, 0.0f, 0.0f));

		// Cross-world ownership safety
		Require(!editorScene->IsValidEntity(pieEnt), "SceneA must reject SceneB entity handle.");
		Require(!editorScene->DestroyEntity(pieEnt), "SceneA must refuse destroying SceneB entity.");
		Require(pieEnt.IsValid(), "SceneB entity must remain valid after cross-world destroy attempt.");

		// Independent time scales & pause states
		Require(gameplayWorld.SetFixedStep(0.02f), "SetFixedStep must succeed.");
		Require(gameplayWorld.SetTimeScale(2.0f), "SetTimeScale must succeed.");
		Require(presentationWorld.SetFixedStep(0.02f), "Presentation SetFixedStep must succeed.");
		pausedWorld.SetPaused(true);

		for (int i = 0; i < 10; ++i)
		{
			presentationWorld.Tick(0.02f);
			gameplayWorld.Tick(0.02f);
			pausedWorld.Tick(0.02f);
		}

		// Presentation-only world: gameplay must NOT run
		Require(editorMotion->FixedCount == 0 && editorMotion->UpdateCount == 0,
			"Presentation-only world must not execute Gameplay phase systems.");
		Require(editorProbe->UpdateCount == 10 && editorProbe->ObservedGameplayDisallowedCount == 10 &&
			editorProbe->ObservedGameplayAllowedCount == 0,
			"Presentation-only world must run Presentation phase with Gameplay disallowed.");
		Require(std::abs(editorEnt.GetComponent<TransformComponent>().position.x) < 1.0e-5f,
			"Presentation-only entity must not move during Presentation-only ticks.");

		// Gameplay world (All phases, 2.0x time scale => 0.04s per tick => 2 fixed steps/tick => 20 fixed steps total)
		Require(pieMotion->FixedCount == 20 && pieMotion->UpdateCount == 10 && !pieMotion->SawDisallowedGameplay,
			"Gameplay world must execute Gameplay fixed + update phases at its own 2x time scale.");
		Require(pieProbe->UpdateCount == 10 && pieProbe->ObservedGameplayAllowedCount == 10,
			"Gameplay world must report Gameplay allowed during its Update.");
		const f32 expectedPieX = 10.0f * 0.02f * 20.0f; // 4.0f
		const f32 actualPieX = pieEnt.GetComponent<WorldTransformComponent>().worldMatrix[3][0];
		Require(std::abs(actualPieX - expectedPieX) < 1.0e-3f,
			"Gameplay entity world transform must reflect 20 fixed steps.");

		// Paused presentation world
		Require(previewMotion->FixedCount == 0 && previewMotion->UpdateCount == 0,
			"Paused world must not run gameplay.");
		Require(pausedWorld.GetTime().TotalTime == 0.0 && pausedWorld.GetTime().TickCount == 0,
			"Paused world must not advance TotalTime or TickCount.");
		Require(previewProbe->UpdateCount == 10, "Paused world still runs Presentation updates with dt=0.");

		// Shutting down Gameplay world must NOT disturb the other two worlds
		gameplayWorld.Shutdown();
		Require(!pieEnt.IsValid() && pieEnt.GetScene() == nullptr, "Gameplay entity handle must invalidate on shutdown.");
		Require(editorEnt.IsValid() && previewEnt.IsValid(), "Other world entities must survive gameplay world shutdown.");
	}

	// 2. Concurrent multi-world create / JobSystem::ParallelFor tick / concurrent destroy stress
	{
		JobSystem::Get().Initialize();

		constexpr uint32 kWorldCount = 8;
		constexpr uint32 kEntitiesPerWorld = 32;
		constexpr int kTicks = 60;
		constexpr f32 kFixedStep = 1.0f / 64.0f;

		struct ParallelWorldSlot
		{
			std::unique_ptr<World> world;
			std::vector<EntityHandle> roots;
			std::vector<EntityHandle> children;
			GameplayMotionSystem* motion = nullptr;
			PresentationProbeSystem* probe = nullptr;
			bool expectGameplay = false;
			f32 timeScale = 1.0f;
		};

		std::vector<ParallelWorldSlot> slots(kWorldCount);

		// Parallel creation
		JobSystem::Get().ParallelFor(kWorldCount, 1u, [&](uint32 idx)
		{
			auto& slot = slots[idx];
			slot.expectGameplay = (idx % 2 == 0);
			slot.timeScale = slot.expectGameplay ? (1.0f + 0.5f * static_cast<f32>(idx / 2)) : 1.0f;
			const uint8 phaseMask = slot.expectGameplay
				? static_cast<uint8>(ESystemPhase::All)
				: static_cast<uint8>(ESystemPhase::Presentation);

			slot.world = std::make_unique<World>(L"ParallelWorld_" + std::to_wstring(idx), phaseMask);
			slot.world->SetFixedStep(kFixedStep);
			slot.world->SetTimeScale(slot.timeScale);

			Scene* scene = slot.world->CreateScene(L"Scene_" + std::to_wstring(idx));
			Require(scene != nullptr, "Parallel world scene creation failed.");

			slot.motion = slot.world->AddSystem<GameplayMotionSystem>();
			slot.probe = slot.world->AddSystem<PresentationProbeSystem>();
			auto* transformSys = slot.world->AddSystem<TransformSystem>();
			Require(slot.motion && slot.probe && transformSys, "Parallel world system creation failed.");
			slot.world->InitializeSystems();

			slot.roots.reserve(kEntitiesPerWorld);
			slot.children.reserve(kEntitiesPerWorld);
			for (uint32 e = 0; e < kEntitiesPerWorld; ++e)
			{
				const EntityHandle root = scene->CreateEntity();
				root.AddComponent<FlagComponent>();
				root.AddComponent<HierarchyComponent>();
				auto& rootTr = root.AddComponent<TransformComponent>();
				rootTr.position = vec3(static_cast<f32>(e), 0.0f, 0.0f);
				root.AddComponent<WorldTransformComponent>();
				root.AddComponent<VelocityComponent>(vec3(1.0f, 0.0f, 0.0f));

				const EntityHandle child = scene->CreateEntity();
				child.AddComponent<FlagComponent>();
				child.AddComponent<HierarchyComponent>();
				auto& childTr = child.AddComponent<TransformComponent>();
				childTr.position = vec3(static_cast<f32>(e), 2.0f, 0.0f);
				child.AddComponent<WorldTransformComponent>();
				Require(scene->ReparentEntity(child, root) == EntityReparentResult::Success,
					"Parallel world ReparentEntity failed.");

				slot.roots.push_back(root);
				slot.children.push_back(child);
			}
		});

		// Parallel ticking across worker threads
		JobSystem::Get().ParallelFor(kWorldCount, 1u, [&](uint32 idx)
		{
			auto& slot = slots[idx];
			for (int tick = 0; tick < kTicks; ++tick)
			{
				slot.world->Tick(kFixedStep);
			}
		});

		// Deterministic verification per world
		for (uint32 idx = 0; idx < kWorldCount; ++idx)
		{
			const auto& slot = slots[idx];
			Require(slot.probe->UpdateCount == kTicks, "Presentation probe must run every tick.");

			if (slot.expectGameplay)
			{
				const int expectedFixed = static_cast<int>(std::llround(static_cast<double>(kTicks) * static_cast<double>(slot.timeScale)));
				Require(slot.motion->FixedCount == expectedFixed, "Simulation world fixed step count mismatch.");
				Require(slot.motion->UpdateCount == kTicks && !slot.motion->SawDisallowedGameplay,
					"Simulation world must run Gameplay updates with Gameplay allowed.");
				Require(slot.probe->ObservedGameplayAllowedCount == kTicks && slot.probe->ObservedGameplayDisallowedCount == 0,
					"Thread-local phase mask leaked into Simulation world.");

				const f32 deltaX = static_cast<f32>(expectedFixed) * kFixedStep;
				for (uint32 e = 0; e < kEntitiesPerWorld; ++e)
				{
					const f32 rootWorldX = slot.roots[e].GetComponent<WorldTransformComponent>().worldMatrix[3][0];
					const f32 childWorldX = slot.children[e].GetComponent<WorldTransformComponent>().worldMatrix[3][0];
					const f32 childWorldY = slot.children[e].GetComponent<WorldTransformComponent>().worldMatrix[3][1];
					const f32 expectedX = static_cast<f32>(e) + deltaX;
					Require(std::abs(rootWorldX - expectedX) < 1.0e-3f, "Parallel simulation root world transform mismatch.");
					Require(std::abs(childWorldX - expectedX) < 1.0e-3f && std::abs(childWorldY - 2.0f) < 1.0e-3f,
						"Parallel simulation child world transform mismatch.");
				}
			}
			else
			{
				Require(slot.motion->FixedCount == 0 && slot.motion->UpdateCount == 0,
					"Preview world must never execute Gameplay systems during parallel tick.");
				Require(slot.probe->ObservedGameplayDisallowedCount == kTicks && slot.probe->ObservedGameplayAllowedCount == 0,
					"Thread-local phase mask leaked from Simulation world into Preview world.");
				for (uint32 e = 0; e < kEntitiesPerWorld; ++e)
				{
					const f32 rootWorldX = slot.roots[e].GetComponent<WorldTransformComponent>().worldMatrix[3][0];
					Require(std::abs(rootWorldX - static_cast<f32>(e)) < 1.0e-3f,
						"Preview world root transform must remain untouched.");
				}
			}
		}

		// Snapshot handles, then destroy all 8 worlds concurrently across workers
		std::vector<EntityHandle> allHandles;
		allHandles.reserve(kWorldCount * kEntitiesPerWorld * 2);
		for (const auto& slot : slots)
		{
			allHandles.insert(allHandles.end(), slot.roots.begin(), slot.roots.end());
			allHandles.insert(allHandles.end(), slot.children.begin(), slot.children.end());
		}

		JobSystem::Get().ParallelFor(kWorldCount, 1u, [&](uint32 idx)
		{
			slots[idx].world.reset();
		});

		for (const EntityHandle h : allHandles)
		{
			Require(!h.IsValid() && h.GetScene() == nullptr,
				"All handles from concurrently destroyed worlds must be safely invalidated.");
		}

		JobSystem::Get().Shutdown();
	}

	std::printf("[MultiWorldIsolationCheck] PASS (3-role isolation + 8-world parallel tick/destroy verified)\n");
	return 0;
}
