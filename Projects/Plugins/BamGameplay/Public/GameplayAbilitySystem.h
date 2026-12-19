#pragma once

#include "Engine_API.h"
#include "GameplayTag.h"
#include "HealthComponent.h"
#include "Types.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
	// ── 속성 모디파이어 연산 방식 ──
	enum class EAttributeModifierOp : uint8
	{
		Add = 0,
		Multiply
	};

	// ── 속성 모디파이어 ──
	struct AttributeModifier
	{
		std::string attributeName;
		EAttributeModifierOp op = EAttributeModifierOp::Add;
		f32 magnitude = 0.0f;
	};

	// ── 단일 속성 값 ──
	struct AttributeValue
	{
		f32 baseValue = 0.0f;
		f32 currentValue = 0.0f;
		f32 minValue = std::numeric_limits<f32>::lowest();
		f32 maxValue = std::numeric_limits<f32>::max();
	};

	// ── 문자열 키 기반 속성 집합 ──
	// 활성 모디파이어를 (base + sumAdd) * prodMul 수식으로 적용하고 [minValue, maxValue]로 클램프한다.
	class AttributeSet final
	{
	public:
		AttributeSet() = default;

		ENGINE_API void SetBaseValue(const std::string& name, f32 value);
		[[nodiscard]] ENGINE_API f32 GetBaseValue(const std::string& name, f32 defaultValue = 0.0f) const noexcept;
		[[nodiscard]] ENGINE_API f32 GetCurrentValue(const std::string& name, f32 defaultValue = 0.0f) const noexcept;
		ENGINE_API void SetBounds(const std::string& name, f32 minValue, f32 maxValue);

		[[nodiscard]] ENGINE_API bool HasAttribute(const std::string& name) const noexcept;
		[[nodiscard]] ENGINE_API const AttributeValue* FindAttribute(const std::string& name) const noexcept;

		// Instant/주기 효과를 baseValue에 직접 반영한다.
		ENGINE_API void ApplyInstantModifier(const AttributeModifier& modifier);

		// 지속/무한 활성 모디파이어 목록을 기준으로 모든 속성의 currentValue를 재계산한다.
		ENGINE_API void Recalculate(std::span<const AttributeModifier> modifiers);

		ENGINE_API void Clear() noexcept;

	private:
		std::unordered_map<std::string, AttributeValue> m_Attributes;
	};

	// ── 게임플레이 효과 지속 정책 ──
	enum class EEffectDurationPolicy : uint8
	{
		Instant = 0,
		Duration,
		Infinite
	};

	// ── 동일 effectId 중첩 정책 ──
	enum class EEffectStackPolicy : uint8
	{
		RefreshDuration = 0,
		StackCount,
		Replace
	};

	using EffectHandle = uint64;
	inline constexpr EffectHandle InvalidEffectHandle = 0;

	// ── 게임플레이 효과 명세 ──
	struct GameplayEffectSpec
	{
		std::string effectId;
		EEffectDurationPolicy durationPolicy = EEffectDurationPolicy::Instant;
		EEffectStackPolicy stackPolicy = EEffectStackPolicy::RefreshDuration;
		f32 durationSeconds = 0.0f;
		f32 periodSeconds = 0.0f;
		uint32 maxStacks = 1;
		std::vector<AttributeModifier> modifiers;
		std::vector<std::string> grantedTags;
	};

	// ── 활성 게임플레이 효과 인스턴스 ──
	struct ActiveGameplayEffect
	{
		EffectHandle handle = InvalidEffectHandle;
		GameplayEffectSpec spec;
		TagOwnerToken tagOwnerToken = GameplayTagContainer::DefaultOwnerToken;
		f64 startTimeSeconds = 0.0;
		f64 endTimeSeconds = 0.0;
		f32 periodAccumulator = 0.0f;
		uint32 stackCount = 1;
	};

	// ── 게임플레이 어빌리티 명세 ──
	struct GameplayAbilitySpec
	{
		std::string abilityId;
		GameplayTagContainer abilityTags;
		GameplayTagQuery activationRequiredTags;
		GameplayTagQuery activationBlockedTags;
		GameplayTagQuery cancelAbilitiesWithTags;
		std::vector<std::string> grantedActiveTags;
		std::string costAttribute;
		f32 costAmount = 0.0f;
		f32 cooldownSeconds = 0.0f;
		std::function<void()> onActivate;
		std::function<void()> onCancel;
	};

	// ── 경량 어빌리티/효과 컴포넌트 ──
	// AttributeSet, GameplayTagContainer, 활성 효과, 어빌리티 실행·취소·쿨다운을 통합 관리한다.
	class AbilitySystemComponent final
	{
	public:
		static constexpr const char* HealthAttributeName = "Health";
		static constexpr const char* MaxHealthAttributeName = "MaxHealth";

		AbilitySystemComponent() = default;

		// 어빌리티 등록/제거
		ENGINE_API bool GrantAbility(const GameplayAbilitySpec& spec);
		ENGINE_API bool RemoveAbility(const std::string& abilityId);

		// 어빌리티 발동/종료/취소
		ENGINE_API bool TryActivateAbility(const std::string& abilityId, f64 nowSeconds);
		ENGINE_API bool EndAbility(const std::string& abilityId);
		ENGINE_API bool CancelAbility(const std::string& abilityId);
		ENGINE_API std::size_t CancelAbilitiesWithTag(const GameplayTag& tag);
		ENGINE_API std::size_t CancelAbilitiesWithTag(std::string_view tagName);

		// 효과 적용/제거/틱
		// Instant 효과는 즉시 반영 후 InvalidEffectHandle을 반환한다.
		// Duration/Infinite 효과는 고유 EffectHandle을 반환하며, 유효하지 않으면 InvalidEffectHandle을 반환한다.
		ENGINE_API EffectHandle ApplyEffect(const GameplayEffectSpec& spec, f64 nowSeconds);
		ENGINE_API bool RemoveEffect(EffectHandle effectHandle);
		ENGINE_API void Tick(f32 dt, f64 nowSeconds);

		// HealthComponent 양방향 동기화
		ENGINE_API void SyncToHealthComponent(HealthComponent& health) const;
		ENGINE_API void SyncFromHealthComponent(const HealthComponent& health);

		// 조회 API
		[[nodiscard]] AttributeSet& GetAttributes() noexcept { return m_Attributes; }
		[[nodiscard]] const AttributeSet& GetAttributes() const noexcept { return m_Attributes; }
		[[nodiscard]] const GameplayTagContainer& GetOwnedTags() const noexcept { return m_OwnedTags; }
		[[nodiscard]] ENGINE_API bool HasTag(const GameplayTag& tag, bool exact = false) const noexcept;
		[[nodiscard]] ENGINE_API bool HasTag(std::string_view tagName, bool exact = false) const noexcept;
		[[nodiscard]] ENGINE_API bool IsAbilityActive(const std::string& abilityId) const noexcept;
		[[nodiscard]] ENGINE_API f64 GetCooldownRemaining(const std::string& abilityId, f64 nowSeconds) const noexcept;
		[[nodiscard]] const std::vector<ActiveGameplayEffect>& GetActiveEffects() const noexcept { return m_ActiveEffects; }

		ENGINE_API void RecalculateAttributes();

	private:
		struct GrantedAbilityEntry
		{
			GameplayAbilitySpec spec;
			bool isActive = false;
			f64 cooldownEndTimeSeconds = 0.0;
			TagOwnerToken activeTagOwnerToken = GameplayTagContainer::DefaultOwnerToken;
		};

		TagOwnerToken AllocateTagOwnerToken() noexcept;
		EffectHandle AllocateEffectHandle() noexcept;
		void GrantTagsForOwner(const std::vector<std::string>& tagNames, TagOwnerToken owner);
		void ApplyPeriodicModifiers(const GameplayEffectSpec& spec, uint32 stackCount);

		AttributeSet m_Attributes;
		GameplayTagContainer m_OwnedTags;
		std::unordered_map<std::string, GrantedAbilityEntry> m_Abilities;
		std::vector<ActiveGameplayEffect> m_ActiveEffects;
		EffectHandle m_NextEffectHandle = 1;
		TagOwnerToken m_NextTagOwnerToken = 1;
	};
}
