#pragma once

#include "GameplayFeedbackService.h"
#include "DataTable.h"
#include "StrategyRpgHelpers.h"
#include <mutex>
#include <string>
#include <unordered_map>

namespace Engine
{
	// 현재 한 번에 한 게임 세션을 실행한다. 씬 교체 중에는 이 상태를 보존한다.
	struct GameplaySession
	{
		std::mutex Mutex;
		std::unordered_map<std::string, DataTable> Tables;
		QuestTracker Quests;
		InventoryContainer Inventory;

		static GameplaySession& Get()
		{
			static GameplaySession session;
			return session;
		}

		void Reset()
		{
			{
				std::lock_guard lock(Mutex);
				Tables.clear();
				Quests.Clear();
				Inventory.Clear();
			}
			CombatEffectService::Reset();
		}
	};
}
