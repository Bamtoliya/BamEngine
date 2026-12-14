#pragma once

#include "Macro.h"

BEGIN(Engine)

class RuntimeLifecycleHooks;

// 기본 내장 도메인 훅(전투 시간 배율·엔티티 히트스톱, 씬 날씨·젖음 갱신, GameplaySession 정리)을 등록한다.
void RegisterDefaultRuntimeFeatureHooks(RuntimeLifecycleHooks& hooks);

END
