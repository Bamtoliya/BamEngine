#include "RigParameterOptimizer.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <glaze/glaze.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

namespace Engine
{
	// Glaze 리플렉션 DTO는 MSVC C7631 방지를 위해 외부 링크 네임스페이스에 배치한다.
	namespace RigOptDetail
	{
		struct JointOverrideDto
		{
			int32 body_index = -1;
			f32 frequency = 10.0f;
			f32 damping = 1.0f;
			f32 max_torque = 160.0f;
			f32 hinge_min_limit = -1.4f;
			f32 hinge_max_limit = 1.4f;
		};

		struct MetricsDto
		{
			f32 total_reward = 0.0f;
			f32 mean_pose_error = 0.0f;
			f32 max_pose_error = 0.0f;
			f32 mean_torque_cost = 0.0f;
			f32 objective_score = 0.0f;
			double eval_time_ms = 0.0;
			int32 steps_executed = 0;
		};

		struct ConstraintsDto
		{
			f32 min_frequency = 2.0f;
			f32 max_frequency = 22.0f;
			f32 min_damping = 0.25f;
			f32 max_damping = 2.0f;
			f32 min_max_torque = 25.0f;
			f32 max_max_torque = 300.0f;
			f32 abs_hinge_limit_max = 1.55f;
		};

		struct RigOverrideFileDto
		{
			std::string format;
			std::string target_env_name;
			uint64_t eval_seed = 0ull;
			int32 eval_steps = 0;
			bool improved = false;
			ConstraintsDto constraints;
			std::vector<JointOverrideDto> joint_overrides;
			MetricsDto baseline_metrics;
			MetricsDto optimized_metrics;
		};
	}

	namespace
	{
		using namespace RigOptDetail;

		bool IsFiniteAndValidConstraint(const RigOptimizationConstraints& c)
		{
			return std::isfinite(c.minFrequency) && std::isfinite(c.maxFrequency) && c.minFrequency > 0.0f && c.minFrequency <= c.maxFrequency &&
				std::isfinite(c.minDamping) && std::isfinite(c.maxDamping) && c.minDamping >= 0.0f && c.minDamping <= c.maxDamping &&
				std::isfinite(c.minMaxTorque) && std::isfinite(c.maxMaxTorque) && c.minMaxTorque > 0.0f && c.minMaxTorque <= c.maxMaxTorque &&
				std::isfinite(c.absHingeLimitMax) && c.absHingeLimitMax > 0.0f;
		}

		bool ValidateJointOverride(const JointRigParamOverride& j, const RigOptimizationConstraints& c, std::string& outError)
		{
			if (j.bodyIndex < 1)
			{
				outError = "Joint override bodyIndex must be >= 1.";
				return false;
			}
			if (!std::isfinite(j.frequency) || j.frequency < c.minFrequency || j.frequency > c.maxFrequency)
			{
				outError = "Joint override frequency out of allowed constraint range.";
				return false;
			}
			if (!std::isfinite(j.damping) || j.damping < c.minDamping || j.damping > c.maxDamping)
			{
				outError = "Joint override damping out of allowed constraint range.";
				return false;
			}
			if (!std::isfinite(j.maxTorque) || j.maxTorque < c.minMaxTorque || j.maxTorque > c.maxMaxTorque)
			{
				outError = "Joint override maxTorque out of allowed constraint range.";
				return false;
			}
			if (!std::isfinite(j.hingeMinLimit) || !std::isfinite(j.hingeMaxLimit) ||
				j.hingeMinLimit >= j.hingeMaxLimit ||
				std::abs(j.hingeMinLimit) > c.absHingeLimitMax ||
				std::abs(j.hingeMaxLimit) > c.absHingeLimitMax)
			{
				outError = "Joint override hinge limits out of allowed constraint range.";
				return false;
			}
			return true;
		}

		MetricsDto ToDto(const RigEvalMetrics& m)
		{
			return { m.totalReward, m.meanPoseError, m.maxPoseError, m.meanTorqueCost, m.objectiveScore, m.evalTimeMs, m.stepsExecuted };
		}

		RigEvalMetrics FromDto(const MetricsDto& d)
		{
			return { d.total_reward, d.mean_pose_error, d.max_pose_error, d.mean_torque_cost, d.objective_score, d.eval_time_ms, d.steps_executed };
		}

		JointRigParamOverride ClampToConstraints(JointRigParamOverride p, const RigOptimizationConstraints& c)
		{
			p.frequency = std::clamp(p.frequency, c.minFrequency, c.maxFrequency);
			p.damping = std::clamp(p.damping, c.minDamping, c.maxDamping);
			p.maxTorque = std::clamp(p.maxTorque, c.minMaxTorque, c.maxMaxTorque);
			p.hingeMinLimit = std::clamp(p.hingeMinLimit, -c.absHingeLimitMax, -0.05f);
			p.hingeMaxLimit = std::clamp(p.hingeMaxLimit, 0.05f, c.absHingeLimitMax);
			return p;
		}
	}

	bool RigOptimizationOverride::Validate(std::string& outError) const
	{
		outError.clear();
		if (format != "bam_rig_override_v1")
		{
			outError = "Unsupported rig override format (expected bam_rig_override_v1).";
			return false;
		}
		if (!IsFiniteAndValidConstraint(constraints))
		{
			outError = "Invalid rig optimization constraints.";
			return false;
		}
		if (jointOverrides.empty())
		{
			outError = "Rig override must contain at least one joint override.";
			return false;
		}
		for (const auto& j : jointOverrides)
		{
			if (!ValidateJointOverride(j, constraints, outError))
				return false;
		}
		return true;
	}

	bool RigOptimizationOverride::ApplyTo(std::vector<ArticulatedBoneDesc>& descs, std::vector<JointRigParamOverride>* outBackup) const
	{
		std::string err;
		if (!Validate(err)) return false;

		for (const auto& j : jointOverrides)
		{
			if (j.bodyIndex < 0 || static_cast<std::size_t>(j.bodyIndex) >= descs.size())
				return false;
		}

		if (outBackup)
		{
			outBackup->clear();
			outBackup->reserve(jointOverrides.size());
			for (const auto& j : jointOverrides)
			{
				const auto& d = descs[static_cast<std::size_t>(j.bodyIndex)];
				JointRigParamOverride b{};
				b.bodyIndex = j.bodyIndex;
				b.frequency = d.motor.frequency;
				b.damping = d.motor.damping;
				b.maxTorque = d.motor.maxTorque;
				b.hingeMinLimit = d.hingeMinLimit;
				b.hingeMaxLimit = d.hingeMaxLimit;
				outBackup->push_back(b);
			}
		}

		for (const auto& j : jointOverrides)
		{
			auto& d = descs[static_cast<std::size_t>(j.bodyIndex)];
			d.motor.frequency = j.frequency;
			d.motor.damping = j.damping;
			d.motor.maxTorque = j.maxTorque;
			d.hingeMinLimit = j.hingeMinLimit;
			d.hingeMaxLimit = j.hingeMaxLimit;
		}
		return true;
	}

	bool RigOptimizationOverride::Revert(std::vector<ArticulatedBoneDesc>& descs, const std::vector<JointRigParamOverride>& backup)
	{
		for (const auto& b : backup)
		{
			if (b.bodyIndex < 0 || static_cast<std::size_t>(b.bodyIndex) >= descs.size())
				return false;
		}
		for (const auto& b : backup)
		{
			auto& d = descs[static_cast<std::size_t>(b.bodyIndex)];
			d.motor.frequency = b.frequency;
			d.motor.damping = b.damping;
			d.motor.maxTorque = b.maxTorque;
			d.hingeMinLimit = b.hingeMinLimit;
			d.hingeMaxLimit = b.hingeMaxLimit;
		}
		return true;
	}

	bool RigOptimizationOverride::SaveToJsonString(std::string& outJson, std::string& outError) const
	{
		if (!Validate(outError)) return false;

		RigOverrideFileDto dto{};
		dto.format = format;
		dto.target_env_name = targetEnvName;
		dto.eval_seed = evalSeed;
		dto.eval_steps = evalSteps;
		dto.improved = improved;
		dto.constraints = {
			constraints.minFrequency, constraints.maxFrequency,
			constraints.minDamping, constraints.maxDamping,
			constraints.minMaxTorque, constraints.maxMaxTorque,
			constraints.absHingeLimitMax
		};
		dto.joint_overrides.reserve(jointOverrides.size());
		for (const auto& j : jointOverrides)
		{
			dto.joint_overrides.push_back({ j.bodyIndex, j.frequency, j.damping, j.maxTorque, j.hingeMinLimit, j.hingeMaxLimit });
		}
		dto.baseline_metrics = ToDto(baselineMetrics);
		dto.optimized_metrics = ToDto(optimizedMetrics);

		constexpr glz::opts kWriteOpts{ .prettify = true };
		if (const auto ec = glz::write<kWriteOpts>(dto, outJson); ec)
		{
			outError = "Failed to serialize rig override JSON.";
			return false;
		}
		return true;
	}

	bool RigOptimizationOverride::LoadFromJsonString(std::string_view jsonText, std::string& outError)
	{
		outError.clear();
		RigOverrideFileDto dto{};
		constexpr glz::opts kReadOpts{ .error_on_unknown_keys = false };
		if (const auto ec = glz::read<kReadOpts>(dto, jsonText); ec)
		{
			outError = "Failed to parse rig override JSON.";
			return false;
		}

		RigOptimizationOverride candidate{};
		candidate.format = std::move(dto.format);
		candidate.targetEnvName = std::move(dto.target_env_name);
		candidate.evalSeed = dto.eval_seed;
		candidate.evalSteps = dto.eval_steps;
		candidate.improved = dto.improved;
		candidate.constraints = {
			dto.constraints.min_frequency, dto.constraints.max_frequency,
			dto.constraints.min_damping, dto.constraints.max_damping,
			dto.constraints.min_max_torque, dto.constraints.max_max_torque,
			dto.constraints.abs_hinge_limit_max
		};
		candidate.jointOverrides.reserve(dto.joint_overrides.size());
		for (const auto& j : dto.joint_overrides)
		{
			candidate.jointOverrides.push_back({ j.body_index, j.frequency, j.damping, j.max_torque, j.hinge_min_limit, j.hinge_max_limit });
		}
		candidate.baselineMetrics = FromDto(dto.baseline_metrics);
		candidate.optimizedMetrics = FromDto(dto.optimized_metrics);

		if (!candidate.Validate(outError))
			return false;

		*this = std::move(candidate);
		return true;
	}

	bool RigOptimizationOverride::SaveToFile(std::string_view filePath, std::string& outError) const
	{
		std::string json;
		if (!SaveToJsonString(json, outError)) return false;

		const std::wstring wide = Unicode::Utf8ToWide(filePath);
		const std::filesystem::path p = PlatformPath::IsVirtualUri(wide) ? PlatformPath::ResolveUri(wide) : std::filesystem::path(wide);
		if (p.has_parent_path())
		{
			std::error_code fsEc;
			std::filesystem::create_directories(p.parent_path(), fsEc);
		}
		std::ofstream out(p, std::ios::binary | std::ios::trunc);
		if (!out.is_open())
		{
			outError = "Failed to open output file for rig override: " + std::string(filePath);
			return false;
		}
		out.write(json.data(), static_cast<std::streamsize>(json.size()));
		if (!out.good())
		{
			outError = "Failed to write rig override file: " + std::string(filePath);
			return false;
		}
		return true;
	}

	bool RigOptimizationOverride::LoadFromFile(std::string_view filePath, std::string& outError)
	{
		outError.clear();
		const std::wstring wide = Unicode::Utf8ToWide(filePath);
		std::filesystem::path resolved = PlatformPath::IsVirtualUri(wide) ? PlatformPath::ResolveUri(wide) : std::filesystem::path(wide);
		std::error_code fsEc;
		if (!PlatformPath::IsVirtualUri(wide) && !std::filesystem::is_regular_file(resolved, fsEc))
		{
			const std::filesystem::path proj = PlatformPath::ResolveProjectRelative(resolved);
			if (std::filesystem::is_regular_file(proj, fsEc))
				resolved = proj;
		}
		std::ifstream in(resolved, std::ios::binary);
		if (!in.is_open())
		{
			outError = "Failed to open rig override file: " + std::string(filePath);
			return false;
		}
		std::ostringstream ss;
		ss << in.rdbuf();
		return LoadFromJsonString(ss.str(), outError);
	}

	RigEvalMetrics RigParameterOptimizer::EvaluateRigConfig(
		const ArticulatedMotionRLConfig& baseConfig,
		const JointRigParamOverride& uniformJointParams,
		IRLPolicy* policy,
		uint64_t seed,
		int32 steps,
		const RigOptimizationSettings& optSettings)
	{
		ArticulatedMotionRLConfig cfg = baseConfig;
		cfg.MotorFrequency = uniformJointParams.frequency;
		cfg.MotorDamping = uniformJointParams.damping;
		cfg.MotorMaxTorque = uniformJointParams.maxTorque;
		cfg.HingeMinLimit = uniformJointParams.hingeMinLimit;
		cfg.HingeMaxLimit = uniformJointParams.hingeMaxLimit;
		cfg.MaxSteps = std::max(steps, 1);

		ArticulatedMotionRLEnvironment env(cfg);
		const int32 numJoints = env.GetNumJoints();
		RLObservation obs = env.Reset(seed);

		std::vector<f32> actionBuf(static_cast<std::size_t>(numJoints), 0.0f);
		double poseErrSum = 0.0;
		f32 maxPoseErr = 0.0f;
		double torqueCostSum = 0.0;
		f32 totalReward = 0.0f;
		int32 executed = 0;

		const f32 torqueScale = std::max(cfg.MotorMaxTorque * cfg.FixedDeltaTime, 1.0f);
		const auto tStart = std::chrono::steady_clock::now();

		for (int32 s = 0; s < cfg.MaxSteps; ++s)
		{
			RLAction act{};
			act.Type = ERLActionType::Continuous;

			if (policy && policy->IsLoaded() && policy->GetObservationDim() == obs.Size() && policy->GetActionDim() == static_cast<std::size_t>(numJoints))
			{
				if (policy->Evaluate(obs.Data, actionBuf))
					act.ContinuousActions = actionBuf;
				else
					act.ContinuousActions.assign(static_cast<std::size_t>(numJoints), 0.0f);
			}
			else
			{
				// 정책이 없을 때의 기준 제어기: 관측의 refAngle을 직접 추종(기존 PD 제어선 비교용)
				act.ContinuousActions.resize(static_cast<std::size_t>(numJoints), 0.0f);
				for (int32 j = 0; j < numJoints; ++j)
				{
					const std::size_t refIdx = 10u + static_cast<std::size_t>(j) * 4u + 2u;
					const f32 refAngle = (refIdx < obs.Data.size()) ? obs.Data[refIdx] : 0.0f;
					act.ContinuousActions[static_cast<std::size_t>(j)] = std::clamp(refAngle / cfg.ActionAngleScale, -1.0f, 1.0f);
				}
			}

			RLStepResult res = env.Step(act);
			obs = std::move(res.Observation);
			totalReward += std::isfinite(res.Reward) ? res.Reward : 0.0f;
			++executed;

			const f32 stepPoseErr = std::isfinite(env.GetLastMeanPoseError()) ? env.GetLastMeanPoseError() : 10.0f;
			poseErrSum += static_cast<double>(stepPoseErr);
			maxPoseErr = std::max(maxPoseErr, stepPoseErr);

			// 실제 Jolt 모터 토크 임펄스 비용 합산
			f32 stepTorqueSq = 0.0f;
			for (int32 j = 0; j < numJoints; ++j)
			{
				PhysicsJointState3D jState{};
				if (env.GetScene() && env.GetRig().GetJointState(*env.GetScene(), static_cast<std::size_t>(j + 1), jState) && jState.valid)
				{
					const f32 tn = jState.motorTorqueImpulse.z / torqueScale;
					if (std::isfinite(tn)) stepTorqueSq += tn * tn;
				}
			}
			torqueCostSum += static_cast<double>(stepTorqueSq) / static_cast<double>(std::max(numJoints, 1));

			if (res.Terminated || res.Truncated)
				break;
		}

		const auto tEnd = std::chrono::steady_clock::now();

		RigEvalMetrics metrics{};
		metrics.totalReward = totalReward;
		metrics.stepsExecuted = executed;
		metrics.meanPoseError = executed > 0 ? static_cast<f32>(poseErrSum / static_cast<double>(executed)) : 0.0f;
		metrics.maxPoseError = maxPoseErr;
		metrics.meanTorqueCost = executed > 0 ? static_cast<f32>(torqueCostSum / static_cast<double>(executed)) : 0.0f;
		metrics.evalTimeMs = std::chrono::duration<double, std::milli>(tEnd - tStart).count();
		metrics.objectiveScore = optSettings.rewardWeight * metrics.totalReward -
			optSettings.poseErrorWeight * metrics.meanPoseError -
			optSettings.torqueCostWeight * metrics.meanTorqueCost;
		return metrics;
	}

	RigOptimizationComparisonReport RigParameterOptimizer::OptimizeAndCompare(
		const ArticulatedMotionRLConfig& baseConfig,
		IRLPolicy* policy,
		const RigOptimizationSettings& settings)
	{
		RigOptimizationComparisonReport report{};
		if (!IsFiniteAndValidConstraint(settings.constraints) || settings.evalSteps <= 0 || settings.iterations <= 0)
		{
			report.errorMessage = "Invalid RigOptimizationSettings or constraints.";
			return report;
		}

		const int32 linkCount = std::clamp(baseConfig.LinkCount, 2, 8);
		const int32 numJoints = linkCount - 1;

		JointRigParamOverride baselineParam{};
		baselineParam.bodyIndex = 1;
		baselineParam.frequency = baseConfig.MotorFrequency;
		baselineParam.damping = baseConfig.MotorDamping;
		baselineParam.maxTorque = baseConfig.MotorMaxTorque;
		baselineParam.hingeMinLimit = baseConfig.HingeMinLimit;
		baselineParam.hingeMaxLimit = baseConfig.HingeMaxLimit;
		baselineParam = ClampToConstraints(baselineParam, settings.constraints);

		report.baseline = EvaluateRigConfig(baseConfig, baselineParam, policy, settings.evalSeed, settings.evalSteps, settings);

		JointRigParamOverride bestParam = baselineParam;
		RigEvalMetrics bestMetrics = report.baseline;

		// 결정론적 탐색(전역 후보 + 국소 섭동 힐클라이밍)으로 제약 내 최적 PD 게인 탐색
		std::mt19937_64 rng(settings.searchSeed);
		std::uniform_real_distribution<f32> freqGlobal(settings.constraints.minFrequency, settings.constraints.maxFrequency);
		std::uniform_real_distribution<f32> dampGlobal(settings.constraints.minDamping, settings.constraints.maxDamping);
		std::uniform_real_distribution<f32> torqueGlobal(settings.constraints.minMaxTorque, settings.constraints.maxMaxTorque);
		std::normal_distribution<f32> normalDist(0.0f, 1.0f);

		const int32 globalExploreCount = std::max(settings.iterations / 2, 1);
		for (int32 iter = 0; iter < settings.iterations; ++iter)
		{
			JointRigParamOverride candidate = bestParam;
			if (iter < globalExploreCount)
			{
				candidate.frequency = freqGlobal(rng);
				candidate.damping = dampGlobal(rng);
				candidate.maxTorque = torqueGlobal(rng);
			}
			else
			{
				const f32 decay = 1.0f - static_cast<f32>(iter - globalExploreCount) / static_cast<f32>(std::max(settings.iterations - globalExploreCount, 1));
				const f32 scale = 0.25f * std::max(decay, 0.15f);
				candidate.frequency += normalDist(rng) * (settings.constraints.maxFrequency - settings.constraints.minFrequency) * scale;
				candidate.damping += normalDist(rng) * (settings.constraints.maxDamping - settings.constraints.minDamping) * scale;
				candidate.maxTorque += normalDist(rng) * (settings.constraints.maxMaxTorque - settings.constraints.minMaxTorque) * scale;
			}
			candidate = ClampToConstraints(candidate, settings.constraints);

			const RigEvalMetrics candMetrics = EvaluateRigConfig(baseConfig, candidate, policy, settings.evalSeed, settings.evalSteps, settings);
			if (std::isfinite(candMetrics.objectiveScore) && candMetrics.objectiveScore > bestMetrics.objectiveScore)
			{
				bestParam = candidate;
				bestMetrics = candMetrics;
			}
		}

		report.optimized = bestMetrics;
		report.improved = (bestMetrics.objectiveScore > report.baseline.objectiveScore + 1.0e-4f);

		report.overrideAsset.format = "bam_rig_override_v1";
		report.overrideAsset.targetEnvName = baseConfig.Name;
		report.overrideAsset.evalSeed = settings.evalSeed;
		report.overrideAsset.evalSteps = settings.evalSteps;
		report.overrideAsset.constraints = settings.constraints;
		report.overrideAsset.baselineMetrics = report.baseline;
		report.overrideAsset.optimizedMetrics = report.optimized;
		report.overrideAsset.improved = report.improved;
		report.overrideAsset.jointOverrides.clear();
		report.overrideAsset.jointOverrides.reserve(static_cast<std::size_t>(numJoints));
		for (int32 j = 0; j < numJoints; ++j)
		{
			JointRigParamOverride entry = bestParam;
			entry.bodyIndex = j + 1;
			report.overrideAsset.jointOverrides.push_back(entry);
		}

		report.succeeded = true;
		return report;
	}
}
