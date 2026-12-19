#include "GameplayAbilitySystem.h"
#include "GameplayTag.h"
#include "HealthComponent.h"

#include <cmath>
#include <iostream>
#include <string>

namespace
{
	int g_Failures = 0;

	void Check(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << message << "\n";
			++g_Failures;
		}
	}

	bool NearlyEqual(Engine::f32 a, Engine::f32 b, Engine::f32 eps = 1e-4f)
	{
		return std::fabs(a - b) <= eps;
	}

	void TestCostAndCooldownRejection()
	{
		Engine::AbilitySystemComponent asc;
		asc.GetAttributes().SetBounds("Mana", 0.0f, 100.0f);
		asc.GetAttributes().SetBaseValue("Mana", 35.0f);

		int activateCount = 0;
		Engine::GameplayAbilitySpec fireball{};
		fireball.abilityId = "Fireball";
		fireball.costAttribute = "Mana";
		fireball.costAmount = 20.0f;
		fireball.cooldownSeconds = 5.0f;
		fireball.onActivate = [&]() { ++activateCount; };

		Check(asc.GrantAbility(fireball), "GrantAbility must succeed");

		// t=1.0: 마나 35 >= 20 -> 발동 성공, 마나 15, 쿨다운 종료 t=6.0
		Check(asc.TryActivateAbility("Fireball", 1.0), "First activation with enough mana must succeed");
		Check(activateCount == 1, "onActivate must be invoked once");
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Mana"), 15.0f), "Mana must be deducted to 15");
		Check(asc.EndAbility("Fireball"), "EndAbility must succeed for active ability");

		// t=3.0: 쿨다운 중 발동 거부
		Check(asc.GetCooldownRemaining("Fireball", 3.0) > 0.0, "Cooldown remaining must be positive at t=3.0");
		Check(!asc.TryActivateAbility("Fireball", 3.0), "Activation during cooldown must be rejected");
		Check(activateCount == 1, "Rejected activation must not call onActivate");

		// t=6.0: 쿨다운 만료되었으나 마나 15 < 20 -> 비용 부족으로 거부
		Check(asc.GetCooldownRemaining("Fireball", 6.0) == 0.0, "Cooldown must be expired at t=6.0");
		Check(!asc.TryActivateAbility("Fireball", 6.0), "Activation with insufficient mana must be rejected");
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Mana"), 15.0f), "Mana must remain unchanged on rejection");

		// 마나 회복 후 t=6.5 -> 재발동 성공
		asc.GetAttributes().SetBaseValue("Mana", 25.0f);
		Check(asc.TryActivateAbility("Fireball", 6.5), "Activation after mana refill and cooldown expiry must succeed");
		Check(activateCount == 2, "onActivate must be invoked on second activation");
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Mana"), 5.0f), "Mana must be deducted to 5");
	}

	void TestHierarchicalBlockedTagQuery()
	{
		auto& registry = Engine::GameplayTagRegistry::Get();
		const auto debuffTag = registry.RegisterTag("State.Debuff");
		(void)registry.RegisterTag("State.Debuff.Stun");

		Engine::AbilitySystemComponent asc;

		Engine::GameplayAbilitySpec dash{};
		dash.abilityId = "Dash";
		dash.activationBlockedTags.RequireAny(debuffTag);
		Check(asc.GrantAbility(dash), "GrantAbility for Dash must succeed");

		// 디버프 없음 -> 발동 가능
		Check(asc.TryActivateAbility("Dash", 0.0), "Dash must activate when no debuff is active");
		Check(asc.EndAbility("Dash"), "EndAbility for Dash must succeed");

		// State.Debuff.Stun 부여 -> State.Debuff 차단 쿼리로 계층 매칭 차단
		Engine::GameplayEffectSpec stunEffect{};
		stunEffect.effectId = "StunEffect";
		stunEffect.durationPolicy = Engine::EEffectDurationPolicy::Duration;
		stunEffect.durationSeconds = 2.0f;
		stunEffect.grantedTags = { "State.Debuff.Stun" };

		const auto stunHandle = asc.ApplyEffect(stunEffect, 1.0);
		Check(stunHandle != Engine::InvalidEffectHandle, "Stun duration effect must return valid handle");
		Check(asc.HasTag("State.Debuff.Stun", true), "ASC must have exact State.Debuff.Stun tag");
		Check(asc.HasTag("State.Debuff", false), "ASC must hierarchically match State.Debuff");
		Check(!asc.TryActivateAbility("Dash", 1.5), "Dash must be blocked while State.Debuff.Stun is active");

		// t=3.0 만료 후 발동 가능
		asc.Tick(2.0f, 3.0);
		Check(!asc.HasTag("State.Debuff", false), "Stun tag must be removed after expiry");
		Check(asc.TryActivateAbility("Dash", 3.1), "Dash must activate again after stun expires");
	}

	void TestSharedTagRefCountAcrossEffects()
	{
		Engine::AbilitySystemComponent asc;

		Engine::GameplayEffectSpec stunShort{};
		stunShort.effectId = "StunShort";
		stunShort.durationPolicy = Engine::EEffectDurationPolicy::Duration;
		stunShort.durationSeconds = 2.0f;
		stunShort.grantedTags = { "State.Debuff.Stun" };

		Engine::GameplayEffectSpec stunLong{};
		stunLong.effectId = "StunLong";
		stunLong.durationPolicy = Engine::EEffectDurationPolicy::Duration;
		stunLong.durationSeconds = 5.0f;
		stunLong.grantedTags = { "State.Debuff.Stun" };

		const auto hShort = asc.ApplyEffect(stunShort, 0.0);
		const auto hLong = asc.ApplyEffect(stunLong, 0.0);
		Check(hShort != Engine::InvalidEffectHandle && hLong != Engine::InvalidEffectHandle,
			"Both overlapping stun effects must apply");
		Check(asc.HasTag("State.Debuff.Stun", true), "Stun tag must be present while both effects are active");

		// t=2.5: 짧은 효과만 만료 -> 긴 효과가 남아있으므로 태그 유지
		asc.Tick(2.5f, 2.5);
		Check(asc.GetActiveEffects().size() == 1, "Only one effect should remain after short effect expires");
		Check(asc.HasTag("State.Debuff.Stun", true), "Stun tag must remain while second effect still owns it");

		// t=5.0: 긴 효과도 만료 -> 태그 완전 제거
		asc.Tick(2.5f, 5.0);
		Check(asc.GetActiveEffects().empty(), "No effects should remain after both expire");
		Check(!asc.HasTag("State.Debuff.Stun", false), "Stun tag must be removed once both effects expire");
	}

	void TestDurationModifierAndPeriodicEffectRevert()
	{
		Engine::AbilitySystemComponent asc;
		asc.GetAttributes().SetBounds("Attack", 0.0f, 500.0f);
		asc.GetAttributes().SetBaseValue("Attack", 100.0f);
		asc.GetAttributes().SetBounds("Health", 0.0f, 100.0f);
		asc.GetAttributes().SetBaseValue("Health", 100.0f);

		// 지속 버프: (100 + 20) * 1.5 = 180
		Engine::GameplayEffectSpec rageBuff{};
		rageBuff.effectId = "RageBuff";
		rageBuff.durationPolicy = Engine::EEffectDurationPolicy::Duration;
		rageBuff.durationSeconds = 4.0f;
		rageBuff.modifiers = {
			{ "Attack", Engine::EAttributeModifierOp::Add, 20.0f },
			{ "Attack", Engine::EAttributeModifierOp::Multiply, 1.5f }
		};
		rageBuff.grantedTags = { "State.Buff.Rage" };

		const auto buffHandle = asc.ApplyEffect(rageBuff, 0.0);
		Check(buffHandle != Engine::InvalidEffectHandle, "RageBuff must return valid handle");
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Attack"), 180.0f),
			"Attack currentValue must be (100 + 20) * 1.5 = 180");
		Check(asc.HasTag("State.Buff.Rage", true), "Rage tag must be granted while buff is active");

		// 주기적 화상 DoT: 1초마다 Health -5, 3초 지속 -> 총 3회(-15)
		Engine::GameplayEffectSpec burnDot{};
		burnDot.effectId = "BurnDot";
		burnDot.durationPolicy = Engine::EEffectDurationPolicy::Duration;
		burnDot.durationSeconds = 3.0f;
		burnDot.periodSeconds = 1.0f;
		burnDot.modifiers = { { "Health", Engine::EAttributeModifierOp::Add, -5.0f } };
		burnDot.grantedTags = { "State.Debuff.Burn" };

		const auto burnHandle = asc.ApplyEffect(burnDot, 0.0);
		Check(burnHandle != Engine::InvalidEffectHandle, "BurnDot must return valid handle");
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Health"), 100.0f),
			"Periodic effect must not double-apply before first period");

		asc.Tick(1.0f, 1.0);
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Health"), 95.0f), "Burn tick 1 must reduce Health to 95");
		asc.Tick(1.0f, 2.0);
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Health"), 90.0f), "Burn tick 2 must reduce Health to 90");
		asc.Tick(1.0f, 3.0);
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Health"), 85.0f), "Burn tick 3 must reduce Health to 85");
		Check(!asc.HasTag("State.Debuff.Burn", false), "Burn tag must be removed at expiry");

		// t=4.0: RageBuff 만료 -> Attack 모디파이어 및 태그 원복
		asc.Tick(1.0f, 4.0);
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Attack"), 100.0f),
			"Attack must revert to baseValue 100 after RageBuff expires");
		Check(!asc.HasTag("State.Buff.Rage", false), "Rage tag must be removed after RageBuff expires");
	}

	void TestCancelAbilitiesWithTags()
	{
		auto& registry = Engine::GameplayTagRegistry::Get();
		const auto channelTag = registry.RegisterTag("Ability.Channel");
		const auto beamTag = registry.RegisterTag("Ability.Channel.Beam");

		Engine::AbilitySystemComponent asc;

		bool beamCancelled = false;
		Engine::GameplayAbilitySpec beam{};
		beam.abilityId = "LaserBeam";
		beam.abilityTags.AddTag(beamTag);
		beam.grantedActiveTags = { "State.Channeling" };
		beam.onCancel = [&]() { beamCancelled = true; };

		Engine::GameplayAbilitySpec dodge{};
		dodge.abilityId = "DodgeRoll";
		dodge.cancelAbilitiesWithTags.RequireAny(channelTag);

		Check(asc.GrantAbility(beam), "GrantAbility for LaserBeam must succeed");
		Check(asc.GrantAbility(dodge), "GrantAbility for DodgeRoll must succeed");

		Check(asc.TryActivateAbility("LaserBeam", 0.0), "LaserBeam must activate");
		Check(asc.IsAbilityActive("LaserBeam"), "LaserBeam must be marked active");
		Check(asc.HasTag("State.Channeling", true), "Active tag State.Channeling must be granted");

		// DodgeRoll 발동 시 Ability.Channel 계층 쿼리로 LaserBeam 중단 및 onCancel 호출
		Check(asc.TryActivateAbility("DodgeRoll", 1.0), "DodgeRoll must activate");
		Check(beamCancelled, "LaserBeam onCancel callback must be invoked");
		Check(!asc.IsAbilityActive("LaserBeam"), "LaserBeam must no longer be active after cancellation");
		Check(!asc.HasTag("State.Channeling", false), "Cancelled ability's grantedActiveTags must be revoked");
	}

	void TestHealthComponentBidirectionalSync()
	{
		Engine::HealthComponent health{};
		health.maxHealth = 120.0f;
		health.currentHealth = 90.0f;
		health.isDead = false;

		Engine::AbilitySystemComponent asc;
		asc.SyncFromHealthComponent(health);

		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("MaxHealth"), 120.0f),
			"SyncFromHealthComponent must copy maxHealth");
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Health"), 90.0f),
			"SyncFromHealthComponent must copy currentHealth");

		// Instant 데미지 -40 적용 후 HealthComponent로 동기화
		Engine::GameplayEffectSpec hit{};
		hit.effectId = "InstantHit";
		hit.durationPolicy = Engine::EEffectDurationPolicy::Instant;
		hit.modifiers = { { "Health", Engine::EAttributeModifierOp::Add, -40.0f } };
		asc.ApplyEffect(hit, 0.0);
		asc.SyncToHealthComponent(health);

		Check(NearlyEqual(health.currentHealth, 50.0f), "SyncToHealthComponent must update currentHealth to 50");
		Check(!health.isDead, "HealthComponent must stay alive at 50 HP");

		// 치명타 데미지 -100 적용 -> 0 클램프 및 isDead = true
		Engine::GameplayEffectSpec lethal{};
		lethal.effectId = "LethalHit";
		lethal.durationPolicy = Engine::EEffectDurationPolicy::Instant;
		lethal.modifiers = { { "Health", Engine::EAttributeModifierOp::Add, -100.0f } };
		asc.ApplyEffect(lethal, 1.0);
		asc.SyncToHealthComponent(health);

		Check(NearlyEqual(health.currentHealth, 0.0f), "SyncToHealthComponent must clamp currentHealth to 0");
		Check(health.isDead, "HealthComponent must mark isDead when Health reaches 0");

		// HealthComponent 리셋 후 다시 ASC로 동기화
		health.ResetHealth();
		asc.SyncFromHealthComponent(health);
		Check(NearlyEqual(asc.GetAttributes().GetCurrentValue("Health"), 120.0f),
			"SyncFromHealthComponent must reflect reset HealthComponent");
	}
}

int main()
{
	TestCostAndCooldownRejection();
	TestHierarchicalBlockedTagQuery();
	TestSharedTagRefCountAcrossEffects();
	TestDurationModifierAndPeriodicEffectRevert();
	TestCancelAbilitiesWithTags();
	TestHealthComponentBidirectionalSync();

	if (g_Failures > 0)
	{
		std::cerr << "GameplayAbilityCheck failed with " << g_Failures << " failure(s).\n";
		return 1;
	}

	std::cout << "All GameplayAbilityCheck tests passed.\n";
	return 0;
}
