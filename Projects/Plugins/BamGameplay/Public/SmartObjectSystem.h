#pragma once

#include "Engine_API.h"
#include "GameplayTag.h"
#include "MathUtil.h"
#include "Types.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Engine
{
	// ── AF-60: 홀드 상호작용 상태 ──
	enum class EHoldInteractionStatus : uint8
	{
		Idle = 0,
		Holding,
		Completed,
		Cancelled
	};

	struct HoldInteractionState
	{
		f32 holdDuration = 1.0f;
		f32 elapsed = 0.0f;
		f32 progress = 0.0f; // [0..1]

		ENGINE_API EHoldInteractionStatus Update(bool isHeld, f32 dt) noexcept;
		ENGINE_API void Reset() noexcept;
	};

	// ── AF-60: 상호작용 후보 선별/점수화 ──
	struct InteractionCandidate
	{
		uint64 candidateId = 0;
		vec3 worldPosition{ 0.0f };
		f32 maxRange = 2.5f;
		f32 priorityWeight = 1.0f;
		bool enabled = true;
		bool consumed = false;
		GameplayTagContainer tags;
		GameplayTagQuery requiredUserTags;
	};

	struct InteractionCandidateQuery
	{
		vec3 origin{ 0.0f };
		f32 maxSearchRange = 0.0f; // > 0이면 min(candidate.maxRange, maxSearchRange)를 유효 사거리로 사용
		GameplayTagContainer userTags;
		GameplayTagQuery requiredCandidateTags;
		f32 distanceWeight = 1.0f;
		f32 priorityScale = 1.0f;
	};

	struct InteractionCandidateScore
	{
		uint64 candidateId = 0;
		f32 distance = 0.0f;
		f32 score = 0.0f;
	};

	// 거리·활성 상태·GameplayTagQuery(계층 매칭) 필터를 통과한 후보를 점수 내림차순으로 반환한다.
	[[nodiscard]] ENGINE_API std::vector<InteractionCandidateScore> RankInteractionCandidates(
		std::span<const InteractionCandidate> candidates,
		const InteractionCandidateQuery& query);

	// 가장 높은 점수의 상호작용 후보를 반환한다(적합한 후보가 없으면 std::nullopt).
	[[nodiscard]] ENGINE_API std::optional<InteractionCandidateScore> SelectBestInteractionCandidate(
		std::span<const InteractionCandidate> candidates,
		const InteractionCandidateQuery& query);

	// ── FP-12: SmartObject 예약 슬롯 ──
	struct SmartObjectSlot
	{
		uint32 slotIndex = 0;
		vec3 localOffset{ 0.0f };
		GameplayTagContainer slotTags;
		GameplayTagQuery requiredUserTags;
		f32 priorityWeight = 1.0f;
	};

	struct SmartObjectDefinition
	{
		uint64 objectId = 0;
		vec3 worldPosition{ 0.0f };
		GameplayTagContainer objectTags;
		std::vector<SmartObjectSlot> slots;
	};

	struct SmartObjectReservationHandle
	{
		uint64 objectId = 0;
		uint32 slotIndex = 0;
		uint64 generation = 0;

		[[nodiscard]] bool IsValid() const noexcept { return objectId != 0 && generation != 0; }

		[[nodiscard]] bool operator==(const SmartObjectReservationHandle& other) const noexcept
		{
			return objectId == other.objectId && slotIndex == other.slotIndex && generation == other.generation;
		}

		[[nodiscard]] bool operator!=(const SmartObjectReservationHandle& other) const noexcept
		{
			return !(*this == other);
		}
	};

	struct SmartObjectSlotMatch
	{
		uint64 objectId = 0;
		uint32 slotIndex = 0;
		vec3 worldPosition{ 0.0f };
		f32 distance = 0.0f;
		f32 score = 0.0f;
	};

	// SmartObject 정의와 슬롯 예약(lease + generation)을 관리하는 스레드 안전 레지스트리.
	// - 모든 슬롯 예약/해제/만료/언로드는 단조 증가 generation으로 stale handle을 거부한다.
	// - QueryAvailableSlots의 slotQuery는 objectTags와 slotTags를 합친 태그 집합에 대해 평가한다.
	class SmartObjectRegistry final
	{
	public:
		ENGINE_API SmartObjectRegistry() = default;
		~SmartObjectRegistry() = default;

		SmartObjectRegistry(const SmartObjectRegistry&) = delete;
		SmartObjectRegistry& operator=(const SmartObjectRegistry&) = delete;

		ENGINE_API bool RegisterObject(const SmartObjectDefinition& definition);
		ENGINE_API bool UnregisterObject(uint64 objectId);

		[[nodiscard]] ENGINE_API std::vector<SmartObjectSlotMatch> QueryAvailableSlots(
			const vec3& origin,
			f32 maxRange,
			const GameplayTagContainer& userTags,
			const GameplayTagQuery& slotQuery) const;

		// 슬롯이 비어 있고 leaseSeconds > 0이면 예약을 획득하고 유효 핸들을 반환한다(경합 시 1개만 성공).
		ENGINE_API SmartObjectReservationHandle TryClaimSlot(
			uint64 objectId,
			uint32 slotIndex,
			uint64 claimantId,
			f64 nowSeconds,
			f64 leaseSeconds);

		[[nodiscard]] ENGINE_API bool IsReservationValid(
			const SmartObjectReservationHandle& handle,
			f64 nowSeconds) const;

		ENGINE_API bool ReleaseSlot(const SmartObjectReservationHandle& handle, uint64 claimantId);
		ENGINE_API bool AbortSlot(const SmartObjectReservationHandle& handle);

		// nowSeconds 기준으로 만료된 활성 예약을 해제하고 generation을 증가시킨 뒤 만료 건수를 반환한다.
		ENGINE_API std::size_t TickExpirations(f64 nowSeconds);

		ENGINE_API void Clear();

		[[nodiscard]] ENGINE_API std::size_t GetRegisteredObjectCount() const;
		[[nodiscard]] ENGINE_API std::size_t GetActiveReservationCount() const;

	private:
		struct SlotRuntimeState
		{
			SmartObjectSlot definition;
			uint64 generation = 0;
			uint64 claimantId = 0;
			f64 expiresAtSeconds = 0.0;
			bool reserved = false;
		};

		struct ObjectRecord
		{
			uint64 objectId = 0;
			vec3 worldPosition{ 0.0f };
			GameplayTagContainer objectTags;
			std::unordered_map<uint32, SlotRuntimeState> slots;
		};

		uint64 AllocateGenerationLocked() noexcept;

		mutable std::mutex m_Mutex;
		std::unordered_map<uint64, ObjectRecord> m_Objects;
		uint64 m_NextGeneration = 1;
	};
}
