#include "Runtime/Private/RuntimeFeatureBindings.h"
#include "RuntimeLifecycleHooks.h"
#include "GameplayFeedbackService.h"
#include "Gameplay/Private/GameplaySession.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "SystemPhase.h"

BEGIN(Engine)

void RegisterDefaultRuntimeFeatureHooks(RuntimeLifecycleHooks& hooks)
{
	// 1. 전역·엔티티별 히트스톱 갱신: 전역 시간 배율을 scaledDt에 반영하고, 엔티티별 히트스톱은 비스케일 dt로 만료시킨다.
	hooks.RegisterPreUpdate([](const std::vector<Scene*>& activeScenes, f32 rawDt, uint8 /*phaseMask*/, f32& inOutScaledDt)
	{
		const f32 hitstopScale = CombatEffectService::Update(rawDt);
		inOutScaledDt *= hitstopScale;
		for (Scene* scene : activeScenes)
		{
			if (!scene) continue;
			CombatEffectService::UpdateEntityHitstops(scene->GetRegistry(), rawDt);
		}
	});

	// 2. 씬 날씨 및 표면 젖음 갱신: 비일시정지 씬에서 Presentation 단계가 포함될 때만 scaledDt로 갱신한다.
	hooks.RegisterPreUpdate([](const std::vector<Scene*>& activeScenes, f32 /*rawDt*/, uint8 phaseMask, f32& inOutScaledDt)
	{
		if ((phaseMask & static_cast<uint8>(ESystemPhase::Presentation)) == 0)
			return;
		for (Scene* scene : activeScenes)
		{
			if (!scene || scene->IsPaused()) continue;
			UpdateSceneWeatherAndWetness(*scene, inOutScaledDt);
		}
	});

	// 3. 종료 시 프로세스 단일 GameplaySession 정리.
	hooks.RegisterShutdown([]()
	{
		GameplaySession::Get().Reset();
	});
}

END
