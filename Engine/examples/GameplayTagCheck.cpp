#include "GameplayTag.h"
#include "TagComponent.h"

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

    void TestTagValidation()
    {
        using Engine::GameplayTagRegistry;

        Check(GameplayTagRegistry::IsValidTagName("State"), "Single segment tag must be valid");
        Check(GameplayTagRegistry::IsValidTagName("State.Debuff.Stun"), "Hierarchical tag must be valid");
        Check(GameplayTagRegistry::IsValidTagName("Faction_A.Unit-01"), "Underscore and hyphen must be valid");

        Check(!GameplayTagRegistry::IsValidTagName(""), "Empty tag must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("."), "Single dot must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName(".A"), "Leading dot must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("A."), "Trailing dot must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("A..B"), "Empty middle segment must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("State. Stun"), "Space inside tag must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName(" State.Stun"), "Leading space must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("State.Stun "), "Trailing space must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("State/Stun"), "Slash separator must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("State\\Stun"), "Backslash separator must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("State:Stun"), "Colon separator must be rejected");
        Check(!GameplayTagRegistry::IsValidTagName("State;Stun"), "Semicolon separator must be rejected");

        GameplayTagRegistry reg;
        const auto v0 = reg.GetVersion();
        const auto bad = reg.RegisterTag("Invalid..Tag");
        Check(!bad.IsValid() && bad.GetId() == Engine::GameplayTag::InvalidId,
            "Registering invalid tag must return invalid GameplayTag");
        Check(reg.GetVersion() == v0, "Failed registration must not increment version");
    }

    void TestAncestorChainAndLookup()
    {
        Engine::GameplayTagRegistry reg;
        const auto v0 = reg.GetVersion();

        const auto stun = reg.RegisterTag("State.Debuff.Stun");
        Check(stun.IsValid(), "Valid tag registration must succeed");
        Check(stun.GetName() == "State.Debuff.Stun", "Canonical name must be preserved");
        Check(reg.GetVersion() == v0 + 1, "New tag registration must increment version");

        const auto debuff = reg.FindTag("State.Debuff");
        const auto state = reg.FindTag("State");
        Check(debuff.IsValid() && state.IsValid(), "Ancestor chain must be auto-registered");
        Check(state.GetId() != debuff.GetId() && debuff.GetId() != stun.GetId(),
            "Each tag in chain must have a distinct runtime ID");

        Check(reg.GetParentId(stun.GetId()) == debuff.GetId(), "Stun parent ID must be Debuff");
        Check(reg.GetParentId(debuff.GetId()) == state.GetId(), "Debuff parent ID must be State");
        Check(reg.GetParentId(state.GetId()) == Engine::GameplayTag::InvalidId, "Root tag parent ID must be 0");
        Check(reg.GetParentTag(stun) == debuff, "GetParentTag must return parent tag");
        Check(reg.GetTagName(stun.GetId()) == "State.Debuff.Stun", "ID-to-name lookup must match");
        Check(reg.FindTagId("State.Debuff") == debuff.GetId(), "Name-to-ID lookup must match");
        Check(reg.GetTagById(state.GetId()) == state, "GetTagById must return registered tag");

        Check(reg.IsDescendantOrSame(stun.GetId(), state.GetId()), "Stun must be descendant of State");
        Check(reg.IsDescendantOrSame(stun.GetId(), debuff.GetId()), "Stun must be descendant of Debuff");
        Check(reg.IsDescendantOrSame(stun.GetId(), stun.GetId()), "Tag must match itself");
        Check(!reg.IsDescendantOrSame(debuff.GetId(), stun.GetId()), "Parent must not be descendant of child");

        // 중복 등록은 기존 ID를 유지하고 버전을 올리지 않는다.
        const auto v1 = reg.GetVersion();
        const auto stunAgain = reg.RegisterTag("State.Debuff.Stun");
        Check(stunAgain.GetId() == stun.GetId(), "Duplicate registration must return stable ID");
        Check(reg.GetVersion() == v1, "Duplicate registration must not increment version");
    }

    void TestHierarchyMatchingDirectionAndExact()
    {
        Engine::GameplayTagRegistry reg;
        const auto stun = reg.RegisterTag("State.Debuff.Stun");
        const auto debuff = reg.FindTag("State.Debuff");
        const auto state = reg.FindTag("State");
        const auto debuffer = reg.RegisterTag("State.Debuffer");
        const Engine::GameplayTag invalid;

        Check(stun.MatchesTag(debuff), "Child tag must match parent tag");
        Check(stun.MatchesTag(state), "Descendant tag must match root ancestor tag");
        Check(stun.MatchesTag(stun), "Tag must match itself");
        Check(!debuff.MatchesTag(stun), "Parent tag must NOT match child tag");
        Check(!state.MatchesTag(stun), "Root tag must NOT match descendant tag");
        Check(!debuffer.MatchesTag(debuff), "Prefix without segment boundary must NOT match");

        Check(!stun.MatchesTag(debuff, true), "Exact match must reject parent tag");
        Check(stun.MatchesTag(stun, true), "Exact match must accept identical tag");
        Check(!invalid.MatchesTag(state), "Invalid tag must not match");
        Check(!stun.MatchesTag(invalid), "Valid tag must not match invalid tag");
    }

    void TestContainerOwnerRefCountAndQueries()
    {
        Engine::GameplayTagRegistry reg;
        const auto stun = reg.RegisterTag("State.Debuff.Stun");
        const auto slow = reg.RegisterTag("State.Debuff.Slow");
        const auto debuff = reg.FindTag("State.Debuff");
        const auto buff = reg.RegisterTag("State.Buff.Haste");

        Engine::GameplayTagContainer container;
        constexpr Engine::TagOwnerToken ownerA = 101;
        constexpr Engine::TagOwnerToken ownerB = 202;
        constexpr Engine::TagOwnerToken ownerC = 303;

        Check(container.AddTag(stun, ownerA), "AddTag for ownerA must succeed");
        Check(container.AddTag(stun, ownerB), "AddTag for ownerB must succeed");
        Check(container.GetTagRefCount(stun) == 2, "RefCount must be 2 with two owners");
        Check(container.GetTagOwnerCount(stun) == 2, "OwnerCount must be 2");
        Check(container.HasTag(stun, true), "Container must have exact stun tag");
        Check(container.HasTag(debuff, false), "Container must match parent debuff tag");
        Check(!container.HasTag(debuff, true), "Container must not exact-match parent debuff tag");

        // 1개 owner만 제거해도 다른 owner가 남아있으면 태그 유지
        Check(container.RemoveTag(stun, ownerA), "Removing ownerA must succeed");
        Check(container.HasTag(stun, true), "Tag must remain while ownerB still holds it");
        Check(container.GetTagRefCount(stun) == 1 && container.GetTagOwnerCount(stun) == 1,
            "RefCount and OwnerCount must drop to 1");

        // 미등록 owner 제거는 실패하며 기존 태그를 유지한다.
        Check(!container.RemoveTag(stun, ownerC), "Removing non-owner must return false");
        Check(container.HasTag(stun, true), "Failed remove must preserve tag");

        // 마지막 owner 제거 시 태그 삭제
        Check(container.RemoveTag(stun, ownerB), "Removing ownerB must succeed");
        Check(!container.HasTag(stun) && !container.HasTag(debuff), "Tag must be removed when last owner releases it");
        Check(container.GetTagRefCount(stun) == 0 && container.IsEmpty(), "Container must be empty");

        // 동일 owner 중복 추가/제거
        container.AddTag(slow, ownerA);
        container.AddTag(slow, ownerA);
        Check(container.GetTagRefCount(slow) == 2 && container.GetTagOwnerCount(slow) == 1,
            "Same owner adding twice must yield refcount 2 and owner count 1");
        container.RemoveTag(slow, ownerA);
        Check(container.HasTag(slow, true) && container.GetTagRefCount(slow) == 1,
            "Removing once must keep tag for same owner");
        container.RemoveTag(slow, ownerA);
        Check(!container.HasTag(slow), "Second remove must clear tag");

        // RemoveAllTagsByOwner 검증
        container.AddTag(stun, ownerA);
        container.AddTag(stun, ownerB);
        container.AddTag(buff, ownerA);
        const std::size_t released = container.RemoveAllTagsByOwner(ownerA);
        Check(released == 2, "RemoveAllTagsByOwner must release both tags owned by ownerA");
        Check(container.HasTag(stun, true), "Shared tag owned by ownerB must remain");
        Check(!container.HasTag(buff), "Tag exclusively owned by ownerA must be removed");

        // HasAll / HasAny / HasNone 검증
        Engine::GameplayTagContainer reqAll;
        reqAll.AddTag(debuff);
        Engine::GameplayTagContainer reqAny;
        reqAny.AddTag(buff);
        reqAny.AddTag(debuff);
        Engine::GameplayTagContainer reqNone;
        reqNone.AddTag(buff);
        Engine::GameplayTagContainer empty;

        Check(container.HasAll(reqAll, false), "HasAll must match hierarchically");
        Check(!container.HasAll(reqAll, true), "HasAll with exact=true must fail on parent tag");
        Check(container.HasAll(empty), "HasAll with empty container must be true");
        Check(container.HasAny(reqAny, false), "HasAny must match when at least one tag matches");
        Check(!container.HasAny(empty), "HasAny with empty container must be false");
        Check(container.HasNone(reqNone, false), "HasNone must pass when none of the tags match");
        Check(container.HasNone(empty), "HasNone with empty container must be true");
    }

    void TestGameplayTagQuery()
    {
        Engine::GameplayTagRegistry reg;
        const auto stun = reg.RegisterTag("State.Debuff.Stun");
        const auto burn = reg.RegisterTag("State.Debuff.Burn");
        const auto debuff = reg.FindTag("State.Debuff");
        const auto immune = reg.RegisterTag("State.Immune.CC");
        const auto haste = reg.RegisterTag("State.Buff.Haste");

        Engine::GameplayTagContainer entityTags;
        entityTags.AddTag(stun);
        entityTags.AddTag(haste);
        Engine::GameplayTagContainer emptyTags;

        // 빈 쿼리 정책: All/Any/None 모두 비어 있으면 무제약 통과
        Engine::GameplayTagQuery emptyQuery;
        Check(emptyQuery.IsEmpty(), "Default query must be empty");
        Check(emptyQuery.Matches(entityTags), "Empty query must match non-empty container");
        Check(emptyQuery.Matches(emptyTags), "Empty query must match empty container");

        // All만 설정(Any/None 비어있음 -> 통과)
        Engine::GameplayTagQuery allOnly;
        allOnly.RequireAll(debuff);
        Check(allOnly.Matches(entityTags), "All-only query must match hierarchically");
        Check(!allOnly.Matches(entityTags, true), "All-only exact query must fail on parent tag");
        Check(!allOnly.Matches(emptyTags), "All-only query must fail on empty container");

        // Any만 설정(All/None 비어있음 -> 통과, Any는 최소 1개 일치 필요)
        Engine::GameplayTagQuery anyOnly;
        anyOnly.RequireAny(burn).RequireAny(haste);
        Check(anyOnly.Matches(entityTags), "Any-only query must pass when one tag matches");
        Check(!anyOnly.Matches(emptyTags), "Non-empty Any query must fail on empty container");

        // None만 설정
        Engine::GameplayTagQuery noneOnly;
        noneOnly.RequireNone(immune);
        Check(noneOnly.Matches(entityTags), "None-only query must pass when forbidden tag is absent");
        Check(noneOnly.Matches(emptyTags), "None-only query must pass on empty container");

        // 복합 All + Any + None 쿼리
        Engine::GameplayTagQuery combined;
        combined.RequireAll(debuff).RequireAny(burn).RequireAny(haste).RequireNone(immune);
        Check(combined.Matches(entityTags), "Combined query must pass");

        entityTags.AddTag(immune);
        Check(!combined.Matches(entityTags), "Combined query must fail once None tag is present");
    }

    void TestRenameRedirectAndCycleRejection()
    {
        Engine::GameplayTagRegistry reg;
        const auto v0 = reg.GetVersion();

        Check(reg.RegisterRedirect("Old.Stun", "State.Debuff.Stun"), "Valid redirect must succeed");
        Check(reg.GetVersion() == v0 + 1, "Redirect registration must increment version");

        const auto registeredViaOld = reg.RegisterTag("Old.Stun");
        Check(registeredViaOld.IsValid() && registeredViaOld.GetName() == "State.Debuff.Stun",
            "RegisterTag via old name must resolve to redirected canonical tag");
        Check(reg.FindTag("Old.Stun") == registeredViaOld,
            "FindTag via old name must resolve to redirected tag");

        // 체인 redirect: A -> B -> C
        Check(reg.RegisterRedirect("Legacy.A", "Legacy.B"), "First hop redirect must succeed");
        Check(reg.RegisterRedirect("Legacy.B", "Legacy.C"), "Second hop redirect must succeed");
        Check(reg.ResolveRedirect("Legacy.A") == "Legacy.C", "Chained redirect must resolve to final target");

        // 자기 자신 / 직접 순환 / 간접 순환 / 잘못된 이름 거부
        Check(!reg.RegisterRedirect("Legacy.A", "Legacy.A"), "Self redirect must be rejected");
        Check(!reg.RegisterRedirect("Legacy.B", "Legacy.A"), "Direct cycle redirect must be rejected");
        Check(!reg.RegisterRedirect("Legacy.C", "Legacy.A"), "Indirect cycle redirect must be rejected");
        Check(!reg.RegisterRedirect("Bad..Old", "Good.New"), "Invalid old name redirect must be rejected");
        Check(!reg.RegisterRedirect("Good.Old", "Bad/New"), "Invalid new name redirect must be rejected");
    }

    void TestTagComponentCompatibility()
    {
        Engine::GameplayTagRegistry reg;
        const auto stun = reg.RegisterTag("State.Debuff.Stun");
        const auto debuff = reg.FindTag("State.Debuff");

        Engine::TagComponent comp;
        comp.tags.insert(L"Player");
        comp.tags.insert(L"State.Debuff.Stun");

        // 기존 평탄 태그 하위 호환
        Check(comp.HasTag("Player"), "Flat UTF-8 tag must match");
        Check(comp.HasTag(L"Player"), "Flat wide tag must match");
        Check(comp.HasTag("Player", true), "Flat exact tag must match");
        Check(!comp.HasTag("Play"), "Partial prefix without dot must not match flat tag");

        // 계층 태그 매칭
        Check(comp.HasTag("State.Debuff"), "Hierarchical UTF-8 parent tag must match");
        Check(comp.HasTag("State"), "Hierarchical root tag must match");
        Check(comp.HasTag(L"State.Debuff"), "Hierarchical wide parent tag must match");
        Check(!comp.HasTag("State.Debuff", true), "Exact match on parent tag must be false");
        Check(comp.HasTag("State.Debuff.Stun", true), "Exact match on full hierarchical tag must be true");
        Check(!comp.HasTag("State.Debuff.Stun.Heavy"), "Parent must not match deeper child query");
        Check(!comp.HasTag("State.Deb"), "Prefix without segment boundary must not match");

        // GameplayTag 오버로드 호환
        Check(comp.HasTag(stun, true), "GameplayTag exact overload must match");
        Check(comp.HasTag(debuff, false), "GameplayTag hierarchical overload must match");
        Check(!comp.HasTag(debuff, true), "GameplayTag exact parent overload must fail");
    }
}

int main()
{
    TestTagValidation();
    TestAncestorChainAndLookup();
    TestHierarchyMatchingDirectionAndExact();
    TestContainerOwnerRefCountAndQueries();
    TestGameplayTagQuery();
    TestRenameRedirectAndCycleRejection();
    TestTagComponentCompatibility();

    if (g_Failures > 0)
    {
        std::cerr << "GameplayTagCheck failed with " << g_Failures << " failure(s).\n";
        return 1;
    }

    std::cout << "All GameplayTagCheck tests passed.\n";
    return 0;
}
