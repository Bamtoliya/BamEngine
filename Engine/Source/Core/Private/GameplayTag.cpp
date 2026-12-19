#include "GameplayTag.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace Engine
{
    bool GameplayTag::MatchesTagName(std::string_view tagName, std::string_view targetName, bool exact) noexcept
    {
        if (tagName.empty() || targetName.empty())
            return false;

        if (tagName == targetName)
            return true;

        if (exact)
            return false;

        return tagName.size() > targetName.size()
            && tagName.starts_with(targetName)
            && tagName[targetName.size()] == '.';
    }

    bool GameplayTag::MatchesTag(const GameplayTag& target, bool exact) const noexcept
    {
        if (!IsValid() || !target.IsValid())
            return false;

        return MatchesTagName(m_Name, target.m_Name, exact);
    }

    bool GameplayTag::MatchesTag(std::string_view targetName, bool exact) const noexcept
    {
        if (!IsValid())
            return false;

        return MatchesTagName(m_Name, targetName, exact);
    }

    GameplayTagRegistry& GameplayTagRegistry::Get()
    {
        static GameplayTagRegistry s_Instance;
        return s_Instance;
    }

    bool GameplayTagRegistry::IsValidTagName(std::string_view name) noexcept
    {
        if (name.empty())
            return false;

        if (name.front() == '.' || name.back() == '.')
            return false;

        bool prevDot = false;
        for (const char rawChar : name)
        {
            const unsigned char ch = static_cast<unsigned char>(rawChar);
            if (ch == '.')
            {
                if (prevDot)
                    return false;
                prevDot = true;
                continue;
            }

            prevDot = false;

            if (ch < 0x80)
            {
                const bool allowed = (std::isalnum(ch) != 0) || ch == '_' || ch == '-';
                if (!allowed)
                    return false;
            }
        }

        return true;
    }

    std::string GameplayTagRegistry::ResolveRedirectLocked(std::string_view name) const
    {
        std::string current(name);
        std::size_t steps = 0;
        const std::size_t maxSteps = m_Redirects.size() + 1;

        while (steps < maxSteps)
        {
            const auto it = m_Redirects.find(current);
            if (it == m_Redirects.end())
                break;

            current = it->second;
            ++steps;
        }

        return current;
    }

    std::uint32_t GameplayTagRegistry::RegisterTagChainLocked(std::string_view canonicalName, bool& outMutated)
    {
        if (const auto existing = m_NameToId.find(std::string(canonicalName)); existing != m_NameToId.end())
            return existing->second;

        std::uint32_t parentId = GameplayTag::InvalidId;
        std::size_t pos = 0;

        while (pos < canonicalName.size())
        {
            const std::size_t nextDot = canonicalName.find('.', pos);
            const std::size_t endPos = (nextDot == std::string_view::npos) ? canonicalName.size() : nextDot;
            const std::string prefix(canonicalName.substr(0, endPos));

            auto it = m_NameToId.find(prefix);
            if (it == m_NameToId.end())
            {
                const std::uint32_t newId = static_cast<std::uint32_t>(m_Records.size() + 1);
                m_Records.push_back(TagRecord{ newId, parentId, prefix });
                m_NameToId.emplace(prefix, newId);
                parentId = newId;
                outMutated = true;
            }
            else
            {
                parentId = it->second;
            }

            if (nextDot == std::string_view::npos)
                break;

            pos = nextDot + 1;
        }

        return parentId;
    }

    GameplayTag GameplayTagRegistry::RegisterTag(std::string_view name)
    {
        if (!IsValidTagName(name))
            return {};

        std::scoped_lock lock(m_Mutex);
        const std::string resolved = ResolveRedirectLocked(name);
        if (!IsValidTagName(resolved))
            return {};

        bool mutated = false;
        const std::uint32_t id = RegisterTagChainLocked(resolved, mutated);
        if (mutated)
            ++m_Version;

        if (id == GameplayTag::InvalidId)
            return {};

        return GameplayTag(id, m_Records[id - 1].CanonicalName);
    }

    GameplayTag GameplayTagRegistry::FindTag(std::string_view name) const
    {
        if (!IsValidTagName(name))
            return {};

        std::scoped_lock lock(m_Mutex);
        const std::string resolved = ResolveRedirectLocked(name);
        const auto it = m_NameToId.find(resolved);
        if (it == m_NameToId.end())
            return {};

        const TagRecord& record = m_Records[it->second - 1];
        return GameplayTag(record.Id, record.CanonicalName);
    }

    std::uint32_t GameplayTagRegistry::FindTagId(std::string_view name) const
    {
        if (!IsValidTagName(name))
            return GameplayTag::InvalidId;

        std::scoped_lock lock(m_Mutex);
        const std::string resolved = ResolveRedirectLocked(name);
        const auto it = m_NameToId.find(resolved);
        return (it != m_NameToId.end()) ? it->second : GameplayTag::InvalidId;
    }

    std::string GameplayTagRegistry::GetTagName(std::uint32_t id) const
    {
        std::scoped_lock lock(m_Mutex);
        if (id == GameplayTag::InvalidId || id > m_Records.size())
            return {};

        return m_Records[id - 1].CanonicalName;
    }

    GameplayTag GameplayTagRegistry::GetTagById(std::uint32_t id) const
    {
        std::scoped_lock lock(m_Mutex);
        if (id == GameplayTag::InvalidId || id > m_Records.size())
            return {};

        const TagRecord& record = m_Records[id - 1];
        return GameplayTag(record.Id, record.CanonicalName);
    }

    std::uint32_t GameplayTagRegistry::GetParentId(std::uint32_t id) const
    {
        std::scoped_lock lock(m_Mutex);
        if (id == GameplayTag::InvalidId || id > m_Records.size())
            return GameplayTag::InvalidId;

        return m_Records[id - 1].ParentId;
    }

    GameplayTag GameplayTagRegistry::GetParentTag(const GameplayTag& tag) const
    {
        if (!tag.IsValid())
            return {};

        std::scoped_lock lock(m_Mutex);
        std::uint32_t id = tag.GetId();
        if (id == GameplayTag::InvalidId || id > m_Records.size() || m_Records[id - 1].CanonicalName != tag.GetName())
        {
            const auto it = m_NameToId.find(tag.ToString());
            if (it == m_NameToId.end())
                return {};
            id = it->second;
        }

        const std::uint32_t parentId = m_Records[id - 1].ParentId;
        if (parentId == GameplayTag::InvalidId || parentId > m_Records.size())
            return {};

        const TagRecord& parent = m_Records[parentId - 1];
        return GameplayTag(parent.Id, parent.CanonicalName);
    }

    bool GameplayTagRegistry::IsDescendantOrSame(std::uint32_t tagId, std::uint32_t ancestorId) const
    {
        if (tagId == GameplayTag::InvalidId || ancestorId == GameplayTag::InvalidId)
            return false;

        std::scoped_lock lock(m_Mutex);
        if (tagId > m_Records.size() || ancestorId > m_Records.size())
            return false;

        std::uint32_t current = tagId;
        while (current != GameplayTag::InvalidId)
        {
            if (current == ancestorId)
                return true;

            current = m_Records[current - 1].ParentId;
        }

        return false;
    }

    std::vector<GameplayTag> GameplayTagRegistry::GetAllTags() const
    {
        std::scoped_lock lock(m_Mutex);
        std::vector<GameplayTag> result;
        result.reserve(m_Records.size());
        for (const TagRecord& record : m_Records)
            result.emplace_back(record.Id, record.CanonicalName);
        return result;
    }

    bool GameplayTagRegistry::RegisterRedirect(std::string_view oldName, std::string_view newName)
    {
        if (!IsValidTagName(oldName) || !IsValidTagName(newName))
            return false;

        if (oldName == newName)
            return false;

        std::scoped_lock lock(m_Mutex);

        // 순환(cycle) 검사: newName에서 기존 redirect 체인을 따라갔을 때 oldName에 도달하면 거부한다.
        std::string cursor(newName);
        std::unordered_set<std::string> visited;
        visited.emplace(oldName);

        while (true)
        {
            if (visited.contains(cursor))
                return false;

            visited.insert(cursor);
            const auto it = m_Redirects.find(cursor);
            if (it == m_Redirects.end())
                break;

            cursor = it->second;
        }

        m_Redirects[std::string(oldName)] = std::string(newName);
        ++m_Version;
        return true;
    }

    std::string GameplayTagRegistry::ResolveRedirect(std::string_view name) const
    {
        std::scoped_lock lock(m_Mutex);
        return ResolveRedirectLocked(name);
    }

    std::uint64_t GameplayTagRegistry::GetVersion() const noexcept
    {
        std::scoped_lock lock(m_Mutex);
        return m_Version;
    }

    bool GameplayTagContainer::AddTag(const GameplayTag& tag, TagOwnerToken owner)
    {
        if (!tag.IsValid())
            return false;

        auto& entry = m_Entries[tag.ToString()];
        if (!entry.Tag.IsValid())
            entry.Tag = tag;

        ++entry.OwnerCounts[owner];
        ++entry.TotalCount;
        return true;
    }

    bool GameplayTagContainer::RemoveTag(const GameplayTag& tag, TagOwnerToken owner)
    {
        if (!tag.IsValid())
            return false;

        const auto entryIt = m_Entries.find(tag.ToString());
        if (entryIt == m_Entries.end())
            return false;

        auto& entry = entryIt->second;
        const auto ownerIt = entry.OwnerCounts.find(owner);
        if (ownerIt == entry.OwnerCounts.end())
            return false;

        if (ownerIt->second > 1)
            --ownerIt->second;
        else
            entry.OwnerCounts.erase(ownerIt);

        if (entry.TotalCount > 0)
            --entry.TotalCount;

        if (entry.TotalCount == 0 || entry.OwnerCounts.empty())
            m_Entries.erase(entryIt);

        return true;
    }

    bool GameplayTagContainer::RemoveTagCompletely(const GameplayTag& tag)
    {
        if (!tag.IsValid())
            return false;

        return m_Entries.erase(tag.ToString()) > 0;
    }

    std::size_t GameplayTagContainer::RemoveAllTagsByOwner(TagOwnerToken owner)
    {
        std::size_t removedTags = 0;

        for (auto it = m_Entries.begin(); it != m_Entries.end();)
        {
            auto& entry = it->second;
            const auto ownerIt = entry.OwnerCounts.find(owner);
            if (ownerIt == entry.OwnerCounts.end())
            {
                ++it;
                continue;
            }

            const std::uint32_t ownerCount = ownerIt->second;
            entry.TotalCount = (entry.TotalCount > ownerCount) ? (entry.TotalCount - ownerCount) : 0;
            entry.OwnerCounts.erase(ownerIt);
            ++removedTags;

            if (entry.TotalCount == 0 || entry.OwnerCounts.empty())
                it = m_Entries.erase(it);
            else
                ++it;
        }

        return removedTags;
    }

    void GameplayTagContainer::Clear() noexcept
    {
        m_Entries.clear();
    }

    bool GameplayTagContainer::HasTag(const GameplayTag& tag, bool exact) const noexcept
    {
        if (!tag.IsValid())
            return false;

        if (m_Entries.contains(tag.ToString()))
            return true;

        if (exact)
            return false;

        for (const auto& [name, entry] : m_Entries)
        {
            if (GameplayTag::MatchesTagName(name, tag.GetName(), false))
                return true;
        }

        return false;
    }

    bool GameplayTagContainer::HasTag(std::string_view tagName, bool exact) const noexcept
    {
        if (tagName.empty())
            return false;

        for (const auto& [name, entry] : m_Entries)
        {
            if (GameplayTag::MatchesTagName(name, tagName, exact))
                return true;
        }

        return false;
    }

    bool GameplayTagContainer::HasAll(const GameplayTagContainer& other, bool exact) const noexcept
    {
        for (const auto& [name, entry] : other.m_Entries)
        {
            if (!HasTag(entry.Tag, exact))
                return false;
        }

        return true;
    }

    bool GameplayTagContainer::HasAny(const GameplayTagContainer& other, bool exact) const noexcept
    {
        for (const auto& [name, entry] : other.m_Entries)
        {
            if (HasTag(entry.Tag, exact))
                return true;
        }

        return false;
    }

    bool GameplayTagContainer::HasNone(const GameplayTagContainer& other, bool exact) const noexcept
    {
        return !HasAny(other, exact);
    }

    std::uint32_t GameplayTagContainer::GetTagRefCount(const GameplayTag& tag) const noexcept
    {
        if (!tag.IsValid())
            return 0;

        const auto it = m_Entries.find(tag.ToString());
        return (it != m_Entries.end()) ? it->second.TotalCount : 0;
    }

    std::size_t GameplayTagContainer::GetTagOwnerCount(const GameplayTag& tag) const noexcept
    {
        if (!tag.IsValid())
            return 0;

        const auto it = m_Entries.find(tag.ToString());
        return (it != m_Entries.end()) ? it->second.OwnerCounts.size() : 0;
    }

    std::vector<GameplayTag> GameplayTagContainer::GetTags() const
    {
        std::vector<GameplayTag> result;
        result.reserve(m_Entries.size());
        for (const auto& [name, entry] : m_Entries)
            result.push_back(entry.Tag);

        std::sort(result.begin(), result.end());
        return result;
    }

    bool GameplayTagQuery::Matches(const GameplayTagContainer& container) const noexcept
    {
        return Matches(container, ExactMatch);
    }

    bool GameplayTagQuery::Matches(const GameplayTagContainer& container, bool exact) const noexcept
    {
        const bool passAll = AllTags.IsEmpty() || container.HasAll(AllTags, exact);
        const bool passAny = AnyTags.IsEmpty() || container.HasAny(AnyTags, exact);
        const bool passNone = NoneTags.IsEmpty() || container.HasNone(NoneTags, exact);
        return passAll && passAny && passNone;
    }
}
