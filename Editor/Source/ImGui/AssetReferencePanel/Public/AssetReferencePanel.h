#pragma once
#include "Editor_Includes.h"
#include "EditorPanelPluginApi.h"
#include "AssetReferenceValidator.h"
#include <chrono>
#include <cmath>
#include <future>
#include <optional>
#include <unordered_map>
#include <vector>
#include <string>
#include <string_view>

BEGIN(Editor)

enum class AssetReferenceTimingKind;

class AssetReferencePanel final
{
public:
    AssetReferencePanel() = default;
    ~AssetReferencePanel();
    void Draw(const PanelHostServicesV2& host);
    void ShowReferences(const std::filesystem::path& asset);
    void RequestScanRefresh(AssetReferenceChanges changes = { true, {} });
    void OnRelocationCommitted();
    void PrepareAssetPathRelocation(const PanelRelocationV2& relocation);
    float GetUsedByHeight() const { return m_UsedByHeight; }
    void SetUsedByHeight(float height)
    {
        if (std::isfinite(height) && height > 0.0f) m_UsedByHeight = height;
    }

private:
    using ReferencePaths = std::vector<std::filesystem::path>;
    struct ReferenceChildren
    {
        ReferencePaths Paths;
        bool AllLeaves = false;
    };
    using ReferenceAdjacency = std::unordered_map<std::filesystem::path, ReferenceChildren>;

    void DrawToolbar();
    bool DrawIssueTypeFilter();
    void DrawSummaryStats();
    void DrawIssuesTable();
    void DrawMigrationPreview();
    void DrawMigrationConfirmModal();
    void StartMigrationPreviewAsync();
    void PollMigrationTasks();
    void RebuildMigrationPreviewRows();
    void ApplyMigrationPlan();
    void IssueMissingAssetIds();
    void UpdateVisibleIssues();
    void AppendVisibleIssues(size_t first);
    void CountAddedIssues(size_t first);
    void ApplyIssueDelta(const AssetReferenceScanDelta& delta);
    void DrawReferences();
    void DrawReferenceToolbar();
    void DrawReferenceMatches(const char* labelKey, const ReferencePaths& matches, std::filesystem::path& next);
    void DrawReferenceTree(const char* labelKey, const ReferenceAdjacency& links, std::filesystem::path& next);
    void DrawReferenceChildren(const ReferenceChildren& children, const ReferenceAdjacency& links,
        ReferencePaths& ancestors, std::filesystem::path& next);
    void DrawReferenceBranch(const std::filesystem::path& path, const ReferenceAdjacency& links,
        ReferencePaths& ancestors, std::filesystem::path& next);
    void NavigateToReference(const std::filesystem::path& asset);
    void StepReferenceHistory(bool forward);
    void SetReferenceTarget(const std::filesystem::path& asset);
    void RebuildReferenceTrees(const std::vector<AssetReferenceLink>& references);
    void ApplyReferenceDelta(const AssetReferenceScanDelta& delta);
    static void UpdateReferenceLeaves(ReferenceChildren& children, const ReferenceAdjacency& links);
    void UpdateReferenceMatches();
    void CollectReferenceMatches(const ReferenceAdjacency& links, std::wstring_view query, ReferencePaths& matches) const;

    void RunValidation(AssetReferenceTimingKind kind);
    void FixSelectedIssue(size_t index);
    void FixAllSafe();
    void ReportRepairResult(size_t count);
    void Notify(const char* messageKey) const;
private:
    const PanelHostServicesV2* m_Host = nullptr;
    AssetReferenceScan m_Scan;
    AssetReferenceScanIndex m_ScanIndex;
    struct MigrationPreviewRow
    {
        std::string Source;
        std::string Target;
    };
    struct MigrationPreviewTaskResult
    {
        AssetReferenceMigrationPreview Preview;
        ProjectReferenceMigrationPlan Plan;
        std::vector<MigrationPreviewRow> Rows;
    };

    AssetReferenceMigrationPreview m_MigrationPreview;
    std::vector<MigrationPreviewRow> m_MigrationPreviewRows;
    ProjectReferenceMigrationPlan m_MigrationPlan;
    AssetReferenceMigrationApplyReport m_MigrationApplyReport;
    AssetReferenceIdIssueReport m_MigrationIdIssueReport;
    std::future<MigrationPreviewTaskResult> m_MigrationPreviewFuture;
    std::future<AssetReferenceIdIssueReport> m_MigrationIssueFuture;
    bool m_MigrationPreviewPending = false;
    bool m_MigrationIssuePending = false;
    AssetReferenceChanges m_PendingScanChanges;
    std::size_t m_IncrementalScans = 0;
    std::vector<size_t> m_VisibleIssueIndices;
    std::unordered_map<EAssetReferenceIssueType, size_t> m_IssueTypeCounts;
    size_t m_FixableIssueCount = 0;
    std::filesystem::path m_ReferenceTarget;
    ReferencePaths m_BackTargets;
    ReferencePaths m_ForwardTargets;
    ReferenceAdjacency m_Dependencies;
    ReferenceAdjacency m_Users;
    ReferencePaths m_MatchingDependencies;
    ReferencePaths m_MatchingUsers;
    float m_UsedByHeight = 180.0f;
    char m_ReferenceSearch[256] = "";
    bool m_ReferenceSearchDirty = false;
    bool m_SelectReferencesTab = false;
    std::optional<std::chrono::steady_clock::time_point> m_ScanAfter;
    bool m_HasScanned = false;
    bool m_HasMigrationPreview = false;
    bool m_HasMigrationPlan = false;
    bool m_HasMigrationApplyReport = false;
    bool m_HasMigrationIdIssueReport = false;
    bool m_OpenMigrationConfirmModal = false;
    bool m_ReferenceTargetMissing = false;
    size_t m_IssueFilterIndex = 0;
    char m_SearchFilter[128] = "";
    std::string m_StatusMessage;
    size_t m_FixedCount = 0;
};

END
