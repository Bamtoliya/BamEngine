#pragma once

#include "Engine_API.h"
#include "GameplayTag.h"
#include "StrategyRpgHelpers.h"
#include "Types.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
	// ── 장비 슬롯 타입 ──
	enum class EquipmentSlotType : uint8
	{
		Weapon = 0,
		OffHand,
		Helmet,
		Armor,
		Accessory
	};

	[[nodiscard]] ENGINE_API std::string_view EquipmentSlotToString(EquipmentSlotType slot) noexcept;
	[[nodiscard]] ENGINE_API std::optional<EquipmentSlotType> ParseEquipmentSlot(std::string_view name) noexcept;

	[[nodiscard]] ENGINE_API std::string_view QuestStateToString(QuestState state) noexcept;
	[[nodiscard]] ENGINE_API std::optional<QuestState> ParseQuestState(std::string_view name) noexcept;

	// ── 아이템 정적 정의 (데이터 주도) ──
	struct ENGINE_API ItemDefinition
	{
		std::string definitionId;
		std::string displayNameKey;
		uint32 maxStack = 1;
		GameplayTagContainer itemTags;
		std::optional<EquipmentSlotType> equipmentSlot;
		std::string visualMeshPath;
		std::string attachSocket;
		std::unordered_map<std::string, f32> statBonuses;
	};

	using ItemDefinitionMap = std::unordered_map<std::string, ItemDefinition>;

	// ── 아이템 런타임 인스턴스 ──
	struct ENGINE_API ItemInstance
	{
		uint64 instanceId = 0;
		std::string definitionId;
		uint32 count = 0;
		GameplayTagContainer instanceTags;

		[[nodiscard]] bool IsEmpty() const noexcept { return count == 0 || definitionId.empty(); }
		[[nodiscard]] bool CanStackWith(const ItemInstance& other) const noexcept;
	};

	// ── 인벤토리 변경 델타 이벤트 ──
	enum class InventoryDeltaType : uint8
	{
		Added = 0,
		Removed,
		Moved,
		Swapped,
		Split,
		Merged,
		Cleared
	};

	struct ENGINE_API InventoryDeltaEvent
	{
		InventoryDeltaType type = InventoryDeltaType::Added;
		std::size_t slotIndex = 0;
		std::size_t secondarySlotIndex = 0;
		uint64 instanceId = 0;
		std::string definitionId;
		int32 countDelta = 0;
	};

	using InventoryDeltaCallback = std::function<void(const InventoryDeltaEvent&)>;

	// ── 원자적 트랜잭션 인벤토리 ──
	// fixedSlotCount > 0이면 고정 슬롯, 0이면 가변 슬롯으로 동작한다.
	// 모든 변경 연산은 실패 시 상태를 전혀 변경하지 않으며 델타 이벤트도 발행하지 않는다.
	class ENGINE_API TransactionalInventory
	{
	public:
		explicit TransactionalInventory(std::size_t fixedSlotCount = 0) noexcept;

		bool AddItem(const std::string& definitionId, uint32 count, const ItemDefinitionMap& defs,
			const GameplayTagContainer& instanceTags = {}, uint64* outPrimaryInstanceId = nullptr);
		bool AddItemInstance(const ItemInstance& instance, const ItemDefinitionMap& defs);
		bool AddItemInstanceUnstacked(const ItemInstance& instance);

		bool RemoveItem(const std::string& definitionId, uint32 count);
		bool RemoveItemAtSlot(std::size_t slotIndex, uint32 count, ItemInstance* outRemoved = nullptr);

		bool MoveSlot(std::size_t fromIndex, std::size_t toIndex);
		bool SplitStack(std::size_t fromIndex, std::size_t toIndex, uint32 splitCount);
		bool MergeStack(std::size_t fromIndex, std::size_t toIndex, const ItemDefinitionMap& defs,
			bool allowPartial = false);

		uint64 SubscribeDelta(InventoryDeltaCallback callback);
		bool UnsubscribeDelta(uint64 subscriptionId);
		void ClearSubscribers() noexcept;

		[[nodiscard]] const std::vector<ItemInstance>& GetSlots() const noexcept { return m_Slots; }
		[[nodiscard]] const ItemInstance* GetSlot(std::size_t index) const noexcept;
		[[nodiscard]] uint32 GetItemCount(const std::string& definitionId) const noexcept;
		[[nodiscard]] std::size_t GetCapacity() const noexcept { return m_Slots.size(); }
		[[nodiscard]] std::size_t GetEmptySlotCount() const noexcept;
		[[nodiscard]] bool IsFixedSize() const noexcept { return m_IsFixedSize; }
		[[nodiscard]] uint64 GetNextInstanceId() const noexcept { return m_NextInstanceId; }

		void Clear();
		void Reset(std::size_t fixedSlotCount);

		// 구독자는 유지한 채 슬롯·용량·인스턴스 ID 상태만 교체한다 (JSON 로드/롤백용).
		void ReplaceStateFrom(const TransactionalInventory& other);
		// 직렬화 로더용 상태 직접 복원 (내부 일관성 검증은 호출측/로더가 보장).
		void RestoreRawState(bool isFixedSize, std::vector<ItemInstance> slots, uint64 nextInstanceId);

	private:
		struct SubscriberEntry
		{
			uint64 id = 0;
			InventoryDeltaCallback callback;
		};

		[[nodiscard]] TransactionalInventory CloneDataOnly() const;
		void EmitDelta(const InventoryDeltaEvent& event) const;
		void EmitDeltas(const std::vector<InventoryDeltaEvent>& events) const;

		std::vector<ItemInstance> m_Slots;
		bool m_IsFixedSize = false;
		uint64 m_NextInstanceId = 1;
		uint64 m_NextSubscriberId = 1;
		std::vector<SubscriberEntry> m_Subscribers;
	};

	// ── 장착 외형 메타데이터 ──
	struct ENGINE_API EquippedVisualInfo
	{
		EquipmentSlotType slot = EquipmentSlotType::Weapon;
		std::string definitionId;
		std::string visualMeshPath;
		std::string attachSocket;
	};

	// ── 장비 관리자 (슬롯별 GameplayTagQuery 조건 + 원자적 장착/스왑/해제) ──
	class ENGINE_API EquipmentManager
	{
	public:
		void SetSlotCondition(EquipmentSlotType slot, GameplayTagQuery query);
		void ClearSlotCondition(EquipmentSlotType slot);
		[[nodiscard]] const GameplayTagQuery* GetSlotCondition(EquipmentSlotType slot) const noexcept;
		[[nodiscard]] const std::unordered_map<EquipmentSlotType, GameplayTagQuery>& GetAllSlotConditions() const noexcept
		{
			return m_SlotConditions;
		}

		bool TryEquipFromInventory(TransactionalInventory& inventory, std::size_t slotIndex,
			EquipmentSlotType equipSlot, const GameplayTagContainer& wearerTags, const ItemDefinitionMap& defs);

		bool TryUnequipToInventory(TransactionalInventory& inventory, EquipmentSlotType equipSlot,
			const ItemDefinitionMap& defs);
		bool TryUnequipToInventory(TransactionalInventory& inventory, EquipmentSlotType equipSlot);

		[[nodiscard]] std::vector<EquippedVisualInfo> GetEquippedVisuals(const ItemDefinitionMap& defs) const;
		[[nodiscard]] std::optional<EquippedVisualInfo> GetSlotVisual(EquipmentSlotType slot,
			const ItemDefinitionMap& defs) const;
		[[nodiscard]] std::unordered_map<std::string, f32> GetTotalStatBonuses(const ItemDefinitionMap& defs) const;

		[[nodiscard]] const ItemInstance* GetEquippedItem(EquipmentSlotType slot) const noexcept;
		[[nodiscard]] bool IsSlotEquipped(EquipmentSlotType slot) const noexcept;
		[[nodiscard]] const std::unordered_map<EquipmentSlotType, ItemInstance>& GetAllEquipped() const noexcept
		{
			return m_Equipped;
		}

		void Clear() noexcept;
		void RestoreRawState(std::unordered_map<EquipmentSlotType, ItemInstance> equipped,
			std::unordered_map<EquipmentSlotType, GameplayTagQuery> slotConditions);

	private:
		std::unordered_map<EquipmentSlotType, ItemInstance> m_Equipped;
		std::unordered_map<EquipmentSlotType, GameplayTagQuery> m_SlotConditions;
	};

	// ── 퀘스트 정의 ──
	struct ENGINE_API QuestObjectiveDefinition
	{
		std::string objectiveId;
		std::string descriptionKey;
		uint32 targetCount = 1;
		// 비어 있으면 공통 목표, 비어 있지 않으면 해당 분기가 선택되었을 때만 활성화된다.
		std::string branchId;
	};

	struct ENGINE_API QuestBranchChoice
	{
		std::string branchId;
		std::string displayNameKey;
	};

	struct ENGINE_API QuestDefinition
	{
		std::string questId;
		std::string titleKey;
		std::vector<std::string> prerequisiteQuestIds;
		std::vector<QuestObjectiveDefinition> objectives;
		std::vector<QuestBranchChoice> branchChoices;
	};

	using QuestDefinitionMap = std::unordered_map<std::string, QuestDefinition>;

	// ── 퀘스트 런타임 상태 ──
	struct ENGINE_API QuestRuntimeEntry
	{
		std::string questId;
		QuestState state = QuestState::NotStarted;
		std::unordered_map<std::string, uint32> objectiveCounts;
		std::string selectedBranchId;
		bool rewardClaimed = false;
	};

	// ── 트랜잭션 퀘스트 로그 (선행 조건 · 목표 진행 · 분기 선택 · 보상 멱등성) ──
	class ENGINE_API TransactionalQuestLog
	{
	public:
		[[nodiscard]] bool CanStartQuest(const std::string& questId, const QuestDefinitionMap& defs) const noexcept;
		bool StartQuest(const std::string& questId, const QuestDefinitionMap& defs);
		bool SelectBranch(const std::string& questId, const std::string& branchId, const QuestDefinitionMap& defs);
		bool AdvanceObjective(const std::string& questId, const std::string& objectiveId, uint32 delta,
			const QuestDefinitionMap& defs);
		bool FailQuest(const std::string& questId);

		// 완료 상태에서만 정확히 1회 true를 반환한다. 중복 호출 시 false.
		bool TryClaimReward(const std::string& questId);

		[[nodiscard]] QuestState GetQuestState(const std::string& questId) const noexcept;
		[[nodiscard]] const QuestRuntimeEntry* GetEntry(const std::string& questId) const noexcept;
		[[nodiscard]] bool IsRewardClaimed(const std::string& questId) const noexcept;
		[[nodiscard]] const std::unordered_map<std::string, QuestRuntimeEntry>& GetEntries() const noexcept
		{
			return m_Entries;
		}

		void Clear() noexcept;
		void RestoreRawState(std::unordered_map<std::string, QuestRuntimeEntry> entries);

	private:
		static bool AreActiveObjectivesCompleted(const QuestRuntimeEntry& entry, const QuestDefinition& def) noexcept;

		std::unordered_map<std::string, QuestRuntimeEntry> m_Entries;
	};

	// ── 플레이어/엔티티/세이브 단위 통합 RPG 상태 ──
	struct ENGINE_API RpgPlayerState
	{
		static constexpr uint32 CurrentSchemaVersion = 1;

		std::string playerId;
		TransactionalInventory inventory;
		EquipmentManager equipment;
		TransactionalQuestLog questLog;

		explicit RpgPlayerState(std::size_t fixedInventorySlots = 0) noexcept
			: inventory(fixedInventorySlots)
		{
		}

		[[nodiscard]] bool SaveToJson(std::string& outJson) const;
		[[nodiscard]] bool LoadFromJson(std::string_view json);
	};
}
