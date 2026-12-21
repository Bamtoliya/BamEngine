#pragma once

#include "EditorBridgeProtocol.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct ModelImportDesc;

namespace Editor
{
    // EditorBridgeService에서 분리한 단일·다중 애셋 비동기 임포트 큐 및 상태 조회 전담 핸들러.
    class EditorBridgeAssetImport final
    {
    public:
        EditorBridgeAssetImport();
        ~EditorBridgeAssetImport();

        EditorBridgeAssetImport(const EditorBridgeAssetImport&) = delete;
        EditorBridgeAssetImport& operator=(const EditorBridgeAssetImport&) = delete;

        void Reset();

        BridgeRpcResponse HandleAssetsImport(const BridgeJsonObject& params);
        BridgeRpcResponse HandleAssetsImportStatus(const BridgeJsonObject& params) const;
        BridgeRpcResponse HandleReimportModel(const std::filesystem::path& sourcePath);

    private:
        enum class ItemStatus
        {
            Queued,
            Running,
            Succeeded,
            Failed,
        };

        enum class ItemKind
        {
            Model,
            Texture,
            Animation,
            Shader,
            Sprite,
            DirectCopy,
            Unsupported,
        };

        struct ImportItemState
        {
            std::filesystem::path SourcePath;
            std::filesystem::path DestDir;
            std::filesystem::path SnapshotRoot;
            std::string SourcePathUtf8;
            std::string DestDirUri;
            ItemKind Kind = ItemKind::Unsupported;
            ItemStatus Status = ItemStatus::Queued;
            bool Overwrite = true;
            bool HasCustomModelOptions = false;
            std::shared_ptr<ModelImportDesc> ModelOptions;
            std::string ResultText;
            std::string ErrorCode;
            std::string ErrorMessage;
            std::chrono::steady_clock::time_point StartedAt{};
            double DurationMs = 0.0;
            std::size_t CreatedAssetCount = 0;
            std::vector<std::string> CreatedAssets;
            std::unordered_map<std::wstring, std::filesystem::file_time_type> PreImportSnapshot;
        };

        struct ImportJobState
        {
            std::string JobId;
            std::string CreatedAtUtc;
            std::vector<ImportItemState> Items;
        };

        struct QueuedWorkItem
        {
            std::weak_ptr<ImportJobState> Job;
            std::size_t ItemIndex = 0;
        };

        void DispatchNext();
        void PruneOldJobs();
        static BridgeJsonObject BuildJobJson(const ImportJobState& job, bool includeItems);
        static const char* ItemStatusToString(ItemStatus status);
        static const char* ItemKindToString(ItemKind kind);

        std::shared_ptr<bool> m_AliveToken;
        std::uint64_t m_NextJobId = 1;
        bool m_HasActiveAsyncItem = false;
        std::deque<std::shared_ptr<ImportJobState>> m_Jobs;
        std::deque<QueuedWorkItem> m_WorkQueue;
    };
}
