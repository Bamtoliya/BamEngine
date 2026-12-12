#pragma once

#include "GraphAnnotations.h"
#include "GraphGameplayApi.h"
#include <cstdint>
#include <string>

namespace Engine::GraphGameplay
{
	// ── 세이브 게임 노드 (SaveGame) ──
	FUNCTION(GRAPH_CALLABLE("Save.WriteCheckpointSlot"), DISPLAY_NAME("NODE_SAVE_WRITE_CHECKPOINT_SLOT"),
		CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_DEFAULT("checkpointId", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"),
		GRAPH_PIN_NAME("checkpointId", "PIN_CHECKPOINT_ID"))
	inline bool WriteCheckpointSlot(std::string slotName, std::string checkpointId)
	{
		return GraphGameplayLibrary::WriteCheckpointSlot(slotName, checkpointId);
	}

	FUNCTION(GRAPH_CALLABLE("Save.LoadCheckpointSlot"), DISPLAY_NAME("NODE_SAVE_LOAD_CHECKPOINT_SLOT"),
		CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"))
	inline bool LoadCheckpointSlot(std::string slotName)
	{
		return GraphGameplayLibrary::LoadCheckpointSlot(slotName);
	}

	FUNCTION(GRAPH_PURE("Save.HasSlot"), DISPLAY_NAME("NODE_SAVE_HAS_SLOT"), CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"))
	inline bool HasSlot(std::string slotName)
	{
		return GraphGameplayLibrary::HasSlot(slotName);
	}

	FUNCTION(GRAPH_CALLABLE("Save.DeleteSlot"), DISPLAY_NAME("NODE_SAVE_DELETE_SLOT"), CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"))
	inline bool DeleteSlot(std::string slotName)
	{
		return GraphGameplayLibrary::DeleteSlot(slotName);
	}

	// ── 데이터 테이블 노드 (DataTable) ──
	FUNCTION(GRAPH_CALLABLE("DataTable.LoadCsv"), DISPLAY_NAME("NODE_DATA_TABLE_LOAD_CSV"),
		CATEGORY("CATEGORY_DATA_TABLE"),
		META("Graph.PinAsset.filePath", "Csv"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("filePath", ""), GRAPH_PIN_DEFAULT("keyColumn", "Id"),
		GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("filePath", "PIN_FILE_PATH"),
		GRAPH_PIN_NAME("keyColumn", "PIN_KEY_COLUMN"))
	inline bool LoadDataTableCsv(std::string tableId, std::string filePath, std::string keyColumn)
	{
		return GraphGameplayLibrary::LoadDataTableCsv(tableId, filePath, keyColumn);
	}

	FUNCTION(GRAPH_PURE("DataTable.EqualsString"), DISPLAY_NAME("NODE_DATA_TABLE_EQUALS_STRING"),
		CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("expectedValue", ""), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("expectedValue", "PIN_EXPECTED_VALUE"))
	inline bool DataTableStringEquals(std::string tableId, std::string key, std::string column, std::string expectedValue)
	{
		return GraphGameplayLibrary::GetDataTableString(tableId, key, column, "") == expectedValue;
	}

	FUNCTION(GRAPH_PURE("DataTable.GetInt"), DISPLAY_NAME("NODE_DATA_TABLE_GET_INT"), CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("defaultValue", 0), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("defaultValue", "PIN_DEFAULT_VALUE"))
	inline std::int64_t GetDataTableInt(std::string tableId, std::string key, std::string column, std::int64_t defaultValue)
	{
		return GraphGameplayLibrary::GetDataTableInt(tableId, key, column, defaultValue);
	}

	FUNCTION(GRAPH_PURE("DataTable.GetFloat"), DISPLAY_NAME("NODE_DATA_TABLE_GET_FLOAT"), CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("defaultValue", 0.0f), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("defaultValue", "PIN_DEFAULT_VALUE"))
	inline float GetDataTableFloat(std::string tableId, std::string key, std::string column, float defaultValue)
	{
		return GraphGameplayLibrary::GetDataTableFloat(tableId, key, column, defaultValue);
	}

	FUNCTION(GRAPH_PURE("DataTable.GetBool"), DISPLAY_NAME("NODE_DATA_TABLE_GET_BOOL"), CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("defaultValue", false), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("defaultValue", "PIN_DEFAULT_VALUE"))
	inline bool GetDataTableBool(std::string tableId, std::string key, std::string column, bool defaultValue)
	{
		return GraphGameplayLibrary::GetDataTableBool(tableId, key, column, defaultValue);
	}

	// ── 퀘스트 노드 (Quest) ──
	FUNCTION(GRAPH_CALLABLE("Quest.Start"), DISPLAY_NAME("NODE_QUEST_START"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_DEFAULT("targetCount", 1), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"),
		GRAPH_PIN_NAME("targetCount", "PIN_TARGET_COUNT"))
	inline bool StartQuest(std::string questId, std::int64_t targetCount)
	{
		return GraphGameplayLibrary::StartQuest(questId, targetCount);
	}

	FUNCTION(GRAPH_CALLABLE("Quest.Advance"), DISPLAY_NAME("NODE_QUEST_ADVANCE"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_DEFAULT("delta", 1), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"),
		GRAPH_PIN_NAME("delta", "PIN_DELTA"))
	inline bool AdvanceQuest(std::string questId, std::int64_t delta)
	{
		return GraphGameplayLibrary::AdvanceQuest(questId, delta);
	}

	FUNCTION(GRAPH_CALLABLE("Quest.Fail"), DISPLAY_NAME("NODE_QUEST_FAIL"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"))
	inline bool FailQuest(std::string questId)
	{
		return GraphGameplayLibrary::FailQuest(questId);
	}

	FUNCTION(GRAPH_PURE("Quest.IsCompleted"), DISPLAY_NAME("NODE_QUEST_IS_COMPLETED"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"))
	inline bool IsQuestCompleted(std::string questId)
	{
		return GraphGameplayLibrary::IsQuestCompleted(questId);
	}

	// ── 인벤토리 노드 (Inventory) ──
	FUNCTION(GRAPH_CALLABLE("Inventory.AddItem"), DISPLAY_NAME("NODE_INVENTORY_ADD_ITEM"), CATEGORY("CATEGORY_INVENTORY"),
		GRAPH_PIN_DEFAULT("itemId", ""), GRAPH_PIN_DEFAULT("count", 1), GRAPH_PIN_DEFAULT("maxStack", 99),
		GRAPH_PIN_NAME("itemId", "PIN_ITEM_ID"), GRAPH_PIN_NAME("count", "PIN_COUNT"),
		GRAPH_PIN_NAME("maxStack", "PIN_MAX_STACK"))
	inline std::int64_t AddInventoryItem(std::string itemId, std::int64_t count, std::int64_t maxStack)
	{
		return GraphGameplayLibrary::AddInventoryItem(itemId, count, maxStack);
	}

	FUNCTION(GRAPH_CALLABLE("Inventory.RemoveItem"), DISPLAY_NAME("NODE_INVENTORY_REMOVE_ITEM"),
		CATEGORY("CATEGORY_INVENTORY"),
		GRAPH_PIN_DEFAULT("itemId", ""), GRAPH_PIN_DEFAULT("count", 1), GRAPH_PIN_NAME("itemId", "PIN_ITEM_ID"),
		GRAPH_PIN_NAME("count", "PIN_COUNT"))
	inline std::int64_t RemoveInventoryItem(std::string itemId, std::int64_t count)
	{
		return GraphGameplayLibrary::RemoveInventoryItem(itemId, count);
	}

	FUNCTION(GRAPH_PURE("Inventory.GetItemCount"), DISPLAY_NAME("NODE_INVENTORY_GET_ITEM_COUNT"),
		CATEGORY("CATEGORY_INVENTORY"),
		GRAPH_PIN_DEFAULT("itemId", ""), GRAPH_PIN_NAME("itemId", "PIN_ITEM_ID"))
	inline std::int64_t GetInventoryItemCount(std::string itemId)
	{
		return GraphGameplayLibrary::GetInventoryItemCount(itemId);
	}

	FUNCTION(GRAPH_CALLABLE("Inventory.Clear"), DISPLAY_NAME("NODE_INVENTORY_CLEAR"), CATEGORY("CATEGORY_INVENTORY"))
	inline void ClearInventory()
	{
		GraphGameplayLibrary::ClearInventory();
	}
}
