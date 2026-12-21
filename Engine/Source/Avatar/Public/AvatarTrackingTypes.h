#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
	class Skeleton;
	struct BoneLocalPose;
	struct SkinnedMeshRendererComponent;

	enum class ETrackingCoordinateSystem : uint8
	{
		LeftHandedYUp = 0, // Unity / VMC / BamEngine
		RightHandedYUp     // glTF / VRM 1.0 / MediaPipe
	};

	struct ENGINE_API TrackedBonePose
	{
		vec3 position = vec3(0.0f);
		quat rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
		bool hasPosition = false;
		bool hasRotation = false;
	};

	// 외부 추적 장치(VMC, MediaPipe, ARKit, 립싱크 등)의 공통 동작·표정 프레임 계약.
	struct ENGINE_API AvatarTrackingFrame
	{
		std::string sourceId;
		uint64 timestampMicros = 0u;
		uint64 sequence = 0u;
		f32 confidence = 1.0f;
		bool valid = false;
		ETrackingCoordinateSystem coordSystem = ETrackingCoordinateSystem::LeftHandedYUp;

		TrackedBonePose rootPose{};
		std::unordered_map<std::string, TrackedBonePose> bonePoses;
		std::unordered_map<std::string, f32> blendshapes;
	};

	struct ENGINE_API AvatarTrackingMappingConfig
	{
		// 외부 표정 키 -> 메시 MorphTarget 이름 별칭 (예: "Blink_L" -> "eyeBlinkLeft")
		std::unordered_map<std::string, std::string> blendshapeAliases;
		// 외부 본 이름 -> 스켈레톤 본 이름 별칭 (예: "Head" -> "mixamorig:Head")
		std::unordered_map<std::string, std::string> boneAliases;

		f32 smoothingAlpha = 0.5f;      // 0..1 (1 = 즉시 반영, 작을수록 부드러움)
		f32 timeoutSeconds = 0.5f;      // 이 시간 이상 패킷이 끊기면 중립으로 복귀
		f32 neutralReturnSpeed = 4.0f;  // 끊김 시 초당 중립 복귀 속도
		bool mirrorLeftRight = false;
	};

	// 프레임 경계에서 추적 프레임을 보정·스무딩하고 SkinnedMesh(표정) 및 Skeleton 포즈(본)에 적용한다.
	class ENGINE_API AvatarTrackingApplier
	{
	public:
		explicit AvatarTrackingApplier(AvatarTrackingMappingConfig config = {});

		void SetConfig(const AvatarTrackingMappingConfig& config) { m_Config = config; }
		[[nodiscard]] const AvatarTrackingMappingConfig& GetConfig() const { return m_Config; }

		// 역순/오래된 timestamp 및 NaN 값을 방어하며 최신 추적 프레임을 수집한다.
		bool IngestFrame(const AvatarTrackingFrame& frame, f64 nowSeconds);

		// 스무딩 및 추적 끊김 시 중립 복귀(blendshape -> 0, bone rotation -> identity)를 진행한다.
		void Update(f32 dt, f64 nowSeconds);

		void ResetToNeutral();

		[[nodiscard]] bool IsTrackingActive() const { return m_TrackingActive; }
		[[nodiscard]] uint64 GetLastAcceptedTimestampMicros() const { return m_LastTimestampMicros; }
		[[nodiscard]] const std::unordered_map<std::string, f32>& GetSmoothedBlendshapes() const { return m_SmoothedBlendshapes; }
		[[nodiscard]] const std::unordered_map<std::string, TrackedBonePose>& GetSmoothedBonePoses() const { return m_SmoothedBones; }

		void ApplyToSkinnedMesh(SkinnedMeshRendererComponent& skinnedMesh) const;
		void ApplyToLocalPose(const Skeleton& skeleton, std::vector<BoneLocalPose>& inOutLocalPose) const;

	private:
		std::string ResolveBlendshapeName(std::string_view rawName) const;
		std::string ResolveBoneName(std::string_view rawName) const;

	private:
		AvatarTrackingMappingConfig m_Config;
		bool m_TrackingActive = false;
		bool m_HasReceivedAnyFrame = false;
		uint64 m_LastTimestampMicros = 0u;
		f64 m_LastReceiveSeconds = 0.0;

		std::unordered_map<std::string, f32> m_TargetBlendshapes;
		std::unordered_map<std::string, f32> m_SmoothedBlendshapes;
		std::unordered_map<std::string, TrackedBonePose> m_TargetBones;
		std::unordered_map<std::string, TrackedBonePose> m_SmoothedBones;
	};
}
