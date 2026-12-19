#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <entt/entity/entity.hpp>

namespace Engine
{
	enum class ECameraBlendCurve : uint8
	{
		Linear,
		EaseIn,
		EaseOut,
		EaseInOut,
		Cubic
	};

	struct CameraPose
	{
		vec3 position = vec3(0.0f);
		quat rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
		f32 fovY = 60.0f;
	};

	struct CameraBlendState
	{
		bool active = false;
		bool holdingTarget = false;
		bool restoring = false;
		bool hasLastPose = false;
		entt::entity targetEntity = entt::null;
		CameraPose startPose{};
		CameraPose lastPose{};
		f32 elapsed = 0.0f;
		f32 duration = 0.0f;
		ECameraBlendCurve curve = ECameraBlendCurve::EaseInOut;
	};

	ENGINE_API f32 EvaluateCameraBlendCurve(ECameraBlendCurve curve, f32 t) noexcept;
	ENGINE_API CameraPose BlendCameraPose(const CameraPose& from, const CameraPose& to, f32 alpha) noexcept;
	ENGINE_API bool TryExtractCameraPose(const entt::registry& registry, entt::entity entity, CameraPose& outPose) noexcept;

	class ENGINE_API CameraBlendController
	{
	public:
		CameraBlendController() = default;

		void StartBlend(entt::entity targetEntity, const CameraPose& currentPose, f32 duration,
			ECameraBlendCurve curve = ECameraBlendCurve::EaseInOut) noexcept;
		void Restore(const CameraPose& currentPose, f32 duration,
			ECameraBlendCurve curve = ECameraBlendCurve::EaseInOut) noexcept;
		bool Step(f32 dt, const CameraPose& targetPose, CameraPose& outPose) noexcept;
		bool Step(const entt::registry& registry, f32 dt, const CameraPose& mainCameraPose, CameraPose& outPose,
			f32 invalidTargetRestoreDuration = 0.0f) noexcept;
		void FallbackIfTargetInvalid(const entt::registry& registry, f32 restoreDuration = 0.0f,
			ECameraBlendCurve curve = ECameraBlendCurve::EaseInOut) noexcept;
		void Reset() noexcept;

		[[nodiscard]] bool IsBlending() const noexcept { return m_State.active; }
		[[nodiscard]] bool IsHoldingTarget() const noexcept { return m_State.holdingTarget; }
		[[nodiscard]] bool IsRestoring() const noexcept { return m_State.restoring; }
		[[nodiscard]] bool IsOverriding() const noexcept { return m_State.active || m_State.holdingTarget; }
		[[nodiscard]] entt::entity GetTargetEntity() const noexcept { return m_State.targetEntity; }
		[[nodiscard]] const CameraBlendState& GetState() const noexcept { return m_State; }

	private:
		CameraBlendState m_State{};
	};
}
