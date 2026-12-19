#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <entt/entity/registry.hpp>
#include <span>

namespace Engine
{

	// ── 히트스톱(Hitstop) 상태 ──
	// 타격 순간의 시간 배율 감속을 비스케일 델타 타임(unscaledDt) 기준으로 관리한다.
	class ENGINE_API HitstopState
	{
	public:
		void Trigger(f32 duration, f32 timeScale = 0.0f);
		void Update(f32 unscaledDt);

		[[nodiscard]] f32 GetEffectiveTimeScale() const;
		[[nodiscard]] bool IsActive() const;
		void Reset();

	private:
		f32 remainingDuration = 0.0f;
		f32 activeTimeScale = 1.0f;
	};

	// ── 엔티티별 히트스톱 ──
	// 대상 계층의 루트 엔티티에 붙는 런타임 전용 상태다(직렬화·리플렉션 없음). 중첩·만료 규칙은 HitstopState와 같다.
	struct ENGINE_API LocalHitstopComponent
	{
		HitstopState state;
	};

	// ── 카메라 셰이크(Camera Shake) 상태 ──
	// 감쇠 진동 기반 위치/회전(도 단위) 오프셋을 생성하며, 중첩 시 더 강한 셰이크를 우선한다.
	class ENGINE_API CameraShakeState
	{
	public:
		void Trigger(f32 intensity, f32 duration, f32 frequency = 25.0f);
		void Update(f32 dt);

		[[nodiscard]] const vec3& GetPositionOffset() const { return positionOffset; }
		[[nodiscard]] const vec3& GetRotationOffsetDeg() const { return rotationOffsetDeg; }
		[[nodiscard]] bool IsActive() const { return remainingDuration > 0.0f; }
		void Reset();

	private:
		f32 GetCurrentAmplitude() const;

	private:
		f32 intensity = 0.0f;
		f32 totalDuration = 0.0f;
		f32 remainingDuration = 0.0f;
		f32 frequency = 25.0f;
		f32 elapsed = 0.0f;

		vec3 positionOffset{ 0.0f };
		vec3 rotationOffsetDeg{ 0.0f };
	};

	// ── 게임플레이 피드백 서비스 (Combat Effect / Hitstop / Camera Shake) ──
	// 히트스톱과 카메라 셰이크 전역 런타임 상태를 스레드 안전하게 관리한다.
	class ENGINE_API CombatEffectService
	{
	public:
		static void TriggerHitstop(f32 duration, f32 timeScale = 0.0f);
		[[nodiscard]] static bool IsHitstopActive();

		static void TriggerCameraShake(f32 intensity, f32 duration, f32 frequency = 25.0f);
		[[nodiscard]] static bool IsCameraShakeActive();

		// 엔티티별 히트스톱: 각 엔티티의 계층 루트에 건다. 해당 루트의 Animator·타임라인만 느려지고 전역 배율은 건드리지 않는다.
		static void TriggerEntityHitstop(entt::registry& registry, std::span<const entt::entity> entities, f32 duration, f32 timeScale = 0.0f);
		// 엔티티(또는 그 조상)의 히트스톱 배율. 걸려 있지 않으면 1.0.
		[[nodiscard]] static f32 GetEntityTimeScale(const entt::registry& registry, entt::entity entity);
		// 비스케일 dt로 엔티티별 히트스톱을 만료시킨다. 장면마다 프레임당 한 번 호출한다.
		static void UpdateEntityHitstops(entt::registry& registry, f32 unscaledDt);

		static f32 Update(f32 unscaledDt);
		[[nodiscard]] static vec3 GetCameraShakePositionOffset();
		[[nodiscard]] static vec3 GetCameraShakeRotationOffsetDeg();
		static void Reset();

		using ExternalAttachmentParentResolverFn = entt::entity(*)(const entt::registry&, entt::entity);
		static void SetExternalAttachmentParentResolver(ExternalAttachmentParentResolverFn fn) noexcept;
	};
}
