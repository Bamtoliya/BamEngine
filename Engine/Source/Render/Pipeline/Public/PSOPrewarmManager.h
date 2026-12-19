#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "RHIPipeline.h"
#include "Result.h"
#include "Types.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

BEGIN(Engine)

class PipelineManager;
class RHI;

inline constexpr uint32 PSO_MANIFEST_MAGIC = 0x4D4F5350u; // "PSOM"
inline constexpr uint32 PSO_MANIFEST_VERSION = 1u;
inline constexpr size_t PSO_MANIFEST_HEADER_SIZE = 16u;

struct PSOBlendStateRecord
{
    bool Enable = false;
    bool EnableColorWriteMask = true;
    uint8 SrcColor = 0;
    uint8 DstColor = 0;
    uint8 ColorBlendOp = 0;
    uint8 SrcAlpha = 0;
    uint8 DstAlpha = 0;
    uint8 AlphaBlendOp = 0;
    uint8 ColorWriteMask = 0x0F;

    bool operator==(const PSOBlendStateRecord&) const = default;
};

struct PSORasterStateRecord
{
    uint8 PipelineType = 0;
    uint8 FillMode = 0;
    uint8 CullMode = 0;
    uint8 FrontFace = 0;
    uint8 Topology = 0;
    bool DepthClipEnable = true;

    bool operator==(const PSORasterStateRecord&) const = default;
};

struct PSODepthStencilStateRecord
{
    bool DepthTestEnable = true;
    bool DepthWriteEnable = true;
    uint8 DepthCompareOp = 0;
    bool StencilTestEnable = false;
    uint8 StencilReadMask = 0xFF;
    uint8 StencilWriteMask = 0xFF;
    uint8 StencilFailOp = 0;
    uint8 StencilDepthFailOp = 0;
    uint8 StencilPassOp = 0;
    uint8 StencilCompareOp = 0;

    bool operator==(const PSODepthStencilStateRecord&) const = default;
};

struct PSOManifestEntry
{
    uint64 PipelineKey = 0;
    uint64 ShaderHash = 0;
    uint64 VertexLayoutHash = 0;
    uint64 RenderTargetFormatHash = 0;
    uint32 ColorAttachmentCount = 1;
    std::array<uint16, MAX_RENDER_TARGET_COUNT> ColorAttachmentFormats{};
    uint16 DepthStencilAttachmentFormat = 0;
    PSOBlendStateRecord BlendState{};
    PSORasterStateRecord RasterState{};
    PSODepthStencilStateRecord DepthStencilState{};
    std::string DebugName;

    bool operator==(const PSOManifestEntry&) const = default;
};

// Collects created graphics/compute PSO descriptions into a deterministic manifest
// (.bam/cache/pso_manifest.bin or cooked .bampak entry) and pre-warms them via JobSystem.
class ENGINE_API PSOPrewarmManager final
{
    NO_COPY(PSOPrewarmManager)
public:
    using PipelineDescResolver = std::function<bool(const PSOManifestEntry& entry, RHIPipelineDesc& outDesc)>;
    using PrewarmCallback = std::function<bool(const PSOManifestEntry& entry)>;

    PSOPrewarmManager() = default;
    ~PSOPrewarmManager();

    // Builds a deterministic manifest record from a live RHIPipelineDesc.
    [[nodiscard]] static PSOManifestEntry BuildEntryFromDesc(
        const RHIPipelineDesc& desc,
        std::string_view debugName = {});

    [[nodiscard]] static std::filesystem::path GetDefaultManifestPath();

    // Records a PSO from a live RHIPipelineDesc (caches the desc in memory for same-session prewarm).
    uint64 RecordPipeline(const RHIPipelineDesc& desc, std::string_view debugName = {});

    // Records a pre-built manifest entry directly (e.g., deserialized or offline collected).
    bool RecordEntry(const PSOManifestEntry& entry);

    [[nodiscard]] size_t GetRecordedCount() const;
    [[nodiscard]] std::vector<PSOManifestEntry> GetEntries() const;
    [[nodiscard]] std::optional<PSOManifestEntry> FindEntry(uint64 pipelineKey) const;
    void ClearEntries();

    // Binary manifest persistence (supports disk paths and mounted .bampak URIs on load).
    [[nodiscard]] EResult SerializeManifest(std::vector<uint8_t>& outBytes) const;
    [[nodiscard]] EResult DeserializeManifest(std::span<const uint8_t> bytes, bool mergeExisting = false);
    [[nodiscard]] EResult SaveManifest(const std::filesystem::path& path = {}) const;
    [[nodiscard]] EResult LoadManifest(const std::filesystem::path& path = {}, bool mergeExisting = false);

    // Pre-compiles collected PSOs before first frame render (optionally async via JobSystem).
    [[nodiscard]] EResult PrewarmManifest(
        PipelineManager* pipelineManager,
        RHI* rhi,
        bool asyncViaJobSystem = true,
        PipelineDescResolver descResolver = nullptr,
        PrewarmCallback customCompiler = nullptr);

    void WaitForPrewarm();

    [[nodiscard]] uint32 GetTotalCount() const noexcept { return m_TotalCount.load(std::memory_order_acquire); }
    [[nodiscard]] uint32 GetCompiledCount() const noexcept { return m_CompiledCount.load(std::memory_order_acquire); }
    [[nodiscard]] uint32 GetFailedCount() const noexcept { return m_FailedCount.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsComplete() const noexcept { return m_Complete.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsPrewarming() const noexcept { return m_InProgress.load(std::memory_order_acquire); }
    [[nodiscard]] f32 GetProgress() const noexcept;

private:
    struct RecordedSlot
    {
        PSOManifestEntry Entry;
        std::optional<RHIPipelineDesc> CachedDesc;
    };

    mutable std::mutex m_EntriesMutex;
    std::unordered_map<uint64, RecordedSlot> m_Entries;

    mutable std::mutex m_StateMutex;
    std::condition_variable m_CompleteCv;
    std::atomic<uint32> m_TotalCount{ 0 };
    std::atomic<uint32> m_CompiledCount{ 0 };
    std::atomic<uint32> m_FailedCount{ 0 };
    std::atomic<bool> m_InProgress{ false };
    std::atomic<bool> m_Complete{ true };
};

END
