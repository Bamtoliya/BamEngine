#pragma once

#include "ArticulatedMotionRLEnvironment.h"
#include "ArticulatedPolicyPlayerComponent.h"
#include "Engine_API.h"
#include "RLPolicy.h"
#include "RigParameterOptimizer.h"
#include "Skeleton.h"
#include "Types.h"

#include <memory>
#include <string>
#include <vector>

namespace Engine
{
	// ArticulatedPolicyPlayerComponent 1개에 대응하는 실시간 정책 추론·물리 스텝·스키닝 역기록 러너.
	class ENGINE_API ArticulatedPolicyRunner
	{
	public:
		ArticulatedPolicyRunner() = default;
		~ArticulatedPolicyRunner() { Shutdown(); }

		ArticulatedPolicyRunner(const ArticulatedPolicyRunner&) = delete;
		ArticulatedPolicyRunner& operator=(const ArticulatedPolicyRunner&) = delete;

		bool Initialize(const ArticulatedPolicyPlayerComponent& config, std::string& outError);
		void Shutdown();

		// 고정 dt 누적기로 정책 추론과 Jolt 물리 스텝을 진행하고 텔레메트리를 갱신한다.
		bool Step(f32 dt, ArticulatedPolicyPlayerComponent& inOutComp);

		// 현재 물리 ArticulatedRig 링크의 월드 변환을 Skeleton 스키닝 행렬(finalBoneMatrices)에 기록한다.
		void WriteSkinningMatrices(const Skeleton& skeleton, const mat4& animatorWorld, std::vector<mat4>& outBoneMatrices) const;

		// 뷰포트 기즈모·디버그 시각화용 링크별 월드 행렬 목록 조회.
		void CollectLinkWorldMatrices(std::vector<mat4>& outLinkWorlds) const;

		[[nodiscard]] bool IsReady() const { return m_Policy && m_Policy->IsLoaded() && m_Env != nullptr; }
		[[nodiscard]] bool HasRigOverride() const { return m_OverrideApplied; }

	private:
		std::unique_ptr<IRLPolicy> m_Policy;
		std::unique_ptr<ArticulatedMotionRLEnvironment> m_Env;
		RLObservation m_LastObs{};
		std::vector<f32> m_ActionBuf;
		f32 m_Accumulator = 0.0f;
		f32 m_StepInterval = 1.0f / 30.0f;
		bool m_OverrideApplied = false;
	};
}
