#pragma once

#include "GameplayFeedbackService.h"
#include "DataTable.h"
#ifndef BAM_WITH_GAMEPLAY_PACK
#define BAM_WITH_GAMEPLAY_PACK 1
#endif
#if BAM_WITH_GAMEPLAY_PACK
#include "StrategyRpgHelpers.h"
#endif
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
#if BAM_WITH_GAMEPLAY_PACK
		QuestTracker Quests;
		InventoryContainer Inventory;
#endif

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
#if BAM_WITH_GAMEPLAY_PACK
				Quests.Clear();
				Inventory.Clear();
#endif
			}
			CombatEffectService::Reset();
		}
	};
}
