#include "CameraBlend.h"
#include "CameraComponent.h"
#include "MathUtil.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/quaternion.hpp>

namespace
{
	constexpr Engine::quat kIdentityRotation(1.0f, 0.0f, 0.0f, 0.0f);

	Engine::quat SafeNormalizeQuat(const Engine::quat& q) noexcept
	{
		if (!Engine::IsFinite(q))
			return kIdentityRotation;
		const Engine::f32 lenSq = glm::dot(q, q);
		if (!std::isfinite(lenSq) || lenSq <= 1.0e-12f)
			return kIdentityRotation;
		return glm::normalize(q);
	}

	Engine::f32 SanitizeUnitParameter(Engine::f32 t) noexcept
	{
		if (std::isnan(t))
			return 0.0f;
		return std::clamp(t, 0.0f, 1.0f);
	}

	Engine::f32 SanitizeDuration(Engine::f32 duration) noexcept
	{
		if (!std::isfinite(duration) || duration <= 0.0f)
			return 0.0f;
		return duration;
	}

	Engine::CameraPose NormalizePose(const Engine::CameraPose& pose) noexcept
	{
		Engine::CameraPose result{};
		result.position = Engine::IsFinite(pose.position) ? pose.position : Engine::vec3(0.0f);
		result.rotation = SafeNormalizeQuat(pose.rotation);
		result.fovY = std::isfinite(pose.fovY) ? pose.fovY : 60.0f;
		return result;
	}
}

namespace Engine
{
	f32 EvaluateCameraBlendCurve(ECameraBlendCurve curve, f32 t) noexcept
	{
		const f32 u = SanitizeUnitParameter(t);
		switch (curve)
		{
		case ECameraBlendCurve::Linear:
			return u;
		case ECameraBlendCurve::EaseIn:
			return u * u;
		case ECameraBlendCurve::EaseOut:
		{
			const f32 inv = 1.0f - u;
			return 1.0f - inv * inv;
		}
		case ECameraBlendCurve::EaseInOut:
			return u * u * (3.0f - 2.0f * u);
		case ECameraBlendCurve::Cubic:
			if (u < 0.5f)
				return 4.0f * u * u * u;
			{
				const f32 f = -2.0f * u + 2.0f;
				return 1.0f - (f * f * f) * 0.5f;
			}
		default:
			return u;
		}
	}

	CameraPose BlendCameraPose(const CameraPose& from, const CameraPose& to, f32 alpha) noexcept
	{
		const CameraPose safeFrom = NormalizePose(from);
		const CameraPose safeTo = NormalizePose(to);
		const f32 u = SanitizeUnitParameter(alpha);

		if (u <= 0.0f)
			return safeFrom;
		if (u >= 1.0f)
			return safeTo;

		quat targetRot = safeTo.rotation;
		if (glm::dot(safeFrom.rotation, targetRot) < 0.0f)
			targetRot = -targetRot;

		CameraPose result{};
		result.position = glm::mix(safeFrom.position, safeTo.position, u);
		result.rotation = SafeNormalizeQuat(glm::slerp(safeFrom.rotation, targetRot, u));
		result.fovY = glm::mix(safeFrom.fovY, safeTo.fovY, u);
		return result;
	}

	bool TryExtractCameraPose(const entt::registry& registry, entt::entity entity, CameraPose& outPose) noexcept
	{
		if (entity == entt::null || !registry.valid(entity))
			return false;

		CameraPose pose{};
		bool hasTransform = false;

		if (const auto* worldTransform = registry.try_get<WorldTransformComponent>(entity))
		{
			const mat4& m = worldTransform->worldMatrix;
			const vec3 pos = vec3(m[3]);
			const vec3 c0 = vec3(m[0]);
			const vec3 c1 = vec3(m[1]);
			const vec3 c2 = vec3(m[2]);
			const f32 l0 = glm::length(c0);
			const f32 l1 = glm::length(c1);
			const f32 l2 = glm::length(c2);
			if (IsFinite(pos) && std::isfinite(l0) && std::isfinite(l1) && std::isfinite(l2) &&
				l0 > 1.0e-6f && l1 > 1.0e-6f && l2 > 1.0e-6f)
			{
				pose.position = pos;
				pose.rotation = SafeNormalizeQuat(glm::quat_cast(mat3(c0 / l0, c1 / l1, c2 / l2)));
				hasTransform = true;
			}
		}

		if (!hasTransform)
		{
			if (const auto* trans = registry.try_get<TransformComponent>(entity))
			{
				if (IsFinite(trans->position) && IsFinite(trans->rotation))
				{
					pose.position = trans->position;
					pose.rotation = SafeNormalizeQuat(trans->rotation);
					hasTransform = true;
				}
			}
		}

		if (!hasTransform)
			return false;

		if (const auto* cam = registry.try_get<CameraComponent>(entity))
		{
			if (std::isfinite(cam->FOV) && cam->FOV > 0.0f && cam->FOV < 180.0f)
				pose.fovY = cam->FOV;
		}

		outPose = pose;
		return true;
	}

	void CameraBlendController::StartBlend(entt::entity targetEntity, const CameraPose& currentPose, f32 duration,
		ECameraBlendCurve curve) noexcept
	{
		// 진행 중인 블렌드를 중단·재전환할 때는 직전 보간 포즈에서 이어받아 튀는 현상을 막는다.
		const CameraPose startPose = (m_State.active && m_State.hasLastPose)
			? m_State.lastPose
			: NormalizePose(currentPose);
		const f32 safeDuration = SanitizeDuration(duration);

		if (targetEntity == entt::null)
		{
			if (IsOverriding())
				Restore(startPose, safeDuration, curve);
			else
				Reset();
			return;
		}

		m_State.active = true;
		m_State.holdingTarget = false;
		m_State.restoring = false;
		m_State.hasLastPose = true;
		m_State.targetEntity = targetEntity;
		m_State.startPose = startPose;
		m_State.lastPose = startPose;
		m_State.elapsed = 0.0f;
		m_State.duration = safeDuration;
		m_State.curve = curve;
	}

	void CameraBlendController::Restore(const CameraPose& currentPose, f32 duration, ECameraBlendCurve curve) noexcept
	{
		if (!m_State.active && !m_State.holdingTarget && !m_State.restoring)
			return;

		const CameraPose startPose = (m_State.hasLastPose && (m_State.active || m_State.restoring))
			? m_State.lastPose
			: NormalizePose(currentPose);
		const f32 safeDuration = SanitizeDuration(duration);

		if (safeDuration <= 1.0e-6f)
		{
			Reset();
			return;
		}

		m_State.active = true;
		m_State.holdingTarget = false;
		m_State.restoring = true;
		m_State.hasLastPose = true;
		m_State.targetEntity = entt::null;
		m_State.startPose = startPose;
		m_State.lastPose = startPose;
		m_State.elapsed = 0.0f;
		m_State.duration = safeDuration;
		m_State.curve = curve;
	}

	bool CameraBlendController::Step(f32 dt, const CameraPose& targetPose, CameraPose& outPose) noexcept
	{
		if (!m_State.active && !m_State.holdingTarget)
			return false;

		const CameraPose safeTarget = NormalizePose(targetPose);
		const f32 safeDt = (std::isfinite(dt) && dt > 0.0f) ? dt : 0.0f;

		if (m_State.active)
		{
			m_State.elapsed += safeDt;
			const f32 rawT = (m_State.duration > 1.0e-6f)
				? std::clamp(m_State.elapsed / m_State.duration, 0.0f, 1.0f)
				: 1.0f;
			const f32 alpha = EvaluateCameraBlendCurve(m_State.curve, rawT);

			outPose = BlendCameraPose(m_State.startPose, safeTarget, alpha);
			m_State.lastPose = outPose;
			m_State.hasLastPose = true;

			if (rawT >= 1.0f)
			{
				if (m_State.restoring)
				{
					Reset();
				}
				else
				{
					m_State.active = false;
					m_State.holdingTarget = true;
				}
			}
			return true;
		}

		// holdingTarget 상태: 타깃 카메라를 계속 추종한다.
		outPose = safeTarget;
		m_State.lastPose = outPose;
		m_State.hasLastPose = true;
		return true;
	}

	void CameraBlendController::FallbackIfTargetInvalid(const entt::registry& registry, f32 restoreDuration,
		ECameraBlendCurve curve) noexcept
	{
		if (!IsOverriding() || m_State.restoring)
			return;

		CameraPose probe{};
		if (m_State.targetEntity != entt::null && registry.valid(m_State.targetEntity) &&
			TryExtractCameraPose(registry, m_State.targetEntity, probe))
			return;

		const f32 safeDuration = SanitizeDuration(restoreDuration);
		if (safeDuration > 1.0e-6f && m_State.hasLastPose)
			Restore(m_State.lastPose, safeDuration, curve);
		else
			Reset();
	}

	bool CameraBlendController::Step(const entt::registry& registry, f32 dt, const CameraPose& mainCameraPose,
		CameraPose& outPose, f32 invalidTargetRestoreDuration) noexcept
	{
		if (!IsOverriding())
			return false;

		if (m_State.restoring)
			return Step(dt, mainCameraPose, outPose);

		CameraPose targetPose{};
		if (m_State.targetEntity == entt::null || !registry.valid(m_State.targetEntity) ||
			!TryExtractCameraPose(registry, m_State.targetEntity, targetPose))
		{
			FallbackIfTargetInvalid(registry, invalidTargetRestoreDuration, m_State.curve);
			if (m_State.restoring)
				return Step(dt, mainCameraPose, outPose);
			outPose = NormalizePose(mainCameraPose);
			return false;
		}

		return Step(dt, targetPose, outPose);
	}

	void CameraBlendController::Reset() noexcept
	{
		m_State = {};
	}
}
