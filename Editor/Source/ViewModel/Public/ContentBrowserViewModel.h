#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace Editor
{
    enum class EContentSortMode : std::uint8_t
    {
        NameAsc,
        NameDesc,
        TypeAsc,
        SizeDesc,
        ModifiedDesc
    };

    struct ContentItemEntry
    {
        std::string Name;
        std::string Extension;
        std::string Path;
        bool IsDirectory = false;
        std::uint64_t FileSize = 0;
        std::int64_t ModifiedUnix = 0;
    };

    struct ContentActionValidation
    {
        bool Allowed = false;
        std::string ReasonKey;
    };

    // Pure C++ ViewModel for ContentBrowserPanel (zero ImGui dependency).
    class ContentBrowserViewModel final
    {
    public:
        void SetItems(std::vector<ContentItemEntry> items);
        const std::vector<ContentItemEntry>& GetAllItems() const { return m_Items; }

        void NavigateTo(const std::string& folderPath, bool recordHistory = true);
        bool GoBack();
        bool GoForward();
        bool GoUp();
        bool CanGoBack() const { return m_HistoryIndex > 0 && !m_History.empty(); }
        bool CanGoForward() const { return m_HistoryIndex + 1 < m_History.size(); }
        const std::string& GetCurrentFolder() const { return m_CurrentFolder; }
        std::vector<std::string> GetBreadcrumbs() const;

        void SetSearchQuery(std::string query);
        const std::string& GetSearchQuery() const { return m_SearchQuery; }

        void SetExtensionFilter(std::string extension);
        const std::string& GetExtensionFilter() const { return m_ExtensionFilter; }

        void SetShowHidden(bool show);
        bool GetShowHidden() const { return m_ShowHidden; }

        void SetSortMode(EContentSortMode mode);
        EContentSortMode GetSortMode() const { return m_SortMode; }

        std::vector<ContentItemEntry> GetVisibleItems() const;

        void Select(const std::string& path, bool clearOthers = true);
        void ToggleSelection(const std::string& path);
        void SelectRange(const std::string& fromPath, const std::string& toPath);
        void ClearSelection();
        bool IsSelected(const std::string& path) const;
        std::vector<std::string> GetSelectedPaths() const;
        std::size_t GetSelectionCount() const { return m_SelectedPaths.size(); }

        ContentActionValidation ValidateNewName(std::string_view newName, bool isDirectory = false) const;
        ContentActionValidation ValidateRename(const std::string& sourcePath, std::string_view newName) const;
        ContentActionValidation ValidateDelete(const std::vector<std::string>& paths) const;
        ContentActionValidation ValidateMoveTo(const std::vector<std::string>& sources, const std::string& targetFolder) const;

        static std::string NormalizePath(std::string_view path);
        static std::string ToLowerAscii(std::string_view text);

    private:
        std::vector<ContentItemEntry> m_Items;
        std::string m_CurrentFolder;
        std::vector<std::string> m_History;
        std::size_t m_HistoryIndex = 0;

        std::string m_SearchQuery;
        std::string m_ExtensionFilter;
        bool m_ShowHidden = false;
        EContentSortMode m_SortMode = EContentSortMode::NameAsc;
        std::unordered_set<std::string> m_SelectedPaths;
    };
}
