#pragma once

#include "ComponentAnnotations.h"
#include "Engine_API.h"
#include "Types.h"

#include <string>

namespace Engine
{
	// 에디터·클라이언트 뷰포트에서 학습된 강화학습 정책(.json / .onnx)과 비파괴 리깅 오버라이드(.bamrigopt.json)를
	// Jolt ArticulatedRig로 실시간 재생하고 AnimatorComponent 스키닝 행렬에 반영하는 ECS 컴포넌트.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_ARTICULATED_POLICY_PLAYER"), CATEGORY("CATEGORY_ANIMATION"))
	struct ENGINE_API ArticulatedPolicyPlayerComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool Enabled = true;
		static constexpr auto ComponentEnableMember = &ArticulatedPolicyPlayerComponent::Enabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, META("AssetPicker", "RLPolicy"), DISPLAY_NAME("PROP_RL_POLICY_PATH"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		std::string policyPath;

		PROPERTY(EDITABLE, ALLOW_MISSING, META("AssetPicker", "RigOpt"), DISPLAY_NAME("PROP_RL_RIG_OVERRIDE_PATH"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		std::string rigOverridePath;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_RL_AUTO_PLAY"), CATEGORY("CATEGORY_PLAYBACK"))
		bool autoPlay = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(2.0, 8.0), DISPLAY_NAME("PROP_RL_LINK_COUNT"), CATEGORY("CATEGORY_BODY_DYNAMICS"))
		int32 linkCount = 3;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.1, 3.0), DISPLAY_NAME("PROP_RL_LINK_LENGTH"), CATEGORY("CATEGORY_BODY_DYNAMICS"))
		f32 linkLength = 0.5f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_RL_ROOT_STATIC"), CATEGORY("CATEGORY_BODY_DYNAMICS"))
		bool rootIsStatic = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.25, 10.0), DISPLAY_NAME("PROP_RL_CYCLE_DURATION"), CATEGORY("CATEGORY_PLAYBACK"))
		f32 referenceCycleDuration = 2.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.05, 1.4), DISPLAY_NAME("PROP_RL_REF_AMPLITUDE"), CATEGORY("CATEGORY_PLAYBACK"))
		f32 referenceAmplitude = 0.65f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.1, 1.5), DISPLAY_NAME("PROP_RL_ACTION_SCALE"), CATEGORY("CATEGORY_PLAYBACK"))
		f32 actionAngleScale = 1.2f;

		// 런타임 상태 텔레메트리 (비직렬화, 에디터 인스펙터 표시용)
		bool runtimePolicyLoaded = false;
		bool runtimeOverrideApplied = false;
		std::string runtimeBackendName;
		f32 runtimeLastReward = 0.0f;
		f32 runtimeLastPoseError = 0.0f;
		f32 runtimePhase = 0.0f;
		double runtimeLastInferMs = 0.0;
	};
}
