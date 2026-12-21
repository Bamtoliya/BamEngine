#pragma once

#include "ComponentAnnotations.h"
#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace Engine
{
	// 3D 아바타 추적(VMC/MediaPipe)·휴머노이드 자동 매핑·표정/립싱크·보조 물리 제어 컴포넌트.
	// AvatarSystem이 엔티티별 독립 AvatarRuntime을 소유·갱신한다.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_AVATAR_CONTROLLER"), CATEGORY("CATEGORY_ANIMATION"))
	struct ENGINE_API AvatarControllerComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool Enabled = true;
		static constexpr auto ComponentEnableMember = &AvatarControllerComponent::Enabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_ENABLE_VMC"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		bool enableVmcReceiver = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableVmcReceiver), DISPLAY_NAME("PROP_AVATAR_VMC_BIND_IP"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		std::string vmcBindIp = "127.0.0.1";

		// 0 지정 시 OS 임시 가용 포트 할당(테스트용), 기본 VMC 표준 포트 39539
		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableVmcReceiver), RANGE(0.0, 65535.0), DISPLAY_NAME("PROP_AVATAR_VMC_PORT"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		int32 vmcPort = 39539;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_AUTO_MAP_HUMANOID"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		bool autoMapHumanoidBones = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_AUTO_MAP_BLENDSHAPES"), CATEGORY("CATEGORY_AVATAR_MAPPING"))
		bool autoMapBlendshapes = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.01, 1.0), DISPLAY_NAME("PROP_AVATAR_SMOOTHING"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		f32 smoothingAlpha = 0.5f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.05, 10.0), DISPLAY_NAME("PROP_AVATAR_TIMEOUT"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		f32 timeoutSeconds = 0.5f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.1, 30.0), DISPLAY_NAME("PROP_AVATAR_NEUTRAL_SPEED"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		f32 neutralReturnSpeed = 4.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_MIRROR"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		bool mirrorLeftRight = false;

		// 외부 표정 이름 -> 메시 MorphTarget 이름 별칭 (예: "Blink_L" -> "eyeBlinkLeft")
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_BLENDSHAPE_ALIASES"), CATEGORY("CATEGORY_AVATAR_MAPPING"))
		std::unordered_map<std::string, std::string> blendshapeAliases;

		// 외부 본 이름 -> 스켈레톤 본 이름 별칭 (비어 있으면 autoMapHumanoidBones 결과 사용)
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_BONE_ALIASES"), CATEGORY("CATEGORY_AVATAR_MAPPING"))
		std::unordered_map<std::string, std::string> boneAliases;

		// 런타임 상태 텔레메트리 (비직렬화, 에디터 인스펙터 상태 표시용)
		bool runtimeVmcListening = false;
		bool runtimeTrackingActive = false;
		uint16 runtimeBoundPort = 0u;
		uint64 runtimePacketsReceived = 0u;
		uint32 runtimeMappedHumanoidBones = 0u;
		uint32 runtimeMappedBlendshapes = 0u;
	};
}
