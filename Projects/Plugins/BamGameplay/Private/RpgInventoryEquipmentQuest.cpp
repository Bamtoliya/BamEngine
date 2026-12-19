#include "RpgInventoryEquipmentQuest.h"

#include <archive/JsonArchive.h>

#include <algorithm>
#include <limits>
#include <unordered_set>
#include <utility>

namespace Engine
{
	namespace RpgDetail
	{
		static std::vector<std::string> ExtractSortedTagNames(const GameplayTagContainer& container)
		{
			std::vector<std::string> names;
			const auto tags = container.GetTags();
			names.reserve(tags.size());
			for (const auto& tag : tags)
			{
				if (tag.IsValid())
				{
					names.push_back(tag.ToString());
				}
			}
			std::sort(names.begin(), names.end());
			return names;
		}

		static bool AreTagContainersEqual(const GameplayTagContainer& a, const GameplayTagContainer& b) noexcept
		{
			if (a.Size() != b.Size())
			{
				return false;
			}
			if (a.IsEmpty())
			{
				return true;
			}
			return ExtractSortedTagNames(a) == ExtractSortedTagNames(b);
		}

		static void MergeTagsInto(GameplayTagContainer& destination, const GameplayTagContainer& source)
		{
			const auto tags = source.GetTags();
			for (const auto& tag : tags)
			{
				if (tag.IsValid())
				{
					destination.AddTag(tag);
				}
			}
		}

		static archive::ArchiveResult WriteTagContainer(archive::IArchive& ar, std::string_view key,
			const GameplayTagContainer& container)
		{
			const std::vector<std::string> names = ExtractSortedTagNames(container);
			return ar.WriteArray(key, names);
		}

		static archive::ArchiveResult ReadTagContainer(const archive::IArchive& ar, std::string_view key,
			GameplayTagContainer& outContainer)
		{
			std::vector<std::string> names;
			if (const auto res = ar.ReadArray(key, names); !res)
			{
				return res;
			}

			GameplayTagContainer parsed;
			auto& registry = GameplayTagRegistry::Get();
			for (const auto& name : names)
			{
				if (!GameplayTagRegistry::IsValidTagName(name))
				{
					return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
				}
				const GameplayTag tag = registry.RegisterTag(name);
				if (!tag.IsValid())
				{
					return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
				}
				parsed.AddTag(tag);
			}

			outContainer = std::move(parsed);
			return {};
		}

		static archive::ArchiveResult WriteItemInstanceFields(archive::IArchive& ar, const ItemInstance& item)
		{
			if (const auto r = ar.Write("InstanceId", item.instanceId); !r) return r;
			if (const auto r = ar.Write("DefinitionId", item.definitionId); !r) return r;
			if (const auto r = ar.Write("Count", item.count); !r) return r;
			return WriteTagContainer(ar, "InstanceTags", item.instanceTags);
		}

		static archive::ArchiveResult ReadItemInstanceFields(const archive::IArchive& ar, ItemInstance& outItem)
		{
			ItemInstance candidate{};
			if (const auto r = ar.Read("InstanceId", candidate.instanceId); !r) return r;
			if (const auto r = ar.Read("DefinitionId", candidate.definitionId); !r) return r;
			if (const auto r = ar.Read("Count", candidate.count); !r) return r;
			if (const auto r = ReadTagContainer(ar, "InstanceTags", candidate.instanceTags); !r) return r;

			if (candidate.instanceId == 0 || candidate.definitionId.empty() || candidate.count == 0)
			{
				return { archive::ArchiveErrorCode::InvalidValue, "ItemInstance" };
			}

			outItem = std::move(candidate);
			return {};
		}

		struct SerializedInventorySlot
		{
			uint64 slotIndex = 0;
			ItemInstance item;
		};

		struct SerializedEquippedEntry
		{
			EquipmentSlotType slot = EquipmentSlotType::Weapon;
			ItemInstance item;
		};

		struct SerializedSlotCondition
		{
			EquipmentSlotType slot = EquipmentSlotType::Weapon;
			GameplayTagQuery query;
		};
	}

	// ── Enum 문자열 변환 ──

	std::string_view EquipmentSlotToString(EquipmentSlotType slot) noexcept
	{
		switch (slot)
		{
		case EquipmentSlotType::Weapon:    return "Weapon";
		case EquipmentSlotType::OffHand:   return "OffHand";
		case EquipmentSlotType::Helmet:    return "Helmet";
		case EquipmentSlotType::Armor:     return "Armor";
		case EquipmentSlotType::Accessory: return "Accessory";
		}
		return "Weapon";
	}

	std::optional<EquipmentSlotType> ParseEquipmentSlot(std::string_view name) noexcept
	{
		if (name == "Weapon")    return EquipmentSlotType::Weapon;
		if (name == "OffHand")   return EquipmentSlotType::OffHand;
		if (name == "Helmet")    return EquipmentSlotType::Helmet;
		if (name == "Armor")     return EquipmentSlotType::Armor;
		if (name == "Accessory") return EquipmentSlotType::Accessory;
		return std::nullopt;
	}

	std::string_view QuestStateToString(QuestState state) noexcept
	{
		switch (state)
		{
		case QuestState::NotStarted: return "NotStarted";
		case QuestState::Active:     return "Active";
		case QuestState::Completed:  return "Completed";
		case QuestState::Failed:     return "Failed";
		}
		return "NotStarted";
	}

	std::optional<QuestState> ParseQuestState(std::string_view name) noexcept
	{
		if (name == "NotStarted") return QuestState::NotStarted;
		if (name == "Active")     return QuestState::Active;
		if (name == "Completed")  return QuestState::Completed;
		if (name == "Failed")     return QuestState::Failed;
		return std::nullopt;
	}

	// ── ItemInstance ──

	bool ItemInstance::CanStackWith(const ItemInstance& other) const noexcept
	{
		if (IsEmpty() || other.IsEmpty())
		{
			return false;
		}
		if (definitionId != other.definitionId)
		{
			return false;
		}
		return RpgDetail::AreTagContainersEqual(instanceTags, other.instanceTags);
	}

	// ── TransactionalInventory ──

	TransactionalInventory::TransactionalInventory(std::size_t fixedSlotCount) noexcept
		: m_IsFixedSize(fixedSlotCount > 0)
	{
		if (fixedSlotCount > 0)
		{
			m_Slots.resize(fixedSlotCount);
		}
	}

	bool TransactionalInventory::AddItem(const std::string& definitionId, uint32 count, const ItemDefinitionMap& defs,
		const GameplayTagContainer& instanceTags, uint64* outPrimaryInstanceId)
	{
		if (definitionId.empty() || count == 0)
		{
			return false;
		}

		const auto defIt = defs.find(definitionId);
		if (defIt == defs.end())
		{
			return false;
		}

		const uint32 maxStack = std::max<uint32>(1, defIt->second.maxStack);
		ItemInstance prototype{};
		prototype.definitionId = definitionId;
		prototype.count = 1;
		prototype.instanceTags = instanceTags;

		std::vector<ItemInstance> stagedSlots = m_Slots;
		uint64 stagedNextId = m_NextInstanceId;
		std::vector<InventoryDeltaEvent> stagedEvents;

		uint32 remaining = count;
		uint64 primaryId = 0;

		// 1단계: 호환 가능한 기존 스택에 우선 적재
		for (std::size_t i = 0; i < stagedSlots.size() && remaining > 0; ++i)
		{
			auto& slot = stagedSlots[i];
			if (!slot.IsEmpty() && slot.CanStackWith(prototype) && slot.count < maxStack)
			{
				const uint32 addable = std::min(remaining, maxStack - slot.count);
				slot.count += addable;
				remaining -= addable;
				if (primaryId == 0)
				{
					primaryId = slot.instanceId;
				}
				stagedEvents.push_back(InventoryDeltaEvent{
					InventoryDeltaType::Added, i, i, slot.instanceId, definitionId, static_cast<int32>(addable)
				});
			}
		}

		// 2단계: 빈 슬롯에 신규 스택 생성
		for (std::size_t i = 0; i < stagedSlots.size() && remaining > 0; ++i)
		{
			auto& slot = stagedSlots[i];
			if (slot.IsEmpty())
			{
				const uint32 addable = std::min(remaining, maxStack);
				const uint64 assignedId = stagedNextId++;
				slot.instanceId = assignedId;
				slot.definitionId = definitionId;
				slot.count = addable;
				slot.instanceTags = instanceTags;
				remaining -= addable;
				if (primaryId == 0)
				{
					primaryId = assignedId;
				}
				stagedEvents.push_back(InventoryDeltaEvent{
					InventoryDeltaType::Added, i, i, assignedId, definitionId, static_cast<int32>(addable)
				});
			}
		}

		// 3단계: 가변 인벤토리라면 슬롯 확장
		while (remaining > 0 && !m_IsFixedSize)
		{
			const uint32 addable = std::min(remaining, maxStack);
			const uint64 assignedId = stagedNextId++;
			const std::size_t newIndex = stagedSlots.size();
			stagedSlots.push_back(ItemInstance{ assignedId, definitionId, addable, instanceTags });
			remaining -= addable;
			if (primaryId == 0)
			{
				primaryId = assignedId;
			}
			stagedEvents.push_back(InventoryDeltaEvent{
				InventoryDeltaType::Added, newIndex, newIndex, assignedId, definitionId, static_cast<int32>(addable)
			});
		}

		// 고정 슬롯 공간 부족 시 원자적 실패 (원본 상태 불변, 이벤트 미발행)
		if (remaining > 0)
		{
			return false;
		}

		m_Slots = std::move(stagedSlots);
		m_NextInstanceId = stagedNextId;
		if (outPrimaryInstanceId)
		{
			*outPrimaryInstanceId = primaryId;
		}
		EmitDeltas(stagedEvents);
		return true;
	}

	bool TransactionalInventory::AddItemInstance(const ItemInstance& instance, const ItemDefinitionMap& defs)
	{
		if (instance.IsEmpty())
		{
			return false;
		}

		const auto defIt = defs.find(instance.definitionId);
		if (defIt == defs.end())
		{
			return false;
		}

		const uint32 maxStack = std::max<uint32>(1, defIt->second.maxStack);

		std::vector<ItemInstance> stagedSlots = m_Slots;
		uint64 stagedNextId = std::max(m_NextInstanceId, instance.instanceId + 1);
		std::vector<InventoryDeltaEvent> stagedEvents;

		uint32 remaining = instance.count;
		bool preservedOriginalId = false;

		for (std::size_t i = 0; i < stagedSlots.size() && remaining > 0; ++i)
		{
			auto& slot = stagedSlots[i];
			if (!slot.IsEmpty() && slot.CanStackWith(instance) && slot.count < maxStack)
			{
				const uint32 addable = std::min(remaining, maxStack - slot.count);
				slot.count += addable;
				remaining -= addable;
				stagedEvents.push_back(InventoryDeltaEvent{
					InventoryDeltaType::Added, i, i, slot.instanceId, instance.definitionId, static_cast<int32>(addable)
				});
			}
		}

		auto allocateId = [&]() -> uint64
		{
			if (!preservedOriginalId && instance.instanceId != 0)
			{
				preservedOriginalId = true;
				return instance.instanceId;
			}
			return stagedNextId++;
		};

		for (std::size_t i = 0; i < stagedSlots.size() && remaining > 0; ++i)
		{
			auto& slot = stagedSlots[i];
			if (slot.IsEmpty())
			{
				const uint32 addable = std::min(remaining, maxStack);
				const uint64 assignedId = allocateId();
				slot.instanceId = assignedId;
				slot.definitionId = instance.definitionId;
				slot.count = addable;
				slot.instanceTags = instance.instanceTags;
				remaining -= addable;
				stagedEvents.push_back(InventoryDeltaEvent{
					InventoryDeltaType::Added, i, i, assignedId, instance.definitionId, static_cast<int32>(addable)
				});
			}
		}

		while (remaining > 0 && !m_IsFixedSize)
		{
			const uint32 addable = std::min(remaining, maxStack);
			const uint64 assignedId = allocateId();
			const std::size_t newIndex = stagedSlots.size();
			stagedSlots.push_back(ItemInstance{ assignedId, instance.definitionId, addable, instance.instanceTags });
			remaining -= addable;
			stagedEvents.push_back(InventoryDeltaEvent{
				InventoryDeltaType::Added, newIndex, newIndex, assignedId, instance.definitionId, static_cast<int32>(addable)
			});
		}

		if (remaining > 0)
		{
			return false;
		}

		m_Slots = std::move(stagedSlots);
		m_NextInstanceId = stagedNextId;
		EmitDeltas(stagedEvents);
		return true;
	}

	bool TransactionalInventory::AddItemInstanceUnstacked(const ItemInstance& instance)
	{
		if (instance.IsEmpty())
		{
			return false;
		}

		std::size_t targetIndex = m_Slots.size();
		for (std::size_t i = 0; i < m_Slots.size(); ++i)
		{
			if (m_Slots[i].IsEmpty())
			{
				targetIndex = i;
				break;
			}
		}

		if (targetIndex == m_Slots.size())
		{
			if (m_IsFixedSize)
			{
				return false;
			}
			m_Slots.emplace_back();
		}

		ItemInstance copy = instance;
		if (copy.instanceId == 0)
		{
			copy.instanceId = m_NextInstanceId++;
		}
		else if (copy.instanceId >= m_NextInstanceId)
		{
			m_NextInstanceId = copy.instanceId + 1;
		}

		m_Slots[targetIndex] = std::move(copy);
		EmitDelta(InventoryDeltaEvent{
			InventoryDeltaType::Added, targetIndex, targetIndex,
			m_Slots[targetIndex].instanceId, m_Slots[targetIndex].definitionId,
			static_cast<int32>(m_Slots[targetIndex].count)
		});
		return true;
	}

	bool TransactionalInventory::RemoveItem(const std::string& definitionId, uint32 count)
	{
		if (definitionId.empty() || count == 0)
		{
			return false;
		}
		if (GetItemCount(definitionId) < count)
		{
			return false;
		}

		std::vector<ItemInstance> stagedSlots = m_Slots;
		std::vector<InventoryDeltaEvent> stagedEvents;
		uint32 remaining = count;

		for (std::size_t i = 0; i < stagedSlots.size() && remaining > 0; ++i)
		{
			auto& slot = stagedSlots[i];
			if (!slot.IsEmpty() && slot.definitionId == definitionId)
			{
				const uint32 take = std::min(remaining, slot.count);
				const uint64 slotInstanceId = slot.instanceId;
				slot.count -= take;
				remaining -= take;
				if (slot.count == 0)
				{
					slot = ItemInstance{};
				}
				stagedEvents.push_back(InventoryDeltaEvent{
					InventoryDeltaType::Removed, i, i, slotInstanceId, definitionId, -static_cast<int32>(take)
				});
			}
		}

		m_Slots = std::move(stagedSlots);
		EmitDeltas(stagedEvents);
		return true;
	}

	bool TransactionalInventory::RemoveItemAtSlot(std::size_t slotIndex, uint32 count, ItemInstance* outRemoved)
	{
		if (slotIndex >= m_Slots.size() || count == 0)
		{
			return false;
		}

		auto& slot = m_Slots[slotIndex];
		if (slot.IsEmpty() || slot.count < count)
		{
			return false;
		}

		const std::string defId = slot.definitionId;
		const uint64 eventInstanceId = slot.instanceId;

		ItemInstance removed{};
		if (count == slot.count)
		{
			removed = std::move(slot);
			slot = ItemInstance{};
		}
		else
		{
			slot.count -= count;
			removed.instanceId = m_NextInstanceId++;
			removed.definitionId = slot.definitionId;
			removed.count = count;
			removed.instanceTags = slot.instanceTags;
		}

		if (outRemoved)
		{
			*outRemoved = std::move(removed);
		}

		EmitDelta(InventoryDeltaEvent{
			InventoryDeltaType::Removed, slotIndex, slotIndex, eventInstanceId, defId, -static_cast<int32>(count)
		});
		return true;
	}

	bool TransactionalInventory::MoveSlot(std::size_t fromIndex, std::size_t toIndex)
	{
		if (fromIndex >= m_Slots.size() || toIndex >= m_Slots.size() || fromIndex == toIndex)
		{
			return false;
		}
		if (m_Slots[fromIndex].IsEmpty())
		{
			return false;
		}

		if (m_Slots[toIndex].IsEmpty())
		{
			m_Slots[toIndex] = std::move(m_Slots[fromIndex]);
			m_Slots[fromIndex] = ItemInstance{};
			EmitDelta(InventoryDeltaEvent{
				InventoryDeltaType::Moved, fromIndex, toIndex,
				m_Slots[toIndex].instanceId, m_Slots[toIndex].definitionId,
				static_cast<int32>(m_Slots[toIndex].count)
			});
		}
		else
		{
			std::swap(m_Slots[fromIndex], m_Slots[toIndex]);
			EmitDelta(InventoryDeltaEvent{
				InventoryDeltaType::Swapped, fromIndex, toIndex,
				m_Slots[toIndex].instanceId, m_Slots[toIndex].definitionId,
				static_cast<int32>(m_Slots[toIndex].count)
			});
		}
		return true;
	}

	bool TransactionalInventory::SplitStack(std::size_t fromIndex, std::size_t toIndex, uint32 splitCount)
	{
		if (fromIndex >= m_Slots.size() || toIndex >= m_Slots.size() || fromIndex == toIndex)
		{
			return false;
		}

		auto& fromSlot = m_Slots[fromIndex];
		auto& toSlot = m_Slots[toIndex];
		if (fromSlot.IsEmpty() || !toSlot.IsEmpty())
		{
			return false;
		}
		if (splitCount == 0 || splitCount >= fromSlot.count)
		{
			return false;
		}

		fromSlot.count -= splitCount;
		const uint64 newInstanceId = m_NextInstanceId++;
		toSlot.instanceId = newInstanceId;
		toSlot.definitionId = fromSlot.definitionId;
		toSlot.count = splitCount;
		toSlot.instanceTags = fromSlot.instanceTags;

		EmitDelta(InventoryDeltaEvent{
			InventoryDeltaType::Split, fromIndex, toIndex,
			newInstanceId, toSlot.definitionId, static_cast<int32>(splitCount)
		});
		return true;
	}

	bool TransactionalInventory::MergeStack(std::size_t fromIndex, std::size_t toIndex,
		const ItemDefinitionMap& defs, bool allowPartial)
	{
		if (fromIndex >= m_Slots.size() || toIndex >= m_Slots.size() || fromIndex == toIndex)
		{
			return false;
		}

		auto& fromSlot = m_Slots[fromIndex];
		auto& toSlot = m_Slots[toIndex];
		if (!fromSlot.CanStackWith(toSlot))
		{
			return false;
		}

		const auto defIt = defs.find(toSlot.definitionId);
		if (defIt == defs.end())
		{
			return false;
		}

		const uint32 maxStack = std::max<uint32>(1, defIt->second.maxStack);
		if (toSlot.count >= maxStack)
		{
			return false;
		}

		const uint32 availableSpace = maxStack - toSlot.count;
		if (!allowPartial && fromSlot.count > availableSpace)
		{
			return false;
		}

		const uint32 movedCount = std::min(fromSlot.count, availableSpace);
		toSlot.count += movedCount;
		fromSlot.count -= movedCount;
		if (fromSlot.count == 0)
		{
			fromSlot = ItemInstance{};
		}

		EmitDelta(InventoryDeltaEvent{
			InventoryDeltaType::Merged, fromIndex, toIndex,
			toSlot.instanceId, toSlot.definitionId, static_cast<int32>(movedCount)
		});
		return true;
	}

	uint64 TransactionalInventory::SubscribeDelta(InventoryDeltaCallback callback)
	{
		if (!callback)
		{
			return 0;
		}
		const uint64 id = m_NextSubscriberId++;
		m_Subscribers.push_back(SubscriberEntry{ id, std::move(callback) });
		return id;
	}

	bool TransactionalInventory::UnsubscribeDelta(uint64 subscriptionId)
	{
		const auto it = std::find_if(m_Subscribers.begin(), m_Subscribers.end(),
			[subscriptionId](const SubscriberEntry& entry) { return entry.id == subscriptionId; });
		if (it == m_Subscribers.end())
		{
			return false;
		}
		m_Subscribers.erase(it);
		return true;
	}

	void TransactionalInventory::ClearSubscribers() noexcept
	{
		m_Subscribers.clear();
	}

	const ItemInstance* TransactionalInventory::GetSlot(std::size_t index) const noexcept
	{
		if (index >= m_Slots.size())
		{
			return nullptr;
		}
		return &m_Slots[index];
	}

	uint32 TransactionalInventory::GetItemCount(const std::string& definitionId) const noexcept
	{
		uint32 total = 0;
		for (const auto& slot : m_Slots)
		{
			if (!slot.IsEmpty() && slot.definitionId == definitionId)
			{
				total += slot.count;
			}
		}
		return total;
	}

	std::size_t TransactionalInventory::GetEmptySlotCount() const noexcept
	{
		std::size_t count = 0;
		for (const auto& slot : m_Slots)
		{
			if (slot.IsEmpty())
			{
				++count;
			}
		}
		return count;
	}

	void TransactionalInventory::Clear()
	{
		bool hadItems = false;
		for (auto& slot : m_Slots)
		{
			if (!slot.IsEmpty())
			{
				hadItems = true;
				slot = ItemInstance{};
			}
		}
		if (!m_IsFixedSize)
		{
			m_Slots.clear();
		}
		if (hadItems)
		{
			EmitDelta(InventoryDeltaEvent{ InventoryDeltaType::Cleared, 0, 0, 0, {}, 0 });
		}
	}

	void TransactionalInventory::Reset(std::size_t fixedSlotCount)
	{
		m_Slots.clear();
		m_IsFixedSize = (fixedSlotCount > 0);
		if (fixedSlotCount > 0)
		{
			m_Slots.resize(fixedSlotCount);
		}
		m_NextInstanceId = 1;
	}

	void TransactionalInventory::ReplaceStateFrom(const TransactionalInventory& other)
	{
		m_Slots = other.m_Slots;
		m_IsFixedSize = other.m_IsFixedSize;
		m_NextInstanceId = other.m_NextInstanceId;
	}

	void TransactionalInventory::RestoreRawState(bool isFixedSize, std::vector<ItemInstance> slots, uint64 nextInstanceId)
	{
		m_IsFixedSize = isFixedSize;
		m_Slots = std::move(slots);
		m_NextInstanceId = std::max<uint64>(1, nextInstanceId);
	}

	TransactionalInventory TransactionalInventory::CloneDataOnly() const
	{
		TransactionalInventory clone(m_IsFixedSize ? m_Slots.size() : 0);
		clone.ReplaceStateFrom(*this);
		return clone;
	}

	void TransactionalInventory::EmitDelta(const InventoryDeltaEvent& event) const
	{
		// 콜백 내부에서 구독 해제가 일어나도 안전하도록 스냅샷 순회
		const auto subscribersSnapshot = m_Subscribers;
		for (const auto& sub : subscribersSnapshot)
		{
			if (sub.callback)
			{
				sub.callback(event);
			}
		}
	}

	void TransactionalInventory::EmitDeltas(const std::vector<InventoryDeltaEvent>& events) const
	{
		for (const auto& event : events)
		{
			EmitDelta(event);
		}
	}

	// ── EquipmentManager ──

	void EquipmentManager::SetSlotCondition(EquipmentSlotType slot, GameplayTagQuery query)
	{
		m_SlotConditions[slot] = std::move(query);
	}

	void EquipmentManager::ClearSlotCondition(EquipmentSlotType slot)
	{
		m_SlotConditions.erase(slot);
	}

	const GameplayTagQuery* EquipmentManager::GetSlotCondition(EquipmentSlotType slot) const noexcept
	{
		const auto it = m_SlotConditions.find(slot);
		return (it != m_SlotConditions.end()) ? &it->second : nullptr;
	}

	bool EquipmentManager::TryEquipFromInventory(TransactionalInventory& inventory, std::size_t slotIndex,
		EquipmentSlotType equipSlot, const GameplayTagContainer& wearerTags, const ItemDefinitionMap& defs)
	{
		const ItemInstance* slotItem = inventory.GetSlot(slotIndex);
		if (!slotItem || slotItem->IsEmpty())
		{
			return false;
		}

		const auto defIt = defs.find(slotItem->definitionId);
		if (defIt == defs.end())
		{
			return false;
		}

		const ItemDefinition& def = defIt->second;
		if (!def.equipmentSlot.has_value() || *def.equipmentSlot != equipSlot)
		{
			return false;
		}

		if (const auto condIt = m_SlotConditions.find(equipSlot); condIt != m_SlotConditions.end())
		{
			GameplayTagContainer combinedTags = wearerTags;
			RpgDetail::MergeTagsInto(combinedTags, def.itemTags);
			RpgDetail::MergeTagsInto(combinedTags, slotItem->instanceTags);
			if (!condIt->second.Matches(combinedTags))
			{
				return false;
			}
		}

		// 구독자 없는 임시 복제본에서 사전 검증(dry-run): 실패 시 원본 인벤토리·장비·델타 이벤트 완전 불변
		TransactionalInventory preSnapshot(inventory.IsFixedSize() ? inventory.GetCapacity() : 0);
		preSnapshot.ReplaceStateFrom(inventory);
		TransactionalInventory dryRun = preSnapshot;

		ItemInstance dryRemoved{};
		if (!dryRun.RemoveItemAtSlot(slotIndex, 1, &dryRemoved))
		{
			return false;
		}

		const auto existingIt = m_Equipped.find(equipSlot);
		if (existingIt != m_Equipped.end())
		{
			if (!dryRun.AddItemInstance(existingIt->second, defs))
			{
				return false;
			}
		}

		// 사전 검증 통과 -> 실제 커밋 (반드시 성공)
		ItemInstance equippedItem{};
		if (!inventory.RemoveItemAtSlot(slotIndex, 1, &equippedItem))
		{
			return false;
		}

		if (existingIt != m_Equipped.end())
		{
			ItemInstance previousItem = existingIt->second;
			if (!inventory.AddItemInstance(previousItem, defs))
			{
				// 방어적 롤백: 이론상 도달하지 않지만 원본 상태 불변식 보장
				inventory.ReplaceStateFrom(preSnapshot);
				return false;
			}
		}

		m_Equipped[equipSlot] = std::move(equippedItem);
		return true;
	}

	bool EquipmentManager::TryUnequipToInventory(TransactionalInventory& inventory, EquipmentSlotType equipSlot,
		const ItemDefinitionMap& defs)
	{
		const auto it = m_Equipped.find(equipSlot);
		if (it == m_Equipped.end())
		{
			return false;
		}

		if (!inventory.AddItemInstance(it->second, defs))
		{
			return false;
		}

		m_Equipped.erase(it);
		return true;
	}

	bool EquipmentManager::TryUnequipToInventory(TransactionalInventory& inventory, EquipmentSlotType equipSlot)
	{
		const auto it = m_Equipped.find(equipSlot);
		if (it == m_Equipped.end())
		{
			return false;
		}

		if (!inventory.AddItemInstanceUnstacked(it->second))
		{
			return false;
		}

		m_Equipped.erase(it);
		return true;
	}

	std::vector<EquippedVisualInfo> EquipmentManager::GetEquippedVisuals(const ItemDefinitionMap& defs) const
	{
		std::vector<EquippedVisualInfo> visuals;
		visuals.reserve(m_Equipped.size());

		for (const auto& [slot, item] : m_Equipped)
		{
			const auto defIt = defs.find(item.definitionId);
			if (defIt == defs.end())
			{
				continue;
			}
			visuals.push_back(EquippedVisualInfo{
				slot, item.definitionId, defIt->second.visualMeshPath, defIt->second.attachSocket
			});
		}

		std::sort(visuals.begin(), visuals.end(), [](const EquippedVisualInfo& a, const EquippedVisualInfo& b) {
			return static_cast<uint8>(a.slot) < static_cast<uint8>(b.slot);
		});
		return visuals;
	}

	std::optional<EquippedVisualInfo> EquipmentManager::GetSlotVisual(EquipmentSlotType slot,
		const ItemDefinitionMap& defs) const
	{
		const auto it = m_Equipped.find(slot);
		if (it == m_Equipped.end())
		{
			return std::nullopt;
		}

		const auto defIt = defs.find(it->second.definitionId);
		if (defIt == defs.end())
		{
			return std::nullopt;
		}

		return EquippedVisualInfo{
			slot, it->second.definitionId, defIt->second.visualMeshPath, defIt->second.attachSocket
		};
	}

	std::unordered_map<std::string, f32> EquipmentManager::GetTotalStatBonuses(const ItemDefinitionMap& defs) const
	{
		std::unordered_map<std::string, f32> totals;
		for (const auto& [slot, item] : m_Equipped)
		{
			const auto defIt = defs.find(item.definitionId);
			if (defIt == defs.end())
			{
				continue;
			}
			for (const auto& [statName, bonus] : defIt->second.statBonuses)
			{
				totals[statName] += bonus;
			}
		}
		return totals;
	}

	const ItemInstance* EquipmentManager::GetEquippedItem(EquipmentSlotType slot) const noexcept
	{
		const auto it = m_Equipped.find(slot);
		return (it != m_Equipped.end()) ? &it->second : nullptr;
	}

	bool EquipmentManager::IsSlotEquipped(EquipmentSlotType slot) const noexcept
	{
		return m_Equipped.find(slot) != m_Equipped.end();
	}

	void EquipmentManager::Clear() noexcept
	{
		m_Equipped.clear();
		m_SlotConditions.clear();
	}

	void EquipmentManager::RestoreRawState(std::unordered_map<EquipmentSlotType, ItemInstance> equipped,
		std::unordered_map<EquipmentSlotType, GameplayTagQuery> slotConditions)
	{
		m_Equipped = std::move(equipped);
		m_SlotConditions = std::move(slotConditions);
	}

	// ── TransactionalQuestLog ──

	bool TransactionalQuestLog::CanStartQuest(const std::string& questId, const QuestDefinitionMap& defs) const noexcept
	{
		const auto defIt = defs.find(questId);
		if (defIt == defs.end())
		{
			return false;
		}

		if (GetQuestState(questId) != QuestState::NotStarted)
		{
			return false;
		}

		for (const auto& prereqId : defIt->second.prerequisiteQuestIds)
		{
			if (GetQuestState(prereqId) != QuestState::Completed)
			{
				return false;
			}
		}

		return true;
	}

	bool TransactionalQuestLog::StartQuest(const std::string& questId, const QuestDefinitionMap& defs)
	{
		if (!CanStartQuest(questId, defs))
		{
			return false;
		}

		const auto& def = defs.at(questId);
		QuestRuntimeEntry entry{};
		entry.questId = questId;
		entry.state = QuestState::Active;
		entry.rewardClaimed = false;
		for (const auto& obj : def.objectives)
		{
			entry.objectiveCounts[obj.objectiveId] = 0;
		}

		m_Entries[questId] = std::move(entry);
		return true;
	}

	bool TransactionalQuestLog::SelectBranch(const std::string& questId, const std::string& branchId,
		const QuestDefinitionMap& defs)
	{
		if (branchId.empty())
		{
			return false;
		}

		const auto entryIt = m_Entries.find(questId);
		const auto defIt = defs.find(questId);
		if (entryIt == m_Entries.end() || defIt == defs.end())
		{
			return false;
		}

		auto& entry = entryIt->second;
		if (entry.state != QuestState::Active || !entry.selectedBranchId.empty())
		{
			return false;
		}

		const auto& branches = defIt->second.branchChoices;
		const bool validBranch = std::any_of(branches.begin(), branches.end(),
			[&branchId](const QuestBranchChoice& choice) { return choice.branchId == branchId; });
		if (!validBranch)
		{
			return false;
		}

		entry.selectedBranchId = branchId;
		if (AreActiveObjectivesCompleted(entry, defIt->second))
		{
			entry.state = QuestState::Completed;
		}
		return true;
	}

	bool TransactionalQuestLog::AdvanceObjective(const std::string& questId, const std::string& objectiveId,
		uint32 delta, const QuestDefinitionMap& defs)
	{
		if (delta == 0)
		{
			return false;
		}

		const auto entryIt = m_Entries.find(questId);
		const auto defIt = defs.find(questId);
		if (entryIt == m_Entries.end() || defIt == defs.end())
		{
			return false;
		}

		auto& entry = entryIt->second;
		if (entry.state != QuestState::Active)
		{
			return false;
		}

		const QuestObjectiveDefinition* targetObj = nullptr;
		for (const auto& obj : defIt->second.objectives)
		{
			if (obj.objectiveId == objectiveId)
			{
				targetObj = &obj;
				break;
			}
		}
		if (!targetObj)
		{
			return false;
		}

		// 분기 전용 목표는 해당 분기가 선택된 상태에서만 진행 가능
		if (!targetObj->branchId.empty() && entry.selectedBranchId != targetObj->branchId)
		{
			return false;
		}

		const uint32 current = entry.objectiveCounts[objectiveId];
		const uint32 clampedTarget = std::max<uint32>(1, targetObj->targetCount);
		const uint32 headroom = (current < clampedTarget) ? (clampedTarget - current) : 0;
		entry.objectiveCounts[objectiveId] = current + std::min(delta, headroom);

		if (AreActiveObjectivesCompleted(entry, defIt->second))
		{
			entry.state = QuestState::Completed;
		}
		return true;
	}

	bool TransactionalQuestLog::FailQuest(const std::string& questId)
	{
		const auto it = m_Entries.find(questId);
		if (it == m_Entries.end() || it->second.state != QuestState::Active)
		{
			return false;
		}

		it->second.state = QuestState::Failed;
		return true;
	}

	bool TransactionalQuestLog::TryClaimReward(const std::string& questId)
	{
		const auto it = m_Entries.find(questId);
		if (it == m_Entries.end())
		{
			return false;
		}
		if (it->second.state != QuestState::Completed || it->second.rewardClaimed)
		{
			return false;
		}

		it->second.rewardClaimed = true;
		return true;
	}

	QuestState TransactionalQuestLog::GetQuestState(const std::string& questId) const noexcept
	{
		const auto it = m_Entries.find(questId);
		return (it != m_Entries.end()) ? it->second.state : QuestState::NotStarted;
	}

	const QuestRuntimeEntry* TransactionalQuestLog::GetEntry(const std::string& questId) const noexcept
	{
		const auto it = m_Entries.find(questId);
		return (it != m_Entries.end()) ? &it->second : nullptr;
	}

	bool TransactionalQuestLog::IsRewardClaimed(const std::string& questId) const noexcept
	{
		const auto it = m_Entries.find(questId);
		return (it != m_Entries.end()) && it->second.rewardClaimed;
	}

	void TransactionalQuestLog::Clear() noexcept
	{
		m_Entries.clear();
	}

	void TransactionalQuestLog::RestoreRawState(std::unordered_map<std::string, QuestRuntimeEntry> entries)
	{
		m_Entries = std::move(entries);
	}

	bool TransactionalQuestLog::AreActiveObjectivesCompleted(const QuestRuntimeEntry& entry,
		const QuestDefinition& def) noexcept
	{
		if (!def.branchChoices.empty() && entry.selectedBranchId.empty())
		{
			return false;
		}

		std::size_t activeObjectiveCount = 0;
		for (const auto& obj : def.objectives)
		{
			if (!obj.branchId.empty() && obj.branchId != entry.selectedBranchId)
			{
				continue;
			}
			++activeObjectiveCount;
			const auto countIt = entry.objectiveCounts.find(obj.objectiveId);
			const uint32 current = (countIt != entry.objectiveCounts.end()) ? countIt->second : 0;
			if (current < std::max<uint32>(1, obj.targetCount))
			{
				return false;
			}
		}

		return activeObjectiveCount > 0 || !entry.selectedBranchId.empty();
	}

	// ── RpgPlayerState JSON 직렬화 왕복 ──

	bool RpgPlayerState::SaveToJson(std::string& outJson) const
	{
		archive::JsonArchive writer;
		if (!writer.Write("SchemaVersion", CurrentSchemaVersion)) return false;
		if (!writer.Write("PlayerId", playerId)) return false;

		// 1. Inventory
		const auto invRes = writer.WriteObject("Inventory", inventory,
			[](archive::IArchive& ar, const TransactionalInventory& inv) -> archive::ArchiveResult
			{
				if (const auto r = ar.Write("IsFixedSize", inv.IsFixedSize()); !r) return r;
				if (const auto r = ar.Write("Capacity", static_cast<uint64>(inv.GetCapacity())); !r) return r;
				if (const auto r = ar.Write("NextInstanceId", inv.GetNextInstanceId()); !r) return r;

				std::vector<RpgDetail::SerializedInventorySlot> occupiedSlots;
				const auto& slots = inv.GetSlots();
				for (std::size_t i = 0; i < slots.size(); ++i)
				{
					if (!slots[i].IsEmpty())
					{
						occupiedSlots.push_back(RpgDetail::SerializedInventorySlot{
							static_cast<uint64>(i), slots[i]
						});
					}
				}

				return ar.WriteObjectArray("Slots", occupiedSlots,
					[](archive::IArchive& elemAr, const RpgDetail::SerializedInventorySlot& entry) -> archive::ArchiveResult
					{
						if (const auto r = elemAr.Write("SlotIndex", entry.slotIndex); !r) return r;
						return RpgDetail::WriteItemInstanceFields(elemAr, entry.item);
					});
			});
		if (!invRes) return false;

		// 2. Equipment
		const auto eqRes = writer.WriteObject("Equipment", equipment,
			[](archive::IArchive& ar, const EquipmentManager& eq) -> archive::ArchiveResult
			{
				std::vector<RpgDetail::SerializedEquippedEntry> equippedEntries;
				equippedEntries.reserve(eq.GetAllEquipped().size());
				for (const auto& [slot, item] : eq.GetAllEquipped())
				{
					equippedEntries.push_back(RpgDetail::SerializedEquippedEntry{ slot, item });
				}
				std::sort(equippedEntries.begin(), equippedEntries.end(),
					[](const auto& a, const auto& b) { return static_cast<uint8>(a.slot) < static_cast<uint8>(b.slot); });

				if (const auto r = ar.WriteObjectArray("Equipped", equippedEntries,
					[](archive::IArchive& elemAr, const RpgDetail::SerializedEquippedEntry& entry) -> archive::ArchiveResult
					{
						if (const auto w = elemAr.Write("Slot", std::string(EquipmentSlotToString(entry.slot))); !w) return w;
						return RpgDetail::WriteItemInstanceFields(elemAr, entry.item);
					}); !r)
				{
					return r;
				}

				std::vector<RpgDetail::SerializedSlotCondition> conditions;
				conditions.reserve(eq.GetAllSlotConditions().size());
				for (const auto& [slot, query] : eq.GetAllSlotConditions())
				{
					conditions.push_back(RpgDetail::SerializedSlotCondition{ slot, query });
				}
				std::sort(conditions.begin(), conditions.end(),
					[](const auto& a, const auto& b) { return static_cast<uint8>(a.slot) < static_cast<uint8>(b.slot); });

				return ar.WriteObjectArray("SlotConditions", conditions,
					[](archive::IArchive& elemAr, const RpgDetail::SerializedSlotCondition& entry) -> archive::ArchiveResult
					{
						if (const auto w = elemAr.Write("Slot", std::string(EquipmentSlotToString(entry.slot))); !w) return w;
						if (const auto w = elemAr.Write("ExactMatch", entry.query.ExactMatch); !w) return w;
						if (const auto w = RpgDetail::WriteTagContainer(elemAr, "AllTags", entry.query.AllTags); !w) return w;
						if (const auto w = RpgDetail::WriteTagContainer(elemAr, "AnyTags", entry.query.AnyTags); !w) return w;
						return RpgDetail::WriteTagContainer(elemAr, "NoneTags", entry.query.NoneTags);
					});
			});
		if (!eqRes) return false;

		// 3. QuestLog
		const auto qRes = writer.WriteObject("QuestLog", questLog,
			[](archive::IArchive& ar, const TransactionalQuestLog& ql) -> archive::ArchiveResult
			{
				std::vector<QuestRuntimeEntry> entries;
				entries.reserve(ql.GetEntries().size());
				for (const auto& [id, entry] : ql.GetEntries())
				{
					entries.push_back(entry);
				}
				std::sort(entries.begin(), entries.end(),
					[](const QuestRuntimeEntry& a, const QuestRuntimeEntry& b) { return a.questId < b.questId; });

				return ar.WriteObjectArray("Entries", entries,
					[](archive::IArchive& elemAr, const QuestRuntimeEntry& entry) -> archive::ArchiveResult
					{
						if (const auto w = elemAr.Write("QuestId", entry.questId); !w) return w;
						if (const auto w = elemAr.Write("State", std::string(QuestStateToString(entry.state))); !w) return w;
						if (const auto w = elemAr.Write("SelectedBranchId", entry.selectedBranchId); !w) return w;
						if (const auto w = elemAr.Write("RewardClaimed", entry.rewardClaimed); !w) return w;
						return elemAr.WriteMap("ObjectiveCounts", entry.objectiveCounts);
					});
			});
		if (!qRes) return false;

		return static_cast<bool>(writer.ToJson(outJson));
	}

	bool RpgPlayerState::LoadFromJson(std::string_view json)
	{
		archive::JsonArchive reader;
		if (!reader.Parse(json))
		{
			return false;
		}

		uint32 schemaVersion = 0;
		if (!reader.Read("SchemaVersion", schemaVersion) || schemaVersion != CurrentSchemaVersion)
		{
			return false;
		}

		RpgPlayerState candidate{};
		if (!reader.Read("PlayerId", candidate.playerId))
		{
			return false;
		}

		// 1. Inventory 읽기
		const auto invRes = reader.ReadObject("Inventory", candidate.inventory,
			[](archive::IArchive& ar, TransactionalInventory& outInv) -> archive::ArchiveResult
			{
				bool isFixedSize = false;
				uint64 capacity = 0;
				uint64 nextInstanceId = 1;
				if (const auto r = ar.Read("IsFixedSize", isFixedSize); !r) return r;
				if (const auto r = ar.Read("Capacity", capacity); !r) return r;
				if (const auto r = ar.Read("NextInstanceId", nextInstanceId); !r) return r;

				if (capacity > 65536)
				{
					return { archive::ArchiveErrorCode::InvalidValue, "Capacity" };
				}

				std::vector<RpgDetail::SerializedInventorySlot> occupiedSlots;
				if (const auto r = ar.ReadObjectArray("Slots", occupiedSlots,
					[](archive::IArchive& elemAr, RpgDetail::SerializedInventorySlot& entry) -> archive::ArchiveResult
					{
						if (const auto s = elemAr.Read("SlotIndex", entry.slotIndex); !s) return s;
						return RpgDetail::ReadItemInstanceFields(elemAr, entry.item);
					}); !r)
				{
					return r;
				}

				std::vector<ItemInstance> slots(static_cast<std::size_t>(capacity));
				std::unordered_set<uint64> usedIndices;
				uint64 maxSeenId = 0;
				for (auto& entry : occupiedSlots)
				{
					if (entry.slotIndex >= capacity || !usedIndices.insert(entry.slotIndex).second)
					{
						return { archive::ArchiveErrorCode::InvalidValue, "Slots" };
					}
					maxSeenId = std::max(maxSeenId, entry.item.instanceId);
					slots[static_cast<std::size_t>(entry.slotIndex)] = std::move(entry.item);
				}

				const uint64 safeNextId = std::max<uint64>(nextInstanceId, maxSeenId + 1);
				outInv.RestoreRawState(isFixedSize, std::move(slots), safeNextId);
				return {};
			});
		if (!invRes)
		{
			return false;
		}

		// 2. Equipment 읽기
		const auto eqRes = reader.ReadObject("Equipment", candidate.equipment,
			[](archive::IArchive& ar, EquipmentManager& outEq) -> archive::ArchiveResult
			{
				std::vector<RpgDetail::SerializedEquippedEntry> equippedEntries;
				if (const auto r = ar.ReadObjectArray("Equipped", equippedEntries,
					[](archive::IArchive& elemAr, RpgDetail::SerializedEquippedEntry& entry) -> archive::ArchiveResult
					{
						std::string slotName;
						if (const auto s = elemAr.Read("Slot", slotName); !s) return s;
						const auto parsedSlot = ParseEquipmentSlot(slotName);
						if (!parsedSlot.has_value())
						{
							return { archive::ArchiveErrorCode::InvalidValue, "Slot" };
						}
						entry.slot = *parsedSlot;
						return RpgDetail::ReadItemInstanceFields(elemAr, entry.item);
					}); !r)
				{
					return r;
				}

				std::unordered_map<EquipmentSlotType, ItemInstance> equippedMap;
				for (auto& entry : equippedEntries)
				{
					if (!equippedMap.emplace(entry.slot, std::move(entry.item)).second)
					{
						return { archive::ArchiveErrorCode::InvalidValue, "Equipped" };
					}
				}

				std::unordered_map<EquipmentSlotType, GameplayTagQuery> conditionsMap;
				bool hasConditions = false;
				if (ar.HasField("SlotConditions", hasConditions) && hasConditions)
				{
					std::vector<RpgDetail::SerializedSlotCondition> conditions;
					if (const auto r = ar.ReadObjectArray("SlotConditions", conditions,
						[](archive::IArchive& elemAr, RpgDetail::SerializedSlotCondition& entry) -> archive::ArchiveResult
						{
							std::string slotName;
							if (const auto s = elemAr.Read("Slot", slotName); !s) return s;
							const auto parsedSlot = ParseEquipmentSlot(slotName);
							if (!parsedSlot.has_value())
							{
								return { archive::ArchiveErrorCode::InvalidValue, "Slot" };
							}
							entry.slot = *parsedSlot;
							if (const auto s = elemAr.Read("ExactMatch", entry.query.ExactMatch); !s) return s;
							if (const auto s = RpgDetail::ReadTagContainer(elemAr, "AllTags", entry.query.AllTags); !s) return s;
							if (const auto s = RpgDetail::ReadTagContainer(elemAr, "AnyTags", entry.query.AnyTags); !s) return s;
							return RpgDetail::ReadTagContainer(elemAr, "NoneTags", entry.query.NoneTags);
						}); !r)
					{
						return r;
					}

					for (auto& cond : conditions)
					{
						if (!conditionsMap.emplace(cond.slot, std::move(cond.query)).second)
						{
							return { archive::ArchiveErrorCode::InvalidValue, "SlotConditions" };
						}
					}
				}

				outEq.RestoreRawState(std::move(equippedMap), std::move(conditionsMap));
				return {};
			});
		if (!eqRes)
		{
			return false;
		}

		// 3. QuestLog 읽기
		const auto qRes = reader.ReadObject("QuestLog", candidate.questLog,
			[](archive::IArchive& ar, TransactionalQuestLog& outQl) -> archive::ArchiveResult
			{
				std::vector<QuestRuntimeEntry> entries;
				if (const auto r = ar.ReadObjectArray("Entries", entries,
					[](archive::IArchive& elemAr, QuestRuntimeEntry& entry) -> archive::ArchiveResult
					{
						if (const auto s = elemAr.Read("QuestId", entry.questId); !s) return s;
						if (entry.questId.empty())
						{
							return { archive::ArchiveErrorCode::InvalidValue, "QuestId" };
						}
						std::string stateName;
						if (const auto s = elemAr.Read("State", stateName); !s) return s;
						const auto parsedState = ParseQuestState(stateName);
						if (!parsedState.has_value())
						{
							return { archive::ArchiveErrorCode::InvalidValue, "State" };
						}
						entry.state = *parsedState;
						if (const auto s = elemAr.Read("SelectedBranchId", entry.selectedBranchId); !s) return s;
						if (const auto s = elemAr.Read("RewardClaimed", entry.rewardClaimed); !s) return s;
						return elemAr.ReadMap("ObjectiveCounts", entry.objectiveCounts);
					}); !r)
				{
					return r;
				}

				std::unordered_map<std::string, QuestRuntimeEntry> entryMap;
				for (auto& entry : entries)
				{
					std::string key = entry.questId;
					if (!entryMap.emplace(std::move(key), std::move(entry)).second)
					{
						return { archive::ArchiveErrorCode::InvalidValue, "Entries" };
					}
				}

				outQl.RestoreRawState(std::move(entryMap));
				return {};
			});
		if (!qRes)
		{
			return false;
		}

		// 모든 검증이 통과한 경우에만 상태 커밋 (실패 시 기존 *this 완전 불변)
		playerId = std::move(candidate.playerId);
		inventory.ReplaceStateFrom(candidate.inventory);
		equipment = std::move(candidate.equipment);
		questLog = std::move(candidate.questLog);
		return true;
	}
}
