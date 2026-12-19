#include "GameplayAbilitySystem.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Engine
{
	// ═══════════════════════════════════════════════════════════════════════════
	// AttributeSet
	// ═══════════════════════════════════════════════════════════════════════════

	void AttributeSet::SetBaseValue(const std::string& name, f32 value)
	{
		if (name.empty() || !std::isfinite(value))
		{
			return;
		}

		AttributeValue& attr = m_Attributes[name];
		attr.baseValue = std::clamp(value, attr.minValue, attr.maxValue);
		attr.currentValue = attr.baseValue;
	}

	f32 AttributeSet::GetBaseValue(const std::string& name, f32 defaultValue) const noexcept
	{
		const auto it = m_Attributes.find(name);
		return (it != m_Attributes.end()) ? it->second.baseValue : defaultValue;
	}

	f32 AttributeSet::GetCurrentValue(const std::string& name, f32 defaultValue) const noexcept
	{
		const auto it = m_Attributes.find(name);
		return (it != m_Attributes.end()) ? it->second.currentValue : defaultValue;
	}

	void AttributeSet::SetBounds(const std::string& name, f32 minValue, f32 maxValue)
	{
		if (name.empty() || !std::isfinite(minValue) || !std::isfinite(maxValue))
		{
			return;
		}

		const f32 lo = std::min(minValue, maxValue);
		const f32 hi = std::max(minValue, maxValue);

		AttributeValue& attr = m_Attributes[name];
		attr.minValue = lo;
		attr.maxValue = hi;
		attr.baseValue = std::clamp(attr.baseValue, lo, hi);
		attr.currentValue = std::clamp(attr.currentValue, lo, hi);
	}

	bool AttributeSet::HasAttribute(const std::string& name) const noexcept
	{
		return m_Attributes.contains(name);
	}

	const AttributeValue* AttributeSet::FindAttribute(const std::string& name) const noexcept
	{
		const auto it = m_Attributes.find(name);
		return (it != m_Attributes.end()) ? &it->second : nullptr;
	}

	void AttributeSet::ApplyInstantModifier(const AttributeModifier& modifier)
	{
		if (modifier.attributeName.empty() || !std::isfinite(modifier.magnitude))
		{
			return;
		}

		AttributeValue& attr = m_Attributes[modifier.attributeName];
		f32 nextBase = attr.baseValue;
		switch (modifier.op)
		{
		case EAttributeModifierOp::Add:
			nextBase += modifier.magnitude;
			break;
		case EAttributeModifierOp::Multiply:
			nextBase *= modifier.magnitude;
			break;
		}

		if (std::isfinite(nextBase))
		{
			attr.baseValue = std::clamp(nextBase, attr.minValue, attr.maxValue);
			attr.currentValue = attr.baseValue;
		}
	}

	void AttributeSet::Recalculate(std::span<const AttributeModifier> modifiers)
	{
		struct ModifierAccum
		{
			f32 sumAdd = 0.0f;
			f32 prodMul = 1.0f;
		};

		std::unordered_map<std::string, ModifierAccum> accumMap;
		accumMap.reserve(m_Attributes.size());

		for (const AttributeModifier& mod : modifiers)
		{
			if (mod.attributeName.empty() || !std::isfinite(mod.magnitude))
			{
				continue;
			}
			if (!m_Attributes.contains(mod.attributeName))
			{
				continue;
			}

			ModifierAccum& acc = accumMap[mod.attributeName];
			switch (mod.op)
			{
			case EAttributeModifierOp::Add:
				acc.sumAdd += mod.magnitude;
				break;
			case EAttributeModifierOp::Multiply:
				acc.prodMul *= mod.magnitude;
				break;
			}
		}

		for (auto& [name, attr] : m_Attributes)
		{
			f32 computed = attr.baseValue;
			const auto it = accumMap.find(name);
			if (it != accumMap.end())
			{
				computed = (attr.baseValue + it->second.sumAdd) * it->second.prodMul;
			}

			if (std::isfinite(computed))
			{
				attr.currentValue = std::clamp(computed, attr.minValue, attr.maxValue);
			}
			else
			{
				attr.currentValue = std::clamp(attr.baseValue, attr.minValue, attr.maxValue);
			}
		}
	}

	void AttributeSet::Clear() noexcept
	{
		m_Attributes.clear();
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// AbilitySystemComponent
	// ═══════════════════════════════════════════════════════════════════════════

	TagOwnerToken AbilitySystemComponent::AllocateTagOwnerToken() noexcept
	{
		if (m_NextTagOwnerToken == GameplayTagContainer::DefaultOwnerToken)
		{
			++m_NextTagOwnerToken;
		}
		return m_NextTagOwnerToken++;
	}

	EffectHandle AbilitySystemComponent::AllocateEffectHandle() noexcept
	{
		if (m_NextEffectHandle == InvalidEffectHandle)
		{
			++m_NextEffectHandle;
		}
		return m_NextEffectHandle++;
	}

	void AbilitySystemComponent::GrantTagsForOwner(const std::vector<std::string>& tagNames, TagOwnerToken owner)
	{
		GameplayTagRegistry& registry = GameplayTagRegistry::Get();
		for (const std::string& tagName : tagNames)
		{
			const GameplayTag tag = registry.RegisterTag(tagName);
			if (tag.IsValid())
			{
				m_OwnedTags.AddTag(tag, owner);
			}
		}
	}

	void AbilitySystemComponent::ApplyPeriodicModifiers(const GameplayEffectSpec& spec, uint32 stackCount)
	{
		const uint32 repeat = std::max<uint32>(1, stackCount);
		for (uint32 s = 0; s < repeat; ++s)
		{
			for (const AttributeModifier& mod : spec.modifiers)
			{
				m_Attributes.ApplyInstantModifier(mod);
			}
		}
	}

	bool AbilitySystemComponent::GrantAbility(const GameplayAbilitySpec& spec)
	{
		if (spec.abilityId.empty())
		{
			return false;
		}

		const auto existing = m_Abilities.find(spec.abilityId);
		if (existing != m_Abilities.end() && existing->second.isActive)
		{
			CancelAbility(spec.abilityId);
		}

		GrantedAbilityEntry entry{};
		entry.spec = spec;
		m_Abilities[spec.abilityId] = std::move(entry);
		return true;
	}

	bool AbilitySystemComponent::RemoveAbility(const std::string& abilityId)
	{
		const auto it = m_Abilities.find(abilityId);
		if (it == m_Abilities.end())
		{
			return false;
		}

		if (it->second.isActive)
		{
			CancelAbility(abilityId);
		}

		return m_Abilities.erase(abilityId) > 0;
	}

	bool AbilitySystemComponent::TryActivateAbility(const std::string& abilityId, f64 nowSeconds)
	{
		if (!std::isfinite(nowSeconds))
		{
			return false;
		}

		const auto it = m_Abilities.find(abilityId);
		if (it == m_Abilities.end())
		{
			return false;
		}

		GrantedAbilityEntry& entry = it->second;
		if (entry.isActive)
		{
			return false;
		}

		// 쿨다운 검사
		if (nowSeconds < entry.cooldownEndTimeSeconds)
		{
			return false;
		}

		// 필수 태그 쿼리 검사 (빈 쿼리는 통과)
		if (!entry.spec.activationRequiredTags.Matches(m_OwnedTags))
		{
			return false;
		}

		// 차단 태그 쿼리 검사 (비어 있지 않고 매칭되면 차단)
		if (!entry.spec.activationBlockedTags.IsEmpty() && entry.spec.activationBlockedTags.Matches(m_OwnedTags))
		{
			return false;
		}

		// 비용 검사
		const bool hasCost = !entry.spec.costAttribute.empty() && std::isfinite(entry.spec.costAmount) && entry.spec.costAmount > 0.0f;
		if (hasCost)
		{
			if (!m_Attributes.HasAttribute(entry.spec.costAttribute) ||
				m_Attributes.GetCurrentValue(entry.spec.costAttribute) < entry.spec.costAmount)
			{
				return false;
			}
		}

		// 비용 차감
		if (hasCost)
		{
			m_Attributes.ApplyInstantModifier(AttributeModifier{ entry.spec.costAttribute, EAttributeModifierOp::Add, -entry.spec.costAmount });
			RecalculateAttributes();
		}

		// 쿨다운 시작
		if (std::isfinite(entry.spec.cooldownSeconds) && entry.spec.cooldownSeconds > 0.0f)
		{
			entry.cooldownEndTimeSeconds = nowSeconds + static_cast<f64>(entry.spec.cooldownSeconds);
		}

		// 취소 대상 기존 활성 어빌리티 중단
		if (!entry.spec.cancelAbilitiesWithTags.IsEmpty())
		{
			std::vector<std::string> toCancel;
			for (const auto& [otherId, otherEntry] : m_Abilities)
			{
				if (otherId == abilityId || !otherEntry.isActive)
				{
					continue;
				}
				if (entry.spec.cancelAbilitiesWithTags.Matches(otherEntry.spec.abilityTags))
				{
					toCancel.push_back(otherId);
				}
			}

			for (const std::string& targetId : toCancel)
			{
				CancelAbility(targetId);
			}
		}

		// 취소 콜백에서 맵이 변경되었을 가능성을 고려해 재조회
		const auto activeIt = m_Abilities.find(abilityId);
		if (activeIt == m_Abilities.end())
		{
			return false;
		}

		GrantedAbilityEntry& activeEntry = activeIt->second;
		activeEntry.isActive = true;
		activeEntry.activeTagOwnerToken = AllocateTagOwnerToken();
		GrantTagsForOwner(activeEntry.spec.grantedActiveTags, activeEntry.activeTagOwnerToken);

		auto onActivate = activeEntry.spec.onActivate;
		if (onActivate)
		{
			onActivate();
		}

		return true;
	}

	bool AbilitySystemComponent::EndAbility(const std::string& abilityId)
	{
		const auto it = m_Abilities.find(abilityId);
		if (it == m_Abilities.end() || !it->second.isActive)
		{
			return false;
		}

		GrantedAbilityEntry& entry = it->second;
		entry.isActive = false;
		if (entry.activeTagOwnerToken != GameplayTagContainer::DefaultOwnerToken)
		{
			m_OwnedTags.RemoveAllTagsByOwner(entry.activeTagOwnerToken);
			entry.activeTagOwnerToken = GameplayTagContainer::DefaultOwnerToken;
		}
		return true;
	}

	bool AbilitySystemComponent::CancelAbility(const std::string& abilityId)
	{
		const auto it = m_Abilities.find(abilityId);
		if (it == m_Abilities.end() || !it->second.isActive)
		{
			return false;
		}

		GrantedAbilityEntry& entry = it->second;
		entry.isActive = false;
		if (entry.activeTagOwnerToken != GameplayTagContainer::DefaultOwnerToken)
		{
			m_OwnedTags.RemoveAllTagsByOwner(entry.activeTagOwnerToken);
			entry.activeTagOwnerToken = GameplayTagContainer::DefaultOwnerToken;
		}

		auto onCancel = entry.spec.onCancel;
		if (onCancel)
		{
			onCancel();
		}
		return true;
	}

	std::size_t AbilitySystemComponent::CancelAbilitiesWithTag(const GameplayTag& tag)
	{
		if (!tag.IsValid())
		{
			return 0;
		}

		std::vector<std::string> toCancel;
		for (const auto& [abilityId, entry] : m_Abilities)
		{
			if (entry.isActive && entry.spec.abilityTags.HasTag(tag, false))
			{
				toCancel.push_back(abilityId);
			}
		}

		std::size_t cancelled = 0;
		for (const std::string& abilityId : toCancel)
		{
			if (CancelAbility(abilityId))
			{
				++cancelled;
			}
		}
		return cancelled;
	}

	std::size_t AbilitySystemComponent::CancelAbilitiesWithTag(std::string_view tagName)
	{
		const GameplayTag tag = GameplayTagRegistry::Get().RegisterTag(tagName);
		return CancelAbilitiesWithTag(tag);
	}

	EffectHandle AbilitySystemComponent::ApplyEffect(const GameplayEffectSpec& spec, f64 nowSeconds)
	{
		if (!std::isfinite(nowSeconds))
		{
			return InvalidEffectHandle;
		}

		if (spec.durationPolicy == EEffectDurationPolicy::Instant)
		{
			ApplyPeriodicModifiers(spec, 1);
			RecalculateAttributes();
			return InvalidEffectHandle;
		}

		if (spec.durationPolicy == EEffectDurationPolicy::Duration &&
			(!std::isfinite(spec.durationSeconds) || spec.durationSeconds <= 0.0f))
		{
			return InvalidEffectHandle;
		}

		// 동일 effectId 중첩 처리
		if (!spec.effectId.empty())
		{
			const auto existingIt = std::find_if(m_ActiveEffects.begin(), m_ActiveEffects.end(),
				[&](const ActiveGameplayEffect& active) { return active.spec.effectId == spec.effectId; });

			if (existingIt != m_ActiveEffects.end())
			{
				switch (spec.stackPolicy)
				{
				case EEffectStackPolicy::RefreshDuration:
					existingIt->startTimeSeconds = nowSeconds;
					if (existingIt->spec.durationPolicy == EEffectDurationPolicy::Duration)
					{
						existingIt->endTimeSeconds = nowSeconds + static_cast<f64>(spec.durationSeconds);
					}
					return existingIt->handle;

				case EEffectStackPolicy::StackCount:
				{
					const uint32 maxStacks = std::max<uint32>(1, spec.maxStacks);
					existingIt->stackCount = std::min(existingIt->stackCount + 1, maxStacks);
					existingIt->startTimeSeconds = nowSeconds;
					if (existingIt->spec.durationPolicy == EEffectDurationPolicy::Duration)
					{
						existingIt->endTimeSeconds = nowSeconds + static_cast<f64>(spec.durationSeconds);
					}
					RecalculateAttributes();
					return existingIt->handle;
				}

				case EEffectStackPolicy::Replace:
					RemoveEffect(existingIt->handle);
					break;
				}
			}
		}

		ActiveGameplayEffect active{};
		active.handle = AllocateEffectHandle();
		active.spec = spec;
		active.tagOwnerToken = AllocateTagOwnerToken();
		active.startTimeSeconds = nowSeconds;
		active.endTimeSeconds = (spec.durationPolicy == EEffectDurationPolicy::Duration)
			? (nowSeconds + static_cast<f64>(spec.durationSeconds))
			: 0.0;
		active.periodAccumulator = 0.0f;
		active.stackCount = 1;

		GrantTagsForOwner(active.spec.grantedTags, active.tagOwnerToken);
		m_ActiveEffects.push_back(std::move(active));
		RecalculateAttributes();

		return m_ActiveEffects.back().handle;
	}

	bool AbilitySystemComponent::RemoveEffect(EffectHandle effectHandle)
	{
		if (effectHandle == InvalidEffectHandle)
		{
			return false;
		}

		const auto it = std::find_if(m_ActiveEffects.begin(), m_ActiveEffects.end(),
			[effectHandle](const ActiveGameplayEffect& active) { return active.handle == effectHandle; });

		if (it == m_ActiveEffects.end())
		{
			return false;
		}

		m_OwnedTags.RemoveAllTagsByOwner(it->tagOwnerToken);
		m_ActiveEffects.erase(it);
		RecalculateAttributes();
		return true;
	}

	void AbilitySystemComponent::Tick(f32 dt, f64 nowSeconds)
	{
		if (!std::isfinite(nowSeconds))
		{
			return;
		}

		const f32 safeDt = (std::isfinite(dt) && dt > 0.0f) ? dt : 0.0f;
		bool dirty = false;

		// 1단계: 주기적 효과 틱 처리
		for (ActiveGameplayEffect& active : m_ActiveEffects)
		{
			if (!std::isfinite(active.spec.periodSeconds) || active.spec.periodSeconds <= 0.0f)
			{
				continue;
			}

			f32 effectiveDt = safeDt;
			if (active.spec.durationPolicy == EEffectDurationPolicy::Duration)
			{
				const f64 prevTime = nowSeconds - static_cast<f64>(safeDt);
				if (prevTime >= active.endTimeSeconds)
				{
					effectiveDt = 0.0f;
				}
				else if (nowSeconds > active.endTimeSeconds)
				{
					effectiveDt = static_cast<f32>(active.endTimeSeconds - prevTime);
				}
			}

			active.periodAccumulator += effectiveDt;
			while (active.periodAccumulator >= active.spec.periodSeconds)
			{
				active.periodAccumulator -= active.spec.periodSeconds;
				ApplyPeriodicModifiers(active.spec, active.stackCount);
				dirty = true;
			}
		}

		// 2단계: 만료된 Duration 효과 제거 및 태그 회수
		const auto newEnd = std::remove_if(m_ActiveEffects.begin(), m_ActiveEffects.end(),
			[&](const ActiveGameplayEffect& active)
			{
				if (active.spec.durationPolicy == EEffectDurationPolicy::Duration && nowSeconds >= active.endTimeSeconds)
				{
					m_OwnedTags.RemoveAllTagsByOwner(active.tagOwnerToken);
					dirty = true;
					return true;
				}
				return false;
			});
		m_ActiveEffects.erase(newEnd, m_ActiveEffects.end());

		if (dirty)
		{
			RecalculateAttributes();
		}
	}

	void AbilitySystemComponent::SyncToHealthComponent(HealthComponent& health) const
	{
		if (m_Attributes.HasAttribute(MaxHealthAttributeName))
		{
			health.maxHealth = std::max(0.0f, m_Attributes.GetCurrentValue(MaxHealthAttributeName));
		}

		if (m_Attributes.HasAttribute(HealthAttributeName))
		{
			const f32 cap = std::max(0.0f, health.maxHealth);
			health.currentHealth = std::clamp(m_Attributes.GetCurrentValue(HealthAttributeName), 0.0f, cap);
			health.isDead = (health.currentHealth <= 0.0f);
		}
	}

	void AbilitySystemComponent::SyncFromHealthComponent(const HealthComponent& health)
	{
		const f32 maxHp = std::isfinite(health.maxHealth) ? std::max(0.0f, health.maxHealth) : 0.0f;
		const f32 curHp = std::isfinite(health.currentHealth) ? std::clamp(health.currentHealth, 0.0f, maxHp) : 0.0f;

		m_Attributes.SetBounds(MaxHealthAttributeName, 0.0f, std::numeric_limits<f32>::max());
		m_Attributes.SetBaseValue(MaxHealthAttributeName, maxHp);

		m_Attributes.SetBounds(HealthAttributeName, 0.0f, maxHp);
		m_Attributes.SetBaseValue(HealthAttributeName, curHp);

		RecalculateAttributes();
	}

	bool AbilitySystemComponent::HasTag(const GameplayTag& tag, bool exact) const noexcept
	{
		return m_OwnedTags.HasTag(tag, exact);
	}

	bool AbilitySystemComponent::HasTag(std::string_view tagName, bool exact) const noexcept
	{
		return m_OwnedTags.HasTag(tagName, exact);
	}

	bool AbilitySystemComponent::IsAbilityActive(const std::string& abilityId) const noexcept
	{
		const auto it = m_Abilities.find(abilityId);
		return (it != m_Abilities.end()) && it->second.isActive;
	}

	f64 AbilitySystemComponent::GetCooldownRemaining(const std::string& abilityId, f64 nowSeconds) const noexcept
	{
		if (!std::isfinite(nowSeconds))
		{
			return 0.0;
		}

		const auto it = m_Abilities.find(abilityId);
		if (it == m_Abilities.end())
		{
			return 0.0;
		}

		const f64 remaining = it->second.cooldownEndTimeSeconds - nowSeconds;
		return (remaining > 0.0) ? remaining : 0.0;
	}

	void AbilitySystemComponent::RecalculateAttributes()
	{
		std::vector<AttributeModifier> ongoingModifiers;
		for (const ActiveGameplayEffect& active : m_ActiveEffects)
		{
			// 주기적 효과(periodSeconds > 0)는 Tick 시 baseValue에 반영되므로 지속 모디파이어에서 제외한다.
			if (std::isfinite(active.spec.periodSeconds) && active.spec.periodSeconds > 0.0f)
			{
				continue;
			}

			const uint32 repeat = std::max<uint32>(1, active.stackCount);
			for (uint32 s = 0; s < repeat; ++s)
			{
				for (const AttributeModifier& mod : active.spec.modifiers)
				{
					ongoingModifiers.push_back(mod);
				}
			}
		}

		m_Attributes.Recalculate(ongoingModifiers);
	}
}
