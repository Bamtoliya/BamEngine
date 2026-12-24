#pragma once

#include "ResourceHandle.h"
#include "Animation.h"
#include "Skeleton.h"
#include "BlendTree1D.h"
#include "BlendTree2D.h"
#include "ReflectionMacro.h"
#include "AnimationEvaluator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

BEGIN(Engine)

ENUM()
enum class EAnimatorParamType : uint8
{
	Float,
	Int,
	Bool,
	Trigger
};

STRUCT()
struct ENGINE_API AnimatorParameter
{
	REFLECT_BODY()
		PROPERTY(EDITABLE)
		EAnimatorParamType type = EAnimatorParamType::Float;
	PROPERTY(EDITABLE)
		float floatValue = 0.0f;
	PROPERTY(EDITABLE)
		int32 intValue = 0;
	PROPERTY(EDITABLE)
		bool boolValue = false;
};

class ENGINE_API AnimatorParameters
{
public:
	void SetFloat(const std::string& name, float value);
	void SetInt(const std::string& name, int32 value);
	void SetBool(const std::string& name, bool value);
	void SetTrigger(const std::string& name);
	void ResetTrigger(const std::string& name);
	float GetFloat(const std::string& name, float defaultValue = 0.0f) const;
	int32 GetInt(const std::string& name, int32 defaultValue = 0) const;
	bool GetBool(const std::string& name, bool defaultValue = false) const;
	bool GetTrigger(const std::string& name) const;
	const std::unordered_map<std::string, AnimatorParameter>& GetAll() const { return m_parameters; }
	std::unordered_map<std::string, AnimatorParameter>& GetAll() { return m_parameters; }
private:
	std::unordered_map<std::string, AnimatorParameter> m_parameters;
};

ENUM()
enum class EConditionMode : uint8
{
	Greater,
	Less,
	Equal,
	NotEqual,
	IfTrue,
	IfFalse
};

STRUCT()
struct ENGINE_API TransitionCondition
{
	REFLECT_BODY()

		PROPERTY(EDITABLE)
		std::string parameterName;

	PROPERTY(EDITABLE)
		EConditionMode mode = EConditionMode::Greater;

	PROPERTY(EDITABLE)
		float threshold = 0.0f;

	bool Evaluate(const AnimatorParameters& params) const;
};

STRUCT()
struct ENGINE_API AnimNotify
{
	REFLECT_BODY()
		PROPERTY(EDITABLE)
		std::string name; // 노티파이 식별자 (예: "Footstep_L", "Attack_Hit")
	PROPERTY(EDITABLE)
		float triggerTime = 0.0f; // 상태 타임라인 내 발동 시간 (초)
	PROPERTY(EDITABLE)
		std::string payload; // 전달할 추가 파라미터 (예: 사운드 키, 소켓 이름 등)
	bool operator==(const AnimNotify& other) const {
		return name == other.name && std::abs(triggerTime - other.triggerTime) < 0.0001f && payload == other.payload;
	}
};
struct ENGINE_API AnimNotifyEvent
{
	std::string stateName;
	std::string notifyName;
	std::string payload;
	float triggerTime = 0.0f;
};

STRUCT()
struct ENGINE_API AnimState
{
	REFLECT_BODY()

		PROPERTY(EDITABLE)
		std::string name;

	PROPERTY(EDITABLE)
		ResourceHandle<Animation> clip;

	PROPERTY(EDITABLE)
		bool isBlendTree = false;
	PROPERTY(EDITABLE)
		BlendTree1D blendTree;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	bool useBlendTree2D = false;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	BlendTree2D blendTree2D;

	bool IsBlendTree2D() const { return isBlendTree && useBlendTree2D; }

	PROPERTY(EDITABLE)
		float playRate = 1.0f;

	PROPERTY(EDITABLE)
	bool isLooping = true;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_LOOP_BLEND_DURATION"))
	float loopBlendDuration = 0.05f;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::vector<AnimNotify> notifies;

	bool IsBlendTree() const { return isBlendTree; }
};

ENUM()
enum class ETransitionConditionLogic : uint8
{
	All,
	Any
};

STRUCT()
struct ENGINE_API TransitionConditionGroup
{
	REFLECT_BODY()

		PROPERTY(EDITABLE)
		ETransitionConditionLogic conditionLogic = ETransitionConditionLogic::All;

	PROPERTY(EDITABLE)
		std::vector<TransitionCondition> conditions;
};

STRUCT()
struct ENGINE_API AnimTransition
{
	REFLECT_BODY()

		PROPERTY(EDITABLE)
		std::string sourceState;

	PROPERTY(EDITABLE)
		std::string targetState;

	PROPERTY(EDITABLE)
		float duration = 0.25f;

	PROPERTY(EDITABLE)
		bool hasExitTime = false;

	PROPERTY(EDITABLE)
		float exitTime = 0.9f;

	PROPERTY(EDITABLE)
		std::vector<TransitionCondition> conditions;

	PROPERTY(EDITABLE, ALLOW_MISSING)
		ETransitionConditionLogic conditionLogic = ETransitionConditionLogic::All;

	PROPERTY(EDITABLE, ALLOW_MISSING)
		ETransitionConditionLogic groupLogic = ETransitionConditionLogic::All;

	PROPERTY(EDITABLE, ALLOW_MISSING)
		std::vector<TransitionConditionGroup> conditionGroups;

	PROPERTY(EDITABLE, ALLOW_MISSING)
		bool fromAnyState = false;

	bool CanTransition(float currentNormalizedTime, const AnimatorParameters& params) const;
	void ConsumeMatchedTriggers(AnimatorParameters& params) const;
};

CLASS()
class ENGINE_API AnimatorStateMachine
{
	REFLECT_BODY()

public:
	PROPERTY(EDITABLE)
		std::string defaultState;

	PROPERTY(EDITABLE)
		std::vector<AnimState> states;

	PROPERTY(EDITABLE)
		std::vector<AnimTransition> transitions;

	PROPERTY(EDITABLE)
		std::unordered_map<std::string, AnimatorParameter> defaultParameters;

	PROPERTY(ALLOW_MISSING)
	std::unordered_map<std::string, std::array<float, 2>> editorNodePositions;

	const AnimState* FindState(const std::string& name) const;
	std::vector<const AnimTransition*> GetTransitionsFrom(const std::string& stateName) const;

	bool SaveToFile(const std::string& filePath) const;
	bool LoadFromFile(const std::string& filePath);
	static std::filesystem::path ResolveControllerPath(const std::filesystem::path& path);
};

class ENGINE_API AnimatorRuntimeState
{
public:
    // Keep the exported special members in one translation unit so all consumers
    // use the same runtime-state layout, including added motion sample vectors.
    AnimatorRuntimeState();
    ~AnimatorRuntimeState();
    AnimatorRuntimeState(const AnimatorRuntimeState&);
    AnimatorRuntimeState(AnimatorRuntimeState&&) noexcept;
    AnimatorRuntimeState& operator=(const AnimatorRuntimeState&);
    AnimatorRuntimeState& operator=(AnimatorRuntimeState&&) noexcept;

	void BindStateMachine(const std::shared_ptr<AnimatorStateMachine>& sm);
	void Reset();
	bool HasStateMachine() const { return m_stateMachine != nullptr; }
	const std::shared_ptr<AnimatorStateMachine>& GetStateMachine() const { return m_stateMachine; }

	void UpdateLocalPose(float dt, const Skeleton& skeleton, std::vector<BoneLocalPose>& outLocalPose);
    // Advance the same state machine without requiring skin data.
    void UpdateModelMotion(float dt);
    const std::vector<ModelMotionSample>& GetModelCurrentSamples() const { return m_modelCurrentSamples; }
    const std::vector<ModelMotionSample>& GetModelTargetSamples() const { return m_modelTargetSamples; }
    float GetModelTransitionAlpha() const { return m_modelTransitionAlpha; }

	void SetFloat(const std::string& name, float value) { m_parameters.SetFloat(name, value); }
	void SetInt(const std::string& name, int32 value) { m_parameters.SetInt(name, value); }
	void SetBool(const std::string& name, bool value) { m_parameters.SetBool(name, value); }
	void SetTrigger(const std::string& name) { m_parameters.SetTrigger(name); }

	float GetFloat(const std::string& name) const { return m_parameters.GetFloat(name); }
	int32 GetInt(const std::string& name) const { return m_parameters.GetInt(name); }
	bool GetBool(const std::string& name) const { return m_parameters.GetBool(name); }

	const std::string& GetCurrentStateName() const { return m_currentStateName; }
	[[nodiscard]] std::optional<vec2> GetCurrentBlendInput() const { return m_currentBlendInput; }
	const Animation* GetCurrentClip() const;
	bool IsTransitioning() const { return m_isTransitioning; }
	std::string_view GetTransitionTargetStateName() const
	{
		return m_isTransitioning ? std::string_view{ m_targetStateName } : std::string_view{};
	}
	float GetTransitionProgress() const { return m_transitionDuration > 0.0f ? (m_transitionElapsed / m_transitionDuration) : 1.0f; }

	float GetStateTime() const { return m_currentStateTime; }
	void SetStateTime(float time) { m_currentStateTime = std::max(0.0f, time); }

	const std::vector<AnimNotifyEvent>& GetTriggeredNotifies() const { return m_triggeredNotifies; }
	std::vector<AnimNotifyEvent> PopTriggeredNotifies() { auto res = std::move(m_triggeredNotifies); m_triggeredNotifies.clear(); return res; }

	AnimatorParameters& GetParameters() { return m_parameters; }
	const AnimatorParameters& GetParameters() const { return m_parameters; }

private:
	std::shared_ptr<AnimatorStateMachine> m_stateMachine;
	AnimatorParameters m_parameters;

	std::string m_currentStateName;
	float m_currentStateTime = 0.0f;

	bool m_isTransitioning = false;
	std::string m_targetStateName;
	float m_targetStateTime = 0.0f;
	float m_transitionElapsed = 0.0f;
	float m_transitionDuration = 0.25f;

	float m_previousStateTime = 0.0f;
	std::vector<AnimNotifyEvent> m_triggeredNotifies;
	std::vector<BoneLocalPose> m_transitionTargetPose;
	std::vector<BoneLocalPose> m_blendSamplePose;
	std::optional<vec2> m_currentBlendInput;
	std::optional<vec2> m_targetBlendInput;
    std::vector<ModelMotionSample> m_modelCurrentSamples, m_modelTargetSamples;
    float m_modelTransitionAlpha = 0.f;
    void UpdatePoseInternal(float dt, const Skeleton* skeleton, std::vector<BoneLocalPose>& outLocalPose);
	void CheckAndTriggerNotifies(const AnimState& state, float prevTime, float newTime, float duration, bool isLooping);
};

END
