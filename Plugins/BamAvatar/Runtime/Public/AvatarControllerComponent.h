#pragma once

#include "ComponentAnnotations.h"
#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace Engine
{
	ENUM(DISPLAY_NAME("ENUM_AVATAR_LIPSYNC_BLEND"))
	enum class EAvatarLipSyncBlend : uint8
	{
		Max = 0,
		Override = 1,
		Additive = 2
	};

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

		// iPhone TrueDepth / iFacialMocap (ARKit 52 BlendShapes + Head/Eye) UDP 수신
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_ENABLE_IFACIALMOCAP"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		bool enableIFacialMocap = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableIFacialMocap), DISPLAY_NAME("PROP_AVATAR_IFACIALMOCAP_BIND_IP"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		std::string iFacialMocapBindIp = "0.0.0.0";

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableIFacialMocap), RANGE(0.0, 65535.0), DISPLAY_NAME("PROP_AVATAR_IFACIALMOCAP_PORT"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		int32 iFacialMocapPort = 49983;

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

		// AF-59 실시간 마이크 립싱크 (FMOD 루프 캡처 기반 5모음 aa/ih/ou/ee/oh + jawOpen 구동)
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_ENABLE_MIC_LIPSYNC"), CATEGORY("CATEGORY_AVATAR_LIPSYNC"))
		bool enableMicLipSync = false;

		// -1 = 시스템 기본 연결 마이크, 0 이상 = FMOD 녹음 장치 인덱스 (인스펙터 콤보박스에서 선택)
		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableMicLipSync), DISPLAY_NAME("PROP_AVATAR_MIC_DEVICE_ID"), CATEGORY("CATEGORY_AVATAR_LIPSYNC"))
		int32 micDeviceId = -1;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableMicLipSync), RANGE(0.1, 8.0), DISPLAY_NAME("PROP_AVATAR_MIC_GAIN"), CATEGORY("CATEGORY_AVATAR_LIPSYNC"))
		f32 micGain = 1.6f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableMicLipSync), RANGE(0.0, 0.25), DISPLAY_NAME("PROP_AVATAR_MIC_NOISE_GATE"), CATEGORY("CATEGORY_AVATAR_LIPSYNC"))
		f32 micNoiseGate = 0.012f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableMicLipSync), DISPLAY_NAME("PROP_AVATAR_LIPSYNC_BLEND_MODE"), CATEGORY("CATEGORY_AVATAR_LIPSYNC"))
		EAvatarLipSyncBlend lipSyncBlendMode = EAvatarLipSyncBlend::Max;

		// AF-20 SpringBone 보조 물리 (머리카락·치마·리본 자동 검출 또는 원본 .vrm 메타데이터)
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_ENABLE_SPRING_BONE"), CATEGORY("CATEGORY_AVATAR_PHYSICS"))
		bool enableSpringBone = true;

		// 선택적 .vrm 원본 경로 (비어 있으면 스켈레톤 동반 .vrm 탐색 또는 본 계층 자동 구성)
		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableSpringBone), META("AssetPicker", "Vrm"), DISPLAY_NAME("PROP_AVATAR_VRM_SPRING_PATH"), CATEGORY("CATEGORY_AVATAR_PHYSICS"))
		std::string vrmSpringBonePath;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableSpringBone), RANGE(0.0, 4.0), DISPLAY_NAME("PROP_AVATAR_SPRING_STIFFNESS"), CATEGORY("CATEGORY_AVATAR_PHYSICS"))
		f32 springStiffnessScale = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableSpringBone), RANGE(0.0, 2.0), DISPLAY_NAME("PROP_AVATAR_SPRING_DRAG"), CATEGORY("CATEGORY_AVATAR_PHYSICS"))
		f32 springDragScale = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableSpringBone), RANGE(0.0, 3.0), DISPLAY_NAME("PROP_AVATAR_SPRING_GRAVITY"), CATEGORY("CATEGORY_AVATAR_PHYSICS"))
		f32 springGravityScale = 1.0f;

		// 몸통(Hips/Spine/Chest) SpringBone 충돌체를 재사용해 팔꿈치·손목의 몸통 침투를 방지한다.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_ENABLE_BODY_COLLISION"), CATEGORY("CATEGORY_AVATAR_PHYSICS"))
		bool enableArmBodyCollisionAvoidance = true;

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
		uint32 runtimeSpringBoneJoints = 0u;
		uint32 runtimeSpringBoneColliders = 0u;
		bool runtimeSpringBoneFromVrm = false;
		bool runtimeMicCapturing = false;
		std::string runtimeMicDeviceName;
		f32 runtimeMicRms = 0.0f;
		f32 runtimeMicJawOpen = 0.0f;
		f32 runtimeMicAa = 0.0f;
		f32 runtimeMicIh = 0.0f;
		f32 runtimeMicOu = 0.0f;
		f32 runtimeMicEe = 0.0f;
		f32 runtimeMicOh = 0.0f;
		std::string runtimeActiveExpressionPreset;
		std::string runtimeActivePosePreset;
	};
}
