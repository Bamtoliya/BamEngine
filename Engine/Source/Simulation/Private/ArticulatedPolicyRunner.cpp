#include "ArticulatedPolicyRunner.h"

#include "Scene.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace Engine
{
	bool ArticulatedPolicyRunner::Initialize(const ArticulatedPolicyPlayerComponent& config, std::string& outError)
	{
		Shutdown();
		outError.clear();

		if (config.policyPath.empty())
		{
			outError = "Policy path is empty.";
			return false;
		}

		m_Policy = LoadRLPolicyFromFile(config.policyPath, outError);
		if (!m_Policy || !m_Policy->IsLoaded())
		{
			m_Policy.reset();
			return false;
		}

		ArticulatedMotionRLConfig envCfg{};
		envCfg.LinkCount = std::clamp(config.linkCount, 2, 8);
		envCfg.LinkLength = std::clamp(config.linkLength, 0.1f, 3.0f);
		envCfg.RootIsStatic = config.rootIsStatic;
		envCfg.Mode = config.rootIsStatic ? EArticulatedTaskMode::MotionTracking : EArticulatedTaskMode::DynamicBalance;
		envCfg.ReferenceCycleDuration = std::clamp(config.referenceCycleDuration, 0.25f, 10.0f);
		envCfg.ReferenceAmplitude = std::clamp(config.referenceAmplitude, 0.05f, 1.4f);
		envCfg.ActionAngleScale = std::clamp(config.actionAngleScale, 0.1f, 1.5f);
		envCfg.RandomizeStartPhase = false;
		envCfg.ResetNoiseAngle = 0.0f;
		envCfg.MaxSteps = 1000000; // 뷰포트 실시간 연속 재생

		if (!config.rigOverridePath.empty())
		{
			RigOptimizationOverride rigOverride{};
			std::string overrideErr;
			if (rigOverride.LoadFromFile(config.rigOverridePath, overrideErr) && !rigOverride.jointOverrides.empty())
			{
				const auto& firstJoint = rigOverride.jointOverrides.front();
				envCfg.MotorFrequency = firstJoint.frequency;
				envCfg.MotorDamping = firstJoint.damping;
				envCfg.MotorMaxTorque = firstJoint.maxTorque;
				envCfg.HingeMinLimit = firstJoint.hingeMinLimit;
				envCfg.HingeMaxLimit = firstJoint.hingeMaxLimit;
				m_OverrideApplied = true;
			}
		}

		m_Env = std::make_unique<ArticulatedMotionRLEnvironment>(envCfg);
		const RLSpace obsSpace = m_Env->GetObservationSpace();
		const RLSpace actSpace = m_Env->GetActionSpace();
		if (obsSpace.Box.Shape.empty() || actSpace.Box.Shape.empty() ||
			static_cast<std::size_t>(obsSpace.Box.Shape[0]) != m_Policy->GetObservationDim() ||
			static_cast<std::size_t>(actSpace.Box.Shape[0]) != m_Policy->GetActionDim())
		{
			outError = "Policy observation/action dimensions do not match ArticulatedPolicyPlayer linkCount.";
			Shutdown();
			return false;
		}

		m_LastObs = m_Env->Reset(0ull);
		m_ActionBuf.assign(m_Policy->GetActionDim(), 0.0f);
		m_StepInterval = std::max(envCfg.FixedDeltaTime * static_cast<f32>(std::max(envCfg.SubStepsPerAction, 1)), 1.0e-3f);
		m_Accumulator = 0.0f;
		return true;
	}

	void ArticulatedPolicyRunner::Shutdown()
	{
		if (m_Env)
		{
			m_Env->Close();
			m_Env.reset();
		}
		m_Policy.reset();
		m_LastObs.Data.clear();
		m_ActionBuf.clear();
		m_Accumulator = 0.0f;
		m_OverrideApplied = false;
	}

	bool ArticulatedPolicyRunner::Step(f32 dt, ArticulatedPolicyPlayerComponent& inOutComp)
	{
		if (!IsReady())
		{
			inOutComp.runtimePolicyLoaded = false;
			inOutComp.runtimeOverrideApplied = false;
			inOutComp.runtimeBackendName.clear();
			return false;
		}

		inOutComp.runtimePolicyLoaded = true;
		inOutComp.runtimeOverrideApplied = m_OverrideApplied;
		inOutComp.runtimeBackendName = std::string(m_Policy->GetBackendName());

		if (!inOutComp.autoPlay || !std::isfinite(dt) || dt <= 0.0f)
			return true;

		m_Accumulator += std::min(dt, 0.1f);
		int32 subSteps = 0;
		while (m_Accumulator >= m_StepInterval && subSteps < 4)
		{
			m_Accumulator -= m_StepInterval;
			++subSteps;

			const auto t0 = std::chrono::steady_clock::now();
			const bool evalOk = m_Policy->Evaluate(m_LastObs.Data, m_ActionBuf);
			const auto t1 = std::chrono::steady_clock::now();
			if (!evalOk) return false;

			inOutComp.runtimeLastInferMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

			RLAction act{};
			act.Type = ERLActionType::Continuous;
			act.ContinuousActions = m_ActionBuf;
			RLStepResult stepRes = m_Env->Step(act);

			inOutComp.runtimeLastReward = stepRes.Reward;
			inOutComp.runtimeLastPoseError = m_Env->GetLastMeanPoseError();
			inOutComp.runtimePhase = m_Env->GetPhase();

			if (stepRes.Terminated || stepRes.Truncated)
				m_LastObs = m_Env->Reset(0ull);
			else
				m_LastObs = std::move(stepRes.Observation);
		}
		return true;
	}

	void ArticulatedPolicyRunner::WriteSkinningMatrices(const Skeleton& skeleton, const mat4& animatorWorld, std::vector<mat4>& outBoneMatrices) const
	{
		if (!m_Env || !m_Env->GetScene()) return;
		m_Env->GetRig().WriteSkinningMatrices(*m_Env->GetScene(), skeleton, animatorWorld, outBoneMatrices);
	}

	void ArticulatedPolicyRunner::CollectLinkWorldMatrices(std::vector<mat4>& outLinkWorlds) const
	{
		outLinkWorlds.clear();
		if (!m_Env || !m_Env->GetScene()) return;

		const auto& reg = m_Env->GetScene()->GetRegistry();
		const auto& bodies = m_Env->GetRig().GetBodies();
		outLinkWorlds.reserve(bodies.size());
		for (const auto& body : bodies)
		{
			if (body.entity != entt::null && reg.valid(body.entity))
			{
				if (const auto* wt = reg.try_get<WorldTransformComponent>(body.entity))
				{
					outLinkWorlds.push_back(wt->worldMatrix);
					continue;
				}
			}
			outLinkWorlds.push_back(mat4(1.0f));
		}
	}
}
