#include "ArticulatedMotionRLEnvironment.h"
#include "VectorizedRLEnvironment.h"
#if !defined(__EMSCRIPTEN__)
#include "RLServer.h"
#endif

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <random>
#include <string_view>
#include <vector>

namespace
{
	using namespace Engine;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[ArticulatedMotionRLCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[ArticulatedMotionRLCheck] PASS: " << description << '\n';
		return true;
	}

	bool AllFinite(const std::vector<float>& values)
	{
		for (float v : values)
			if (!std::isfinite(v)) return false;
		return true;
	}

	// 관측 벡터에서 각 관절의 기준 각도(refAngle)를 읽어 PD 목표로 추종하는 기준 정책.
	RLAction MakeReferenceTrackingAction(const RLObservation& obs, int32 numJoints, f32 actionAngleScale)
	{
		RLAction act;
		act.Type = ERLActionType::Continuous;
		act.ContinuousActions.resize(static_cast<std::size_t>(numJoints), 0.0f);
		for (int32 j = 0; j < numJoints; ++j)
		{
			// 관측 레이아웃: root(10) + joint[j] = [angle, angVel, refAngle, refErr]
			const std::size_t refIdx = 10u + static_cast<std::size_t>(j) * 4u + 2u;
			const f32 refAngle = (refIdx < obs.Data.size()) ? obs.Data[refIdx] : 0.0f;
			act.ContinuousActions[static_cast<std::size_t>(j)] = std::clamp(refAngle / actionAngleScale, -1.0f, 1.0f);
		}
		return act;
	}
}

int main()
{
	bool ok = true;

	// 1. 결정론적 Reset(seed) 및 Space 계약 검증
	{
		ArticulatedMotionRLConfig cfg{};
		cfg.LinkCount = 3;
		cfg.MaxSteps = 120;
		ArticulatedMotionRLEnvironment env(cfg);

		const RLSpace obsSpace = env.GetObservationSpace();
		const RLSpace actSpace = env.GetActionSpace();
		ok &= Expect(obsSpace.Type == ERLActionType::Continuous && obsSpace.Box.Shape.size() == 1 && obsSpace.Box.Shape[0] == 21,
			"3-link ArticulatedMotionRLEnvironment observation dim == 21");
		ok &= Expect(actSpace.Type == ERLActionType::Continuous && actSpace.Box.Shape.size() == 1 && actSpace.Box.Shape[0] == 2,
			"3-link ArticulatedMotionRLEnvironment action dim == 2");

		const RLObservation obsA = env.Reset(2026ull);
		const RLObservation obsB = env.Reset(2026ull);
		const RLObservation obsC = env.Reset(7777ull);
		ok &= Expect(obsA.Size() == 21u && AllFinite(obsA.Data) && obsA.Data == obsB.Data,
			"Same seed Reset produces identical finite observation");
		ok &= Expect(obsA.Data != obsC.Data, "Different seed Reset produces distinct initial phase/state");
	}

	// 2. DeepMimic 모션 추종: 기준 추종 정책이 무작위 정책 대비 포즈 오차 대폭 감소 및 보상 상승
	{
		ArticulatedMotionRLConfig cfg{};
		cfg.LinkCount = 3;
		cfg.MaxSteps = 100;
		cfg.RandomizeStartPhase = false;
		cfg.ResetNoiseAngle = 0.0f;
		ArticulatedMotionRLEnvironment env(cfg);

		// 무작위 정책 평가
		std::mt19937 rng(1234u);
		std::uniform_real_distribution<f32> actDist(-1.0f, 1.0f);
		(void)env.Reset(10ull);
		f32 randomRewardSum = 0.0f;
		f32 randomPoseErrSum = 0.0f;
		bool randomAllFinite = true;
		for (int i = 0; i < cfg.MaxSteps; ++i)
		{
			RLAction a;
			a.Type = ERLActionType::Continuous;
			a.ContinuousActions = { actDist(rng), actDist(rng) };
			const RLStepResult res = env.Step(a);
			randomAllFinite &= AllFinite(res.Observation.Data) && std::isfinite(res.Reward);
			randomRewardSum += res.Reward;
			randomPoseErrSum += env.GetLastMeanPoseError();
		}
		ok &= Expect(randomAllFinite, "All random steps output finite obs and reward");

		// 기준 모션 추종 정책 평가
		RLObservation obs = env.Reset(10ull);
		f32 trackRewardSum = 0.0f;
		f32 trackPoseErrSum = 0.0f;
		bool truncatedAtEnd = false;
		for (int i = 0; i < cfg.MaxSteps; ++i)
		{
			const RLAction a = MakeReferenceTrackingAction(obs, env.GetNumJoints(), cfg.ActionAngleScale);
			const RLStepResult res = env.Step(a);
			obs = res.Observation;
			trackRewardSum += res.Reward;
			trackPoseErrSum += env.GetLastMeanPoseError();
			if (i == cfg.MaxSteps - 1) truncatedAtEnd = res.Truncated && !res.Terminated;
		}

		const f32 randomMeanErr = randomPoseErrSum / static_cast<f32>(cfg.MaxSteps);
		const f32 trackMeanErr = trackPoseErrSum / static_cast<f32>(cfg.MaxSteps);
		std::cout << "[ArticulatedMotionRLCheck] Random reward=" << randomRewardSum << " err=" << randomMeanErr
			<< " | Track reward=" << trackRewardSum << " err=" << trackMeanErr << '\n';

		ok &= Expect(trackRewardSum > randomRewardSum + 10.0f, "Tracking policy achieves significantly higher reward than random policy");
		ok &= Expect(trackMeanErr < randomMeanErr * 0.5f, "Tracking policy reduces mean pose error by >50% vs random");
		ok &= Expect(truncatedAtEnd, "Episode truncates cleanly at MaxSteps");
	}

	// 3. DynamicBalance 모드: 바닥 접촉 및 낙하 조기 종료 검증
	{
		ArticulatedMotionRLConfig cfg{};
		cfg.Name = "ArticulatedBalance-v0";
		cfg.Mode = EArticulatedTaskMode::DynamicBalance;
		cfg.RootIsStatic = false;
		cfg.MaxSteps = 120;
		cfg.FallHeightThreshold = 0.7f;
		ArticulatedMotionRLEnvironment env(cfg);

		(void)env.Reset(77ull);
		bool sawFinite = true;
		bool sawTerminatedOrTruncated = false;
		for (int i = 0; i < cfg.MaxSteps; ++i)
		{
			RLAction a;
			a.Type = ERLActionType::Continuous;
			a.ContinuousActions = { 1.0f, -1.0f };
			const RLStepResult res = env.Step(a);
			sawFinite &= AllFinite(res.Observation.Data) && std::isfinite(res.Reward);
			if (res.Terminated || res.Truncated)
			{
				sawTerminatedOrTruncated = true;
				break;
			}
		}
		ok &= Expect(sawFinite, "DynamicBalance steps remain finite");
		ok &= Expect(sawTerminatedOrTruncated, "DynamicBalance terminates or truncates cleanly");
	}

	// 4. VectorizedRLEnvironment + RLServer 배치 프로토콜 연동
	{
		ArticulatedMotionRLConfig cfg{};
		cfg.MaxSteps = 20;
		auto vecEnv = VectorizedRLEnvironment::CreateArticulatedMotion(4, cfg, true);
		vecEnv->Initialize();

#if !defined(__EMSCRIPTEN__)
		RLServer server;
		server.SetVectorizedEnvironment(vecEnv);
		const std::string infoResp = server.ProcessCommand("{\"cmd\":\"VEC_INFO\"}");
		const std::string resetResp = server.ProcessCommand("{\"cmd\":\"VEC_RESET\",\"seed\":100}");
		const std::string stepResp = server.ProcessCommand("{\"cmd\":\"VEC_STEP\",\"actions\":[[0.1,-0.1],[0.0,0.0],[-0.2,0.2],[0.3,-0.3]]}");
		ok &= Expect(infoResp.find("\"num_envs\":4") != std::string::npos && infoResp.find("\"low\":[") != std::string::npos,
			"RLServer VEC_INFO works for ArticulatedMotion");
		ok &= Expect(resetResp.find("\"status\":\"ok\"") != std::string::npos, "RLServer VEC_RESET succeeds");
		ok &= Expect(stepResp.find("\"status\":\"ok\"") != std::string::npos && stepResp.find("\"pose_error\":") != std::string::npos,
			"RLServer VEC_STEP succeeds and exposes pose_error info");
#endif
		vecEnv->CloseAll();
	}

	return ok ? 0 : 1;
}
