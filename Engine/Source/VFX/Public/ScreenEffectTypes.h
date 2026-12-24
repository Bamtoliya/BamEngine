#pragma once

#include "Engine_API.h"
#include "FloatCurve.h"
#include "Macro.h"
#include "ReflectionMacro.h"
#include "ResourceHandle.h"
#include "ScreenEffectDrawData.h"
#include "Types.h"

BEGIN(Engine)

class MaterialInterface;

// VFX 트랙·컴포넌트의 배치 좌표 공간
ENUM(DISPLAY_NAME("ENUM_VFX_ATTACH_SPACE"))
enum class EVFXAttachSpace : uint8
{
	World = 0,   // 월드/엔티티 트랜스폼 기준 (기본)
	Camera = 1   // 현재 렌더링 카메라 기준 (카메라 앞 3D 바람 터널, 렌즈 앞 입자 등)
};

// 에디터·리플렉션·게임플레이에서 사용하는 풀스크린 화면 이펙트 유형
ENUM(DISPLAY_NAME("ENUM_SCREEN_EFFECT_TYPE"))
enum class EScreenEffectType : uint8
{
	SpeedLines = 0,     // 바람 갈라지는 방사형 속도선
	RadialBlur = 1,     // 대시/충격파 중심 방사형 블러
	VignetteFlash = 2,  // 피격/저체력 화면 가장자리 비네트
	ColorFlash = 3,     // 섬광/임팩트 화면 틴트 플래시
	CustomMaterial = 4  // EMaterialDomain::PostProcess 셰이더 그래프 머티리얼
};

inline EScreenEffectBuiltinMode ToScreenEffectBuiltinMode(EScreenEffectType type) noexcept
{
	return static_cast<EScreenEffectBuiltinMode>(static_cast<uint32>(type));
}

// 게임플레이 일회성(One-Shot) 화면 이펙트 재생 디스크립터
struct ENGINE_API ScreenEffectPlayDesc
{
	EScreenEffectType type = EScreenEffectType::SpeedLines;
	ResourceHandle<MaterialInterface> customMaterial;
	f32 duration = 0.35f;
	f32 fadeIn = 0.04f;
	f32 fadeOut = 0.2f;
	f32 peakIntensity = 1.0f;
	bool useIntensityCurve = false;
	FloatCurve intensityCurve = FloatCurve::CreateSpike(1.0f, 0.15f);
	vec2 centerUV = vec2(0.5f, 0.5f);
	vec2 direction = vec2(0.0f, 0.0f);
	vec4 color = vec4(1.0f, 1.0f, 1.0f, 0.85f);
	f32 innerRadius = 0.35f;
	f32 outerRadius = 0.95f;
	f32 density = 42.0f;
	f32 speed = 14.0f;
	f32 blurStrength = 0.15f;
	int32 priority = 0;
	bool useWorldAttenuation = false;
	vec3 worldOrigin = vec3(0.0f);
	f32 attenuationRadius = 0.0f;
};

// 게임플레이 지속형(State/Channel) 화면 이펙트 제어 디스크립터 (예: 대시 속도 연동 바람 속도선)
struct ENGINE_API ScreenEffectChannelDesc
{
	EScreenEffectType type = EScreenEffectType::SpeedLines;
	ResourceHandle<MaterialInterface> customMaterial;
	f32 targetIntensity = 0.0f;     // 목표 강도 (0~1+)
	f32 blendSpeed = 8.0f;          // 초당 보간 속도 (0 이하이면 즉시 반영)
	vec2 centerUV = vec2(0.5f, 0.5f);
	vec2 direction = vec2(0.0f, 0.0f);
	vec4 color = vec4(0.92f, 0.97f, 1.0f, 0.85f);
	f32 innerRadius = 0.38f;
	f32 outerRadius = 0.95f;
	f32 density = 48.0f;
	f32 speed = 18.0f;
	f32 blurStrength = 0.12f;
	int32 priority = 0;
};

END
