#include "RLPolicy.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <glaze/glaze.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>

#if defined(BAM_ENABLE_ONNX) && BAM_ENABLE_ONNX
#include <onnxruntime_cxx_api.h>
#endif

namespace Engine
{
	namespace RLPolicyDetail
	{
		struct MlpWeightsJson
		{
			std::vector<std::vector<f32>> w1;
			std::vector<f32> b1;
			std::vector<std::vector<f32>> w2;
			std::vector<f32> b2;
		};

		struct MlpPolicyFileJson
		{
			std::string format;
			std::size_t obs_dim = 0u;
			std::size_t hidden_dim = 0u;
			std::size_t act_dim = 0u;
			std::string activation;
			std::optional<std::vector<f32>> obs_mean;
			std::optional<std::vector<f32>> obs_std;
			std::optional<f32> action_scale;
			MlpWeightsJson weights;
		};

		struct StepInfoPoseErrorJson
		{
			std::optional<f32> pose_error;
		};
	}

	namespace
	{
		using RLPolicyDetail::MlpWeightsJson;
		using RLPolicyDetail::MlpPolicyFileJson;
		using RLPolicyDetail::StepInfoPoseErrorJson;

		bool AllFiniteSpan(std::span<const f32> values)
		{
			for (f32 v : values)
				if (!std::isfinite(v)) return false;
			return true;
		}

		std::filesystem::path ResolvePolicyFilesystemPath(std::string_view utf8Path)
		{
			const std::wstring wide = Unicode::Utf8ToWide(utf8Path);
			if (PlatformPath::IsVirtualUri(wide))
				return PlatformPath::ResolveUri(wide);
			const std::filesystem::path raw(wide);
			std::error_code ec;
			if (std::filesystem::is_regular_file(raw, ec))
				return raw;
			const std::filesystem::path proj = PlatformPath::ResolveProjectRelative(raw);
			if (std::filesystem::is_regular_file(proj, ec))
				return proj;
			return raw;
		}

		std::string ToLowerExt(std::string_view filePath)
		{
			const std::wstring wide = Unicode::Utf8ToWide(filePath);
			std::string ext = Unicode::WideToUtf8(std::filesystem::path(wide).extension().wstring());
			for (char& ch : ext)
				ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			return ext;
		}
	}

	bool MlpRLPolicy::LoadFromJsonString(std::string_view jsonText, std::string& outError)
	{
		m_Loaded = false;
		m_ObsDim = 0u;
		m_HiddenDim = 0u;
		m_ActDim = 0u;
		m_W1.clear();
		m_B1.clear();
		m_W2.clear();
		m_B2.clear();
		m_ObsMean.clear();
		m_ObsStd.clear();
		m_ActionScale = 1.0f;
		m_HiddenScratch.clear();
		outError.clear();

		MlpPolicyFileJson parsed{};
		constexpr glz::opts kOpts{ .error_on_unknown_keys = false };
		if (const auto ec = glz::read<kOpts>(parsed, jsonText); ec)
		{
			outError = "Failed to parse MLP policy JSON.";
			return false;
		}

		if (parsed.format != "bam_rl_mlp_v1")
		{
			outError = "Unsupported MLP policy format (expected bam_rl_mlp_v1).";
			return false;
		}
		if (parsed.activation != "tanh")
		{
			outError = "Unsupported MLP activation (expected tanh).";
			return false;
		}
		if (parsed.obs_dim == 0u || parsed.hidden_dim == 0u || parsed.act_dim == 0u)
		{
			outError = "MLP policy dimensions must be positive.";
			return false;
		}
		if (parsed.weights.w1.size() != parsed.obs_dim || parsed.weights.b1.size() != parsed.hidden_dim ||
			parsed.weights.w2.size() != parsed.hidden_dim || parsed.weights.b2.size() != parsed.act_dim)
		{
			outError = "MLP policy weight matrix dimensions do not match obs_dim/hidden_dim/act_dim.";
			return false;
		}

		std::vector<f32> flatW1;
		flatW1.reserve(parsed.obs_dim * parsed.hidden_dim);
		for (const auto& row : parsed.weights.w1)
		{
			if (row.size() != parsed.hidden_dim || !AllFiniteSpan(row))
			{
				outError = "Invalid or non-finite row in w1.";
				return false;
			}
			flatW1.insert(flatW1.end(), row.begin(), row.end());
		}

		if (!AllFiniteSpan(parsed.weights.b1))
		{
			outError = "Non-finite value in b1.";
			return false;
		}

		std::vector<f32> flatW2;
		flatW2.reserve(parsed.hidden_dim * parsed.act_dim);
		for (const auto& row : parsed.weights.w2)
		{
			if (row.size() != parsed.act_dim || !AllFiniteSpan(row))
			{
				outError = "Invalid or non-finite row in w2.";
				return false;
			}
			flatW2.insert(flatW2.end(), row.begin(), row.end());
		}

		if (!AllFiniteSpan(parsed.weights.b2))
		{
			outError = "Non-finite value in b2.";
			return false;
		}

		if (parsed.obs_mean.has_value() || parsed.obs_std.has_value())
		{
			if (!parsed.obs_mean.has_value() || !parsed.obs_std.has_value() ||
				parsed.obs_mean->size() != parsed.obs_dim || parsed.obs_std->size() != parsed.obs_dim ||
				!AllFiniteSpan(*parsed.obs_mean) || !AllFiniteSpan(*parsed.obs_std))
			{
				outError = "Invalid obs_mean/obs_std normalization vector.";
				return false;
			}
			for (f32 s : *parsed.obs_std)
			{
				if (s <= 1.0e-8f)
				{
					outError = "obs_std entries must be strictly positive.";
					return false;
				}
			}
			m_ObsMean = std::move(*parsed.obs_mean);
			m_ObsStd = std::move(*parsed.obs_std);
		}

		if (parsed.action_scale.has_value())
		{
			if (!std::isfinite(*parsed.action_scale) || *parsed.action_scale <= 0.0f)
			{
				outError = "action_scale must be finite and positive.";
				return false;
			}
			m_ActionScale = *parsed.action_scale;
		}

		m_ObsDim = parsed.obs_dim;
		m_HiddenDim = parsed.hidden_dim;
		m_ActDim = parsed.act_dim;
		m_W1 = std::move(flatW1);
		m_B1 = std::move(parsed.weights.b1);
		m_W2 = std::move(flatW2);
		m_B2 = std::move(parsed.weights.b2);
		m_HiddenScratch.resize(m_HiddenDim, 0.0f);
		m_Loaded = true;
		return true;
	}

	bool MlpRLPolicy::LoadFromFile(std::string_view filePath, std::string& outError)
	{
		outError.clear();
		std::ifstream file(ResolvePolicyFilesystemPath(filePath), std::ios::binary);
		if (!file.is_open())
		{
			outError = "Failed to open policy file: " + std::string(filePath);
			return false;
		}
		std::ostringstream ss;
		ss << file.rdbuf();
		return LoadFromJsonString(ss.str(), outError);
	}

	bool MlpRLPolicy::Evaluate(std::span<const f32> observation, std::vector<f32>& outAction)
	{
		if (!m_Loaded || observation.size() != m_ObsDim)
			return false;

		const bool useNorm = (m_ObsMean.size() == m_ObsDim && m_ObsStd.size() == m_ObsDim);
		std::copy(m_B1.begin(), m_B1.end(), m_HiddenScratch.begin());
		for (std::size_t i = 0; i < m_ObsDim; ++i)
		{
			f32 x = std::isfinite(observation[i]) ? observation[i] : 0.0f;
			if (useNorm) x = (x - m_ObsMean[i]) / m_ObsStd[i];
			const f32* row = m_W1.data() + i * m_HiddenDim;
			for (std::size_t h = 0; h < m_HiddenDim; ++h)
				m_HiddenScratch[h] += x * row[h];
		}
		for (std::size_t h = 0; h < m_HiddenDim; ++h)
			m_HiddenScratch[h] = std::tanh(m_HiddenScratch[h]);

		outAction.assign(m_B2.begin(), m_B2.end());
		for (std::size_t h = 0; h < m_HiddenDim; ++h)
		{
			const f32 hv = m_HiddenScratch[h];
			const f32* row = m_W2.data() + h * m_ActDim;
			for (std::size_t a = 0; a < m_ActDim; ++a)
				outAction[a] += hv * row[a];
		}
		for (std::size_t a = 0; a < m_ActDim; ++a)
		{
			const f32 v = std::tanh(outAction[a]) * m_ActionScale;
			outAction[a] = std::isfinite(v) ? v : 0.0f;
		}
		return true;
	}

	struct OnnxRLPolicy::Impl
	{
		bool Loaded = false;
		std::size_t ObsDim = 0u;
		std::size_t ActDim = 0u;
#if defined(BAM_ENABLE_ONNX) && BAM_ENABLE_ONNX
		Ort::Env Env{ ORT_LOGGING_LEVEL_WARNING, "BamEngineRLPolicy" };
		std::unique_ptr<Ort::Session> Session;
		Ort::MemoryInfo MemoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
		std::string InputName;
		std::string OutputName;
		std::vector<f32> InputScratch;
#endif
	};

	OnnxRLPolicy::OnnxRLPolicy() : m_Impl(std::make_unique<Impl>()) {}
	OnnxRLPolicy::~OnnxRLPolicy() = default;

	bool OnnxRLPolicy::IsBackendAvailable()
	{
#if defined(BAM_ENABLE_ONNX) && BAM_ENABLE_ONNX
		return true;
#else
		return false;
#endif
	}

	bool OnnxRLPolicy::LoadFromFile(std::string_view onnxPath, std::string& outError)
	{
		m_Impl->Loaded = false;
		m_Impl->ObsDim = 0u;
		m_Impl->ActDim = 0u;
		outError.clear();

#if defined(BAM_ENABLE_ONNX) && BAM_ENABLE_ONNX
		try
		{
			Ort::SessionOptions opts;
			opts.SetIntraOpNumThreads(1);
			opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_EXTENDED);
			const std::filesystem::path p = ResolvePolicyFilesystemPath(onnxPath);
			if (!std::filesystem::exists(p))
			{
				outError = "ONNX policy file not found: " + std::string(onnxPath);
				return false;
			}
#if defined(_WIN32)
			m_Impl->Session = std::make_unique<Ort::Session>(m_Impl->Env, p.wstring().c_str(), opts);
#else
			m_Impl->Session = std::make_unique<Ort::Session>(m_Impl->Env, p.string().c_str(), opts);
#endif
			Ort::AllocatorWithDefaultOptions allocator;
			auto inName = m_Impl->Session->GetInputNameAllocated(0, allocator);
			auto outName = m_Impl->Session->GetOutputNameAllocated(0, allocator);
			m_Impl->InputName = inName.get();
			m_Impl->OutputName = outName.get();

			const auto inShape = m_Impl->Session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
			const auto outShape = m_Impl->Session->GetOutputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
			if (inShape.empty() || outShape.empty() || inShape.back() <= 0 || outShape.back() <= 0)
			{
				outError = "ONNX policy must expose static trailing observation/action dimensions.";
				return false;
			}
			m_Impl->ObsDim = static_cast<std::size_t>(inShape.back());
			m_Impl->ActDim = static_cast<std::size_t>(outShape.back());
			m_Impl->InputScratch.resize(m_Impl->ObsDim, 0.0f);
			m_Impl->Loaded = true;
			return true;
		}
		catch (const std::exception& ex)
		{
			outError = std::string("ONNX Runtime load error: ") + ex.what();
			m_Impl->Session.reset();
			return false;
		}
#else
		(void)onnxPath;
		outError = "ONNX Runtime backend is disabled. Configure CMake with -DBAMENGINE_ENABLE_ONNX=ON.";
		return false;
#endif
	}

	bool OnnxRLPolicy::IsLoaded() const { return m_Impl && m_Impl->Loaded; }
	std::size_t OnnxRLPolicy::GetObservationDim() const { return m_Impl ? m_Impl->ObsDim : 0u; }
	std::size_t OnnxRLPolicy::GetActionDim() const { return m_Impl ? m_Impl->ActDim : 0u; }

	bool OnnxRLPolicy::Evaluate(std::span<const f32> observation, std::vector<f32>& outAction)
	{
#if defined(BAM_ENABLE_ONNX) && BAM_ENABLE_ONNX
		if (!m_Impl || !m_Impl->Loaded || !m_Impl->Session || observation.size() != m_Impl->ObsDim)
			return false;
		for (std::size_t i = 0; i < m_Impl->ObsDim; ++i)
			m_Impl->InputScratch[i] = std::isfinite(observation[i]) ? observation[i] : 0.0f;

		const int64_t inDims[2] = { 1, static_cast<int64_t>(m_Impl->ObsDim) };
		Ort::Value inputTensor = Ort::Value::CreateTensor<f32>(
			m_Impl->MemoryInfo, m_Impl->InputScratch.data(), m_Impl->InputScratch.size(), inDims, 2);
		const char* inNames[1] = { m_Impl->InputName.c_str() };
		const char* outNames[1] = { m_Impl->OutputName.c_str() };
		auto outputs = m_Impl->Session->Run(Ort::RunOptions{ nullptr }, inNames, &inputTensor, 1, outNames, 1);
		if (outputs.empty()) return false;

		const f32* outPtr = outputs[0].GetTensorData<f32>();
		outAction.resize(m_Impl->ActDim);
		for (std::size_t i = 0; i < m_Impl->ActDim; ++i)
			outAction[i] = std::isfinite(outPtr[i]) ? outPtr[i] : 0.0f;
		return true;
#else
		(void)observation;
		(void)outAction;
		return false;
#endif
	}

	std::unique_ptr<IRLPolicy> LoadRLPolicyFromFile(std::string_view filePath, std::string& outError)
	{
		outError.clear();
		const std::string ext = ToLowerExt(filePath);
		if (ext == ".onnx")
		{
			auto policy = std::make_unique<OnnxRLPolicy>();
			if (!policy->LoadFromFile(filePath, outError))
				return nullptr;
			return policy;
		}
		if (ext == ".json" || ext == ".bampolicy" || ext == ".rlpolicy")
		{
			auto policy = std::make_unique<MlpRLPolicy>();
			if (!policy->LoadFromFile(filePath, outError))
				return nullptr;
			return policy;
		}
		outError = "Unsupported policy file extension (expected .bampolicy/.json or .onnx): " + std::string(filePath);
		return nullptr;
	}

	RLPolicyEvalReport EvaluateRLPolicy(IRLEnvironment& env, IRLPolicy& policy, uint64_t seed, int32 maxSteps)
	{
		RLPolicyEvalReport report{};
		if (!policy.IsLoaded())
		{
			report.errorMessage = "Policy is not loaded.";
			return report;
		}
		if (maxSteps <= 0)
		{
			report.errorMessage = "maxSteps must be positive.";
			return report;
		}

		const RLSpace obsSpace = env.GetObservationSpace();
		const RLSpace actSpace = env.GetActionSpace();
		if (actSpace.Type != ERLActionType::Continuous || obsSpace.Box.Shape.empty() || actSpace.Box.Shape.empty())
		{
			report.errorMessage = "EvaluateRLPolicy requires continuous Box observation/action spaces.";
			return report;
		}
		if (static_cast<std::size_t>(obsSpace.Box.Shape[0]) != policy.GetObservationDim() ||
			static_cast<std::size_t>(actSpace.Box.Shape[0]) != policy.GetActionDim())
		{
			report.errorMessage = "Policy dimensions do not match environment spaces.";
			return report;
		}

		RLObservation obs = env.Reset(seed);
		std::vector<f32> actionBuf;
		actionBuf.reserve(policy.GetActionDim());
		std::vector<double> inferTimesMs;
		inferTimesMs.reserve(static_cast<std::size_t>(maxSteps));

		double poseErrSum = 0.0;
		int32 poseErrCount = 0;
		const auto tAllStart = std::chrono::steady_clock::now();

		for (int32 step = 0; step < maxSteps; ++step)
		{
			const auto tInfStart = std::chrono::steady_clock::now();
			const bool evalOk = policy.Evaluate(obs.Data, actionBuf);
			const auto tInfEnd = std::chrono::steady_clock::now();
			if (!evalOk)
			{
				report.errorMessage = "Policy::Evaluate failed during rollout.";
				return report;
			}
			inferTimesMs.push_back(std::chrono::duration<double, std::milli>(tInfEnd - tInfStart).count());

			RLAction act{};
			act.Type = ERLActionType::Continuous;
			act.ContinuousActions = actionBuf;
			RLStepResult stepRes = env.Step(act);

			report.totalReward += std::isfinite(stepRes.Reward) ? stepRes.Reward : 0.0f;
			++report.stepsExecuted;
			obs = std::move(stepRes.Observation);

			if (!stepRes.InfoJson.empty())
			{
				StepInfoPoseErrorJson infoParsed{};
				constexpr glz::opts kOpts{ .error_on_unknown_keys = false };
				if (!glz::read<kOpts>(infoParsed, stepRes.InfoJson) && infoParsed.pose_error.has_value() && std::isfinite(*infoParsed.pose_error))
				{
					poseErrSum += static_cast<double>(*infoParsed.pose_error);
					++poseErrCount;
				}
			}

			if (stepRes.Terminated || stepRes.Truncated)
			{
				report.terminated = stepRes.Terminated;
				report.truncated = stepRes.Truncated;
				break;
			}
		}

		const auto tAllEnd = std::chrono::steady_clock::now();
		report.totalElapsedSeconds = std::max(std::chrono::duration<double>(tAllEnd - tAllStart).count(), 1.0e-9);
		report.stepsPerSecond = static_cast<double>(report.stepsExecuted) / report.totalElapsedSeconds;
		report.meanPoseError = poseErrCount > 0 ? static_cast<f32>(poseErrSum / static_cast<double>(poseErrCount)) : 0.0f;

		if (!inferTimesMs.empty())
		{
			double sum = 0.0;
			for (double ms : inferTimesMs) sum += ms;
			report.meanInferenceMs = sum / static_cast<double>(inferTimesMs.size());
			std::sort(inferTimesMs.begin(), inferTimesMs.end());
			const std::size_t p95Idx = std::min(inferTimesMs.size() - 1u, static_cast<std::size_t>(static_cast<double>(inferTimesMs.size()) * 0.95));
			report.p95InferenceMs = inferTimesMs[p95Idx];
		}

		report.succeeded = true;
		return report;
	}
}
