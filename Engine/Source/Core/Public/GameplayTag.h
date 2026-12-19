#pragma once

#include "Engine_API.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
    using TagOwnerToken = std::uint64_t;

    // 계층형 게임플레이 태그 (예: "State.Debuff.Stun").
    // 직렬화 기준은 canonical UTF-8 문자열이며, 런타임 ID(0 = invalid)는 레지스트리에서 안정적으로 부여된다.
    class GameplayTag final
    {
    public:
        static constexpr std::uint32_t InvalidId = 0;

        GameplayTag() = default;
        GameplayTag(std::uint32_t id, std::string canonicalName) noexcept
            : m_Id(id), m_Name(std::move(canonicalName))
        {
        }

        [[nodiscard]] bool IsValid() const noexcept { return m_Id != InvalidId && !m_Name.empty(); }
        [[nodiscard]] std::uint32_t GetId() const noexcept { return m_Id; }
        [[nodiscard]] std::string_view GetName() const noexcept { return m_Name; }
        [[nodiscard]] const std::string& ToString() const noexcept { return m_Name; }

        // this가 target과 일치하거나(exact=true/false) target의 하위 태그인지(exact=false) 검사한다.
        // 예: "State.Debuff.Stun".MatchesTag("State.Debuff") == true, 반대는 false.
        [[nodiscard]] ENGINE_API bool MatchesTag(const GameplayTag& target, bool exact = false) const noexcept;
        [[nodiscard]] ENGINE_API bool MatchesTag(std::string_view targetName, bool exact = false) const noexcept;

        // 레지스트리 없이 문자열만으로 세그먼트 경계('.') 기준 계층 매칭을 수행한다.
        [[nodiscard]] ENGINE_API static bool MatchesTagName(std::string_view tagName, std::string_view targetName, bool exact = false) noexcept;

        [[nodiscard]] bool operator==(const GameplayTag& other) const noexcept
        {
            if (!IsValid() && !other.IsValid())
                return true;
            if (!IsValid() || !other.IsValid())
                return false;
            return m_Name == other.m_Name;
        }

        [[nodiscard]] bool operator!=(const GameplayTag& other) const noexcept { return !(*this == other); }
        [[nodiscard]] bool operator<(const GameplayTag& other) const noexcept { return m_Name < other.m_Name; }

    private:
        std::uint32_t m_Id = InvalidId;
        std::string m_Name;
    };

    // 계층형 GameplayTag의 등록, 유효성 검증, 조상 체인 관리, rename redirect를 담당하는 레지스트리.
    class GameplayTagRegistry final
    {
    public:
        ENGINE_API GameplayTagRegistry() = default;
        ~GameplayTagRegistry() = default;

        GameplayTagRegistry(const GameplayTagRegistry&) = delete;
        GameplayTagRegistry& operator=(const GameplayTagRegistry&) = delete;

        // 프로세스 전역 기본 태그 레지스트리 인스턴스
        [[nodiscard]] ENGINE_API static GameplayTagRegistry& Get();

        // 빈 문자열, 빈 세그먼트(".A", "A.", "A..B"), 공백, 잘못된 구분자('/', '\\', ':' 등)를 거부한다.
        [[nodiscard]] ENGINE_API static bool IsValidTagName(std::string_view name) noexcept;

        // 태그를 등록하고 조상 체인("A.B.C" -> "A", "A.B", "A.B.C")을 자동 등록한다.
        // rename redirect가 있으면 최종 대상으로 해석해 등록한다. 유효하지 않으면 invalid 태그를 반환한다.
        ENGINE_API GameplayTag RegisterTag(std::string_view name);

        // 이미 등록된 태그를 조회한다(redirect 적용). 미등록이면 invalid 태그를 반환한다.
        [[nodiscard]] ENGINE_API GameplayTag FindTag(std::string_view name) const;
        [[nodiscard]] ENGINE_API std::uint32_t FindTagId(std::string_view name) const;
        [[nodiscard]] ENGINE_API std::string GetTagName(std::uint32_t id) const;
        [[nodiscard]] ENGINE_API GameplayTag GetTagById(std::uint32_t id) const;
        [[nodiscard]] ENGINE_API std::uint32_t GetParentId(std::uint32_t id) const;
        [[nodiscard]] ENGINE_API GameplayTag GetParentTag(const GameplayTag& tag) const;
        [[nodiscard]] ENGINE_API bool IsDescendantOrSame(std::uint32_t tagId, std::uint32_t ancestorId) const;
        [[nodiscard]] ENGINE_API std::vector<GameplayTag> GetAllTags() const;

        // oldName -> newName rename redirect를 등록한다.
        // 유효하지 않은 이름, 자기 자신 redirect, 순환(cycle) redirect는 거부하고 false를 반환한다.
        ENGINE_API bool RegisterRedirect(std::string_view oldName, std::string_view newName);
        [[nodiscard]] ENGINE_API std::string ResolveRedirect(std::string_view name) const;

        // 태그 등록 또는 redirect 변경 시 단조 증가하는 버전 카운터
        [[nodiscard]] ENGINE_API std::uint64_t GetVersion() const noexcept;

    private:
        struct TagRecord
        {
            std::uint32_t Id = GameplayTag::InvalidId;
            std::uint32_t ParentId = GameplayTag::InvalidId;
            std::string CanonicalName;
        };

        std::string ResolveRedirectLocked(std::string_view name) const;
        std::uint32_t RegisterTagChainLocked(std::string_view canonicalName, bool& outMutated);

        mutable std::mutex m_Mutex;
        std::vector<TagRecord> m_Records; // index = id - 1
        std::unordered_map<std::string, std::uint32_t> m_NameToId;
        std::unordered_map<std::string, std::string> m_Redirects;
        std::uint64_t m_Version = 0;
    };

    // 명시 태그와 owner token 기반 refcount를 관리하는 컨테이너.
    // 동일 태그를 여러 owner가 추가했을 때 1개만 제거해도 남은 owner가 있으면 태그가 유지된다.
    class GameplayTagContainer final
    {
    public:
        static constexpr TagOwnerToken DefaultOwnerToken = 0;

        GameplayTagContainer() = default;

        ENGINE_API bool AddTag(const GameplayTag& tag, TagOwnerToken owner = DefaultOwnerToken);
        ENGINE_API bool RemoveTag(const GameplayTag& tag, TagOwnerToken owner = DefaultOwnerToken);
        ENGINE_API bool RemoveTagCompletely(const GameplayTag& tag);
        ENGINE_API std::size_t RemoveAllTagsByOwner(TagOwnerToken owner);
        ENGINE_API void Clear() noexcept;

        [[nodiscard]] ENGINE_API bool HasTag(const GameplayTag& tag, bool exact = false) const noexcept;
        [[nodiscard]] ENGINE_API bool HasTag(std::string_view tagName, bool exact = false) const noexcept;

        // other가 비어 있으면 HasAll=true, HasAny=false, HasNone=true.
        [[nodiscard]] ENGINE_API bool HasAll(const GameplayTagContainer& other, bool exact = false) const noexcept;
        [[nodiscard]] ENGINE_API bool HasAny(const GameplayTagContainer& other, bool exact = false) const noexcept;
        [[nodiscard]] ENGINE_API bool HasNone(const GameplayTagContainer& other, bool exact = false) const noexcept;

        [[nodiscard]] ENGINE_API std::uint32_t GetTagRefCount(const GameplayTag& tag) const noexcept;
        [[nodiscard]] ENGINE_API std::size_t GetTagOwnerCount(const GameplayTag& tag) const noexcept;
        [[nodiscard]] ENGINE_API std::vector<GameplayTag> GetTags() const;

        [[nodiscard]] bool IsEmpty() const noexcept { return m_Entries.empty(); }
        [[nodiscard]] std::size_t Size() const noexcept { return m_Entries.size(); }

    private:
        struct TagEntry
        {
            GameplayTag Tag;
            std::unordered_map<TagOwnerToken, std::uint32_t> OwnerCounts;
            std::uint32_t TotalCount = 0;
        };

        std::unordered_map<std::string, TagEntry> m_Entries;
    };

    // All / Any / None 조건으로 GameplayTagContainer를 평가하는 쿼리.
    // 빈 조건 정책:
    // - AllTags가 비어 있으면 All 조건 통과 (요구 태그 없음)
    // - AnyTags가 비어 있으면 Any 조건 통과 (Any 제약 미설정; 비어 있지 않으면 최소 1개 일치 필요)
    // - NoneTags가 비어 있으면 None 조건 통과 (금지 태그 없음)
    struct GameplayTagQuery final
    {
        GameplayTagContainer AllTags;
        GameplayTagContainer AnyTags;
        GameplayTagContainer NoneTags;
        bool ExactMatch = false;

        GameplayTagQuery& RequireAll(const GameplayTag& tag)
        {
            AllTags.AddTag(tag);
            return *this;
        }

        GameplayTagQuery& RequireAny(const GameplayTag& tag)
        {
            AnyTags.AddTag(tag);
            return *this;
        }

        GameplayTagQuery& RequireNone(const GameplayTag& tag)
        {
            NoneTags.AddTag(tag);
            return *this;
        }

        [[nodiscard]] bool IsEmpty() const noexcept
        {
            return AllTags.IsEmpty() && AnyTags.IsEmpty() && NoneTags.IsEmpty();
        }

        [[nodiscard]] ENGINE_API bool Matches(const GameplayTagContainer& container) const noexcept;
        [[nodiscard]] ENGINE_API bool Matches(const GameplayTagContainer& container, bool exact) const noexcept;
    };
}

namespace std
{
    template<>
    struct hash<Engine::GameplayTag>
    {
        std::size_t operator()(const Engine::GameplayTag& tag) const noexcept
        {
            return std::hash<std::string_view>{}(tag.GetName());
        }
    };
}
