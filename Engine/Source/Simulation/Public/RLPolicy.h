#pragma once

#include "Engine_API.h"
#include "RLEnvironment.h"
#include "Types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
	// 학습된 강화학습 정책의 C++ 런타임 추론 공통 계약.
	// 학습 도구(Python) 의존성과 분리되어 Editor/Client에서 실시간 실행된다.
	class ENGINE_API IRLPolicy
	{
	public:
		virtual ~IRLPolicy() = default;

		[[nodiscard]] virtual bool IsLoaded() const = 0;
		[[nodiscard]] virtual std::size_t GetObservationDim() const = 0;
		[[nodiscard]] virtual std::size_t GetActionDim() const = 0;
		[[nodiscard]] virtual std::string_view GetBackendName() const = 0;

		// outAction 버퍼를 재사용해 매 스텝 힙 재할당 없이 연속 행동을 계산한다.
		[[nodiscard]] virtual bool Evaluate(std::span<const f32> observation, std::vector<f32>& outAction) = 0;
	};

	// 외부 ML 라이브러리 없이 동작하는 내장 2층 MLP 정책 추론기 (포맷: bam_rl_mlp_v1 JSON).
	class ENGINE_API MlpRLPolicy final : public IRLPolicy
	{
	public:
		MlpRLPolicy() = default;
		virtual ~MlpRLPolicy() override = default;

		bool LoadFromJsonString(std::string_view jsonText, std::string& outError);
		bool LoadFromFile(std::string_view filePath, std::string& outError);

		[[nodiscard]] virtual bool IsLoaded() const override { return m_Loaded; }
		[[nodiscard]] virtual std::size_t GetObservationDim() const override { return m_ObsDim; }
		[[nodiscard]] virtual std::size_t GetActionDim() const override { return m_ActDim; }
		[[nodiscard]] virtual std::string_view GetBackendName() const override { return "NativeMLP"; }
		[[nodiscard]] virtual bool Evaluate(std::span<const f32> observation, std::vector<f32>& outAction) override;

	private:
		bool m_Loaded = false;
		std::size_t m_ObsDim = 0u;
		std::size_t m_HiddenDim = 0u;
		std::size_t m_ActDim = 0u;
		std::vector<f32> m_W1; // [obsDim * hiddenDim], row-major
		std::vector<f32> m_B1; // [hiddenDim]
		std::vector<f32> m_W2; // [hiddenDim * actDim], row-major
		std::vector<f32> m_B2; // [actDim]
		std::vector<f32> m_ObsMean;
		std::vector<f32> m_ObsStd;
		f32 m_ActionScale = 1.0f;
		std::vector<f32> m_HiddenScratch;
	};

	// 선택적 ONNX Runtime C++ 추론 백엔드 (BAMENGINE_ENABLE_ONNX=ON 시 활성화).
	class ENGINE_API OnnxRLPolicy final : public IRLPolicy
	{
	public:
		OnnxRLPolicy();
		virtual ~OnnxRLPolicy() override;

		OnnxRLPolicy(const OnnxRLPolicy&) = delete;
		OnnxRLPolicy& operator=(const OnnxRLPolicy&) = delete;

		static bool IsBackendAvailable();
		bool LoadFromFile(std::string_view onnxPath, std::string& outError);

		[[nodiscard]] virtual bool IsLoaded() const override;
		[[nodiscard]] virtual std::size_t GetObservationDim() const override;
		[[nodiscard]] virtual std::size_t GetActionDim() const override;
		[[nodiscard]] virtual std::string_view GetBackendName() const override { return "OnnxRuntime"; }
		[[nodiscard]] virtual bool Evaluate(std::span<const f32> observation, std::vector<f32>& outAction) override;

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};

	struct ENGINE_API RLPolicyEvalReport
	{
		bool succeeded = false;
		int32 stepsExecuted = 0;
		f32 totalReward = 0.0f;
		f32 meanPoseError = 0.0f;
		bool terminated = false;
		bool truncated = false;
		double meanInferenceMs = 0.0;
		double p95InferenceMs = 0.0;
		double totalElapsedSeconds = 0.0;
		double stepsPerSecond = 0.0;
		std::string errorMessage;
	};

	// 확장자(.json -> MlpRLPolicy, .onnx -> OnnxRLPolicy)로 정책을 자동 로드한다.
	ENGINE_API std::unique_ptr<IRLPolicy> LoadRLPolicyFromFile(std::string_view filePath, std::string& outError);

	// Python 없이 C++에서 고정 seed 정책 재생 및 추론 지연(ms)/처리량(steps/s)을 측정한다.
	ENGINE_API RLPolicyEvalReport EvaluateRLPolicy(IRLEnvironment& env, IRLPolicy& policy, uint64_t seed, int32 maxSteps);
}
