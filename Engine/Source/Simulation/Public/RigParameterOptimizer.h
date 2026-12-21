#pragma once

#include "ArticulatedMotionRLEnvironment.h"
#include "ArticulatedRig.h"
#include "Engine_API.h"
#include "RLPolicy.h"
#include "Types.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
	// 관절 1개의 비파괴 리깅/PD 모터 파라미터 오버라이드.
	struct ENGINE_API JointRigParamOverride
	{
		int32 bodyIndex = -1;
		f32 frequency = 10.0f;
		f32 damping = 1.0f;
		f32 maxTorque = 160.0f;
		f32 hingeMinLimit = -1.4f;
		f32 hingeMaxLimit = 1.4f;
	};

	// 최적화 시 반드시 유지해야 할 파라미터 허용 범위 제약.
	struct ENGINE_API RigOptimizationConstraints
	{
		f32 minFrequency = 2.0f;
		f32 maxFrequency = 22.0f;
		f32 minDamping = 0.25f;
		f32 maxDamping = 2.0f;
		f32 minMaxTorque = 25.0f;
		f32 maxMaxTorque = 300.0f;
		f32 absHingeLimitMax = 1.55f;
	};

	// 동일 조건 평가 지표 (포즈 오차·토크 비용·보상·실행 시간).
	struct ENGINE_API RigEvalMetrics
	{
		f32 totalReward = 0.0f;
		f32 meanPoseError = 0.0f;
		f32 maxPoseError = 0.0f;
		f32 meanTorqueCost = 0.0f;
		f32 objectiveScore = 0.0f;
		double evalTimeMs = 0.0;
		int32 stepsExecuted = 0;
	};

	// 원본 리깅 자산을 덮어쓰지 않고 별도로 저장·적용·되돌리기 가능한 오버라이드 자산 (.bamrigopt.json).
	struct ENGINE_API RigOptimizationOverride
	{
		std::string format = "bam_rig_override_v1";
		std::string targetEnvName;
		uint64_t evalSeed = 9000ull;
		int32 evalSteps = 120;
		RigOptimizationConstraints constraints{};
		std::vector<JointRigParamOverride> jointOverrides;
		RigEvalMetrics baselineMetrics{};
		RigEvalMetrics optimizedMetrics{};
		bool improved = false;

		[[nodiscard]] bool Validate(std::string& outError) const;
		bool ApplyTo(std::vector<ArticulatedBoneDesc>& descs, std::vector<JointRigParamOverride>* outBackup = nullptr) const;
		static bool Revert(std::vector<ArticulatedBoneDesc>& descs, const std::vector<JointRigParamOverride>& backup);

		bool SaveToJsonString(std::string& outJson, std::string& outError) const;
		bool LoadFromJsonString(std::string_view jsonText, std::string& outError);
		bool SaveToFile(std::string_view filePath, std::string& outError) const;
		bool LoadFromFile(std::string_view filePath, std::string& outError);
	};

	struct ENGINE_API RigOptimizationSettings
	{
		uint64_t evalSeed = 9000ull;
		uint64_t searchSeed = 2026ull;
		int32 evalSteps = 100;
		int32 iterations = 24;
		f32 poseErrorWeight = 3.0f;
		f32 torqueCostWeight = 0.25f;
		f32 rewardWeight = 0.05f;
		RigOptimizationConstraints constraints{};
	};

	struct ENGINE_API RigOptimizationComparisonReport
	{
		bool succeeded = false;
		bool improved = false;
		RigEvalMetrics baseline{};
		RigEvalMetrics optimized{};
		RigOptimizationOverride overrideAsset{};
		std::string errorMessage;
	};

	// 15절 F / 17절 C / 지침 11절 계약에 따른 관절 PD·제약 파라미터 최적화 및 동일 조건 비교기.
	class ENGINE_API RigParameterOptimizer
	{
	public:
		// 동일 seed/스텝/모션/정책 조건에서 지정 파라미터의 품질·비용을 측정한다.
		// policy가 nullptr이면 관측의 기준 각도를 직접 추종하는 결정론적 기본 PD 제어기로 평가한다.
		static RigEvalMetrics EvaluateRigConfig(
			const ArticulatedMotionRLConfig& baseConfig,
			const JointRigParamOverride& uniformJointParams,
			IRLPolicy* policy,
			uint64_t seed,
			int32 steps,
			const RigOptimizationSettings& optSettings);

		// 기준(Baseline) vs 최적 후보를 동일 조건에서 비교하고 비파괴 오버라이드 자산을 생성한다.
		static RigOptimizationComparisonReport OptimizeAndCompare(
			const ArticulatedMotionRLConfig& baseConfig,
			IRLPolicy* policy,
			const RigOptimizationSettings& settings);
	};
}
