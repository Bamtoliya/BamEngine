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
		m_PresetOverride.ClearPresets();
		m_PresetOverride.RegisterDefaultVrmExpressions();
		m_RequestedExpressionPreset.clear();
		m_RequestedPosePreset.clear();

		if (!springJoints.empty())
		{
			m_SpringBone.Initialize(skeleton, springJoints, springColliders, initialWorld, initialPose);
		}
		else
		{
			m_SpringBone.Clear();
		}

		// 몸통(Hips/Spine/Chest/UpperChest) 충돌체만 선별해 팔-몸통 침투 회피에 재사용한다.
		m_BodyColliders.clear();
		auto isTorsoBone = [&](int32 boneIdx) -> bool
		{
			if (boneIdx < 0) return true;
			const uint32 idx = static_cast<uint32>(boneIdx);
			return idx == m_HumanoidMap.GetBoneIndex(EHumanoidBone::Hips) ||
				idx == m_HumanoidMap.GetBoneIndex(EHumanoidBone::Spine) ||
				idx == m_HumanoidMap.GetBoneIndex(EHumanoidBone::Chest) ||
				idx == m_HumanoidMap.GetBoneIndex(EHumanoidBone::UpperChest);
		};
		for (const SpringBoneCollider& col : springColliders)
		{
			if (isTorsoBone(col.attachBoneIndex))
				m_BodyColliders.push_back(col);
		}

		auto toSigned = [](uint32 idx) -> int32
		{
			return (idx == HumanoidBoneMap::kInvalidBoneIndex) ? -1 : static_cast<int32>(idx);
		};
		m_LeftArmChain = ArmIKChainDesc{};
		m_LeftArmChain.upperArmIndex = toSigned(m_HumanoidMap.GetBoneIndex(EHumanoidBone::LeftUpperArm));
		m_LeftArmChain.lowerArmIndex = toSigned(m_HumanoidMap.GetBoneIndex(EHumanoidBone::LeftLowerArm));
		m_LeftArmChain.handIndex = toSigned(m_HumanoidMap.GetBoneIndex(EHumanoidBone::LeftHand));
		m_RightArmChain = ArmIKChainDesc{};
		m_RightArmChain.upperArmIndex = toSigned(m_HumanoidMap.GetBoneIndex(EHumanoidBone::RightUpperArm));
		m_RightArmChain.lowerArmIndex = toSigned(m_HumanoidMap.GetBoneIndex(EHumanoidBone::RightLowerArm));
		m_RightArmChain.handIndex = toSigned(m_HumanoidMap.GetBoneIndex(EHumanoidBone::RightHand));

		AvatarPoseSolverConfig solverCfg = m_PoseSolver.GetConfig();
		solverCfg.enabled = config.enableBodyCollisionAvoidance;
		m_PoseSolver.SetConfig(solverCfg);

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
		m_PresetOverride.ClearPresets();
		m_RequestedExpressionPreset.clear();
		m_RequestedPosePreset.clear();
		m_HumanoidMap.Clear();
		m_SpringBone.Clear();
		m_BodyColliders.clear();
		m_LeftArmChain = ArmIKChainDesc{};
		m_RightArmChain = ArmIKChainDesc{};
		m_Initialized = false;
	}

	void AvatarRuntime::UpdateTrackingSettings(f32 smoothingAlpha, f32 timeoutSeconds, f32 neutralReturnSpeed, bool mirrorLeftRight)
	{
		AvatarTrackingMappingConfig liveCfg = m_TrackingApplier.GetConfig();
		liveCfg.smoothingAlpha = std::clamp(smoothingAlpha, 0.01f, 1.0f);
		liveCfg.timeoutSeconds = std::max(timeoutSeconds, 0.0f);
		liveCfg.neutralReturnSpeed = std::max(neutralReturnSpeed, 0.1f);
		const bool mirrorChanged = (liveCfg.mirrorLeftRight != mirrorLeftRight);
		liveCfg.mirrorLeftRight = mirrorLeftRight;
		m_TrackingApplier.SetConfig(liveCfg);
		if (mirrorChanged)
			m_TrackingApplier.ResetToNeutral();
		m_Config.trackingMapping.smoothingAlpha = liveCfg.smoothingAlpha;
		m_Config.trackingMapping.timeoutSeconds = liveCfg.timeoutSeconds;
		m_Config.trackingMapping.neutralReturnSpeed = liveCfg.neutralReturnSpeed;
		m_Config.trackingMapping.mirrorLeftRight = liveCfg.mirrorLeftRight;
	}

	void AvatarRuntime::UpdateLipSyncSettings(const LipSyncConfig& config, ELipSyncBlendMode blendMode)
	{
		m_Config.lipSyncConfig = config;
		m_Config.lipSyncBlendMode = blendMode;
		m_LipSync.SetConfig(config);
	}

	void AvatarRuntime::SetSpringBoneScales(f32 stiffnessScale, f32 dragScale, f32 gravityScale)
	{
		m_SpringBone.SetParameterScales(stiffnessScale, dragScale, gravityScale);
	}

	void AvatarRuntime::SetBodyCollisionAvoidanceEnabled(bool enabled)
	{
		m_Config.enableBodyCollisionAvoidance = enabled;
		AvatarPoseSolverConfig solverCfg = m_PoseSolver.GetConfig();
		solverCfg.enabled = enabled;
		m_PoseSolver.SetConfig(solverCfg);
	}

	void AvatarRuntime::SetActiveExpressionPreset(std::string_view name)
	{
		if (m_RequestedExpressionPreset == name)
			return;
		m_RequestedExpressionPreset.assign(name);
		if (m_RequestedExpressionPreset.empty())
			m_PresetOverride.ClearExpression();
		else
			(void)m_PresetOverride.ActivateExpression(m_RequestedExpressionPreset);
	}

	void AvatarRuntime::SetActivePosePreset(std::string_view name)
	{
		if (m_RequestedPosePreset == name)
			return;
		m_RequestedPosePreset.assign(name);
		if (m_RequestedPosePreset.empty())
			m_PresetOverride.ClearPose();
		else
			(void)m_PresetOverride.ActivatePose(m_RequestedPosePreset);
	}

	void AvatarRuntime::ResetSpringBones(const Skeleton& skeleton, const mat4& worldMatrix, const std::vector<BoneLocalPose>& pose)
	{
		m_SpringBone.Reset(skeleton, worldMatrix, pose);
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

		// 2. 추적 스무딩 / 끊김 시 중립 복귀 / 프리셋 페이드 업데이트
		m_TrackingApplier.Update(dt, nowSeconds);
		m_PresetOverride.Update(dt);

		// 3. 추적 본 회전 적용 -> 포즈 프리셋 오버라이드 -> 팔-몸통 충돌 회피 -> SpringBone 보조 물리 적용 (표준 평가 순서)
		m_TrackingApplier.ApplyToLocalPose(skeleton, inOutLocalPose);
		m_PresetOverride.ApplyToLocalPose(skeleton, inOutLocalPose);
		if (m_Config.enableBodyCollisionAvoidance && !m_BodyColliders.empty())
		{
			(void)m_PoseSolver.ApplyBodyCollisionAvoidance(skeleton, worldMatrix, m_LeftArmChain, m_BodyColliders, inOutLocalPose);
			(void)m_PoseSolver.ApplyBodyCollisionAvoidance(skeleton, worldMatrix, m_RightArmChain, m_BodyColliders, inOutLocalPose);
		}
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

		auto blendOne = [&](const std::string& targetKey, f32 incoming)
		{
			const f32 existing = mergedBlends.contains(targetKey) ? mergedBlends[targetKey] : 0.0f;
			switch (m_Config.lipSyncBlendMode)
			{
			case ELipSyncBlendMode::Override: mergedBlends[targetKey] = std::clamp(incoming, 0.0f, 1.0f); break;
			case ELipSyncBlendMode::Additive: mergedBlends[targetKey] = std::clamp(existing + incoming, 0.0f, 1.0f); break;
			case ELipSyncBlendMode::Max:
			default: mergedBlends[targetKey] = std::clamp(std::max(existing, incoming), 0.0f, 1.0f); break;
			}
		};

		const auto& aliases = m_TrackingApplier.GetConfig().blendshapeAliases;
		auto resolveAlias = [&](const char* key) -> const std::string*
		{
			if (const auto it = aliases.find(key); it != aliases.end() && !it->second.empty())
				return &it->second;
			return nullptr;
		};

		const auto& cur = m_LipSync.GetCurrent();
		const bool hasDistinctVowels = (resolveAlias("ih") != nullptr) || (resolveAlias("ou") != nullptr) ||
			(resolveAlias("ee") != nullptr) || (resolveAlias("oh") != nullptr);
		const std::string* jawAlias = resolveAlias("jawOpen");
		const std::string* aaAlias = resolveAlias("aa");

		// 원시 키(단위 테스트 및 ARKit/VRM 1.0 직접 매칭용) 기록
		blendOne("jawOpen", cur.jawOpen);
		blendOne("aa", cur.aa);
		blendOne("ih", cur.ih);
		blendOne("ou", cur.ou);
		blendOne("ee", cur.ee);
		blendOne("oh", cur.oh);

		// VRoid(Fcl_MTH_A/I/U/E/O) 등 별칭 매핑된 메시 모프 타깃 기록 (5모음이 분리된 모델에서는 jawOpen이 Fcl_MTH_A를 덮어쓰지 않도록 보호)
		if (jawAlias && *jawAlias != "jawOpen" && !(hasDistinctVowels && aaAlias && *jawAlias == *aaAlias))
			blendOne(*jawAlias, cur.jawOpen);
		if (aaAlias && *aaAlias != "aa") blendOne(*aaAlias, cur.aa);
		if (const auto* a = resolveAlias("ih"); a && *a != "ih") blendOne(*a, cur.ih);
		if (const auto* a = resolveAlias("ou"); a && *a != "ou") blendOne(*a, cur.ou);
		if (const auto* a = resolveAlias("ee"); a && *a != "ee") blendOne(*a, cur.ee);
		if (const auto* a = resolveAlias("oh"); a && *a != "oh") blendOne(*a, cur.oh);

		// 이전 프리셋이 남긴 가중치가 메시에서 중첩되거나 해제 후 고정되지 않도록,
		// 기본 프리셋 키/별칭을 0.0f로 보충한다 (이미 추적·립싱크로 채워진 키는 유지).
		static constexpr const char* kPresetBlendKeys[] = {
			"Joy", "Angry", "Sorrow", "Fun", "Surprised",
			"mouthSmileLeft", "mouthSmileRight", "cheekSquintLeft", "cheekSquintRight",
			"browDownLeft", "browDownRight", "mouthFrownLeft", "mouthFrownRight",
			"browInnerUp", "eyeWideLeft", "eyeWideRight", "jawOpen"
		};
		for (const char* key : kPresetBlendKeys)
		{
			mergedBlends.try_emplace(key, 0.0f);
			if (const auto* alias = resolveAlias(key); alias && *alias != key)
				mergedBlends.try_emplace(*alias, 0.0f);
		}

		// 표정 프리셋 오버라이드 적용 (ARKit 원시 키 + 별칭/VRM 프리셋명 전파)
		m_PresetOverride.ApplyToBlendshapes(mergedBlends);
		const std::string& activeExpr = m_PresetOverride.GetActiveExpressionName();
		const f32 exprWeight = m_PresetOverride.GetExpressionWeight();
		if (!activeExpr.empty() && exprWeight > 1.0e-4f)
		{
			if (const auto* presetAlias = resolveAlias(activeExpr.c_str()); presetAlias && *presetAlias != activeExpr)
				mergedBlends[*presetAlias] = std::max(mergedBlends[*presetAlias], std::clamp(exprWeight, 0.0f, 1.0f));
			const std::unordered_map<std::string, f32> snapshot = mergedBlends;
			for (const auto& [k, v] : snapshot)
			{
				if (const auto it = aliases.find(k); it != aliases.end() && !it->second.empty() && it->second != k)
				{
					mergedBlends[it->second] = std::max(mergedBlends[it->second], v);
				}
			}
		}

		return mergedBlends;
	}
}
