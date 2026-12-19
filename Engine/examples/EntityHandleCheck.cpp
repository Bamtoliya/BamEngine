#include "Entity.h"
#include "Scene.h"
#include "WorldComponents.h"
#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	void Require(bool condition, const char* message)
	{
		if (!condition)
		{
			std::fprintf(stderr, "[EntityHandleCheck] FAILED: %s\n", message);
			std::exit(1);
		}
	}

	struct TestTag
	{
		int value = 0;
	};
}

int main()
{
	using Engine::Entity;
	using Engine::EntityHandle;
	using Engine::Scene;

	// 1. Value-type layout and trivial copyability guarantees
	static_assert(sizeof(EntityHandle) <= 16, "EntityHandle must be <= 16 bytes.");
	static_assert(std::is_trivially_copyable_v<EntityHandle>, "EntityHandle must be trivially copyable.");
	static_assert(std::is_trivially_destructible_v<EntityHandle>, "EntityHandle must be trivially destructible.");
	static_assert(std::is_same_v<Entity, EntityHandle>, "Entity and EntityHandle must be the same value type.");

	// 2. Null / default handle checks
	{
		constexpr EntityHandle nullDefault{};
		constexpr EntityHandle nullExplicit = EntityHandle::Null();
		Require(nullDefault == nullExplicit, "Null handles must compare equal.");
		Require(nullDefault.IsNull(), "Default EntityHandle must be null.");
		Require(!nullDefault.IsValid(), "Default EntityHandle must not be valid.");
		Require(!bool(nullDefault), "Default EntityHandle bool conversion must be false.");
		Require(nullDefault.GetScene() == nullptr, "Default EntityHandle scene must be nullptr.");
		Require(nullDefault.GetEntityHandle() == entt::null, "Default EntityHandle entt handle must be entt::null.");
	}

	// 3. Create, find, component access, hash/map support
	{
		Scene* scene = Scene::Create();
		Require(scene != nullptr, "Scene::Create must succeed.");
		Require(!scene->GetSceneHandle().IsNull(), "Live Scene must have a valid SceneHandle.");

		const EntityHandle a = scene->CreateEntity();
		const EntityHandle b = scene->CreateEntity();
		Require(a.IsValid() && b.IsValid(), "Created entities must be valid.");
		Require(a != b, "Distinct entities must not compare equal.");
		Require(a.GetScene() == scene && b.GetScene() == scene, "Entity::GetScene must resolve owning Scene.");

		const EntityHandle aCopy = a;
		Require(aCopy == a && aCopy.IsValid(), "Copied EntityHandle must remain equal and valid.");
		Require(scene->FindEntity(a.GetEntityHandle()) == a, "FindEntity must return matching EntityHandle.");
		const auto idA = a.GetComponent<Engine::IDComponent>().id;
		Require(scene->FindEntityById(idA) == a, "FindEntityById must return matching EntityHandle.");

		a.AddComponent<TestTag>(42);
		Require(a.HasComponent<TestTag>(), "HasComponent must return true after AddComponent.");
		Require(a.GetComponent<TestTag>().value == 42, "GetComponent must return added component.");
		Require(a.TryGetComponent<TestTag>() != nullptr && a.TryGetComponent<TestTag>()->value == 42,
			"TryGetComponent must return pointer to component.");
		a.RemoveComponent<TestTag>();
		Require(!a.HasComponent<TestTag>() && a.TryGetComponent<TestTag>() == nullptr,
			"RemoveComponent must remove component.");

		std::unordered_set<EntityHandle> set{ a, b, aCopy };
		Require(set.size() == 2 && set.contains(a) && set.contains(b), "std::hash<EntityHandle> must work in unordered_set.");
		std::unordered_map<EntityHandle, int> map;
		map[a] = 10;
		map[b] = 20;
		Require(map[aCopy] == 10 && map[b] == 20, "std::hash<EntityHandle> must work in unordered_map.");

		// 4. Stale entity invalidation via EnTT version even when slot index is recycled
		Require(scene->DestroyEntity(a), "DestroyEntity must succeed for live entity.");
		Require(!a.IsValid() && !aCopy.IsValid(), "Destroyed EntityHandle and its copies must become invalid.");
		Require(!a.IsNull(), "Stale handle retains non-null fields until cleared, while IsValid() is false.");
		Require(!scene->DestroyEntity(a), "Second DestroyEntity on stale handle must return false.");

		std::vector<EntityHandle> recycled;
		recycled.reserve(64);
		for (int i = 0; i < 64; ++i)
			recycled.push_back(scene->CreateEntity());

		Require(!a.IsValid() && !aCopy.IsValid(), "Stale EntityHandle must stay invalid after EnTT slot recycling.");
		for (const EntityHandle fresh : recycled)
		{
			Require(fresh.IsValid(), "Newly created entity must be valid.");
			Require(fresh != a, "Recycled entity must have a different EnTT version and never equal stale handle.");
		}

		// ClearEntities invalidation
		scene->ClearEntities();
		Require(!b.IsValid(), "ClearEntities must invalidate surviving handles.");
		for (const EntityHandle fresh : recycled)
			Require(!fresh.IsValid(), "ClearEntities must invalidate all entities.");

		const EntityHandle postClear = scene->CreateEntity();
		Require(postClear.IsValid() && postClear != b, "Post-clear entity must be valid and distinct from cleared handles.");

		// 5. Raw registry.create() without IDComponent must be rejected by Scene::IsValidEntity / FindEntity
		const entt::entity raw = scene->GetRegistry().create();
		Require(!scene->IsValidEntity(raw), "Raw registry.create() without IDComponent must not be valid Scene entity.");
		Require(scene->FindEntity(raw).IsNull(), "FindEntity on raw unregistered entity must return Null.");

		Safe_Release(scene);
	}

	// 6. Scene destruction UAF safety via SceneHandle generation
	{
		Scene* sceneA = Scene::Create();
		Require(sceneA != nullptr, "SceneA creation must succeed.");
		const Engine::SceneHandle handleA = sceneA->GetSceneHandle();
		const EntityHandle entA = sceneA->CreateEntity();
		Require(entA.IsValid() && entA.GetScene() == sceneA, "entA must resolve sceneA while alive.");

		Safe_Release(sceneA);

		Require(!entA.IsValid(), "EntityHandle must become invalid immediately after owning Scene is released.");
		Require(entA.GetScene() == nullptr, "EntityHandle::GetScene must return nullptr after Scene release.");

		// Recreate scene immediately to exercise SceneSlotTable index reuse with incremented generation
		Scene* sceneB = Scene::Create();
		Require(sceneB != nullptr, "SceneB creation must succeed.");
		const Engine::SceneHandle handleB = sceneB->GetSceneHandle();
		Require(handleA != handleB, "Recycled Scene slot must have a different generation.");

		const EntityHandle entB = sceneB->CreateEntity();
		Require(entB.IsValid() && entB.GetScene() == sceneB, "entB must be valid in sceneB.");
		Require(!entA.IsValid() && entA.GetScene() == nullptr,
			"Stale entA from destroyed sceneA must NOT alias entB in recycled sceneB.");
		Require(entA != entB, "Stale entA must never compare equal to entB.");
		Require(!sceneB->DestroyEntity(entA), "sceneB must reject DestroyEntity for handle owned by destroyed sceneA.");

		Safe_Release(sceneB);
		Require(!entB.IsValid() && entB.GetScene() == nullptr, "entB must become invalid after sceneB release.");
	}

	// 7. 10,000 entity bulk create/destroy stress test (zero heap Entity wrappers)
	{
		Scene* scene = Scene::Create();
		Require(scene != nullptr, "Stress test Scene creation must succeed.");

		constexpr std::size_t kCount = 10000;
		std::vector<EntityHandle> entities;
		entities.reserve(kCount);
		for (std::size_t i = 0; i < kCount; ++i)
			entities.push_back(scene->CreateEntity());

		for (const EntityHandle e : entities)
			Require(e.IsValid(), "All 10K created entities must be valid.");

		for (std::size_t i = 0; i < kCount; i += 2)
			Require(scene->DestroyEntity(entities[i]), "Even-indexed entity destroy must succeed.");

		for (std::size_t i = 0; i < kCount; ++i)
		{
			if (i % 2 == 0)
				Require(!entities[i].IsValid(), "Destroyed even-indexed entity must be invalid.");
			else
				Require(entities[i].IsValid(), "Surviving odd-indexed entity must remain valid.");
		}

		scene->ClearEntities();
		for (const EntityHandle e : entities)
			Require(!e.IsValid(), "All 10K entities must be invalid after ClearEntities.");

		Safe_Release(scene);
	}

	std::printf("[EntityHandleCheck] PASS (sizeof(EntityHandle)=%zu, trivially_copyable=true)\n",
		sizeof(EntityHandle));
	return 0;
}
