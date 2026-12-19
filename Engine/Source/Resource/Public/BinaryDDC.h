#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Result.h"
#include "Types.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace archive
{
    class BeveArchive;
    struct ArchiveResult;
}

BEGIN(Engine)

inline constexpr uint32 BDDC_MAGIC = 0x43444442u; // "BDDC" ('B' | ('D' << 8) | ('D' << 16) | ('C' << 24))
inline constexpr uint32 BDDC_HEADER_VERSION = 1u;
inline constexpr size_t BDDC_HEADER_SIZE = 48u;
inline constexpr uint32 BDDC_FLAG_COMPRESSED_LZ4 = 1u << 0;
inline constexpr uint64 BDDC_MAX_ENTRY_BYTES = 512ULL * 1024 * 1024; // 512 MB safety cap
inline constexpr size_t BDDC_MIN_COMPRESS_BYTES = 64u;

struct DDCKey
{
    std::string AssetUri;
    std::string AssetType;
    uint64 ContentHash = 0;
    uint32 FormatVersion = 1;

    bool operator==(const DDCKey&) const = default;
};

struct DDCStats
{
    uint64 HitCount = 0;
    uint64 MissCount = 0;
    uint64 PutCount = 0;
    uint64 CompressedPutCount = 0;
    uint64 CorruptionCount = 0;
    uint64 EvictionCount = 0;
    uint64 BytesRead = 0;
    uint64 BytesWritten = 0;
};

// Content-addressed binary Derived Data Cache (.bam/ddc/ or configurable root).
// Stores cooked binary payloads with BDDC header, IEEE CRC32 integrity checks, and optional LZ4 compression.
// Thread-safe for concurrent TryGet/Put/Invalidate/EvictIfExceedsBudget calls.
class ENGINE_API BinaryDDC final
{
    NO_COPY(BinaryDDC)
public:
    BinaryDDC();
    explicit BinaryDDC(std::filesystem::path rootDirectory);
    ~BinaryDDC() = default;

    [[nodiscard]] static BinaryDDC& Get() noexcept;

    void SetRootDirectory(const std::filesystem::path& rootDirectory);
    [[nodiscard]] std::filesystem::path GetRootDirectory() const;

    void SetEnabled(bool enabled) noexcept;
    [[nodiscard]] bool IsEnabled() const noexcept;

    [[nodiscard]] bool TryGet(const DDCKey& key, std::vector<uint8_t>& outBytes) const;
    bool Put(const DDCKey& key, std::span<const uint8_t> bytes, bool enableCompression = true);
    bool Invalidate(const DDCKey& key);
    [[nodiscard]] bool Contains(const DDCKey& key) const;

    // Evicts least-recently-used entries until total disk usage under root <= maxBytes.
    // Returns number of evicted files.
    size_t EvictIfExceedsBudget(uint64 maxBytes);

    // Removes all cached .bddc files under root and clears access tracking.
    void Clear();

    [[nodiscard]] std::filesystem::path GetEntryFilePath(const DDCKey& key) const;
    [[nodiscard]] uint64 GetTotalDiskBytes() const;

    [[nodiscard]] DDCStats GetStats() const;
    void ResetStats();

    // Fast-load helper: loads a JSON document via BinaryDDC-cached BEVE binary.
    // On hit, skips JSON parsing and decodes cached BEVE directly into outArchive.
    // On miss, parses JSON once, cooks to BEVE, caches in BinaryDDC, and decodes outArchive.
    [[nodiscard]] archive::ArchiveResult LoadJsonBytesAsBeveCached(
        std::string_view assetUri,
        std::string_view assetType,
        std::span<const uint8_t> rawJsonBytes,
        archive::BeveArchive& outArchive,
        uint32 formatVersion = 1,
        bool* outWasCacheHit = nullptr);

    [[nodiscard]] static uint64 ComputeContentHash64(std::span<const uint8_t> bytes) noexcept;
    [[nodiscard]] static uint64 ComputeContentHash64(std::string_view text) noexcept;
    [[nodiscard]] static uint64 ComputeKeyHash64(const DDCKey& key) noexcept;
    [[nodiscard]] static uint32 ComputeCrc32(std::span<const uint8_t> bytes) noexcept;

private:
    [[nodiscard]] std::filesystem::path ResolveRootLocked() const;
    [[nodiscard]] std::filesystem::path BuildEntryPathLocked(const DDCKey& key, uint64& outKeyHash) const;

private:
    mutable std::shared_mutex m_Mutex;
    std::filesystem::path m_RootDirectory;
    bool m_HasExplicitRoot = false;
    std::atomic<bool> m_Enabled{ true };

    mutable std::mutex m_MetaMutex;
    mutable uint64 m_AccessCounter = 0;
    mutable std::unordered_map<std::string, uint64> m_AccessOrder;
    mutable DDCStats m_Stats{};
};

END
