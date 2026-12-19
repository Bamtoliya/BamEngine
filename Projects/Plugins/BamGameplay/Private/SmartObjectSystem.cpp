#include "SmartObjectSystem.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
	namespace SmartObjectDetail
	{
		bool MatchesObjectAndSlotQuery(
			const GameplayTagContainer& objectTags,
			const GameplayTagContainer& slotTags,
			const GameplayTagQuery& query)
		{
			if (query.IsEmpty())
			{
				return true;
			}

			if (objectTags.IsEmpty())
			{
				return query.Matches(slotTags);
			}

			if (slotTags.IsEmpty())
			{
				return query.Matches(objectTags);
			}

			GameplayTagContainer combined;
			for (const GameplayTag& tag : objectTags.GetTags())
			{
				combined.AddTag(tag);
			}
			for (const GameplayTag& tag : slotTags.GetTags())
			{
				combined.AddTag(tag);
			}
			return query.Matches(combined);
		}
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// HoldInteractionState
	// ═══════════════════════════════════════════════════════════════════════════

	EHoldInteractionStatus HoldInteractionState::Update(bool isHeld, f32 dt) noexcept
	{
		if (!IsFinite(holdDuration))
		{
			Reset();
			return EHoldInteractionStatus::Idle;
		}

		const f32 safeDt = (IsFinite(dt) && dt > 0.0f) ? dt : 0.0f;

		if (!isHeld)
		{
			if (elapsed > 0.0f && progress < 1.0f)
			{
				Reset();
				return EHoldInteractionStatus::Cancelled;
			}

			Reset();
			return EHoldInteractionStatus::Idle;
		}

		if (holdDuration <= 0.0f)
		{
			elapsed = 0.0f;
			progress = 1.0f;
			return EHoldInteractionStatus::Completed;
		}

		elapsed = std::min(elapsed + safeDt, holdDuration);
		progress = std::clamp(elapsed / holdDuration, 0.0f, 1.0f);

		if (elapsed >= holdDuration)
		{
			progress = 1.0f;
			return EHoldInteractionStatus::Completed;
		}

		return EHoldInteractionStatus::Holding;
	}

	void HoldInteractionState::Reset() noexcept
	{
		elapsed = 0.0f;
		progress = 0.0f;
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// Interaction Candidate Selection
	// ═══════════════════════════════════════════════════════════════════════════

	std::vector<InteractionCandidateScore> RankInteractionCandidates(
		std::span<const InteractionCandidate> candidates,
		const InteractionCandidateQuery& query)
	{
		std::vector<InteractionCandidateScore> results;
		if (candidates.empty() || !IsFinite(query.origin) || !IsFinite(query.distanceWeight) || !IsFinite(query.priorityScale))
		{
			return results;
		}

		results.reserve(candidates.size());

		for (const InteractionCandidate& candidate : candidates)
		{
			if (!candidate.enabled || candidate.consumed)
			{
				continue;
			}

			if (!IsFinite(candidate.worldPosition) || !IsFinite(candidate.maxRange) || candidate.maxRange <= 0.0f)
			{
				continue;
			}

			if (!IsFinite(candidate.priorityWeight))
			{
				continue;
			}

			const f32 effectiveRange = (IsFinite(query.maxSearchRange) && query.maxSearchRange > 0.0f)
				? std::min(candidate.maxRange, query.maxSearchRange)
				: candidate.maxRange;

			const f32 distance = glm::length(candidate.worldPosition - query.origin);
			if (!IsFinite(distance) || distance > effectiveRange)
			{
				continue;
			}

			if (!query.requiredCandidateTags.Matches(candidate.tags))
			{
				continue;
			}

			if (!candidate.requiredUserTags.Matches(query.userTags))
			{
				continue;
			}

			const f32 closeness = 1.0f - std::clamp(distance / effectiveRange, 0.0f, 1.0f);
			const f32 score = candidate.priorityWeight * query.priorityScale + closeness * query.distanceWeight;

			results.push_back(InteractionCandidateScore{
				candidate.candidateId,
				distance,
				score
			});
		}

		std::sort(results.begin(), results.end(), [](const InteractionCandidateScore& a, const InteractionCandidateScore& b)
		{
			if (a.score != b.score)
			{
				return a.score > b.score;
			}
			if (a.distance != b.distance)
			{
				return a.distance < b.distance;
			}
			return a.candidateId < b.candidateId;
		});

		return results;
	}

	std::optional<InteractionCandidateScore> SelectBestInteractionCandidate(
		std::span<const InteractionCandidate> candidates,
		const InteractionCandidateQuery& query)
	{
		const std::vector<InteractionCandidateScore> ranked = RankInteractionCandidates(candidates, query);
		if (ranked.empty())
		{
			return std::nullopt;
		}
		return ranked.front();
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// SmartObjectRegistry
	// ═══════════════════════════════════════════════════════════════════════════

	uint64 SmartObjectRegistry::AllocateGenerationLocked() noexcept
	{
		if (m_NextGeneration == 0)
		{
			m_NextGeneration = 1;
		}
		const uint64 gen = m_NextGeneration++;
		if (m_NextGeneration == 0)
		{
			m_NextGeneration = 1;
		}
		return gen;
	}

	bool SmartObjectRegistry::RegisterObject(const SmartObjectDefinition& definition)
	{
		if (definition.objectId == 0 || !IsFinite(definition.worldPosition))
		{
			return false;
		}

		ObjectRecord record;
		record.objectId = definition.objectId;
		record.worldPosition = definition.worldPosition;
		record.objectTags = definition.objectTags;

		for (const SmartObjectSlot& slot : definition.slots)
		{
			if (!IsFinite(slot.localOffset) || !IsFinite(slot.priorityWeight))
			{
				return false;
			}
			if (record.slots.contains(slot.slotIndex))
			{
				return false;
			}

			SlotRuntimeState state;
			state.definition = slot;
			record.slots.emplace(slot.slotIndex, std::move(state));
		}

		std::lock_guard<std::mutex> lock(m_Mutex);

		// 기존 오브젝트가 있었다면 이전 예약 generation을 무효화한 뒤 교체한다.
		for (auto& [slotIndex, state] : record.slots)
		{
			(void)slotIndex;
			state.generation = AllocateGenerationLocked();
		}

		m_Objects.insert_or_assign(definition.objectId, std::move(record));
		return true;
	}

	bool SmartObjectRegistry::UnregisterObject(uint64 objectId)
	{
		if (objectId == 0)
		{
			return false;
		}

		std::lock_guard<std::mutex> lock(m_Mutex);
		const auto it = m_Objects.find(objectId);
		if (it == m_Objects.end())
		{
			return false;
		}

		for (auto& [slotIndex, state] : it->second.slots)
		{
			(void)slotIndex;
			state.reserved = false;
			state.claimantId = 0;
			state.expiresAtSeconds = 0.0;
			state.generation = AllocateGenerationLocked();
		}

		m_Objects.erase(it);
		return true;
	}

	std::vector<SmartObjectSlotMatch> SmartObjectRegistry::QueryAvailableSlots(
		const vec3& origin,
		f32 maxRange,
		const GameplayTagContainer& userTags,
		const GameplayTagQuery& slotQuery) const
	{
		std::vector<SmartObjectSlotMatch> matches;
		if (!IsFinite(origin) || !IsFinite(maxRange) || maxRange < 0.0f)
		{
			return matches;
		}

		std::lock_guard<std::mutex> lock(m_Mutex);

		for (const auto& [objectId, record] : m_Objects)
		{
			for (const auto& [slotIndex, state] : record.slots)
			{
				if (state.reserved)
				{
					continue;
				}

				const vec3 slotWorldPos = record.worldPosition + state.definition.localOffset;
				if (!IsFinite(slotWorldPos))
				{
					continue;
				}

				const f32 distance = glm::length(slotWorldPos - origin);
				if (!IsFinite(distance) || distance > maxRange)
				{
					continue;
				}

				if (!state.definition.requiredUserTags.Matches(userTags))
				{
					continue;
				}

				if (!SmartObjectDetail::MatchesObjectAndSlotQuery(record.objectTags, state.definition.slotTags, slotQuery))
				{
					continue;
				}

				const f32 closeness = (maxRange > 0.0f) ? (1.0f - std::clamp(distance / maxRange, 0.0f, 1.0f)) : 1.0f;
				const f32 score = state.definition.priorityWeight + closeness;

				matches.push_back(SmartObjectSlotMatch{
					objectId,
					slotIndex,
					slotWorldPos,
					distance,
					score
				});
			}
		}

		std::sort(matches.begin(), matches.end(), [](const SmartObjectSlotMatch& a, const SmartObjectSlotMatch& b)
		{
			if (a.score != b.score)
			{
				return a.score > b.score;
			}
			if (a.distance != b.distance)
			{
				return a.distance < b.distance;
			}
			if (a.objectId != b.objectId)
			{
				return a.objectId < b.objectId;
			}
			return a.slotIndex < b.slotIndex;
		});

		return matches;
	}

	SmartObjectReservationHandle SmartObjectRegistry::TryClaimSlot(
		uint64 objectId,
		uint32 slotIndex,
		uint64 claimantId,
		f64 nowSeconds,
		f64 leaseSeconds)
	{
		if (objectId == 0 || claimantId == 0 || !IsFinite(nowSeconds) || !IsFinite(leaseSeconds) || leaseSeconds <= 0.0)
		{
			return {};
		}

		std::lock_guard<std::mutex> lock(m_Mutex);
		const auto objIt = m_Objects.find(objectId);
		if (objIt == m_Objects.end())
		{
			return {};
		}

		const auto slotIt = objIt->second.slots.find(slotIndex);
		if (slotIt == objIt->second.slots.end())
		{
			return {};
		}

		SlotRuntimeState& state = slotIt->second;
		if (state.reserved)
		{
			return {};
		}

		const uint64 generation = AllocateGenerationLocked();
		state.reserved = true;
		state.claimantId = claimantId;
		state.generation = generation;
		state.expiresAtSeconds = nowSeconds + leaseSeconds;

		return SmartObjectReservationHandle{ objectId, slotIndex, generation };
	}

	bool SmartObjectRegistry::IsReservationValid(const SmartObjectReservationHandle& handle, f64 nowSeconds) const
	{
		if (!handle.IsValid() || !IsFinite(nowSeconds))
		{
			return false;
		}

		std::lock_guard<std::mutex> lock(m_Mutex);
		const auto objIt = m_Objects.find(handle.objectId);
		if (objIt == m_Objects.end())
		{
			return false;
		}

		const auto slotIt = objIt->second.slots.find(handle.slotIndex);
		if (slotIt == objIt->second.slots.end())
		{
			return false;
		}

		const SlotRuntimeState& state = slotIt->second;
		return state.reserved && state.generation == handle.generation && nowSeconds < state.expiresAtSeconds;
	}

	bool SmartObjectRegistry::ReleaseSlot(const SmartObjectReservationHandle& handle, uint64 claimantId)
	{
		if (!handle.IsValid() || claimantId == 0)
		{
			return false;
		}

		std::lock_guard<std::mutex> lock(m_Mutex);
		const auto objIt = m_Objects.find(handle.objectId);
		if (objIt == m_Objects.end())
		{
			return false;
		}

		const auto slotIt = objIt->second.slots.find(handle.slotIndex);
		if (slotIt == objIt->second.slots.end())
		{
			return false;
		}

		SlotRuntimeState& state = slotIt->second;
		if (!state.reserved || state.generation != handle.generation || state.claimantId != claimantId)
		{
			return false;
		}

		state.reserved = false;
		state.claimantId = 0;
		state.expiresAtSeconds = 0.0;
		state.generation = AllocateGenerationLocked();
		return true;
	}

	bool SmartObjectRegistry::AbortSlot(const SmartObjectReservationHandle& handle)
	{
		if (!handle.IsValid())
		{
			return false;
		}

		std::lock_guard<std::mutex> lock(m_Mutex);
		const auto objIt = m_Objects.find(handle.objectId);
		if (objIt == m_Objects.end())
		{
			return false;
		}

		const auto slotIt = objIt->second.slots.find(handle.slotIndex);
		if (slotIt == objIt->second.slots.end())
		{
			return false;
		}

		SlotRuntimeState& state = slotIt->second;
		if (!state.reserved || state.generation != handle.generation)
		{
			return false;
		}

		state.reserved = false;
		state.claimantId = 0;
		state.expiresAtSeconds = 0.0;
		state.generation = AllocateGenerationLocked();
		return true;
	}

	std::size_t SmartObjectRegistry::TickExpirations(f64 nowSeconds)
	{
		if (!IsFinite(nowSeconds))
		{
			return 0;
		}

		std::lock_guard<std::mutex> lock(m_Mutex);
		std::size_t expiredCount = 0;

		for (auto& [objectId, record] : m_Objects)
		{
			(void)objectId;
			for (auto& [slotIndex, state] : record.slots)
			{
				(void)slotIndex;
				if (state.reserved && nowSeconds >= state.expiresAtSeconds)
				{
					state.reserved = false;
					state.claimantId = 0;
					state.expiresAtSeconds = 0.0;
					state.generation = AllocateGenerationLocked();
					++expiredCount;
				}
			}
		}

		return expiredCount;
	}

	void SmartObjectRegistry::Clear()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		for (auto& [objectId, record] : m_Objects)
		{
			(void)objectId;
			for (auto& [slotIndex, state] : record.slots)
			{
				(void)slotIndex;
				state.reserved = false;
				state.claimantId = 0;
				state.expiresAtSeconds = 0.0;
				state.generation = AllocateGenerationLocked();
			}
		}
		m_Objects.clear();
	}

	std::size_t SmartObjectRegistry::GetRegisteredObjectCount() const
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		return m_Objects.size();
	}

	std::size_t SmartObjectRegistry::GetActiveReservationCount() const
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		std::size_t count = 0;
		for (const auto& [objectId, record] : m_Objects)
		{
			(void)objectId;
			for (const auto& [slotIndex, state] : record.slots)
			{
				(void)slotIndex;
				if (state.reserved)
				{
					++count;
				}
			}
		}
		return count;
	}
}
