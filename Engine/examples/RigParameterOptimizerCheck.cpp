#include "RigParameterOptimizer.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	using namespace Engine;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[RigParameterOptimizerCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[RigParameterOptimizerCheck] PASS: " << description << '\n';
		return true;
	}
}

int main()
{
	bool ok = true;

	// 1. 의도적으로 약한 기준 PD 게인에서 동일 조건 최적화 비교 검증
	ArticulatedMotionRLConfig baseCfg{};
	baseCfg.LinkCount = 3;
	baseCfg.RandomizeStartPhase = false;
	baseCfg.ResetNoiseAngle = 0.0f;
	baseCfg.MotorFrequency = 2.5f;  // 의도적 저강성 기준선
	baseCfg.MotorDamping = 0.30f;   // 저감쇠
	baseCfg.MotorMaxTorque = 35.0f; // 저토크

	RigOptimizationSettings optSettings{};
	optSettings.evalSeed = 9000ull;
	optSettings.searchSeed = 2026ull;
	optSettings.evalSteps = 80;
	optSettings.iterations = 18;

	const RigOptimizationComparisonReport report = RigParameterOptimizer::OptimizeAndCompare(baseCfg, nullptr, optSettings);
	ok &= Expect(report.succeeded, "OptimizeAndCompare succeeds");
	ok &= Expect(report.improved, "Optimized rig parameters strictly beat weak baseline under identical seed/steps");
	ok &= Expect(report.optimized.meanPoseError < report.baseline.meanPoseError,
		"Optimized rig reduces mean pose error vs baseline");
	ok &= Expect(report.optimized.objectiveScore > report.baseline.objectiveScore,
		"Optimized rig improves composite objective score");

	std::cout << "[RigParameterOptimizerCheck] Baseline err=" << report.baseline.meanPoseError
		<< " rew=" << report.baseline.totalReward << " score=" << report.baseline.objectiveScore
		<< " | Optimized err=" << report.optimized.meanPoseError
		<< " rew=" << report.optimized.totalReward << " score=" << report.optimized.objectiveScore << '\n';

	// 2. 원본 비파괴 ApplyTo + Revert 100% 원복 검증
	{
		std::vector<ArticulatedBoneDesc> descs(3);
		for (int i = 0; i < 3; ++i)
		{
			descs[i].boneIndex = i;
			descs[i].parentBodyIndex = i - 1;
			descs[i].motor = { EPhysicsMotorMode::Position, 2.5f, 0.30f, 35.0f, 0.0f };
			descs[i].hingeMinLimit = -1.4f;
			descs[i].hingeMaxLimit = 1.4f;
		}

		std::vector<JointRigParamOverride> backup;
		ok &= Expect(report.overrideAsset.ApplyTo(descs, &backup), "ApplyTo succeeds and captures backup");
		ok &= Expect(backup.size() == 2u, "Backup captures all 2 actuated joints");
		ok &= Expect(descs[1].motor.frequency == report.overrideAsset.jointOverrides[0].frequency,
			"ApplyTo updates joint frequency in-place");

		ok &= Expect(RigOptimizationOverride::Revert(descs, backup), "Revert succeeds");
		ok &= Expect(std::abs(descs[1].motor.frequency - 2.5f) < 1.0e-6f &&
			std::abs(descs[1].motor.damping - 0.30f) < 1.0e-6f &&
			std::abs(descs[1].motor.maxTorque - 35.0f) < 1.0e-6f,
			"Revert restores original ArticulatedBoneDesc parameters exactly");
	}

	// 3. .bamrigopt.json 저장/로드 라운드트립 및 제약 위반 거부 검증
	{
		const std::filesystem::path tmpPath = std::filesystem::temp_directory_path() / "bamengine_rig_opt_check.bamrigopt.json";
		std::string err;
		ok &= Expect(report.overrideAsset.SaveToFile(tmpPath.string(), err), "SaveToFile writes .bamrigopt.json");

		RigOptimizationOverride loaded{};
		ok &= Expect(loaded.LoadFromFile(tmpPath.string(), err), "LoadFromFile restores .bamrigopt.json");
		ok &= Expect(loaded.jointOverrides.size() == report.overrideAsset.jointOverrides.size() &&
			std::abs(loaded.jointOverrides[0].frequency - report.overrideAsset.jointOverrides[0].frequency) < 1.0e-4f &&
			loaded.improved == report.overrideAsset.improved,
			"Loaded override matches saved parameters and comparison flags");

		std::error_code rmEc;
		std::filesystem::remove(tmpPath, rmEc);

		// 제약 위반 JSON 거부
		RigOptimizationOverride invalid{};
		const char* outOfRangeJson = R"({
			"format": "bam_rig_override_v1",
			"target_env_name": "test",
			"eval_seed": 1,
			"eval_steps": 10,
			"improved": true,
			"constraints": { "min_frequency": 2.0, "max_frequency": 20.0, "min_damping": 0.2, "max_damping": 2.0, "min_max_torque": 20.0, "max_max_torque": 300.0, "abs_hinge_limit_max": 1.55 },
			"joint_overrides": [ { "body_index": 1, "frequency": 999.0, "damping": 1.0, "max_torque": 100.0, "hinge_min_limit": -1.2, "hinge_max_limit": 1.2 } ],
			"baseline_metrics": {},
			"optimized_metrics": {}
		})";
		ok &= Expect(!invalid.LoadFromJsonString(outOfRangeJson, err) && !err.empty(),
			"Out-of-constraint rig override JSON is rejected");
	}

	return ok ? 0 : 1;
}
