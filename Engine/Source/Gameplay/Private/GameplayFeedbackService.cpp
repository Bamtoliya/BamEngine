#include "GameplayFeedbackService.h"
#include "HierarchyComponent.h"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace Engine
{
	namespace GameplayFeedbackDetail
	{
		constexpr f32 TwoPi = 6.28318530717958647692f;
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// HitstopState
	// ═══════════════════════════════════════════════════════════════════════════

	void HitstopState::Trigger(f32 duration, f32 timeScale)
	{
		if (!std::isfinite(duration) || duration <= 0.0f)
			return;

		const f32 safeScale = std::isfinite(timeScale) ? std::clamp(timeScale, 0.0f, 1.0f) : 0.0f;
		if (IsActive())
		{
			remainingDuration = std::max(remainingDuration, duration);
			activeTimeScale = std::min(activeTimeScale, safeScale);
		}
		else
		{
			remainingDuration = duration;
			activeTimeScale = safeScale;
		}
	}

	void HitstopState::Update(f32 unscaledDt)
	{
		if (!IsActive() || !std::isfinite(unscaledDt) || unscaledDt <= 0.0f)
			return;

		remainingDuration -= unscaledDt;
		if (remainingDuration <= 0.0f)
		{
			Reset();
		}
	}

	f32 HitstopState::GetEffectiveTimeScale() const
	{
		return IsActive() ? activeTimeScale : 1.0f;
	}

	bool HitstopState::IsActive() const
	{
		return remainingDuration > 0.0f;
	}

	void HitstopState::Reset()
	{
		remainingDuration = 0.0f;
		activeTimeScale = 1.0f;
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// CameraShakeState
	// ═══════════════════════════════════════════════════════════════════════════

	void CameraShakeState::Trigger(f32 newIntensity, f32 duration, f32 newFrequency)
	{
		if (!std::isfinite(newIntensity) || newIntensity <= 0.0f || !std::isfinite(duration) || duration <= 0.0f)
			return;

		// 중첩 시 현재 감쇠된 진폭보다 크거나 같을 때만 새 셰이크로 덮어쓴다.
		if (IsActive() && newIntensity < GetCurrentAmplitude())
			return;

		intensity = newIntensity;
		totalDuration = duration;
		remainingDuration = duration;
		frequency = (std::isfinite(newFrequency) && newFrequency > 0.0f) ? newFrequency : 25.0f;
		elapsed = 0.0f;
	}

	void CameraShakeState::Update(f32 dt)
	{
		if (!IsActive())
			return;

		if (!std::isfinite(dt) || dt <= 0.0f)
			return;

		elapsed += dt;
		remainingDuration -= dt;
		if (remainingDuration <= 0.0f)
		{
			Reset();
			return;
		}

		const f32 envelope = GetCurrentAmplitude();
		const f32 omega = GameplayFeedbackDetail::TwoPi * frequency;

		positionOffset.x = envelope * std::sin(omega * elapsed);
		positionOffset.y = envelope * std::sin(omega * elapsed * 1.13f + 1.57f);
		positionOffset.z = envelope * std::cos(omega * elapsed * 0.87f + 0.78f) * 0.5f;

		rotationOffsetDeg.x = envelope * 1.5f * std::sin(omega * elapsed * 1.27f + 0.4f);
		rotationOffsetDeg.y = envelope * 1.5f * std::cos(omega * elapsed * 0.93f + 1.1f);
		rotationOffsetDeg.z = envelope * 2.5f * std::sin(omega * elapsed * 1.41f + 2.3f);
	}

	void CameraShakeState::Reset()
	{
		intensity = 0.0f;
		totalDuration = 0.0f;
		remainingDuration = 0.0f;
		frequency = 25.0f;
		elapsed = 0.0f;
		positionOffset = vec3(0.0f);
		rotationOffsetDeg = vec3(0.0f);
	}

	f32 CameraShakeState::GetCurrentAmplitude() const
	{
		if (remainingDuration <= 0.0f || totalDuration <= 0.0f)
			return 0.0f;

		const f32 t = std::clamp(remainingDuration / totalDuration, 0.0f, 1.0f);
		return intensity * (t * t);
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// CombatEffectService
	// ═══════════════════════════════════════════════════════════════════════════

	namespace
	{
		std::mutex& GetCombatEffectMutex()
		{
			static std::mutex s_mutex;
			return s_mutex;
		}

		HitstopState& GetCombatHitstopState()
		{
			static HitstopState s_hitstop;
			return s_hitstop;
		}

		CameraShakeState& GetCombatCameraShakeState()
		{
			static CameraShakeState s_cameraShake;
			return s_cameraShake;
		}
	}

	void CombatEffectService::TriggerHitstop(f32 duration, f32 timeScale)
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		GetCombatHitstopState().Trigger(duration, timeScale);
	}

	bool CombatEffectService::IsHitstopActive()
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		return GetCombatHitstopState().IsActive();
	}

	void CombatEffectService::TriggerCameraShake(f32 intensity, f32 duration, f32 frequency)
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		GetCombatCameraShakeState().Trigger(intensity, duration, frequency);
	}

	bool CombatEffectService::IsCameraShakeActive()
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		return GetCombatCameraShakeState().IsActive();
	}

	namespace
	{
		CombatEffectService::ExternalAttachmentParentResolverFn s_AttachmentParentResolver = nullptr;

		entt::entity FindHitstopRoot(const entt::registry& registry, entt::entity entity)
		{
			// 계층 부모를 따라 올라가고, 소켓 부착(SocketAttachmentComponent)은 위치만 따라가는 관계라 부착 대상으로 넘어간다.
			// 소켓 대상 사이의 순환은 계층에서 막지 않으므로 단계 수를 제한한다.
			for (int32 step = 0; step < 64 && entity != entt::null && registry.valid(entity); ++step)
			{
				entt::entity next = entt::null;
				if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity); hierarchy && hierarchy->parent != entt::null)
					next = hierarchy->parent;
				else if (s_AttachmentParentResolver)
					next = s_AttachmentParentResolver(registry, entity);
				if (next == entt::null || !registry.valid(next))
					break;
				entity = next;
			}
			return entity;
		}
	}

	void CombatEffectService::SetExternalAttachmentParentResolver(ExternalAttachmentParentResolverFn fn) noexcept
	{
		s_AttachmentParentResolver = fn;
	}

	void CombatEffectService::TriggerEntityHitstop(entt::registry& registry, std::span<const entt::entity> entities, f32 duration, f32 timeScale)
	{
		for (const entt::entity entity : entities)
		{
			const entt::entity root = FindHitstopRoot(registry, entity);
			if (root == entt::null || !registry.valid(root))
				continue;
			registry.get_or_emplace<LocalHitstopComponent>(root).state.Trigger(duration, timeScale);
		}
	}

	f32 CombatEffectService::GetEntityTimeScale(const entt::registry& registry, entt::entity entity)
	{
		const entt::entity root = FindHitstopRoot(registry, entity);
		if (root == entt::null || !registry.valid(root))
			return 1.0f;
		const auto* local = registry.try_get<LocalHitstopComponent>(root);
		return local ? local->state.GetEffectiveTimeScale() : 1.0f;
	}

	void CombatEffectService::UpdateEntityHitstops(entt::registry& registry, f32 unscaledDt)
	{
		auto view = registry.view<LocalHitstopComponent>();
		for (const entt::entity entity : view)
		{
			auto& local = view.get<LocalHitstopComponent>(entity);
			local.state.Update(unscaledDt);
			if (!local.state.IsActive())
				registry.remove<LocalHitstopComponent>(entity); // 순회 중 현재 엔티티의 컴포넌트 제거는 EnTT에서 허용된다
		}
	}

	f32 CombatEffectService::Update(f32 unscaledDt)
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		auto& hitstop = GetCombatHitstopState();
		hitstop.Update(unscaledDt);
		GetCombatCameraShakeState().Update(unscaledDt);
		return hitstop.GetEffectiveTimeScale();
	}

	vec3 CombatEffectService::GetCameraShakePositionOffset()
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		return GetCombatCameraShakeState().GetPositionOffset();
	}

	vec3 CombatEffectService::GetCameraShakeRotationOffsetDeg()
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		return GetCombatCameraShakeState().GetRotationOffsetDeg();
	}

	void CombatEffectService::Reset()
	{
		std::lock_guard<std::mutex> lock(GetCombatEffectMutex());
		GetCombatHitstopState().Reset();
		GetCombatCameraShakeState().Reset();
	}
}
