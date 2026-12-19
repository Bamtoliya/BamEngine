#include "Entity.h"
#include "Scene.h"
#include <array>
#include <atomic>
#include <mutex>
#include <vector>

BEGIN(Engine)

namespace
{
	constexpr std::uint32_t MaxSceneSlots = 4096;

	struct SceneSlot
	{
		std::atomic<std::uint32_t> generation{ 1 };
		std::atomic<Scene*> scene{ nullptr };
	};

	struct SceneSlotTable
	{
		std::array<SceneSlot, MaxSceneSlots> slots{};
		std::mutex writeMutex;
		std::vector<std::uint32_t> freeIndices;
		std::uint32_t nextIndex = 1; // 0 is reserved for invalid handle

		SceneHandle Register(Scene* scene) noexcept
		{
			if (!scene) return {};
			std::lock_guard<std::mutex> lock(writeMutex);

			std::uint32_t slotIndex = 0;
			if (!freeIndices.empty())
			{
				slotIndex = freeIndices.back();
				freeIndices.pop_back();
			}
			else
			{
				if (nextIndex >= MaxSceneSlots)
					return {};
				slotIndex = nextIndex++;
			}

			auto& slot = slots[slotIndex];
			std::uint32_t nextGen = slot.generation.load(std::memory_order_relaxed) + 1;
			if (nextGen == 0) nextGen = 1;

			slot.scene.store(scene, std::memory_order_relaxed);
			slot.generation.store(nextGen, std::memory_order_release);
			return SceneHandle{ slotIndex, nextGen };
		}

		void Unregister(SceneHandle handle) noexcept
		{
			if (handle.index == 0 || handle.index >= MaxSceneSlots || handle.generation == 0)
				return;

			std::lock_guard<std::mutex> lock(writeMutex);
			auto& slot = slots[handle.index];
			if (slot.generation.load(std::memory_order_relaxed) != handle.generation)
				return;

			std::uint32_t invalidatedGen = handle.generation + 1;
			if (invalidatedGen == 0) invalidatedGen = 1;

			slot.generation.store(invalidatedGen, std::memory_order_release);
			slot.scene.store(nullptr, std::memory_order_release);
			freeIndices.push_back(handle.index);
		}

		Scene* Resolve(SceneHandle handle) const noexcept
		{
			if (handle.index == 0 || handle.index >= MaxSceneSlots || handle.generation == 0)
				return nullptr;

			const auto& slot = slots[handle.index];
			if (slot.generation.load(std::memory_order_acquire) != handle.generation)
				return nullptr;

			Scene* ptr = slot.scene.load(std::memory_order_acquire);
			if (slot.generation.load(std::memory_order_acquire) != handle.generation)
				return nullptr;

			return ptr;
		}
	};

	SceneSlotTable& GetSceneSlotTable() noexcept
	{
		static SceneSlotTable table;
		return table;
	}
}

namespace SceneHandleRegistry
{
	SceneHandle RegisterScene(Scene* scene) noexcept
	{
		return GetSceneSlotTable().Register(scene);
	}

	void UnregisterScene(SceneHandle handle) noexcept
	{
		GetSceneSlotTable().Unregister(handle);
	}

	Scene* ResolveScene(SceneHandle handle) noexcept
	{
		return GetSceneSlotTable().Resolve(handle);
	}
}

Entity::Entity(entt::entity handle, Scene* scene) noexcept
	: m_EntityHandle(handle)
	, m_SceneHandle(scene ? scene->GetSceneHandle() : SceneHandle{})
{
}

Scene* Entity::GetScene() const noexcept
{
	return SceneHandleRegistry::ResolveScene(m_SceneHandle);
}

bool Entity::IsValid() const noexcept
{
	if (m_EntityHandle == entt::null || m_SceneHandle.IsNull())
		return false;

	const Scene* scene = SceneHandleRegistry::ResolveScene(m_SceneHandle);
	return scene != nullptr && scene->IsValidEntity(m_EntityHandle);
}

END
