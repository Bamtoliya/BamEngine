#include "AvatarRuntime.h"
#include "SkinnedMeshRendererComponent.h"

namespace Engine::Avatar
{
	bool AvatarRuntime::Initialize(
		const Skeleton& skeleton,
		const AvatarRuntimeConfig& config,
		const std::vector<SpringBoneJointDesc>& springJoints,
		const std::vector<SpringBoneCollider>& springColliders,
		const mat4& initialWorld,
		const std::vector<BoneLocalPose>& initialPose)
	{
		Shutdown();
		m_Config = config;

		AvatarTrackingMappingConfig effectiveMapping = config.trackingMapping;
		if (config.autoMapHumanoidBones)
		{
			(void)m_HumanoidMap.AutoMapFromSkeleton(skeleton);
			const auto autoAliases = m_HumanoidMap.BuildTrackingBoneAliases(skeleton);
			for (const auto& [stdName, skelBoneName] : autoAliases)
			{
				// 사용자가 명시한 별칭이 있으면 우선 보존한다.
				if (!effectiveMapping.boneAliases.contains(stdName))
					effectiveMapping.boneAliases[stdName] = skelBoneName;
			}
		}

		m_TrackingApplier.SetConfig(effectiveMapping);
		m_TrackingApplier.ResetToNeutral();
		m_LipSync.SetConfig(config.lipSyncConfig);
		m_LipSync.Reset();

		if (!springJoints.empty())
		{
			m_SpringBone.Initialize(skeleton, springJoints, springColliders, initialWorld, initialPose);
		}

		if (config.enableVmcReceiver)
		{
			if (!m_VmcReceiver.Start(config.vmcConfig))
				return false;
		}

		m_Initialized = true;
		return true;
	}

	void AvatarRuntime::Shutdown()
	{
		m_VmcReceiver.Stop();
		m_TrackingApplier.ResetToNeutral();
		m_LipSync.Reset();
		m_HumanoidMap.Clear();
		m_Initialized = false;
	}

	bool AvatarRuntime::IngestTrackingFrame(const AvatarTrackingFrame& frame, f64 nowSeconds)
	{
		return m_TrackingApplier.IngestFrame(frame, nowSeconds);
	}

	LipSyncResult AvatarRuntime::ProcessAudioPcm(std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels, f32 dt)
	{
		return m_LipSync.ProcessPcmSamples(interleavedSamples, sampleRate, channels, dt);
	}

	void AvatarRuntime::UpdateAndApply(
		f32 dt,
		f64 nowSeconds,
		const Skeleton& skeleton,
		const mat4& worldMatrix,
		std::vector<BoneLocalPose>& inOutLocalPose,
		SkinnedMeshRendererComponent* outSkinnedMesh)
	{
		if (!m_Initialized) return;

		// 1. VMC UDP 수신 폴링
		if (m_VmcReceiver.IsRunning())
		{
			AvatarTrackingFrame vmcFrame{};
			if (m_VmcReceiver.Poll(nowSeconds, vmcFrame))
			{
				(void)m_TrackingApplier.IngestFrame(vmcFrame, nowSeconds);
			}
		}

		// 2. 추적 스무딩 / 끊김 시 중립 복귀
		m_TrackingApplier.Update(dt, nowSeconds);

		// 3. 추적 본 회전 적용 -> SpringBone 보조 물리 적용 (표준 평가 순서)
		m_TrackingApplier.ApplyToLocalPose(skeleton, inOutLocalPose);
		if (m_SpringBone.GetJointCount() > 0u)
		{
			m_SpringBone.Step(dt, skeleton, worldMatrix, inOutLocalPose);
		}

		// 4. 추적 표정 + 립싱크 합성 후 SkinnedMeshRendererComponent에 반영
		if (outSkinnedMesh)
		{
			const auto mergedBlends = BuildMergedBlendshapes();
			for (const auto& [name, weight] : mergedBlends)
			{
				outSkinnedMesh->SetMorphWeight(name, weight);
			}
		}
	}

	std::unordered_map<std::string, f32> AvatarRuntime::BuildMergedBlendshapes() const
	{
		std::unordered_map<std::string, f32> mergedBlends = m_TrackingApplier.GetSmoothedBlendshapes();
		m_LipSync.ApplyToBlendshapes(mergedBlends, m_Config.lipSyncBlendMode);
		return mergedBlends;
	}
}
