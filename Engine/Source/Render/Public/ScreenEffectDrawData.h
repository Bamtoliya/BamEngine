#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"
#include <cstdint>

BEGIN(Engine)

class MaterialInterface;

// 풀스크린 화면 이펙트 내장 셰이더 모드 (screenEffectPS.hlsl의 Mode와 동일한 값)
enum class EScreenEffectBuiltinMode : uint32
{
	SpeedLines = 0,     // 방사형 바람/질주 속도선 (+ 선택적 방사형 블러)
	RadialBlur = 1,     // 중심 방사형 블러 (+ 선택적 미세 색수차)
	VignetteFlash = 2,  // 화면 테두리 피격/경고 비네트
	ColorFlash = 3,     // 풀스크린 섬광/틴트 플래시
	CustomMaterial = 4  // EMaterialDomain::PostProcess 커스텀 머티리얼
};

// Render/PostProcess가 VFX 모듈에 직접 의존하지 않고 소비하는 프레임 단위 화면 이펙트 드로우 항목
struct ENGINE_API ScreenEffectDrawItem
{
	EScreenEffectBuiltinMode mode = EScreenEffectBuiltinMode::SpeedLines;
	f32 intensity = 0.0f;           // 최종 적용 강도 (0 이하면 스킵)
	f32 time = 0.0f;                // 애니메이션 누적 시간(초)
	f32 normalizedAge = 0.0f;       // 0~1 정규화 진행도(지속형 채널은 0.5)
	vec2 centerUV = vec2(0.5f);     // 방사형 효과 중심 UV (기본 화면 중앙)
	vec2 direction = vec2(0.0f);    // 방향성 오프셋/스크롤 벡터
	vec4 color = vec4(1.0f);        // 효과 색상(RGB) 및 기본 알파(A)
	f32 innerRadius = 0.35f;        // 중심 보호 반경 (SpeedLines/Vignette/RadialBlur)
	f32 outerRadius = 0.95f;        // 외곽 최대 반경
	f32 density = 42.0f;            // 속도선 줄기 밀도 / 노이즈 주파수
	f32 speed = 14.0f;              // 스트릭 흐름·깜빡임 속도
	f32 blurStrength = 0.15f;       // 방사형 블러 또는 색수차 보조 강도
	int32 priority = 0;             // 낮을수록 먼저 합성
	MaterialInterface* customMaterial = nullptr; // mode == CustomMaterial일 때 사용
};

END
