#include "ContentBrowserViewModel.h"
#include <algorithm>
#include <cctype>

namespace Editor
{
    std::string ContentBrowserViewModel::NormalizePath(std::string_view path)
    {
        std::string out(path);
        std::replace(out.begin(), out.end(), '\\', '/');
        while (out.size() > 1 && out.back() == '/')
            out.pop_back();
        return out;
    }

    std::string ContentBrowserViewModel::ToLowerAscii(std::string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (const char ch : text)
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        return out;
    }

    void ContentBrowserViewModel::SetItems(std::vector<ContentItemEntry> items)
    {
        for (auto& item : items)
        {
            item.Path = NormalizePath(item.Path);
            item.Extension = ToLowerAscii(item.Extension);
        }
        m_Items = std::move(items);
    }

    void ContentBrowserViewModel::NavigateTo(const std::string& folderPath, bool recordHistory)
    {
        const std::string normalized = NormalizePath(folderPath);
        if (m_CurrentFolder == normalized && !m_History.empty())
            return;

        m_CurrentFolder = normalized;
        if (recordHistory)
        {
            if (!m_History.empty() && m_HistoryIndex + 1 < m_History.size())
                m_History.erase(m_History.begin() + static_cast<std::ptrdiff_t>(m_HistoryIndex + 1), m_History.end());
            m_History.push_back(normalized);
            m_HistoryIndex = m_History.size() - 1;
        }
        m_SelectedPaths.clear();
    }

    bool ContentBrowserViewModel::GoBack()
    {
        if (!CanGoBack()) return false;
        --m_HistoryIndex;
        m_CurrentFolder = m_History[m_HistoryIndex];
        m_SelectedPaths.clear();
        return true;
    }

    bool ContentBrowserViewModel::GoForward()
    {
        if (!CanGoForward()) return false;
        ++m_HistoryIndex;
        m_CurrentFolder = m_History[m_HistoryIndex];
        m_SelectedPaths.clear();
        return true;
    }

    bool ContentBrowserViewModel::GoUp()
    {
        if (m_CurrentFolder.empty()) return false;
        const std::size_t slash = m_CurrentFolder.find_last_of('/');
        if (slash == std::string::npos || slash == 0)
        {
            if (m_CurrentFolder.empty()) return false;
            NavigateTo("", true);
            return true;
        }
        NavigateTo(m_CurrentFolder.substr(0, slash), true);
        return true;
    }

    std::vector<std::string> ContentBrowserViewModel::GetBreadcrumbs() const
    {
        std::vector<std::string> crumbs;
        std::size_t start = 0;
        while (start < m_CurrentFolder.size())
        {
            const std::size_t slash = m_CurrentFolder.find('/', start);
            if (slash == std::string::npos)
            {
                crumbs.push_back(m_CurrentFolder.substr(start));
                break;
            }
            if (slash > start)
                crumbs.push_back(m_CurrentFolder.substr(start, slash - start));
            start = slash + 1;
        }
        return crumbs;
    }

    void ContentBrowserViewModel::SetSearchQuery(std::string query) { m_SearchQuery = std::move(query); }
    void ContentBrowserViewModel::SetExtensionFilter(std::string extension) { m_ExtensionFilter = ToLowerAscii(extension); }
    void ContentBrowserViewModel::SetShowHidden(bool show) { m_ShowHidden = show; }
    void ContentBrowserViewModel::SetSortMode(EContentSortMode mode) { m_SortMode = mode; }

    std::vector<ContentItemEntry> ContentBrowserViewModel::GetVisibleItems() const
    {
        const std::string queryLower = ToLowerAscii(m_SearchQuery);
        std::vector<ContentItemEntry> visible;
        visible.reserve(m_Items.size());

        for (const auto& item : m_Items)
        {
            if (!m_ShowHidden && !item.Name.empty() && item.Name.front() == '.')
                continue;
            if (!item.IsDirectory && !m_ExtensionFilter.empty() && item.Extension != m_ExtensionFilter)
                continue;
            if (!queryLower.empty() && ToLowerAscii(item.Name).find(queryLower) == std::string::npos)
                continue;
            visible.push_back(item);
        }

        std::sort(visible.begin(), visible.end(), [this](const ContentItemEntry& a, const ContentItemEntry& b)
        {
            if (a.IsDirectory != b.IsDirectory) return a.IsDirectory; // Folders always first.
            switch (m_SortMode)
            {
            case EContentSortMode::NameDesc:
                return ToLowerAscii(a.Name) > ToLowerAscii(b.Name);
            case EContentSortMode::TypeAsc:
                if (a.Extension != b.Extension) return a.Extension < b.Extension;
                return ToLowerAscii(a.Name) < ToLowerAscii(b.Name);
            case EContentSortMode::SizeDesc:
                if (a.FileSize != b.FileSize) return a.FileSize > b.FileSize;
                return ToLowerAscii(a.Name) < ToLowerAscii(b.Name);
            case EContentSortMode::ModifiedDesc:
                if (a.ModifiedUnix != b.ModifiedUnix) return a.ModifiedUnix > b.ModifiedUnix;
                return ToLowerAscii(a.Name) < ToLowerAscii(b.Name);
            case EContentSortMode::NameAsc:
            default:
                return ToLowerAscii(a.Name) < ToLowerAscii(b.Name);
            }
        });
        return visible;
    }

    void ContentBrowserViewModel::Select(const std::string& path, bool clearOthers)
    {
        if (clearOthers) m_SelectedPaths.clear();
        if (!path.empty()) m_SelectedPaths.insert(NormalizePath(path));
    }

    void ContentBrowserViewModel::ToggleSelection(const std::string& path)
    {
        const std::string normalized = NormalizePath(path);
        if (normalized.empty()) return;
        if (!m_SelectedPaths.erase(normalized))
            m_SelectedPaths.insert(normalized);
    }

    void ContentBrowserViewModel::SelectRange(const std::string& fromPath, const std::string& toPath)
    {
        const auto visible = GetVisibleItems();
        const std::string normFrom = NormalizePath(fromPath);
        const std::string normTo = NormalizePath(toPath);
        std::size_t idxA = visible.size(), idxB = visible.size();
        for (std::size_t i = 0; i < visible.size(); ++i)
        {
            if (visible[i].Path == normFrom) idxA = i;
            if (visible[i].Path == normTo) idxB = i;
        }
        if (idxA == visible.size() || idxB == visible.size()) return;
        const auto [lo, hi] = std::minmax(idxA, idxB);
        for (std::size_t i = lo; i <= hi; ++i)
            m_SelectedPaths.insert(visible[i].Path);
    }

    void ContentBrowserViewModel::ClearSelection() { m_SelectedPaths.clear(); }

    bool ContentBrowserViewModel::IsSelected(const std::string& path) const
    {
        return m_SelectedPaths.contains(NormalizePath(path));
    }

    std::vector<std::string> ContentBrowserViewModel::GetSelectedPaths() const
    {
        std::vector<std::string> out(m_SelectedPaths.begin(), m_SelectedPaths.end());
        std::sort(out.begin(), out.end());
        return out;
    }

    ContentActionValidation ContentBrowserViewModel::ValidateNewName(std::string_view newName, bool) const
    {
        if (newName.empty()) return { false, "ContentBrowser.RenameEmpty" };
        if (newName == "." || newName == "..") return { false, "ContentBrowser.RenameInvalid" };
        if (newName.back() == ' ' || newName.back() == '.') return { false, "ContentBrowser.RenameInvalid" };
        for (const char ch : newName)
        {
            if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' ||
                ch == '"' || ch == '<' || ch == '>' || ch == '|')
            {
                return { false, "ContentBrowser.RenameInvalidChar" };
            }
        }
        return { true, {} };
    }

    ContentActionValidation ContentBrowserViewModel::ValidateRename(const std::string& sourcePath, std::string_view newName) const
    {
        if (sourcePath.empty()) return { false, "ContentBrowser.NoSelection" };
        return ValidateNewName(newName, false);
    }

    ContentActionValidation ContentBrowserViewModel::ValidateDelete(const std::vector<std::string>& paths) const
    {
        if (paths.empty()) return { false, "ContentBrowser.NoSelection" };
        return { true, {} };
    }

    ContentActionValidation ContentBrowserViewModel::ValidateMoveTo(
        const std::vector<std::string>& sources, const std::string& targetFolder) const
    {
        if (sources.empty()) return { false, "ContentBrowser.NoSelection" };
        const std::string normTarget = NormalizePath(targetFolder);
        for (const auto& src : sources)
        {
            const std::string normSrc = NormalizePath(src);
            if (normSrc.empty()) return { false, "ContentBrowser.InvalidMoveSource" };
            if (normTarget == normSrc || (normTarget.starts_with(normSrc) && normTarget.size() > normSrc.size() && normTarget[normSrc.size()] == '/'))
                return { false, "ContentBrowser.CannotMoveIntoSelf" };
        }
        return { true, {} };
    }
}
