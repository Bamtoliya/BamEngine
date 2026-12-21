#include "ArticulatedMotionRLEnvironment.h"
#include "RLPolicy.h"

#include <cmath>
#include <iostream>
#include <sstream>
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
			std::cerr << "[RLPolicyCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[RLPolicyCheck] PASS: " << description << '\n';
		return true;
	}

	// 관측 벡터(21차원)의 refAngle(index 12, 16)을 읽어 PD 목표로 출력하는 결정론적 MLP JSON 생성.
	std::string BuildReferenceTrackingMlpJson(f32 gain)
	{
		constexpr std::size_t obsDim = 21u;
		constexpr std::size_t hiddenDim = 2u;
		constexpr std::size_t actDim = 2u;

		std::ostringstream ss;
		ss << "{\"format\":\"bam_rl_mlp_v1\",\"obs_dim\":21,\"hidden_dim\":2,\"act_dim\":2,\"activation\":\"tanh\",\"weights\":{";
		ss << "\"w1\":[";
		for (std::size_t i = 0; i < obsDim; ++i)
		{
			if (i > 0) ss << ",";
			const f32 c0 = (i == 12u) ? gain : 0.0f;
			const f32 c1 = (i == 16u) ? gain : 0.0f;
			ss << "[" << c0 << "," << c1 << "]";
		}
		ss << "],\"b1\":[0.0,0.0],\"w2\":[[1.0,0.0],[0.0,1.0]],\"b2\":[0.0,0.0]}}";
		return ss.str();
	}
}

int main()
{
	bool ok = true;

	// 1. MlpRLPolicy JSON 로드 및 수동 행렬곱 수치 정확도 검증
	{
		const char* tinyJson = R"({
			"format": "bam_rl_mlp_v1",
			"obs_dim": 2,
			"hidden_dim": 2,
			"act_dim": 1,
			"activation": "tanh",
			"weights": {
				"w1": [[0.5, -0.25], [0.1, 0.4]],
				"b1": [0.1, -0.2],
				"w2": [[0.8], [-0.6]],
				"b2": [0.05]
			}
		})";

		MlpRLPolicy policy;
		std::string err;
		ok &= Expect(policy.LoadFromJsonString(tinyJson, err) && policy.IsLoaded(), "MlpRLPolicy loads valid JSON");
		ok &= Expect(policy.GetObservationDim() == 2u && policy.GetActionDim() == 1u, "MlpRLPolicy reports exact obs/act dims");

		const std::vector<f32> obs = { 1.0f, -2.0f };
		std::vector<f32> act;
		ok &= Expect(policy.Evaluate(obs, act) && act.size() == 1u, "MlpRLPolicy::Evaluate succeeds");

		const f32 h0 = std::tanh(1.0f * 0.5f + (-2.0f) * 0.1f + 0.1f);
		const f32 h1 = std::tanh(1.0f * (-0.25f) + (-2.0f) * 0.4f - 0.2f);
		const f32 expected = std::tanh(h0 * 0.8f + h1 * (-0.6f) + 0.05f);
		ok &= Expect(std::abs(act[0] - expected) < 1.0e-5f, "MlpRLPolicy output matches exact manual matmul");

		// 잘못된 입력 차원 거부
		const std::vector<f32> badObs = { 1.0f };
		ok &= Expect(!policy.Evaluate(badObs, act), "MlpRLPolicy rejects mismatched observation dimension");
	}

	// 2. 실패 경로 검증: 잘못된 포맷·차원 불일치·미존재 파일·비활성 ONNX 백엔드
	{
		MlpRLPolicy badPolicy;
		std::string err;
		ok &= Expect(!badPolicy.LoadFromJsonString("{\"format\":\"wrong\"}", err) && !err.empty(),
			"MlpRLPolicy rejects unsupported format with diagnostic");
		ok &= Expect(!badPolicy.LoadFromFile("NonExistent/Path/policy.json", err) && !err.empty(),
			"MlpRLPolicy rejects missing file cleanly");

		auto badExt = LoadRLPolicyFromFile("dummy.txt", err);
		ok &= Expect(!badExt && !err.empty(), "LoadRLPolicyFromFile rejects unsupported extension");

		if (!OnnxRLPolicy::IsBackendAvailable())
		{
			auto onnx = LoadRLPolicyFromFile("dummy.onnx", err);
			ok &= Expect(!onnx && err.find("BAMENGINE_ENABLE_ONNX") != std::string::npos,
				"Disabled ONNX backend returns actionable CMake option message");
		}
	}

	// 3. ArticulatedMotionRLEnvironment에서 C++ 추론 재생 및 영(zero) 정책 대비 성능·추론 지연 검증
	{
		ArticulatedMotionRLConfig cfg{};
		cfg.LinkCount = 3;
		cfg.MaxSteps = 80;
		cfg.RandomizeStartPhase = false;
		cfg.ResetNoiseAngle = 0.0f;
		ArticulatedMotionRLEnvironment env(cfg);

		MlpRLPolicy zeroPolicy;
		MlpRLPolicy trackPolicy;
		std::string err;
		ok &= Expect(zeroPolicy.LoadFromJsonString(BuildReferenceTrackingMlpJson(0.0f), err), "Zero MLP policy loads");
		ok &= Expect(trackPolicy.LoadFromJsonString(BuildReferenceTrackingMlpJson(1.1f), err), "Tracking MLP policy loads");

		const RLPolicyEvalReport zeroReport = EvaluateRLPolicy(env, zeroPolicy, 9000ull, cfg.MaxSteps);
		const RLPolicyEvalReport trackReport = EvaluateRLPolicy(env, trackPolicy, 9000ull, cfg.MaxSteps);

		std::cout << "[RLPolicyCheck] Zero reward=" << zeroReport.totalReward << " err=" << zeroReport.meanPoseError
			<< " | Track reward=" << trackReport.totalReward << " err=" << trackReport.meanPoseError
			<< " | infer_mean=" << trackReport.meanInferenceMs << "ms p95=" << trackReport.p95InferenceMs << "ms\n";

		ok &= Expect(zeroReport.succeeded && trackReport.succeeded, "EvaluateRLPolicy succeeds for both policies");
		ok &= Expect(trackReport.totalReward > zeroReport.totalReward + 10.0f, "Trained/tracking MLP beats zero policy reward");
		ok &= Expect(trackReport.meanPoseError < zeroReport.meanPoseError * 0.5f, "Tracking MLP halves pose error vs zero policy");
		ok &= Expect(std::isfinite(trackReport.meanInferenceMs) && trackReport.meanInferenceMs < 5.0,
			"C++ MLP inference latency stays well under 5 ms/step");
	}

	return ok ? 0 : 1;
}
