#include "SmartObjectSystem.h"
#include "GameplayTag.h"

#include <atomic>
#include <cmath>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
	using namespace Engine;

	bool ApproxEqual(f32 a, f32 b, f32 eps = 0.001f)
	{
		return std::fabs(a - b) <= eps;
	}

	bool Expect(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << message << '\n';
			return false;
		}
		return true;
	}

	bool CheckHoldInteractionState()
	{
		HoldInteractionState state;
		state.holdDuration = 1.0f;

		if (!Expect(state.Update(false, 0.1f) == EHoldInteractionStatus::Idle, "Initial released state must be Idle"))
			return false;
		if (!Expect(ApproxEqual(state.progress, 0.0f), "Initial progress must be 0"))
			return false;

		if (!Expect(state.Update(true, 0.4f) == EHoldInteractionStatus::Holding, "Partial hold must be Holding"))
			return false;
		if (!Expect(ApproxEqual(state.elapsed, 0.4f) && ApproxEqual(state.progress, 0.4f), "Partial hold progress mismatch"))
			return false;

		if (!Expect(state.Update(false, 0.1f) == EHoldInteractionStatus::Cancelled, "Release mid-hold must be Cancelled"))
			return false;
		if (!Expect(ApproxEqual(state.elapsed, 0.0f) && ApproxEqual(state.progress, 0.0f), "Cancel must reset progress"))
			return false;
		if (!Expect(state.Update(false, 0.1f) == EHoldInteractionStatus::Idle, "Post-cancel released update must be Idle"))
			return false;

		if (!Expect(state.Update(true, 0.6f) == EHoldInteractionStatus::Holding, "First hold step must be Holding"))
			return false;
		if (!Expect(state.Update(true, 0.6f) == EHoldInteractionStatus::Completed, "Reaching duration must be Completed"))
			return false;
		if (!Expect(ApproxEqual(state.progress, 1.0f) && ApproxEqual(state.elapsed, 1.0f), "Completed state must clamp to 1.0"))
			return false;

		// 완료 후 손을 떼면 Cancelled가 아닌 Idle로 복귀해야 한다.
		if (!Expect(state.Update(false, 0.1f) == EHoldInteractionStatus::Idle, "Release after completion must be Idle"))
			return false;

		state.holdDuration = 0.0f;
		if (!Expect(state.Update(true, 0.0f) == EHoldInteractionStatus::Completed && ApproxEqual(state.progress, 1.0f), "Instant hold must complete immediately"))
			return false;

		state.Reset();
		if (!Expect(ApproxEqual(state.elapsed, 0.0f) && ApproxEqual(state.progress, 0.0f), "Reset must zero elapsed and progress"))
			return false;

		return true;
	}

	bool CheckInteractionCandidateSelection()
	{
		GameplayTagRegistry& tagRegistry = GameplayTagRegistry::Get();
		const GameplayTag interactRoot = tagRegistry.RegisterTag("Interact");
		const GameplayTag interactDoor = tagRegistry.RegisterTag("Interact.Door");
		const GameplayTag interactChest = tagRegistry.RegisterTag("Interact.Chest");
		const GameplayTag stateStunned = tagRegistry.RegisterTag("State.Debuff.Stun");
		const GameplayTag roleThief = tagRegistry.RegisterTag("Role.Thief");

		InteractionCandidate door;
		door.candidateId = 10;
		door.worldPosition = vec3(1.0f, 0.0f, 0.0f);
		door.maxRange = 3.0f;
		door.priorityWeight = 1.0f;
		door.tags.AddTag(interactDoor);

		InteractionCandidate chest;
		chest.candidateId = 20;
		chest.worldPosition = vec3(2.0f, 0.0f, 0.0f);
		chest.maxRange = 3.0f;
		chest.priorityWeight = 2.0f;
		chest.tags.AddTag(interactChest);
		chest.requiredUserTags.RequireAll(roleThief).RequireNone(stateStunned);

		InteractionCandidate consumedChest = chest;
		consumedChest.candidateId = 30;
		consumedChest.worldPosition = vec3(0.5f, 0.0f, 0.0f);
		consumedChest.consumed = true;

		const std::vector<InteractionCandidate> candidates{ door, chest, consumedChest };

		InteractionCandidateQuery query;
		query.origin = vec3(0.0f);
		query.requiredCandidateTags.RequireAll(interactRoot);

		// Role.Thief가 없으므로 chest는 탈락하고 door가 선택된다.
		const auto bestNoRole = SelectBestInteractionCandidate(candidates, query);
		if (!Expect(bestNoRole.has_value() && bestNoRole->candidateId == 10, "Without required user tag, door must win"))
			return false;

		// Role.Thief를 보유하면 우선순위 가중치가 높은 chest가 선택된다.
		query.userTags.AddTag(roleThief);
		const auto bestWithRole = SelectBestInteractionCandidate(candidates, query);
		if (!Expect(bestWithRole.has_value() && bestWithRole->candidateId == 20, "With required user tag, higher-priority chest must win"))
			return false;

		// 금지 태그(State.Debuff.Stun)가 있으면 chest는 다시 탈락한다.
		query.userTags.AddTag(stateStunned);
		const auto bestStunned = SelectBestInteractionCandidate(candidates, query);
		if (!Expect(bestStunned.has_value() && bestStunned->candidateId == 10, "Stunned user must not match chest"))
			return false;

		return true;
	}

	bool CheckSmartObjectContentionAndStaleHandle()
	{
		SmartObjectRegistry registry;

		SmartObjectDefinition bench;
		bench.objectId = 1001;
		bench.worldPosition = vec3(2.0f, 0.0f, 0.0f);
		SmartObjectSlot slot0;
		slot0.slotIndex = 0;
		slot0.localOffset = vec3(0.0f, 0.0f, 0.5f);
		bench.slots.push_back(slot0);

		if (!Expect(registry.RegisterObject(bench), "RegisterObject must succeed"))
			return false;

		// 1. 순차 경합: AI 1, AI 2가 같은 슬롯을 예약하면 1개만 성공한다.
		const SmartObjectReservationHandle handleA = registry.TryClaimSlot(1001, 0, 101, 0.0, 5.0);
		const SmartObjectReservationHandle handleB = registry.TryClaimSlot(1001, 0, 102, 0.0, 5.0);
		if (!Expect(handleA.IsValid() && !handleB.IsValid(), "Sequential contention must allow only one claimant"))
			return false;
		if (!Expect(registry.IsReservationValid(handleA, 1.0), "Claimed handle must be valid inside lease"))
			return false;
		if (!Expect(!registry.ReleaseSlot(handleA, 102), "Wrong claimant must not release slot"))
			return false;
		if (!Expect(registry.ReleaseSlot(handleA, 101), "Owner claimant must release slot"))
			return false;

		// 2. 해제된 stale generation 핸들로 재검증·재해제·강제중단 시 거부되어야 한다.
		if (!Expect(!registry.IsReservationValid(handleA, 1.0), "Released stale handle must be invalid"))
			return false;
		if (!Expect(!registry.ReleaseSlot(handleA, 101), "Re-releasing stale handle must fail"))
			return false;
		if (!Expect(!registry.AbortSlot(handleA), "Aborting stale handle must fail"))
			return false;

		// 3. 멀티스레드 동시 경합: 2개 스레드가 같은 슬롯에 진입해도 정확히 1개만 성공한다.
		std::atomic<int> successCount{ 0 };
		std::atomic<bool> startFlag{ false };
		SmartObjectReservationHandle winnerHandle{};
		uint64 winnerId = 0;
		std::mutex resultMutex;

		auto worker = [&](uint64 aiId)
		{
			while (!startFlag.load(std::memory_order_acquire))
			{
				std::this_thread::yield();
			}
			const SmartObjectReservationHandle h = registry.TryClaimSlot(1001, 0, aiId, 2.0, 3.0);
			if (h.IsValid())
			{
				successCount.fetch_add(1, std::memory_order_relaxed);
				std::lock_guard<std::mutex> lock(resultMutex);
				winnerHandle = h;
				winnerId = aiId;
			}
		};

		std::thread t1(worker, 201);
		std::thread t2(worker, 202);
		startFlag.store(true, std::memory_order_release);
		t1.join();
		t2.join();

		if (!Expect(successCount.load() == 1, "Concurrent contention between 2 AIs must produce exactly 1 winner"))
			return false;
		if (!Expect(winnerHandle.generation != handleA.generation, "New reservation must have strictly different generation"))
			return false;
		if (!Expect(!registry.ReleaseSlot(handleA, winnerId), "Old stale handle must be rejected even with new owner id"))
			return false;
		if (!Expect(registry.ReleaseSlot(winnerHandle, winnerId), "Winning handle must release cleanly"))
			return false;

		return true;
	}

	bool CheckLeaseExpirationAndUnregister()
	{
		SmartObjectRegistry registry;

		SmartObjectDefinition anvil;
		anvil.objectId = 2002;
		anvil.worldPosition = vec3(0.0f);
		SmartObjectSlot slot;
		slot.slotIndex = 0;
		anvil.slots.push_back(slot);

		if (!Expect(registry.RegisterObject(anvil), "RegisterObject for anvil must succeed"))
			return false;

		// 1. Lease 만료 처리
		const SmartObjectReservationHandle firstHandle = registry.TryClaimSlot(2002, 0, 301, 10.0, 4.0);
		if (!Expect(firstHandle.IsValid(), "First anvil claim must succeed"))
			return false;
		if (!Expect(registry.IsReservationValid(firstHandle, 13.9), "Handle must be valid right before expiration"))
			return false;
		if (!Expect(!registry.IsReservationValid(firstHandle, 14.0), "Handle must be invalid at expiration time"))
			return false;

		const std::size_t expiredCount = registry.TickExpirations(14.0);
		if (!Expect(expiredCount == 1, "TickExpirations must expire 1 slot"))
			return false;
		if (!Expect(!registry.ReleaseSlot(firstHandle, 301), "Expired stale handle must not release"))
			return false;

		const SmartObjectReservationHandle secondHandle = registry.TryClaimSlot(2002, 0, 302, 14.0, 5.0);
		if (!Expect(secondHandle.IsValid() && secondHandle.generation != firstHandle.generation, "Another AI must claim after lease expiration with new generation"))
			return false;

		// 2. UnregisterObject 시 활성 예약 자동 무효화
		if (!Expect(registry.UnregisterObject(2002), "UnregisterObject must succeed"))
			return false;
		if (!Expect(!registry.IsReservationValid(secondHandle, 15.0), "Unregister must invalidate active reservation"))
			return false;
		if (!Expect(!registry.ReleaseSlot(secondHandle, 302), "Release after unregister must fail"))
			return false;
		if (!Expect(registry.GetActiveReservationCount() == 0, "Active reservation count must be 0 after unregister"))
			return false;

		// 동일 objectId/slotIndex 재등록 후에도 언로드 전 핸들은 거부되어야 한다.
		if (!Expect(registry.RegisterObject(anvil), "Re-registering anvil must succeed"))
			return false;
		const SmartObjectReservationHandle thirdHandle = registry.TryClaimSlot(2002, 0, 303, 20.0, 5.0);
		if (!Expect(thirdHandle.IsValid() && thirdHandle.generation != secondHandle.generation, "Re-registered claim must get newer generation"))
			return false;
		if (!Expect(!registry.IsReservationValid(secondHandle, 21.0), "Pre-unregister handle must remain invalid after re-registration"))
			return false;

		return true;
	}

	bool CheckSlotTagQueryFiltering()
	{
		GameplayTagRegistry& tagRegistry = GameplayTagRegistry::Get();
		const GameplayTag objWorkstation = tagRegistry.RegisterTag("SmartObject.Workstation");
		const GameplayTag slotCraft = tagRegistry.RegisterTag("SmartObject.Slot.Craft");
		const GameplayTag slotSit = tagRegistry.RegisterTag("SmartObject.Slot.Sit");
		const GameplayTag userBlacksmith = tagRegistry.RegisterTag("Skill.Blacksmith");
		const GameplayTag stateInjured = tagRegistry.RegisterTag("State.Debuff.Injured");

		SmartObjectRegistry registry;

		SmartObjectDefinition station;
		station.objectId = 3003;
		station.worldPosition = vec3(0.0f);
		station.objectTags.AddTag(objWorkstation);

		SmartObjectSlot craftSlot;
		craftSlot.slotIndex = 0;
		craftSlot.localOffset = vec3(2.0f, 0.0f, 0.0f);
		craftSlot.slotTags.AddTag(slotCraft);
		craftSlot.requiredUserTags.RequireAll(userBlacksmith).RequireNone(stateInjured);
		craftSlot.priorityWeight = 1.0f;

		SmartObjectSlot craftHighSlot;
		craftHighSlot.slotIndex = 1;
		craftHighSlot.localOffset = vec3(3.0f, 0.0f, 0.0f);
		craftHighSlot.slotTags.AddTag(slotCraft);
		craftHighSlot.priorityWeight = 3.0f;

		SmartObjectSlot sitSlot;
		sitSlot.slotIndex = 2;
		sitSlot.localOffset = vec3(1.0f, 0.0f, 0.0f);
		sitSlot.slotTags.AddTag(slotSit);
		sitSlot.priorityWeight = 10.0f;

		station.slots = { craftSlot, craftHighSlot, sitSlot };
		if (!Expect(registry.RegisterObject(station), "RegisterObject for station must succeed"))
			return false;

		GameplayTagContainer userTags;
		userTags.AddTag(userBlacksmith);

		GameplayTagQuery craftQuery;
		craftQuery.RequireAll(objWorkstation).RequireAll(slotCraft);

		const auto matches = registry.QueryAvailableSlots(vec3(0.0f), 5.0f, userTags, craftQuery);
		if (!Expect(matches.size() == 2, "Only 2 craft slots must match tag query"))
			return false;
		if (!Expect(matches[0].slotIndex == 1 && matches[1].slotIndex == 0, "Slots must be sorted by descending score"))
			return false;

		// slotIndex 1을 예약하면 QueryAvailableSlots에서 제외된다.
		const SmartObjectReservationHandle claimed = registry.TryClaimSlot(3003, 1, 401, 0.0, 10.0);
		if (!Expect(claimed.IsValid(), "Claiming slot 1 must succeed"))
			return false;

		const auto afterClaim = registry.QueryAvailableSlots(vec3(0.0f), 5.0f, userTags, craftQuery);
		if (!Expect(afterClaim.size() == 1 && afterClaim[0].slotIndex == 0, "Claimed slot must be excluded from QueryAvailableSlots"))
			return false;

		// 금지 태그를 가진 사용자는 requiredUserTags에서 필터링된다.
		userTags.AddTag(stateInjured);
		const auto injuredMatches = registry.QueryAvailableSlots(vec3(0.0f), 5.0f, userTags, craftQuery);
		if (!Expect(injuredMatches.empty(), "User with forbidden tag must match no slots"))
			return false;

		return true;
	}
}

int main()
{
	if (!CheckHoldInteractionState())
		return 1;
	if (!CheckInteractionCandidateSelection())
		return 1;
	if (!CheckSmartObjectContentionAndStaleHandle())
		return 1;
	if (!CheckLeaseExpirationAndUnregister())
		return 1;
	if (!CheckSlotTagQueryFiltering())
		return 1;

	std::cout << "[PASS] SmartObjectCheck\n";
	return 0;
}
