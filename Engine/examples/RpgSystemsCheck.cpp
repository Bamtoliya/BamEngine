#include "RpgInventoryEquipmentQuest.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	using namespace Engine;

	bool ApproxEqual(f32 a, f32 b, f32 eps = 0.001f)
	{
		return std::fabs(a - b) <= eps;
	}

	bool Expect(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << message << '\n';
			return false;
		}
		return true;
	}

	ItemDefinitionMap BuildTestItemDefinitions()
	{
		auto& tags = GameplayTagRegistry::Get();
		const GameplayTag tagWeapon = tags.RegisterTag("Item.Weapon.Sword");
		const GameplayTag tagDagger = tags.RegisterTag("Item.Weapon.Dagger");
		const GameplayTag tagArmor = tags.RegisterTag("Item.Armor.Plate");
		const GameplayTag tagConsumable = tags.RegisterTag("Item.Consumable.Potion");

		ItemDefinitionMap defs;

		ItemDefinition potion{};
		potion.definitionId = "potion_hp";
		potion.displayNameKey = "item.potion_hp.name";
		potion.maxStack = 10;
		potion.itemTags.AddTag(tagConsumable);
		defs[potion.definitionId] = potion;

		ItemDefinition sword{};
		sword.definitionId = "sword_iron";
		sword.displayNameKey = "item.sword_iron.name";
		sword.maxStack = 1;
		sword.itemTags.AddTag(tagWeapon);
		sword.equipmentSlot = EquipmentSlotType::Weapon;
		sword.visualMeshPath = "Assets/Meshes/Weapons/IronSword.bammesh";
		sword.attachSocket = "hand_r_socket";
		sword.statBonuses["Attack"] = 18.0f;
		sword.statBonuses["CritRate"] = 0.05f;
		defs[sword.definitionId] = sword;

		ItemDefinition dagger{};
		dagger.definitionId = "dagger_throw";
		dagger.displayNameKey = "item.dagger_throw.name";
		dagger.maxStack = 5;
		dagger.itemTags.AddTag(tagDagger);
		dagger.equipmentSlot = EquipmentSlotType::Weapon;
		dagger.visualMeshPath = "Assets/Meshes/Weapons/ThrowingDagger.bammesh";
		dagger.attachSocket = "hand_r_socket";
		dagger.statBonuses["Attack"] = 8.0f;
		defs[dagger.definitionId] = dagger;

		ItemDefinition armor{};
		armor.definitionId = "armor_plate";
		armor.displayNameKey = "item.armor_plate.name";
		armor.maxStack = 1;
		armor.itemTags.AddTag(tagArmor);
		armor.equipmentSlot = EquipmentSlotType::Armor;
		armor.visualMeshPath = "Assets/Meshes/Armor/PlateArmor.bammesh";
		armor.attachSocket = "spine_socket";
		armor.statBonuses["Defense"] = 25.0f;
		armor.statBonuses["MaxHP"] = 100.0f;
		armor.statBonuses["Attack"] = 2.0f;
		defs[armor.definitionId] = armor;

		return defs;
	}

	bool CheckInventoryTransactionsAndEvents()
	{
		const ItemDefinitionMap defs = BuildTestItemDefinitions();
		TransactionalInventory inv(4);

		std::vector<InventoryDeltaEvent> events;
		const uint64 subId = inv.SubscribeDelta([&events](const InventoryDeltaEvent& e) {
			events.push_back(e);
		});

		// 1. AddItem 성공 및 이벤트 확인
		uint64 potionId = 0;
		if (!Expect(inv.AddItem("potion_hp", 8, defs, {}, &potionId) && potionId != 0,
			"AddItem(potion_hp, 8) should succeed"))
			return false;
		if (!Expect(events.size() == 1 && events.back().type == InventoryDeltaType::Added && events.back().countDelta == 8,
			"AddItem must emit Added delta event"))
			return false;

		// 2. SplitStack 정상 분할 및 새 instanceId 발급
		if (!Expect(inv.SplitStack(0, 1, 3), "SplitStack(0 -> 1, 3) should succeed"))
			return false;
		if (!Expect(inv.GetSlot(0)->count == 5 && inv.GetSlot(1)->count == 3 &&
			inv.GetSlot(0)->instanceId != inv.GetSlot(1)->instanceId,
			"SplitStack counts or distinct instanceIds mismatch"))
			return false;
		if (!Expect(events.back().type == InventoryDeltaType::Split &&
			events.back().slotIndex == 0 && events.back().secondarySlotIndex == 1 && events.back().countDelta == 3,
			"SplitStack must emit Split delta event"))
			return false;

		// 3. SplitStack 실패 시 상태 불변 및 이벤트 미발행
		const std::size_t eventCountBeforeFail = events.size();
		if (!Expect(!inv.SplitStack(0, 1, 2), "SplitStack into occupied slot must fail"))
			return false;
		if (!Expect(!inv.SplitStack(0, 2, 0) && !inv.SplitStack(0, 2, 5), "SplitStack with 0 or >=count must fail"))
			return false;
		if (!Expect(inv.GetSlot(0)->count == 5 && inv.GetSlot(1)->count == 3 && events.size() == eventCountBeforeFail,
			"Failed SplitStack must keep state unchanged and emit no events"))
			return false;

		// 4. MoveSlot 이동 및 스왑
		if (!Expect(inv.MoveSlot(1, 2) && inv.GetSlot(1)->IsEmpty() && inv.GetSlot(2)->count == 3,
			"MoveSlot to empty slot should succeed"))
			return false;
		if (!Expect(events.back().type == InventoryDeltaType::Moved, "MoveSlot to empty should emit Moved"))
			return false;

		if (!Expect(inv.MoveSlot(0, 2) && inv.GetSlot(0)->count == 3 && inv.GetSlot(2)->count == 5,
			"MoveSlot to occupied slot should swap"))
			return false;
		if (!Expect(events.back().type == InventoryDeltaType::Swapped, "MoveSlot swap should emit Swapped"))
			return false;

		// 5. MergeStack 오버플로우 원자적 거부 (allowPartial=false)
		if (!Expect(inv.AddItem("potion_hp", 9, defs), "AddItem(potion_hp, 9) should top up and create new stack"))
			return false;
		// 슬롯 상태 확인: 슬롯0(10), 슬롯2(7) -> 합계 17 > maxStack(10)
		const uint32 slot0Before = inv.GetSlot(0)->count;
		const uint32 slot2Before = inv.GetSlot(2)->count;
		const std::size_t eventsBeforeOverflowMerge = events.size();
		if (!Expect(!inv.MergeStack(2, 0, defs, false), "MergeStack exceeding maxStack must fail atomically"))
			return false;
		if (!Expect(inv.GetSlot(0)->count == slot0Before && inv.GetSlot(2)->count == slot2Before &&
			events.size() == eventsBeforeOverflowMerge,
			"Failed MergeStack must not mutate slots or emit events"))
			return false;

		// 6. MergeStack 정상 병합
		if (!Expect(inv.RemoveItemAtSlot(0, 6), "RemoveItemAtSlot(0, 6) should succeed"))
			return false;
		if (!Expect(inv.RemoveItemAtSlot(2, 3), "RemoveItemAtSlot(2, 3) should succeed"))
			return false;
		// 슬롯0(4) + 슬롯2(4) -> 슬롯0(8), 슬롯2 비움
		if (!Expect(inv.MergeStack(2, 0, defs, false), "MergeStack within maxStack should succeed"))
			return false;
		if (!Expect(inv.GetSlot(0)->count == 8 && inv.GetSlot(2)->IsEmpty() &&
			events.back().type == InventoryDeltaType::Merged && events.back().countDelta == 4,
			"MergeStack result or Merged event mismatch"))
			return false;

		// 7. 고정 슬롯 공간 부족 AddItem 원자적 거부
		const std::size_t eventsBeforeFullFail = events.size();
		if (!Expect(!inv.AddItem("sword_iron", 5, defs), "AddItem exceeding fixed capacity must fail atomically"))
			return false;
		if (!Expect(inv.GetItemCount("sword_iron") == 0 && events.size() == eventsBeforeFullFail,
			"Failed AddItem must leave inventory completely unchanged"))
			return false;

		// 8. 구독 해제 확인
		if (!Expect(inv.UnsubscribeDelta(subId), "UnsubscribeDelta should succeed"))
			return false;
		const std::size_t eventsAfterUnsub = events.size();
		if (!Expect(inv.RemoveItem("potion_hp", 2) && events.size() == eventsAfterUnsub,
			"Unsubscribed callback must not receive further events"))
			return false;

		return true;
	}

	bool CheckEquipmentConditionsAndRollback()
	{
		auto& tags = GameplayTagRegistry::Get();
		const GameplayTag classWarrior = tags.RegisterTag("Class.Warrior");
		const GameplayTag classMage = tags.RegisterTag("Class.Mage");
		const GameplayTag stateDisarmed = tags.RegisterTag("State.Disarmed");

		const ItemDefinitionMap defs = BuildTestItemDefinitions();
		TransactionalInventory inv(4);
		EquipmentManager equipment;

		GameplayTagQuery weaponQuery;
		weaponQuery.RequireAll(classWarrior).RequireNone(stateDisarmed);
		equipment.SetSlotCondition(EquipmentSlotType::Weapon, weaponQuery);

		if (!Expect(inv.AddItem("sword_iron", 1, defs) && inv.AddItem("armor_plate", 1, defs),
			"Adding sword and armor to inventory failed"))
			return false;

		// 1. GameplayTagQuery 조건 미달(Mage) -> 장착 거부 & 상태 불변
		GameplayTagContainer mageTags;
		mageTags.AddTag(classMage);
		if (!Expect(!equipment.TryEquipFromInventory(inv, 0, EquipmentSlotType::Weapon, mageTags, defs),
			"Mage must be rejected by Warrior Weapon slot condition"))
			return false;
		if (!Expect(!equipment.IsSlotEquipped(EquipmentSlotType::Weapon) && inv.GetItemCount("sword_iron") == 1,
			"Rejected equip must leave inventory and equipment unchanged"))
			return false;

		// 2. 금지 태그(State.Disarmed) 포함 -> 장착 거부
		GameplayTagContainer disarmedWarriorTags;
		disarmedWarriorTags.AddTag(classWarrior);
		disarmedWarriorTags.AddTag(stateDisarmed);
		if (!Expect(!equipment.TryEquipFromInventory(inv, 0, EquipmentSlotType::Weapon, disarmedWarriorTags, defs),
			"Disarmed Warrior must be rejected by NoneTags condition"))
			return false;

		// 3. 정상 장착 (Weapon + Armor)
		GameplayTagContainer warriorTags;
		warriorTags.AddTag(classWarrior);
		if (!Expect(equipment.TryEquipFromInventory(inv, 0, EquipmentSlotType::Weapon, warriorTags, defs),
			"Warrior should equip sword_iron"))
			return false;
		if (!Expect(equipment.TryEquipFromInventory(inv, 1, EquipmentSlotType::Armor, warriorTags, defs),
			"Warrior should equip armor_plate"))
			return false;
		if (!Expect(inv.GetItemCount("sword_iron") == 0 && inv.GetItemCount("armor_plate") == 0,
			"Equipped items should be removed from inventory"))
			return false;

		// 4. 외형/소켓 메타데이터와 스탯 보너스 분리 집계 검증
		const auto weaponVisual = equipment.GetSlotVisual(EquipmentSlotType::Weapon, defs);
		const auto allVisuals = equipment.GetEquippedVisuals(defs);
		if (!Expect(weaponVisual.has_value() &&
			weaponVisual->visualMeshPath == "Assets/Meshes/Weapons/IronSword.bammesh" &&
			weaponVisual->attachSocket == "hand_r_socket" && allVisuals.size() == 2,
			"Equipped visual metadata mismatch"))
			return false;

		const auto bonuses = equipment.GetTotalStatBonuses(defs);
		if (!Expect(ApproxEqual(bonuses.at("Attack"), 20.0f) &&
			ApproxEqual(bonuses.at("Defense"), 25.0f) &&
			ApproxEqual(bonuses.at("MaxHP"), 100.0f) &&
			ApproxEqual(bonuses.at("CritRate"), 0.05f),
			"Total equipment stat bonuses aggregation mismatch"))
			return false;

		// 5. 공간 부족 시 스왑 완전 롤백 검증 (고정 1슬롯 인벤토리에 단검 2개 스택, Weapon 슬롯엔 검 장착 중)
		TransactionalInventory tightInv(1);
		if (!Expect(tightInv.AddItem("dagger_throw", 2, defs), "Adding 2 throwing daggers to 1-slot inv failed"))
			return false;

		std::size_t tightEventCount = 0;
		tightInv.SubscribeDelta([&tightEventCount](const InventoryDeltaEvent&) { ++tightEventCount; });

		if (!Expect(!equipment.TryEquipFromInventory(tightInv, 0, EquipmentSlotType::Weapon, warriorTags, defs),
			"Swap must fail when remaining stack occupies only slot and previous weapon cannot fit"))
			return false;
		if (!Expect(tightInv.GetSlot(0)->definitionId == "dagger_throw" && tightInv.GetSlot(0)->count == 2 &&
			equipment.GetEquippedItem(EquipmentSlotType::Weapon)->definitionId == "sword_iron" &&
			tightEventCount == 0,
			"Failed swap must completely rollback inventory, equipment, and emit zero events"))
			return false;

		// 6. 공간 부족 시 해제(Unequip) 완전 롤백 검증
		if (!Expect(!equipment.TryUnequipToInventory(tightInv, EquipmentSlotType::Weapon, defs) &&
			!equipment.TryUnequipToInventory(tightInv, EquipmentSlotType::Weapon),
			"Unequip into full fixed inventory must fail"))
			return false;
		if (!Expect(equipment.GetEquippedItem(EquipmentSlotType::Weapon)->definitionId == "sword_iron" &&
			tightEventCount == 0,
			"Failed unequip must keep item equipped and emit zero events"))
			return false;

		// 7. 여유 공간이 있는 인벤토리로 정상 해제
		if (!Expect(equipment.TryUnequipToInventory(inv, EquipmentSlotType::Weapon, defs) &&
			!equipment.IsSlotEquipped(EquipmentSlotType::Weapon) &&
			inv.GetItemCount("sword_iron") == 1,
			"Unequip into inventory with space should succeed"))
			return false;

		return true;
	}

	bool CheckQuestPrerequisitesBranchesAndIdempotency()
	{
		QuestDefinitionMap defs;

		QuestDefinition intro{};
		intro.questId = "q_intro";
		intro.titleKey = "quest.intro.title";
		intro.objectives.push_back(QuestObjectiveDefinition{ "talk_elder", "quest.intro.talk", 1, "" });
		defs[intro.questId] = intro;

		QuestDefinition dragon{};
		dragon.questId = "q_dragon";
		dragon.titleKey = "quest.dragon.title";
		dragon.prerequisiteQuestIds.push_back("q_intro");
		dragon.branchChoices.push_back(QuestBranchChoice{ "slay", "quest.dragon.branch.slay" });
		dragon.branchChoices.push_back(QuestBranchChoice{ "negotiate", "quest.dragon.branch.negotiate" });
		dragon.objectives.push_back(QuestObjectiveDefinition{ "reach_lair", "quest.dragon.lair", 1, "" });
		dragon.objectives.push_back(QuestObjectiveDefinition{ "kill_dragon", "quest.dragon.kill", 1, "slay" });
		dragon.objectives.push_back(QuestObjectiveDefinition{ "offer_tribute", "quest.dragon.tribute", 2, "negotiate" });
		defs[dragon.questId] = dragon;

		QuestDefinition side{};
		side.questId = "q_side";
		side.titleKey = "quest.side.title";
		side.objectives.push_back(QuestObjectiveDefinition{ "collect_herb", "quest.side.herb", 3, "" });
		defs[side.questId] = side;

		TransactionalQuestLog log;

		// 1. 선행 조건 미충족 시 시작 거부
		if (!Expect(!log.CanStartQuest("q_dragon", defs) && !log.StartQuest("q_dragon", defs),
			"Quest with incomplete prerequisite must not start"))
			return false;

		// 2. 선행 퀘스트 완료 전 보상 수령 거부 -> 완료 후 정확히 1회만 성공
		if (!Expect(log.StartQuest("q_intro", defs) && log.GetQuestState("q_intro") == QuestState::Active,
			"Starting q_intro failed"))
			return false;
		if (!Expect(!log.TryClaimReward("q_intro"), "Active quest must not allow reward claim"))
			return false;
		if (!Expect(log.AdvanceObjective("q_intro", "talk_elder", 1, defs) &&
			log.GetQuestState("q_intro") == QuestState::Completed,
			"Advancing q_intro objective should complete quest"))
			return false;
		if (!Expect(log.TryClaimReward("q_intro") && log.IsRewardClaimed("q_intro"),
			"First TryClaimReward on completed quest must succeed"))
			return false;
		if (!Expect(!log.TryClaimReward("q_intro"),
			"Second TryClaimReward must return false (idempotency)"))
			return false;

		// 3. 선행 조건 충족 후 분기 퀘스트 시작
		if (!Expect(log.CanStartQuest("q_dragon", defs) && log.StartQuest("q_dragon", defs),
			"q_dragon should start after q_intro completion"))
			return false;

		// 분기 선택 전 분기 전용 목표 진행 거부
		if (!Expect(!log.AdvanceObjective("q_dragon", "kill_dragon", 1, defs),
			"Branch-specific objective must not advance before selecting branch"))
			return false;

		// 공통 목표 완료해도 분기 미선택이면 Active 유지
		if (!Expect(log.AdvanceObjective("q_dragon", "reach_lair", 1, defs) &&
			log.GetQuestState("q_dragon") == QuestState::Active,
			"Quest with branchChoices must stay Active until branch is selected"))
			return false;

		// 분기 선택 (negotiate) 및 중복 선택 거부
		if (!Expect(log.SelectBranch("q_dragon", "negotiate", defs), "Selecting negotiate branch failed"))
			return false;
		if (!Expect(!log.SelectBranch("q_dragon", "slay", defs), "Selecting branch a second time must fail"))
			return false;
		if (!Expect(!log.AdvanceObjective("q_dragon", "kill_dragon", 1, defs),
			"Unselected branch objective must be rejected"))
			return false;

		// 선택된 분기 목표 완료 -> 퀘스트 완료 및 1회 보상 수령
		if (!Expect(log.AdvanceObjective("q_dragon", "offer_tribute", 1, defs) &&
			log.GetQuestState("q_dragon") == QuestState::Active &&
			log.AdvanceObjective("q_dragon", "offer_tribute", 1, defs) &&
			log.GetQuestState("q_dragon") == QuestState::Completed,
			"Selected branch objective completion should complete q_dragon"))
			return false;
		if (!Expect(log.TryClaimReward("q_dragon") && !log.TryClaimReward("q_dragon"),
			"q_dragon reward claim must succeed exactly once"))
			return false;

		// 4. 실패 퀘스트 보상 수령 거부
		if (!Expect(log.StartQuest("q_side", defs) && log.FailQuest("q_side") &&
			log.GetQuestState("q_side") == QuestState::Failed && !log.TryClaimReward("q_side"),
			"Failed quest must reject reward claim"))
			return false;

		return true;
	}

	bool CheckPlayerStateJsonRoundTripAndCorruptionRollback()
	{
		auto& tags = GameplayTagRegistry::Get();
		const GameplayTag classWarrior = tags.RegisterTag("Class.Warrior");
		const GameplayTag tagBound = tags.RegisterTag("Item.State.Soulbound");

		const ItemDefinitionMap itemDefs = BuildTestItemDefinitions();
		QuestDefinitionMap questDefs;
		QuestDefinition q1{};
		q1.questId = "q_main";
		q1.titleKey = "quest.main.title";
		q1.branchChoices.push_back(QuestBranchChoice{ "dawn", "quest.main.dawn" });
		q1.objectives.push_back(QuestObjectiveDefinition{ "escort", "quest.main.escort", 2, "dawn" });
		questDefs[q1.questId] = q1;

		RpgPlayerState original(6);
		original.playerId = "hero_001";

		GameplayTagContainer boundTags;
		boundTags.AddTag(tagBound);
		if (!Expect(original.inventory.AddItem("potion_hp", 4, itemDefs, boundTags) &&
			original.inventory.AddItem("sword_iron", 1, itemDefs) &&
			original.inventory.AddItem("armor_plate", 1, itemDefs),
			"Populating original inventory failed"))
			return false;

		GameplayTagQuery weaponCond;
		weaponCond.RequireAll(classWarrior);
		original.equipment.SetSlotCondition(EquipmentSlotType::Weapon, weaponCond);

		GameplayTagContainer warriorTags;
		warriorTags.AddTag(classWarrior);
		if (!Expect(original.equipment.TryEquipFromInventory(original.inventory, 1, EquipmentSlotType::Weapon, warriorTags, itemDefs),
			"Equipping sword_iron on original player failed"))
			return false;

		if (!Expect(original.questLog.StartQuest("q_main", questDefs) &&
			original.questLog.SelectBranch("q_main", "dawn", questDefs) &&
			original.questLog.AdvanceObjective("q_main", "escort", 2, questDefs) &&
			original.questLog.TryClaimReward("q_main"),
			"Setting up original quest state failed"))
			return false;

		// 1. JSON 저장 및 왕복 복원
		std::string savedJson;
		if (!Expect(original.SaveToJson(savedJson) && !savedJson.empty(), "RpgPlayerState::SaveToJson failed"))
			return false;

		RpgPlayerState restored;
		if (!Expect(restored.LoadFromJson(savedJson), "RpgPlayerState::LoadFromJson failed"))
			return false;

		if (!Expect(restored.playerId == "hero_001" &&
			restored.inventory.IsFixedSize() &&
			restored.inventory.GetCapacity() == 6 &&
			restored.inventory.GetItemCount("potion_hp") == 4 &&
			restored.inventory.GetItemCount("armor_plate") == 1 &&
			restored.inventory.GetSlot(0)->instanceTags.HasTag(tagBound),
			"Restored inventory state mismatch"))
			return false;

		if (!Expect(restored.equipment.IsSlotEquipped(EquipmentSlotType::Weapon) &&
			restored.equipment.GetEquippedItem(EquipmentSlotType::Weapon)->definitionId == "sword_iron" &&
			restored.equipment.GetSlotCondition(EquipmentSlotType::Weapon) != nullptr &&
			restored.equipment.GetSlotCondition(EquipmentSlotType::Weapon)->AllTags.HasTag(classWarrior),
			"Restored equipment or slot conditions mismatch"))
			return false;

		const QuestRuntimeEntry* restoredQuest = restored.questLog.GetEntry("q_main");
		if (!Expect(restoredQuest != nullptr &&
			restoredQuest->state == QuestState::Completed &&
			restoredQuest->selectedBranchId == "dawn" &&
			restoredQuest->rewardClaimed &&
			!restored.questLog.TryClaimReward("q_main"),
			"Restored quest state or reward idempotency mismatch"))
			return false;

		// 2. 손상 JSON / 잘못된 스키마 버전 시 기존 상태 완전 보존 검증
		if (!Expect(!restored.LoadFromJson("{ corrupted json !!!"), "Corrupted JSON must fail LoadFromJson"))
			return false;
		if (!Expect(!restored.LoadFromJson(R"({"SchemaVersion": 99, "PlayerId": "bad"})"),
			"Unsupported SchemaVersion must fail LoadFromJson"))
			return false;
		if (!Expect(!restored.LoadFromJson(R"({"SchemaVersion": 1, "PlayerId": "partial", "Inventory": {"IsFixedSize": true, "Capacity": 1, "NextInstanceId": 2, "Slots": [{"SlotIndex": 5, "InstanceId": 1, "DefinitionId": "potion_hp", "Count": 1, "InstanceTags": []}]}, "Equipment": {"Equipped": [], "SlotConditions": []}, "QuestLog": {"Entries": []}})"),
			"Out-of-bounds inventory slot index must fail LoadFromJson"))
			return false;

		if (!Expect(restored.playerId == "hero_001" &&
			restored.inventory.GetItemCount("potion_hp") == 4 &&
			restored.equipment.IsSlotEquipped(EquipmentSlotType::Weapon) &&
			restored.questLog.GetQuestState("q_main") == QuestState::Completed &&
			restored.questLog.IsRewardClaimed("q_main"),
			"Failed LoadFromJson calls must preserve existing RpgPlayerState completely"))
			return false;

		return true;
	}
}

int main()
{
	if (!CheckInventoryTransactionsAndEvents()) return 1;
	if (!CheckEquipmentConditionsAndRollback()) return 2;
	if (!CheckQuestPrerequisitesBranchesAndIdempotency()) return 3;
	if (!CheckPlayerStateJsonRoundTripAndCorruptionRollback()) return 4;

	std::cout << "[PASS] RpgSystemsCheck (TransactionalInventory, EquipmentManager, TransactionalQuestLog, RpgPlayerState JSON)\n";
	return 0;
}
